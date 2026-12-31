// RING bench (core tests/bench_api.h): one stereo block of each effect.
// Ring Mod: each Wave at Freq 70, Spread 50, AM 30, Mix 70; Wavefold: each
// Shape at Fold 100 and at Fold 0 (the input near the first fold: the ADAA
// quotient's branch most often), Bias 30, Tone 70, Mix 70. The largest of each
// is printed.
#include <cstdio>
#include <initializer_list>

#include "audio/audio_tables.h"
#include "bench_api.h"
#include "ringfold.h"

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
            l[i] = float(int32_t(x)) * (0.9f / 2147483648.0f);
            r[i] = -l[i];
        }
        const double t0 = otbench::nowUnits();
        fx.process(state, nullptr, s, true, l, r, kBlock);
        sum += otbench::nowUnits() - t0;
    }
    return sum / n;
}

}  // namespace

void ringfoldBench() {
    using namespace ot::audio;
    double ring = 0, fold = 0;
    for (uint8_t w = 0; w < ringfold::kWaves; ++w) {
        const double t = timeOne(ringfold::gRingEffect, {{w, 70, 50, 30, 70, 0}});
        ring = t > ring ? t : ring;
    }
    for (uint8_t sh = 0; sh < ringfold::kShapes; ++sh)
        for (uint8_t f : {0, 100}) {
            const double t = timeOne(ringfold::gFoldEffect, {{sh, f, 30, 70, 50, 70}});
            fold = t > fold ? t : fold;
        }
    std::printf("    ring.unit.ring %8.1f  (one stereo block, each Wave, Freq 70, Spread 50, AM 30, Mix 70, limit 14500 M4 insn)\n",
                ring);
    std::printf("    ring.unit.fold %8.1f  (one stereo block, each Shape, Fold 100 / 0, Bias 30, Tone 70, Mix 70, limit 14500 M4 insn)\n",
                fold);
}
