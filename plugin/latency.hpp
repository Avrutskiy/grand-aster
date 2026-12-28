#pragma once
#ifndef ASTER_LOW_LATENCY
#define ASTER_LOW_LATENCY 0
#endif

// Keep the host delay fixed for the lifetime of a plug-in. The low-latency
// build shortens the output queue without changing the engine or filters.
namespace aster {
#if defined(_WIN32) || defined(ASTER_PORTABLE)
constexpr int leadBlocks = ASTER_LOW_LATENCY ? 4 : 8;
#else
constexpr int leadBlocks = ASTER_LOW_LATENCY ? 3 : 4;
#endif
constexpr int lead = leadBlocks * 128;
constexpr int forceDelay = 32;
constexpr int radius = 32;
constexpr double latency(double rate) {
    return (lead + forceDelay + (rate == 48000 ? 0 : radius)) / 48000.;
}
} // namespace aster
