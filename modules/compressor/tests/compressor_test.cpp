// COMP Compressor effect (opentracker-fx modules/compressor): the settings
// table and laws; a fresh Off instance leaves the bus untouched; the static
// curve follows the Ratio above the knee and is unity below it; the attack
// and release time constants; the Makeup law; the stereo link keeps the
// image; Punch lets the start of a note through; silence in, silence out;
// switching and slammed settings do not click; Off fades out and then passes
// the bus bit for bit; random settings stay bounded; no denormals; a NaN /
// Inf input does not latch; the golden hash; the module offers the effect.
#include "test.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "audio/synth_engine.h"
#include "audio/va_dsp.h"
#include "compressor.h"
#include "modules/module.h"

using namespace ot;
using namespace ot::audio;

namespace ot {
namespace mod {
IModule& compressorModule();
}  // namespace mod
}  // namespace ot

namespace {
constexpr uint32_t kN = kBlock;
constexpr double kFs = double(kSampleRate);
constexpr double kPi = 3.14159265358979323846;
using Buf = std::vector<float>;
IEffect& FX = comp::gCompressorEffect;

struct Rig {
    alignas(8) uint8_t state[kEffectStateMax] = {};
    bool run(const EffectSettings& s, bool on, float* l, float* r) { return FX.process(state, nullptr, s, on, l, r, kN); }
    void runAll(const EffectSettings& s, Buf& L, Buf& R, bool on = true) {
        for (size_t b = 0; b + kN <= L.size(); b += kN) run(s, on, L.data() + b, R.data() + b);
    }
    const comp::Inst& st() const { return *reinterpret_cast<const comp::Inst*>(state); }
};

// Mode, Thresh, Ratio, Attack, Release, Makeup.
EffectSettings set(uint8_t mode, uint8_t th, uint8_t ratio, uint8_t att = 50, uint8_t rel = 40, uint8_t mk = 0) {
    return EffectSettings{{mode, th, ratio, att, rel, mk}};
}
EffectSettings with(EffectSettings s, int i, uint8_t v) {
    s.v[i] = v;
    return s;
}

Buf sine(double hz, float amp, size_t frames) {
    Buf x(frames);
    for (size_t i = 0; i < frames; ++i) x[i] = float(amp * std::sin(2.0 * kPi * hz * double(i) / kFs));
    return x;
}
Buf neg(const Buf& x) {
    Buf y(x);
    for (float& v : y) v = -v;
    return y;
}
double rms(const Buf& x, size_t from, size_t to) {
    double s = 0;
    for (size_t i = from; i < to; ++i) s += double(x[i]) * x[i];
    return std::sqrt(s / double(to - from));
}
double dB(double g) { return 20.0 * std::log10(g); }

// The output level (dB re full-scale sine) of a steady sine at amp (dBFS
// peak), frequency fs / 16 (a whole cycle in each 16-frame detector window).
double outDb(const EffectSettings& s, double inDb) {
    Rig rg;
    const Buf x = sine(kFs / 16.0, float(std::pow(10.0, inDb / 20.0)), 400 * kN);
    Buf L = x, R = neg(x);
    rg.runAll(s, L, R);
    const size_t a = 300 * kN;
    return dB(rms(L, a, L.size()) * std::sqrt(2.0));
}

float maxStep(const Buf& x, size_t from, size_t to) {
    float m = 0;
    for (size_t i = from + 1; i < to; ++i) m = std::fmax(m, std::fabs(x[i] - x[i - 1]));
    return m;
}

uint64_t fnv(const Buf& l, const Buf& r) {
    uint64_t h = 1469598103934665603ull;
    for (const Buf* x : {&l, &r})
        for (float s : *x) {
            uint32_t w;
            std::memcpy(&w, &s, 4);
            for (int k = 0; k < 4; ++k) {
                h ^= (w >> (8 * k)) & 0xFFu;
                h *= 1099511628211ull;
            }
        }
    return h;
}
}  // namespace

