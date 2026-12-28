#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif
#include "../plugin/latency.hpp"
constexpr int leadCallbacks = (aster::lead + 511) / 512;
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <thread>
#include <vector>
using namespace Steinberg;
using namespace Steinberg::Vst;
using Clock = std::chrono::steady_clock;

// Sum CPU time across the plug-in, host and worker threads. MSVC's clock()
// measures wall time, so use the process counters directly on Windows.
static double cpuSeconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return NAN;
    auto seconds = [](FILETIME t) {
        return (double(t.dwHighDateTime) * 4294967296. + t.dwLowDateTime) * 1.e-7;
    };
    return seconds(kernel) + seconds(user);
#else
    const auto ticks = std::clock();
    return ticks == std::clock_t(-1) ? NAN : double(ticks) / CLOCKS_PER_SEC;
#endif
}

int main(int argc, char **argv) {
    if (argc < 2)
        return 1;
    std::string error;
    auto module = VST3::Hosting::Module::create(argv[1], error);
    if (!module) {
        fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    auto &factory = module->getFactory();
    auto plugin = factory.createInstance<IComponent>(factory.classInfos().at(0).ID());
    if (!plugin || plugin->initialize(nullptr) != kResultOk)
        return 2;
    IAudioProcessor *p = nullptr;
    if (plugin->queryInterface(IAudioProcessor::iid, (void **)&p) != kResultOk)
        return 3;
    const bool paced = argc > 2 && std::string(argv[2]) == "--timing";
    const bool dense = argc > 2 && std::string(argv[2]) == "--dense";
    int mode = paced ? kRealtime : kOffline;
    ProcessSetup setup{mode, kSample32, 512, 48000};
    const auto loading = Clock::now();
    if (p->setupProcessing(setup) != kResultOk || plugin->setActive(true) != kResultOk ||
        p->getLatencySamples() != aster::lead + aster::forceDelay)
        return 4;
    p->setProcessing(true);
    const auto activation = std::chrono::duration<double>(Clock::now() - loading).count();
    EventList events(64);
    ParameterChanges params;
    float l[512], r[512], *channels[] = {l, r};
    AudioBusBuffers bus;
    bus.numChannels = 2;
    bus.channelBuffers32 = channels;
    ProcessData d;
    d.processMode = mode;
    d.numOutputs = 1;
    d.outputs = &bus;
    d.inputEvents = &events;
    d.inputParameterChanges = &params;
    d.numSamples = 512;
    const int blocks = paced ? 750 : (dense ? 375 : 100) + leadCallbacks;
    std::vector<float> capture(blocks * 1024);
    int over = 0, late = 0;
    double peak = 0;
#ifdef _WIN32
    struct Timer {
        Timer() {
            timeBeginPeriod(1);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        }
        ~Timer() { timeEndPeriod(1); }
    } timer;
#endif
    const auto cpu = cpuSeconds();
    auto origin = Clock::now();
    for (int j = 0; j < blocks; j++) {
        auto start = origin + std::chrono::nanoseconds(j * 512LL * 1000000000 / 48000);
        if (paced)
            std::this_thread::sleep_until(start);
        auto begin = Clock::now();
        events.clear();
        params.clearQueue();
        auto cc = [&](ParamID id, double v) {
            int32 idx;
            params.addParameterData(id, idx)->addPoint(0, v, idx);
        };
        auto note = [&](int key, bool down) {
            Event e{};
            if (down) {
                e.type = Event::kNoteOnEvent;
                e.noteOn.pitch = key;
                e.noteOn.velocity = 64.f / 127;
                e.noteOn.noteId = -1;
            } else {
                e.type = Event::kNoteOffEvent;
                e.noteOff.pitch = key;
                e.noteOff.noteId = -1;
            }
            events.addEvent(e);
        };
        if (!j)
            cc(0, 60. / 72);
        if (dense) {
            // Four seconds of sustained load, identical MIDI on every host.
            if (!j) {
                for (int key = 32; key < 96; ++key)
                    note(key, true);
                if (events.getEventCount() != 64)
                    return 10;
            }
        } else if (paced) {
            if (j % 192 == 0)
                cc(64, 1);
            if (j % 192 == 180)
                cc(64, 0);
            if (j % 12 == 0) {
                if (j >= 48)
                    note(48 + ((j - 48) / 12) % 14, false);
                note(48 + (j / 12) % 14, true);
            }
        } else if (j == 25 || j == 75)
            note(64, j == 25);
        if (p->process(d) != kResultOk) {
            fprintf(stderr, "render failed at block %d\n", j);
            return 5;
        }
        auto end = Clock::now();
        const auto budget = std::chrono::nanoseconds(10666667);
        if (end > begin + budget)
            ++over;
        if (end > start + budget)
            ++late;
        for (int i = 0; i < 512; i++)
            for (int c = 0; c < 2; c++) {
                float x = channels[c][i];
                if (!std::isfinite(x) || (!paced && j * 512 + i < (dense ? 0 : 25 * 512) + aster::lead && x != 0))
                    return 6;
                peak = std::max(peak, std::abs(double(x)));
                capture[j * 1024 + i * 2 + c] = x;
            }
    }
    printf("peak %.7g, wall %.3fs", peak,
           std::chrono::duration<double>(Clock::now() - origin).count());
    if (dense)
        printf(", CPU %.3fs, activation %.3fs, latency %u samples", cpuSeconds() - cpu,
               activation, unsigned(p->getLatencySamples()));
    if (paced)
        printf(", %d overruns and %d scheduled misses / %d buffers", over, late, blocks);
    puts("");
    const int path = dense ? 3 : 2;
    if (!paced && argc > path) {
        auto f = fopen(argv[path], "wbx");
        if (!f)
            return 7;
        const auto count = capture.size() - leadCallbacks * 1024;
        if (fwrite(capture.data() + aster::lead * 2, 4, count, f) != count)
            return 8;
        fclose(f);
    }
    p->setProcessing(false);
    plugin->setActive(false);
    p->release();
    plugin->terminate();
    return peak > .001 ? 0 : 9;
}
