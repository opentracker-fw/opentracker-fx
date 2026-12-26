// COMP bench (core tests/bench_api.h): one stereo block, timed in Clean (peak
// detector) and Glue (mean-square detector) over loud noise that keeps the
// gain moving (Thresh 80, Ratio 100, Attack 0, Release 0); the larger is
// printed.
#include <cstdio>

#include "audio/audio_tables.h"
#include "bench_api.h"
#include "compressor.h"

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
        const float amp = (b & 1) ? 0.9f : 0.05f;
        for (uint32_t i = 0; i < kBlock; ++i) {
            x = x * 1664525u + 1013904223u;
            l[i] = float(int32_t(x)) * (amp / 2147483648.0f);
            r[i] = -l[i];
        }
        const double t0 = otbench::nowUnits();
        fx.process(state, nullptr, s, true, l, r, kBlock);
        sum += otbench::nowUnits() - t0;
    }
    return sum / n;
}

}  // namespace

void compressorBench() {
    using namespace ot::audio;
    const double a = timeOne(comp::gCompressorEffect, {{comp::kClean, 80, 100, 0, 0, 20}});
    const double b = timeOne(comp::gCompressorEffect, {{comp::kGlue, 80, 100, 0, 0, 20}});
    std::printf("    comp.unit %8.1f  (one stereo block, Clean / Glue, Thresh 80, Ratio 100, limit 5000 M4 insn)\n",
                a > b ? a : b);
}