TEST(comp_settings_table) {
    CHECK_STR(FX.id(), "COMP");
    CHECK_STR(FX.name(), "Compress");
    CHECK(std::strlen(FX.name()) <= 8);
    CHECK_EQ(FX.paramCount(), 6);
    CHECK(FX.stateBytes() <= kEffectStateMax);
    CHECK_EQ(FX.workBytes(), 0u);
    CHECK(FX.tailFrames() >= uint32_t(kSampleRate));
    const char* labels[6] = {"Mode", "Thresh", "Ratio", "Attack", "Release", "Makeup"};
    const uint8_t def[6] = {comp::kClean, 50, 40, 50, 40, 20};
    for (int i = 0; i < 6; ++i) {
        const EffectParam& p = FX.param(i);
        CHECK_STR(p.label, labels[i]);
        CHECK(std::strlen(p.label) <= 11);
        CHECK(p.max <= 100);
        CHECK_EQ(int(p.def), int(def[i]));
        CHECK((p.names != nullptr) == (i == 0));   // the first is an enum (the Insert page puts Off before it)
        CHECK_EQ(int(p.max), i == 0 ? 2 : 100);
    }
    const char* modes[3] = {"Clean", "Punch", "Glue"};
    char t[16];
    for (uint8_t v = 0; v < 3; ++v) {
        FX.valueText(0, v, t, sizeof t);
        CHECK_STR(t, modes[v]);
    }
    // The laws.
    CHECK(comp::threshDb(0) == 0.0f);
    CHECK_NEAR(comp::threshDb(100), -48.0f, 1e-4f);
    CHECK(comp::ratio(0) == 1.0f);
    CHECK_NEAR(comp::ratio(100), 20.0f, 1e-4f);
    CHECK_NEAR(comp::ratio(40), 1.0f + 0.16f * 19.0f, 1e-4f);
    CHECK_NEAR(comp::attackS(0), 0.0003f, 1e-6f);
    CHECK_NEAR(comp::attackS(100), 0.1f, 2e-4f);
    CHECK_NEAR(comp::releaseS(0), 0.02f, 1e-5f);
    CHECK_NEAR(comp::releaseS(100), 1.0f, 2e-3f);
    CHECK(comp::makeupDb(0) == 0.0f);
    CHECK_NEAR(comp::makeupDb(100), 24.0f, 1e-4f);
    // The curve: flat below the knee, 1 - 1 / ratio above it, (1 - 1 / ratio)
    // x knee / 8 at the knee's middle.
    CHECK(comp::reductionDb(-40.0f, -24.0f, 4.0f, 6.0f) == 0.0f);
    CHECK_NEAR(comp::reductionDb(-12.0f, -24.0f, 4.0f, 6.0f), 12.0f * 0.75f, 1e-4f);
    CHECK_NEAR(comp::reductionDb(-24.0f, -24.0f, 4.0f, 6.0f), 0.75f * 9.0f / 12.0f, 1e-4f);
    CHECK(comp::reductionDb(0.0f, -24.0f, 1.0f, 6.0f) == 0.0f);
    for (float x : {1e-6f, 0.001f, 0.3f, 1.0f, 1.7f, 100.0f})
        CHECK_NEAR(comp::log2Fast(x), std::log2(x), 2e-5f);
}

TEST(comp_fresh_off_leaves_the_bus_untouched) {
    Rig rg;
    float l[kN], r[kN], l0[kN], r0[kN];
    for (uint32_t i = 0; i < kN; ++i) l[i] = l0[i] = std::sin(0.01f * float(i)), r[i] = r0[i] = -l[i];
    CHECK(!rg.run(effectDefaults(FX), false, l, r));
    CHECK(std::memcmp(l, l0, sizeof l) == 0);
    CHECK(std::memcmp(r, r0, sizeof r) == 0);
}

TEST(comp_static_curve_matches_ratio) {
    // Thresh -24 dB: inputs 12 and 18 dB above it (past every knee).
    for (uint8_t mode = 0; mode < 3; ++mode)
        for (uint8_t rv : {40, 70, 100}) {
            const EffectSettings s = set(mode, 50, rv);
            const double a = outDb(s, -12.0), b = outDb(s, -6.0);
            const double want = 6.0 / double(comp::ratio(rv));
            const double atA = -24.0 + 12.0 / double(comp::ratio(rv));
            std::printf("  %s Ratio %d: -12 -> %.2f, -6 -> %.2f dB (slope %.3f, want %.3f)\n", comp::kModeName[mode],
                        rv, a, b, b - a, want);
            CHECK_NEAR(b - a, want, 0.12);
            CHECK_NEAR(a, atA, 0.3);
        }
}

TEST(comp_below_threshold_is_unity) {
    // 20 dB under Thresh, Makeup 0: the bus passes unchanged once the wet is in.
    for (uint8_t mode = 0; mode < 3; ++mode) {
        Rig rg;
        const Buf x = sine(220.0, 0.005f, 40 * kN);
        Buf L = x, R = neg(x);
        rg.runAll(set(mode, 50, 100), L, R);
        float d = 0;
        for (size_t i = kN; i < L.size(); ++i) d = std::fmax(d, std::fabs(L[i] - x[i]));
        CHECK(d == 0.0f);
        CHECK(rg.st().gr == 0.0f);
    }
}

