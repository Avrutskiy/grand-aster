#include "adapter.hpp"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "public.sdk/source/vst/vsteditcontroller.h"
#ifdef _WIN32
#include <windows.h>
#include <intrin.h>
#else
#include <chrono>
#include <dlfcn.h>
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
const FUID processorID(0x7FC3DC53, 0x38734839, 0xA755625A, 0x6C2993A4);
const FUID controllerID(0x26EA44AA, 0xAD194272, 0xA64D624F, 0xAF854595);
constexpr double defaultLevel = 52. / 72.;
bool readLevel(IBStream *s, double &x) {
    int32 size = 0;
    return s && s->read(&x, sizeof x, &size) == kResultOk && size == sizeof x && std::isfinite(x) &&
           x >= 0 && x <= 1;
}

std::filesystem::path resources() {
#ifdef _WIN32
    HMODULE module = nullptr;
    std::vector<wchar_t> buf(32768);
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&resources), &module))
        throw std::runtime_error("Cannot locate Grand Aster");
    auto n = GetModuleFileNameW(module, buf.data(), DWORD(buf.size()));
    if (!n || n >= buf.size())
        throw std::runtime_error("Invalid bundle path");
    std::filesystem::path binary(buf.data());
#else
    Dl_info info{};
    if (!dladdr(reinterpret_cast<const void *>(&resources), &info) || !info.dli_fname)
        throw std::runtime_error("Cannot locate Grand Aster");
    std::filesystem::path binary(info.dli_fname);
#endif
    return binary.parent_path().parent_path() / "Resources";
}

class Controller final : public EditController, public IMidiMapping {
  public:
    static FUnknown *create(void *) { return static_cast<IEditController *>(new Controller); }
    DELEGATE_REFCOUNT(EditController)
    tresult PLUGIN_API queryInterface(const char *iid, void **obj) override {
        QUERY_INTERFACE(iid, obj, IMidiMapping::iid, IMidiMapping)
        return EditController::queryInterface(iid, obj);
    }
    tresult PLUGIN_API initialize(FUnknown *ctx) override {
        auto rc = EditController::initialize(ctx);
        if (rc != kResultOk)
            return rc;
        parameters.addParameter(
            new RangeParameter(STR16("Output gain"), 0, STR16("dB"), -60., 12., -8.));
        parameters.addParameter(STR16("Sustain"), nullptr, 1, 0., 0, 64);
        parameters.addParameter(STR16("All sound off"), nullptr, 0, 0., 0, 120);
        parameters.addParameter(STR16("All notes off"), nullptr, 0, 0., 0, 123);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentState(IBStream *s) override {
        double v;
        return readLevel(s, v) ? setParamNormalized(0, v) : kResultFalse;
    }
    tresult PLUGIN_API getMidiControllerAssignment(int32 bus, int16 ch, CtrlNumber cc,
                                                   ParamID &id) override {
        if (bus || ch < 0 || ch >= 16 || (cc != 64 && cc != 120 && cc != 123))
            return kResultFalse;
        id = cc;
        return kResultOk;
    }
};

#ifdef __APPLE__
// Realtime mode is also used by scanners and by hosts rendering ahead.
// Observe the interval outside the plugin as well as the callback cadence.
struct CallbackPacing {
    using Clock = std::chrono::steady_clock;
    Clock::time_point previousEntry{}, previousReturn{};
    double previousPeriod = 0;
    int score = 0;
    bool paced = false;

    bool observe(Clock::time_point entry, int frames, double rate, bool realtime) {
        if (!realtime) {
            *this = {};
            return false;
        }
        if (previousPeriod > 0) {
            const double interval = std::chrono::duration<double>(entry - previousEntry).count();
            const double gap = std::chrono::duration<double>(entry - previousReturn).count();
            const bool regular = interval >= .65 * previousPeriod &&
                                 interval <= 1.6 * previousPeriod && gap >= previousPeriod / 32;
            score = std::clamp(score + (regular ? 1 : -1), 0, 6);
            if (score >= 3)
                paced = true;
            else if (score == 0)
                paced = false;
        }
        previousEntry = entry;
        previousPeriod = frames / rate;
        return paced;
    }
};
#endif

class Piano final : public AudioEffect {
    aster::Inbox input;
    std::unique_ptr<aster::Adapter> piano;
    double rate = 0;
    std::atomic<double> level{defaultLevel};
#ifdef __APPLE__
    CallbackPacing pacing;
#endif

