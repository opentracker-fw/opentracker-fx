// FILT bench (core tests/bench_api.h): one stereo block, timed with the LFO
// and with the envelope follower (Env Up, the costlier path: the follower runs
// per sample) at Reso 80, Depth 100; the larger is printed.
#include <cstdio>

#include "audio/audio_tables.h"
#include "bench_api.h"
#include "filter.h"

namespace {

double timeOne(ot::audio::IEffect& fx, const ot::audio::EffectSettings& s) {
    using namespace ot::audio;
    alignas(8) static uint8_t state[kEffectStateMax];
    static float l[kBlock], r[kBlock];
    for (uint8_t& b : state) b = 0;
    uint32_t x = 1;
    const int n = 400 / otbench::scale();
    double sum = 0.0;
    for (int b = 0; b < n; ++b) {
        for (uint32_t i = 0; i < kBlock; ++i) {
            x = x * 1664525u + 1013904223u;
            l[i] = float(int32_t(x)) * (0.5f / 2147483648.0f);
            r[i] = -l[i];
        }
        const double t0 = otbench::nowUnits();
        fx.process(state, nullptr, s, true, l, r, kBlock);
        sum += otbench::nowUnits() - t0;
    }
    return sum / n;
}

}  // namespace

void filterBench() {
    using namespace ot::audio;
    const double a = timeOne(filt::gFilterEffect, {{filt::kLp, 55, 80, filt::kLfo, 100, 100}});
    const double b = timeOne(filt::gFilterEffect, {{filt::kBp, 55, 80, filt::kEnvUp, 40, 100}});
    std::printf("    filt.unit %8.1f  (one stereo block, LFO / Env Up, Reso 80, Depth 100, limit 8500 M4 insn)\n",
                a > b ? a : b);
}