TEST(comp_attack_and_release_times) {
    // A step from -40 to -6 dB and back at Thresh 50 (-24 dB), Ratio 100, run
    // in 16-frame calls: the reduction (state) reaches 63 % of its swing after
    // one time constant.
    for (uint8_t av : {0, 30, 50, 80}) {
        const uint8_t rv = uint8_t(100 - av);
        Rig rg;
        float l[comp::kSub], r[comp::kSub];
        int t = 0;
        auto step = [&](float amp) {
            for (uint32_t i = 0; i < comp::kSub; ++i, ++t)
                l[i] = amp * std::sin(2.0f * 3.14159265f * float(t) / 16.0f), r[i] = -l[i];
            FX.process(rg.state, nullptr, set(comp::kClean, 50, 100, av, rv), true, l, r, comp::kSub);
            return double(rg.st().gr);
        };
        for (int b = 0; b < 100; ++b) step(0.01f);
        const int len = int(3.0 * kFs / comp::kSub);
        std::vector<double> up, down;
        for (int b = 0; b < len; ++b) up.push_back(step(0.5f));
        const double top = up.back();
        for (int b = 0; b < len; ++b) down.push_back(step(0.01f));
        int at = 0, rt = 0;
        while (up[size_t(at)] < 0.632 * top) ++at;
        while (down[size_t(rt)] > 0.368 * top) ++rt;
        // Interpolated to the frame between two updates.
        auto cross = [](const std::vector<double>& v, int i, double lvl, double from) {
            const double a = i ? v[size_t(i - 1)] : from, b = v[size_t(i)];
            return (double(i) + (lvl - a) / (b - a)) * comp::kSub / kFs;
        };
        const double ta = cross(up, at, 0.632 * top, 0.0), tr = cross(down, rt, 0.368 * top, top);
        const double wa = std::fmax(double(comp::attackS(av)), double(comp::kModeSet[comp::kClean].attackMinS));
        const double wr = double(comp::releaseS(rv));
        std::printf("  Attack %d: %.2f ms (%.2f); Release %d: %.1f ms (%.1f); reduction %.1f dB\n", av, ta * 1e3,
                    wa * 1e3, rv, tr * 1e3, wr * 1e3, top);
        CHECK(std::fabs(ta - wa) < 0.1 * wa + 0.0002);
        CHECK(std::fabs(tr - wr) < 0.05 * wr + 0.0002);
        CHECK_NEAR(top, 18.0 * (1.0 - 1.0 / 20.0), 0.2);
    }
}

TEST(comp_makeup_law) {
    // Below Thresh: Makeup alone, +24 dB x v / 100.
    for (uint8_t v : {0, 25, 50, 100}) {
        const double g = outDb(set(comp::kClean, 100, 100, 50, 40, v), -60.0) + 60.0;
        CHECK_NEAR(g, double(comp::makeupDb(v)), 0.01);
    }
    CHECK_NEAR(outDb(effectDefaults(FX), -60.0) + 60.0, 4.8, 0.01);
}

TEST(comp_stereo_link_keeps_the_image) {
    // A loud left and a quiet right: both get the same gain.
    for (uint8_t mode = 0; mode < 3; ++mode) {
        Rig rg;
        const Buf x = sine(330.0, 0.8f, 100 * kN);
        Buf L = x, R(x.size());
        for (size_t i = 0; i < x.size(); ++i) R[i] = -0.1f * x[i];
        rg.runAll(set(mode, 80, 100, 0, 0, 30), L, R);
        double worst = 0;
        for (size_t i = 0; i < L.size(); ++i)
            if (std::fabs(x[i]) > 0.05f) worst = std::fmax(worst, std::fabs(double(R[i]) / double(L[i]) + 0.1));
        std::printf("  %s: R / L off by %.2g\n", comp::kModeName[mode], worst);
        CHECK(worst < 1e-5);
        CHECK(rms(L, 50 * kN, L.size()) < 0.5 * rms(x, 50 * kN, x.size()));   // it did compress
    }
}