  public:
    Piano() { setControllerClass(controllerID); }
    static FUnknown *create(void *) { return static_cast<IAudioProcessor *>(new Piano); }
    tresult PLUGIN_API initialize(FUnknown *ctx) override {
        auto rc = AudioEffect::initialize(ctx);
        if (rc != kResultOk)
            return rc;
        addEventInput(STR16("MIDI"), 16);
        addAudioOutput(STR16("Stereo"), SpeakerArr::kStereo);
        return kResultOk;
    }
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement *, int32 ins, SpeakerArrangement *out,
                                          int32 outs) override {
        return !ins && outs == 1 && out && *out == SpeakerArr::kStereo ? kResultOk : kResultFalse;
    }
    tresult PLUGIN_API setActive(TBool active) override {
#ifdef __APPLE__
        pacing = {};
#endif
        if (active) {
#ifdef _WIN32
            int cpu[4]{};
            __cpuid(cpu, 1);
            if (!(cpu[2] & (1 << 12)) || !IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE))
                return kResultFalse;
#endif
            double hz = processSetup.sampleRate;
            if (!(hz >= 1000 && hz <= 1500000))
                return kResultFalse;
            if (!piano || rate != hz) {
                try {
                    piano.reset();
                    piano = std::make_unique<aster::Adapter>(resources(), hz);
                    rate = hz;
                } catch (const std::exception &e) {
                    fprintf(stderr, "Grand Aster: %s\n", e.what());
                    return kResultFalse;
                }
            }
        } else if (piano) {
            input.clear();
            piano->reset();
        }
        return AudioEffect::setActive(active);
    }
    tresult PLUGIN_API setProcessing(TBool on) override {
#ifdef __APPLE__
        pacing = {};
#endif
        if (!on && piano) {
            input.clear();
            piano->reset();
        }
        return kResultOk;
    }
    uint32 PLUGIN_API getLatencySamples() override {
        auto hz = processSetup.sampleRate;
        return hz > 0 ? uint32(std::lround(aster::latency(hz) * hz)) : aster::lead + aster::forceDelay;
    }
    uint32 PLUGIN_API getTailSamples() override { return uint32(std::ceil(20 * rate)); }
    tresult PLUGIN_API setState(IBStream *s) override {
        double v;
        if (!readLevel(s, v))
            return kResultFalse;
        level = v;
        return kResultOk;
    }
    tresult PLUGIN_API getState(IBStream *s) override {
        double v = level.load();
        int32 n = 0;
        return s && s->write(&v, sizeof v, &n) == kResultOk && n == sizeof v ? kResultOk
                                                                             : kResultFalse;
    }
    tresult PLUGIN_API process(ProcessData &d) override {
#ifdef __APPLE__
        const auto entry = CallbackPacing::Clock::now();
#endif
        if (auto *changes = d.inputParameterChanges) {
            for (int32 j = 0; j < changes->getParameterCount(); ++j) {
                auto *q = changes->getParameterData(j);
                if (!q)
                    continue;
                for (int32 i = 0; i < q->getPointCount(); ++i) {
                    int32 t;
                    double v;
                    if (q->getPoint(i, t, v) != kResultOk || !std::isfinite(v))
                        continue;
                    auto id = q->getParameterId();
                    if (id == 0)
                        level = std::clamp(v, 0., 1.);
                    else if (id == 64)
                        input.push(std::max(t, 0), 0, v >= .5);
                    else if (id == 120 || id == 123)
                        input.push(std::max(t, 0), id, 0);
                }
            }
        }
        if (auto *events = d.inputEvents) {
            for (int32 i = 0; i < events->getEventCount(); ++i) {
                Event e{};
                if (events->getEvent(i, e) != kResultOk || e.busIndex != 0)
                    continue;
                int key, vel = 0;
                if (e.type == Event::kNoteOnEvent) {
                    key = e.noteOn.pitch;
                    if (!std::isfinite(e.noteOn.velocity))
                        continue;
                    if (e.noteOn.velocity > 0)
                        vel = std::max(1, int(std::lround(127 * std::min(e.noteOn.velocity, 1.f))));
                } else if (e.type == Event::kNoteOffEvent)
                    key = e.noteOff.pitch;
                else
                    continue;
                if (key >= 21 && key <= 108)
                    input.push(std::max(e.sampleOffset, 0), key + (vel ? 128 : 0), vel);
            }
        }
        if (!d.numSamples || !d.numOutputs)
            return kResultOk;
        if (!piano || d.numSamples < 0 || d.symbolicSampleSize != kSample32 || !d.outputs ||
            d.outputs[0].numChannels != 2)
            return kResultFalse;
        auto **out = d.outputs[0].channelBuffers32;
        if (!out || !out[0] || !out[1])
            return kResultFalse;
        d.outputs[0].silenceFlags = 0;
        double gain = std::pow(10., (level.load() * 72. - 60.) / 20.);
        const bool offline = d.processMode != kRealtime;
#ifdef __APPLE__
        const bool paced = pacing.observe(entry, d.numSamples, rate, !offline);
        const bool ok = piano->render(input, out[0], out[1], d.numSamples, gain, offline, paced);
        pacing.previousReturn = CallbackPacing::Clock::now();
#else
        const bool ok = piano->render(input, out[0], out[1], d.numSamples, gain, offline);
#endif
        if (ok)
            return kResultOk;
        std::fill_n(out[0], d.numSamples, 0.f);
        std::fill_n(out[1], d.numSamples, 0.f);
        input.clear();
        piano->reset();
        return kResultFalse;
    }
};
} // namespace
BEGIN_FACTORY_DEF("Avrutskiy", "https://github.com/Avrutskiy/grand-aster", "")
DEF_CLASS2(INLINE_UID_FROM_FUID(processorID), PClassInfo::kManyInstances, kVstAudioEffectClass,
           "Grand Aster", 0, "Instrument|Piano", "0.1.0-rc.7", kVstVersionString, Piano::create)
DEF_CLASS2(INLINE_UID_FROM_FUID(controllerID), PClassInfo::kManyInstances,
           kVstComponentControllerClass, "Grand Aster Controller", 0, "", "0.1.0-rc.7",
           kVstVersionString, Controller::create)
END_FACTORY
