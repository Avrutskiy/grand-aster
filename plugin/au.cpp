#include "adapter.hpp"
#include <AudioUnitSDK/AUPlugInDispatch.h>
#include <AudioUnitSDK/MusicDeviceBase.h>
#include <dlfcn.h>
#include <cstdio>

namespace {
// Resolve resources relative to the loaded executable, even in a sandboxed
// out-of-process host. No paths or device settings come from the environment.
std::filesystem::path resources() {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<const void *>(&resources), &info) || !info.dli_fname)
        throw std::runtime_error("Cannot locate the instrument bundle");
    return std::filesystem::path(info.dli_fname).parent_path().parent_path() / "Resources";
}
} // namespace
class GrandAster final : public ausdk::MusicDeviceBase {
    std::atomic<UInt32> offline{0};
    aster::Inbox input;
    std::unique_ptr<aster::Adapter> adapter;
    unsigned rate() { return unsigned(Output(0).GetStreamFormat().mSampleRate); }

  public:
    explicit GrandAster(AudioComponentInstance ci) : MusicDeviceBase(ci, 0, 1) {
        CreateElements();
        Globals()->SetParameter(0, -8.f);
    }
    bool CanScheduleParameters() const noexcept override { return false; }
    bool StreamFormatWritable(AudioUnitScope scope, AudioUnitElement bus) override {
        return scope == kAudioUnitScope_Output && bus == 0;
    }
    UInt32 SupportedNumChannels(const AUChannelInfo **info) override {
        static const AUChannelInfo layout{0, 2};
        if (info)
            *info = &layout;
        return 1;
    }
    bool ValidFormat(AudioUnitScope scope, AudioUnitElement bus,
                     const AudioStreamBasicDescription &fmt) override {
        double hz = fmt.mSampleRate;
        return fmt.mChannelsPerFrame == 2 && hz >= 32000 && hz <= 192000 && hz == std::floor(hz) &&
               AUBase::ValidFormat(scope, bus, fmt);
    }
    OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope s, AudioUnitElement e,
                             UInt32 &size, bool &writable) override {
        if (id == kAudioUnitProperty_OfflineRender && s == kAudioUnitScope_Global && !e) {
            size = sizeof(UInt32);
            writable = true;
            return noErr;
        }
        return MusicDeviceBase::GetPropertyInfo(id, s, e, size, writable);
    }
    OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope s, AudioUnitElement e,
                         void *data) override {
        if (id == kAudioUnitProperty_OfflineRender && s == kAudioUnitScope_Global && !e) {
            *static_cast<UInt32 *>(data) = offline.load();
            return noErr;
        }
        return MusicDeviceBase::GetProperty(id, s, e, data);
    }
    OSStatus SetProperty(AudioUnitPropertyID id, AudioUnitScope s, AudioUnitElement e,
                         const void *data, UInt32 size) override {
        if (id == kAudioUnitProperty_OfflineRender && s == kAudioUnitScope_Global && !e) {
            if (size != sizeof(UInt32) || !data)
                return kAudioUnitErr_InvalidPropertyValue;
            offline = *static_cast<const UInt32 *>(data) != 0;
            return noErr;
        }
        return MusicDeviceBase::SetProperty(id, s, e, data, size);
    }
    Float64 GetLatency() noexcept override { return aster::latency(rate()); }
    bool SupportsTail() noexcept override { return true; }
    Float64 GetTailTime() noexcept override { return 20.; }
    OSStatus GetParameterInfo(AudioUnitScope scope, AudioUnitParameterID id,
                              AudioUnitParameterInfo &info) override {
        if (scope != kAudioUnitScope_Global || id != 0)
            return kAudioUnitErr_InvalidParameter;
        info = {};
        std::snprintf(info.name, sizeof(info.name), "Output gain");
        info.cfNameString = CFSTR("Output gain");
        info.unit = kAudioUnitParameterUnit_Decibels;
        info.minValue = -60;
        info.maxValue = 12;
        info.defaultValue = -8;
        info.flags = kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable |
                     kAudioUnitParameterFlag_HasCFNameString;
        return noErr;
    }
    OSStatus Initialize() override {
        try {
            input.clear();
            adapter = std::make_unique<aster::Adapter>(resources(), rate());
            return noErr;
        } catch (const std::exception &e) {
            std::fprintf(stderr, "Grand Aster: %s\n", e.what());
        } catch (...) {
        }
        return kAudioUnitErr_FailedInitialization;
    }
    void Cleanup() override {
        adapter.reset();
        input.clear();
    }
    OSStatus Reset(AudioUnitScope s, AudioUnitElement e) override {
        input.clear();
        if (adapter)
            adapter->reset();
        return BaseReset(s, e);
    }
    OSStatus HandleMIDIEvent(UInt8 status, UInt8, UInt8 key, UInt8 value,
                             UInt32 offset) noexcept override {
        if (value > 127)
            return noErr;
        if ((status == 0x90 || status == 0x80) && key >= 21 && key <= 108) {
            if (status == 0x90 && value)
                input.push(offset, key + 128, value);
            else
                input.push(offset, key, 0);
        } else if (status == 0xb0) {
            if (key == 64)
                input.push(offset, 0, value >= 64 ? 1. : 0.);
            else if (key == 120 || key == 123)
                input.push(offset, key, 0.);
        }
        return noErr;
    }
    OSStatus Render(AudioUnitRenderActionFlags &, const AudioTimeStamp &,
                    UInt32 frames) noexcept override {
        if (!adapter)
            return kAudioUnitErr_Uninitialized;
        auto &buffers = Output(0).GetBufferList();
        if (buffers.mNumberBuffers != 2)
            return kAudioUnitErr_FormatNotSupported;
        auto l = static_cast<float *>(buffers.mBuffers[0].mData);
        auto r = static_cast<float *>(buffers.mBuffers[1].mData);
        if (!l || !r)
            return kAudioUnitErr_InvalidPropertyValue;
        float db = GetParameterRT(0);
        if (!std::isfinite(db))
            db = -8.f;
        if (adapter->render(input, l, r, frames, std::pow(10., std::clamp(db, -60.f, 12.f) / 20.),
                            offline.load()))
            return noErr;
        std::fill_n(l, frames, 0.f);
        std::fill_n(r, frames, 0.f);
        adapter->reset();
        return kAudioUnitErr_CannotDoInCurrentContext;
    }
};
AUSDK_COMPONENT_ENTRY(ausdk::AUMusicDeviceFactory, GrandAster)