TEST(comp_punch_passes_the_transient) {
    // Silence, then a loud 1 kHz tone, Attack 0 (Clean 0.3 ms, Punch 10 ms):
    // the level of the first 3 ms against the settled level (no look-ahead:
    // the first 16 frames pass in every mode).
    double first[3], settled[3];
    for (uint8_t mode = 0; mode < 3; ++mode) {
        Rig rg;
        Buf L(200 * kN, 0.0f);
        const Buf tone = sine(1000.0, 0.8f, L.size());
        for (size_t i = 20 * kN; i < L.size(); ++i) L[i] = tone[i];
        Buf R = neg(L);
        rg.runAll(set(mode, 70, 100, 0, 40), L, R);
        first[mode] = dB(rms(L, 20 * kN, 20 * kN + size_t(0.003 * kFs)) * std::sqrt(2.0));
        settled[mode] = dB(rms(L, 150 * kN, L.size()) * std::sqrt(2.0));
        std::printf("  %s: first 3 ms %.1f dB, settled %.1f dB\n", comp::kModeName[mode], first[mode], settled[mode]);
    }
    CHECK(first[comp::kPunch] - settled[comp::kPunch] > 6.0);
    CHECK(first[comp::kPunch] - first[comp::kClean] > 4.0);
    CHECK(first[comp::kClean] - settled[comp::kClean] < first[comp::kPunch] - settled[comp::kPunch] - 4.0);
}

TEST(comp_silence_in_silence_out) {
    Rig rg;
    Buf L(50 * kN, 0.0f), R(L);
    rg.runAll(effectDefaults(FX), L, R);
    bool zero = true;
    for (size_t i = 0; i < L.size(); ++i) zero = zero && L[i] == 0.0f && R[i] == 0.0f;
    CHECK(zero);
    CHECK(rg.st().gr == 0.0f);
    // After a loud burst: exact zeros out, and the reduction back at 0 within
    // 400 blocks (and it stays so).
    uint32_t z = 3;
    float l[kN], r[kN];
    for (int b = 0; b < 20; ++b) {
        for (uint32_t i = 0; i < kN; ++i) l[i] = 0.9f * va::lcg(z), r[i] = 0.9f * va::lcg(z);
        rg.run(effectDefaults(FX), true, l, r);
    }
    CHECK(rg.st().gr > 6.0f);
    int quietAt = -1;
    bool stays = true, zeros = true;
    for (int b = 0; b < 500; ++b) {
        std::memset(l, 0, sizeof l);
        std::memset(r, 0, sizeof r);
        rg.run(effectDefaults(FX), true, l, r);
        for (uint32_t i = 0; i < kN; ++i) zeros = zeros && l[i] == 0.0f && r[i] == 0.0f;
        const bool q = rg.st().gr == 0.0f;
        if (q && quietAt < 0) quietAt = b;
        if (!q && quietAt >= 0) stays = false;
    }
    std::printf("  reduction back at 0 %d blocks after a burst\n", quietAt);
    CHECK(zeros);
    CHECK(quietAt >= 0 && quietAt <= 400);
    CHECK(stays);
}

// The host stops calling an insert tailFrames() after its slot goes quiet:
// by then the reduction is back at 0 even at the slowest Release (silence
// releases no slower than ~80 ms), so the next note does not start ducked.
TEST(comp_gain_recovers_within_the_tail) {
    for (uint8_t mode = 0; mode < 3; ++mode) {
        Rig rg;
        const EffectSettings s = set(mode, 100, 100, 50, 100, 0);
        uint32_t z = 5;
        float l[kN], r[kN];
        for (int b = 0; b < 200; ++b) {
            for (uint32_t i = 0; i < kN; ++i) l[i] = 0.9f * va::lcg(z), r[i] = 0.9f * va::lcg(z);
            rg.run(s, true, l, r);
        }
        const float loud = rg.st().gr;
        const int tail = int(FX.tailFrames() / kN);
        for (int b = 0; b < tail; ++b) {
            std::memset(l, 0, sizeof l);
            std::memset(r, 0, sizeof r);
            rg.run(s, true, l, r);
        }
        std::printf("  %s: reduction %.1f dB, %.4f dB after the %d-block tail\n", comp::kModeName[mode], loud,
                    rg.st().gr, tail);
        CHECK(loud > 40.0f);
        CHECK(rg.st().gr == 0.0f);
    }
    // The tail is a whole number of blocks, at least one second.
    CHECK(FX.tailFrames() % kN == 0);
    CHECK(FX.tailFrames() >= uint32_t(kSampleRate));
}

