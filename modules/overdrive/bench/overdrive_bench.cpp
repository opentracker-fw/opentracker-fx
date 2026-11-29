// ODST bench (core tests/bench_api.h): one stereo block of each effect, timed
// at Drive 100 and at the Drive where the clipper input sits near +-1 (the
// ADAA kernel's costliest branch most often: Overdrive 17, Distortion 0), Tone
// 60, Mix 70, Distortion Scoop; the larger of the two is printed.
#include <cstdio>

#include "audio/audio_tables.h"
#include "bench_api.h"
#include "overdrive.h"

namespace {

double timeOne(ot::audio::IEffect& fx, const ot::audio::EffectSettings& s) {
    using namespace ot::audio;
    alignas(8) static uint8_t state[kEffectStateMax], work[kEffectWorkMax];
    static float l[kBlock], r[kBlock];
    for (uint8_t& b : state) b = 0;
    for (uint8_t& b : work) b = 0;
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
        fx.process(state, fx.workBytes() ? work : nullptr, s, true, l, r, kBlock);
        sum += otbench::nowUnits() - t0;
    }
    return sum / n;
}

double worst(ot::audio::IEffect& fx, uint8_t type, uint8_t knee) {
    const double a = timeOne(fx, {{type, 100, 60, 50, 70, 0}});
    const double b = timeOne(fx, {{type, knee, 60, 50, 70, 0}});
    return a > b ? a : b;
}

}  // namespace

void overdriveBench() {
    using namespace ot::audio;
    std::printf("    odst.unit.ovdr %8.1f  (one stereo block, Full, Drive 100 / 17, Tone 60, Mix 70, limit 14000 M4 insn)\n",
                worst(odst::gOverdriveEffect, odst::kFull, 17));
    std::printf("    odst.unit.dist %8.1f  (one stereo block, Scoop, Drive 100 / 0, Tone 60, Mix 70, limit 14000 M4 insn)\n",
                worst(odst::gDistortionEffect, odst::kScoop, 0));
}