namespace {
float steadyStep(const EffectSettings& s, bool on) {
    Rig rg;
    Buf L = sine(220.0, 0.4f, 120 * kN), R = neg(L);
    rg.runAll(s, L, R, on);
    return maxStep(L, 90 * kN, 120 * kN);
}
void noClick(const EffectSettings& a, bool onA, const EffectSettings& b, bool onB, const char* what) {
    Rig rg;
    const int blocks = 120, at = 100;
    Buf L = sine(220.0, 0.4f, size_t(blocks) * kN), R = neg(L);
    for (int k = 0; k < blocks; ++k)
        rg.run(k < at ? a : b, k < at ? onA : onB, L.data() + size_t(k) * kN, R.data() + size_t(k) * kN);
    const float sw = maxStep(L, size_t(at) * kN - 1, size_t(at + 2) * kN);
    const float ref = std::fmax(steadyStep(a, onA), steadyStep(b, onB));
    if (!(sw <= 1.25f * ref + 0.01f)) std::printf("  %s: step %.4f, steady %.4f\n", what, sw, ref);
    CHECK(sw <= 1.25f * ref + 0.01f);
}
}  // namespace

TEST(comp_on_off_and_slammed_params_do_not_click) {
    const EffectSettings d = set(comp::kClean, 70, 70, 50, 0, 40);   // hard, the fastest release
    noClick(d, false, d, true, "on");
    noClick(d, true, d, false, "off");
    noClick(with(d, 1, 0), true, with(d, 1, 100), true, "thresh down");
    noClick(with(d, 1, 100), true, with(d, 1, 0), true, "thresh up");
    noClick(with(d, 2, 0), true, with(d, 2, 100), true, "ratio");
    noClick(with(d, 5, 0), true, with(d, 5, 100), true, "makeup up");
    noClick(with(d, 5, 100), true, with(d, 5, 0), true, "makeup down");
    for (uint8_t a = 0; a < 3; ++a)
        for (uint8_t b = 0; b < 3; ++b)
            if (a != b) noClick(with(d, 0, a), true, with(d, 0, b), true, "mode");
}

TEST(comp_off_fades_out_then_passes_bit_for_bit) {
    Rig rg;
    float l[kN], r[kN], l0[kN], r0[kN];
    auto fill = [&](int b) {
        for (uint32_t i = 0; i < kN; ++i)
            l[i] = l0[i] = 0.3f * std::sin(0.03f * float(b * int(kN) + int(i))), r[i] = r0[i] = -l[i];
    };
    const EffectSettings s = effectDefaults(FX);
    for (int b = 0; b < 20; ++b) {
        fill(b);
        CHECK(rg.run(s, true, l, r));
    }
    fill(20);
    CHECK(!rg.run(s, false, l, r));
    CHECK(std::fabs(l[kN - 1] - l0[kN - 1]) < 0.02f);
    CHECK(std::memcmp(l, l0, sizeof l) != 0);
    CHECK(rg.st().gr == 0.0f && rg.st().g == 0.0f);
    for (int b = 21; b < 24; ++b) {
        fill(b);
        CHECK(!rg.run(s, false, l, r));
        CHECK(std::memcmp(l, l0, sizeof l) == 0);
        CHECK(std::memcmp(r, r0, sizeof r) == 0);
    }
    fill(24);
    CHECK(rg.run(s, true, l, r));
    CHECK(std::fabs(l[0] - l0[0]) < 0.02f);
}

TEST(comp_random_settings_stay_bounded) {
    Rig rg;
    uint32_t x = 11;
    float l[kN], r[kN];
    EffectSettings s{};
    float peak = 0;
    bool finite = true;
    for (int b = 0; b < 4000; ++b) {
        if (b % 30 == 0) {
            x = x * 1664525u + 1013904223u;
            s = set(uint8_t((x >> 3) % 3), uint8_t((x >> 6) % 101), uint8_t((x >> 13) % 101), uint8_t((x >> 20) % 101),
                    uint8_t((x >> 9) % 101), uint8_t((x >> 24) % 101));
        }
        const float amp = (b / 7) % 3 == 0 ? 0.02f : 1.0f;
        for (uint32_t i = 0; i < kN; ++i) l[i] = amp * va::lcg(x), r[i] = -l[i];
        rg.run(s, (b / 100) % 4 != 3, l, r);
        for (uint32_t i = 0; i < kN; ++i) {
            finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
            peak = std::fmax(peak, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
        }
    }
    std::printf("  random: peak %.2f\n", peak);
    CHECK(finite);
    CHECK(peak <= 16.0f);   // at most the input at +24 dB Makeup
}

TEST(comp_denormals) {
    auto clean = [](const Buf& x) {
        for (float v : x)
            if (!std::isfinite(v) || std::fpclassify(v) == FP_SUBNORMAL) return false;
        return true;
    };
    for (uint8_t mode = 0; mode < 3; ++mode) {
        Rig rg;
        const EffectSettings s = set(mode, 60, 80, 20, 40, 20);
        uint32_t z = 9;
        Buf L(100 * kN), R(L.size());
        for (size_t i = 0; i < L.size(); ++i) L[i] = 8.0f * va::lcg(z), R[i] = 8.0f * va::lcg(z);
        for (size_t i = 0; i < L.size(); i += 7) L[i] = R[i] = (i & 8) ? 1e6f : -1e6f;
        rg.runAll(s, L, R);
        CHECK(clean(L) && clean(R));
        Buf tl(2000 * kN, 0.0f), tr(tl.size(), 0.0f);
        tl[5] = 1e-30f;
        rg.runAll(s, tl, tr);
        CHECK(clean(tl) && clean(tr));
        CHECK(tl.back() == 0.0f && tr.back() == 0.0f);
        CHECK(rg.st().gr == 0.0f);
        const float* f = reinterpret_cast<const float*>(rg.state);
        for (uint32_t i = 0; i < FX.stateBytes() / 4; ++i) CHECK(std::fpclassify(f[i]) != FP_SUBNORMAL);
    }
}

TEST(comp_non_finite_input_recovers) {
    // A NaN, an Inf or a huge sample: the output is finite again within two
    // blocks and the gain is back to the settled level within half a second.
    const float poison[3] = {std::nanf(""), INFINITY, 3e38f};
    for (float p : poison)
        for (uint8_t mode = 0; mode < 3; ++mode) {
            Rig rg;
            const EffectSettings s = set(mode, 50, 70, 50, 40, 20);
            Buf L = sine(220.0, 0.5f, 400 * kN), R = neg(L);
            Buf C = L, D = R;
            L[5 * kN + 17] = p;
            rg.runAll(s, L, R);
            Rig ref;
            ref.runAll(s, C, D);
            bool ok = true;
            for (size_t i = 7 * kN; i < L.size(); ++i) ok = ok && std::isfinite(L[i]) && std::isfinite(R[i]);
            CHECK(ok);
            const float* f = reinterpret_cast<const float*>(rg.state);
            for (uint32_t i = 0; i < FX.stateBytes() / 4; ++i) CHECK(std::isfinite(f[i]));
            CHECK(std::fabs(rms(L, 300 * kN, 400 * kN) / rms(C, 300 * kN, 400 * kN) - 1.0) < 0.01);
        }
}

// Golden hash (host build, -ffp-contract=off): every Mode, Thresh, Ratio,
// Attack, Release and Makeup moving over a tone pair with a level swell, then
// Off. Update only for an intended change of the sound.
TEST(comp_golden_hash) {
    Rig rg;
    Buf l = sine(330.0, 0.5f, 180 * kN), r = sine(523.0, 0.4f, l.size());
    for (size_t i = 0; i < l.size(); ++i) {
        const float sw = 0.2f + 0.8f * float(std::fabs(std::sin(double(i) * 2e-4)));
        l[i] = sw * (l[i] + 0.5f * r[i]), r[i] = sw * (r[i] - 0.3f * l[i]);
    }
    for (int b = 0; b < 180; ++b) {
        const EffectSettings s = set(uint8_t((b / 20) % 3), uint8_t(20 + (b * 7) % 81), uint8_t((b / 10) % 2 ? 90 : 30),
                                     uint8_t(b < 100 ? 20 : 70), uint8_t(b < 60 ? 30 : 70), uint8_t(b < 140 ? 20 : 60));
        rg.run(s, b < 170, l.data() + size_t(b) * kN, r.data() + size_t(b) * kN);
    }
    const uint64_t got = fnv(l, r);
    std::printf("  COMP golden: %016llx\n", (unsigned long long)got);
    CHECK_EQ(got, uint64_t(0x31c5db822c61bc0full));
}

TEST(comp_module_offers_the_effect) {
    mod::IModule& m = mod::compressorModule();
    CHECK_STR(m.info().id, "COMP");
    CHECK(m.info().caps & mod::kCapEffect);
    CHECK(m.effect(0) == &comp::gCompressorEffect);
    CHECK(m.effect(1) == nullptr);
    CHECK(m.masterInsert() == nullptr);
}
