// FILT Filter effect (opentracker-fx modules/filter): the settings table; a
// fresh Off instance leaves the bus untouched; the low-, band- and high-pass
// responses; the resonant peak sits at the cutoff; the LFO sweeps at its
// rate; the envelope opens (Env Up) or closes (Env Dn) the filter with the
// level; silence in, silence out; switching, a Type change and slammed
// settings do not click; Off fades out and then passes the bus bit for bit;
// random settings stay bounded; no denormals; a NaN / Inf input does not
// latch; the golden hash; the module offers the effect.
#include "test.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "audio/synth_engine.h"
#include "audio/va_dsp.h"
#include "filter.h"
#include "modules/module.h"

using namespace ot;
using namespace ot::audio;

namespace ot {
namespace mod {
IModule& filterModule();
}  // namespace mod
}  // namespace ot

namespace {
constexpr uint32_t kN = kBlock;
constexpr double kFs = double(kSampleRate);
constexpr double kPi = 3.14159265358979323846;
using Buf = std::vector<float>;
IEffect& FX = filt::gFilterEffect;

struct Rig {
    alignas(8) uint8_t state[kEffectStateMax] = {};
    bool run(const EffectSettings& s, bool on, float* l, float* r) { return FX.process(state, nullptr, s, on, l, r, kN); }
    void runAll(const EffectSettings& s, Buf& L, Buf& R, bool on = true) {
        for (size_t b = 0; b + kN <= L.size(); b += kN) run(s, on, L.data() + b, R.data() + b);
    }
    const filt::Inst& st() const { return *reinterpret_cast<const filt::Inst*>(state); }
    // The filter memory and the follower are all zero.
    bool filtersZero() const {
        const filt::Inst& i = st();
        return i.s1[0] == 0.0f && i.s1[1] == 0.0f && i.s2[0] == 0.0f && i.s2[1] == 0.0f && i.env == 0.0f;
    }
};

// Type, Cutoff, Reso, Mod, Rate, Depth.
EffectSettings set(uint8_t type, uint8_t cut, uint8_t reso, uint8_t mod = filt::kLfo, uint8_t rate = 40,
                   uint8_t depth = 0) {
    return EffectSettings{{type, cut, reso, mod, rate, depth}};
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

// The level change (dB) at s on a sine at hz (left; the right gets -x).
double gainDb(const EffectSettings& s, double hz, float amp = 0.25f) {
    Rig rg;
    const Buf x = sine(hz, amp, 120 * kN);
    Buf L = x, R = neg(x);
    rg.runAll(s, L, R);
    const size_t a = 60 * kN;
    return dB(rms(L, a, L.size()) / rms(x, a, x.size()));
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
double tanG(double hz) { return std::tan(kPi * hz / kFs); }
}  // namespace

TEST(filt_settings_table) {
    CHECK_STR(FX.id(), "FILT");
    CHECK_STR(FX.name(), "Filter");
    CHECK(std::strlen(FX.name()) <= 8);
    CHECK_EQ(FX.paramCount(), 6);
    CHECK(FX.stateBytes() <= kEffectStateMax);
    CHECK_EQ(FX.workBytes(), 0u);
    CHECK(FX.tailFrames() == 64 * kBlock);
    const char* labels[6] = {"Type", "Cutoff", "Reso", "Mod", "Rate", "Depth"};
    const uint8_t def[6] = {filt::kLp, 55, 30, filt::kLfo, 40, 50};
    for (int i = 0; i < 6; ++i) {
        const EffectParam& p = FX.param(i);
        CHECK_STR(p.label, labels[i]);
        CHECK(std::strlen(p.label) <= 11);
        CHECK(p.max <= 100);
        CHECK_EQ(int(p.def), int(def[i]));
        CHECK((p.names != nullptr) == (i == 0 || i == 3));   // the first is an enum (the Insert page puts Off before it)
        CHECK_EQ(int(p.max), (i == 0 || i == 3) ? 2 : 100);
    }
    const char* types[3] = {"LP", "BP", "HP"};
    const char* mods[3] = {"LFO", "Env Up", "Env Dn"};
    char t[16];
    for (uint8_t v = 0; v < 3; ++v) {
        FX.valueText(0, v, t, sizeof t);
        CHECK_STR(t, types[v]);
        FX.valueText(3, v, t, sizeof t);
        CHECK_STR(t, mods[v]);
    }
    // The laws.
    CHECK_NEAR(filt::cutoffHz(0), 40.0f, 0.1f);
    CHECK_NEAR(filt::cutoffHz(100), 16000.0f, 40.0f);
    CHECK_NEAR(filt::cutoffHz(55), 40.0f * std::pow(400.0f, 0.55f), 3.0f);
    CHECK_NEAR(filt::resoK(0), 2.0f, 1e-3f);
    CHECK_NEAR(filt::resoK(100), 0.1f, 1e-3f);
    CHECK_NEAR(filt::rateHz(0), 0.05f, 1e-4f);
    CHECK_NEAR(filt::rateHz(100), 10.0f, 0.02f);
    CHECK_NEAR(filt::releaseS(0), 0.02f, 1e-4f);
    CHECK_NEAR(filt::releaseS(100), 0.5f, 1e-3f);
    CHECK_NEAR(filt::depthOct(100), 4.0f, 1e-5f);
    CHECK(filt::depthOct(0) == 0.0f);
    CHECK(filt::passGain(2.0f) == 1.0f);
    CHECK_NEAR(filt::passGain(0.1f), std::sqrt(0.2f), 1e-5f);
}

TEST(filt_fresh_off_leaves_the_bus_untouched) {
    Rig rg;
    float l[kN], r[kN], l0[kN], r0[kN];
    for (uint32_t i = 0; i < kN; ++i) l[i] = l0[i] = std::sin(0.01f * float(i)), r[i] = r0[i] = -l[i];
    CHECK(!rg.run(effectDefaults(FX), false, l, r));
    CHECK(std::memcmp(l, l0, sizeof l) == 0);
    CHECK(std::memcmp(r, r0, sizeof r) == 0);
}

TEST(filt_lp_bp_hp_responses) {
    // Cutoff 55 (1.08 kHz), Reso 30, no modulation: an octave-spaced look at
    // three tones (fc / 8, fc, 8 fc).
    const double fc = filt::cutoffHz(55);
    double g[3][3];
    for (uint8_t t = 0; t < 3; ++t) {
        int k = 0;
        for (double hz : {fc / 8.0, fc, fc * 8.0}) g[t][k++] = gainDb(set(t, 55, 30), hz);
        std::printf("  %s: %+.1f %+.1f %+.1f dB\n", filt::kTypeName[t], g[t][0], g[t][1], g[t][2]);
    }
    CHECK(std::fabs(g[filt::kLp][0]) < 0.5);
    CHECK(g[filt::kLp][2] < -30.0);
    CHECK(std::fabs(g[filt::kHp][2]) < 0.5);
    CHECK(g[filt::kHp][0] < -30.0);
    // Band-pass: the pass gain plus k, so the peak is 1 + passGain(k) / k
    // (Reso 30: k 0.81, +7 dB).
    const double kd = double(filt::resoK(30));
    CHECK(std::fabs(g[filt::kBp][1] - dB(1.0 + double(filt::passGain(filt::resoK(30))) / kd)) < 0.5);
    CHECK(g[filt::kBp][1] - g[filt::kBp][0] > 18.0 && g[filt::kBp][1] - g[filt::kBp][2] > 18.0);   // three octaves out
    // The two-pole slopes: 12 dB an octave well past the corner.
    const double f30 = filt::cutoffHz(30);
    CHECK_NEAR(gainDb(set(filt::kLp, 30, 30), f30 * 4.0) - gainDb(set(filt::kLp, 30, 30), f30 * 8.0), 12.0, 1.0);
}

TEST(filt_bp_on_a_saw_is_near_the_dry_level) {
    // A broadband saw (220 Hz) at the defaults but Type BP: within 6 dB of
    // the dry level (an auto-wah should not drop the part out of the mix);
    // at Reso 100 (Q 10: a harmonic or two) within 8 dB.
    for (uint8_t reso : {0, 30, 100}) {
        Rig rg;
        Buf x(160 * kN);
        for (size_t i = 0; i < x.size(); ++i) {
            const double p = 220.0 * double(i) / kFs;
            x[i] = float(0.5 * (2.0 * (p - std::floor(p)) - 1.0));
        }
        Buf L = x, R = neg(x);
        rg.runAll(with(with(effectDefaults(FX), 0, filt::kBp), 2, reso), L, R);
        const double d = dB(rms(L, 40 * kN, L.size()) / rms(x, 40 * kN, x.size()));
        std::printf("  BP Reso %d on a saw: %+.1f dB\n", reso, d);
        CHECK(std::fabs(d) < (reso == 100 ? 8.0 : 6.0));
    }
}

TEST(filt_resonance_peaks_at_cutoff) {
    for (uint8_t cut : {30, 55, 75}) {
        const double fc = filt::cutoffHz(cut);
        double best = -1e9, at = 0;
        for (double hz = fc * 0.6; hz < fc * 1.6; hz *= 1.01) {
            const double g = gainDb(set(filt::kLp, cut, 100), hz, 0.05f);
            if (g > best) best = g, at = hz;
        }
        const double pass = gainDb(set(filt::kLp, cut, 100), fc / 8.0, 0.05f);
        std::printf("  Cutoff %d (%.0f Hz): peak %+.1f dB at %.0f Hz, passband %+.1f dB\n", cut, fc, best, at, pass);
        CHECK(std::fabs(at / fc - 1.0) < 0.05);
        CHECK(best - pass > 16.0);   // Q 10: +20 dB over the passband
        CHECK(best < 14.0);          // in bounds (the pass gain takes 7 dB off)
    }
}

TEST(filt_lfo_sweeps_at_rate) {
    // Rate 60, Depth 50 (+-2 octaves) around Cutoff 30 (241 Hz): the
    // integrator gain per block over 4 s.
    const EffectSettings s = set(filt::kLp, 30, 30, filt::kLfo, 60, 50);
    Rig rg;
    const int blocks = int(4.0 * kFs / kN);
    std::vector<double> lg;
    float l[kN], r[kN];
    for (int b = 0; b < blocks; ++b) {
        for (uint32_t i = 0; i < kN; ++i) l[i] = r[i] = 0.1f * std::sin(0.05f * float(b * int(kN) + int(i)));
        rg.run(s, true, l, r);
        lg.push_back(std::log2(double(rg.st().g)));
    }
    double lo = 1e9, hi = -1e9, mean = 0;
    for (double v : lg) lo = std::fmin(lo, v), hi = std::fmax(hi, v), mean += v;
    mean /= double(lg.size());
    int ups = 0, first = -1, last = -1;
    for (size_t b = 1; b < lg.size(); ++b)
        if (lg[b - 1] < mean && lg[b] >= mean) {
            if (first < 0) first = int(b);
            last = int(b);
            ++ups;
        }
    const double hz = double(ups - 1) / (double(last - first) * kN / kFs);
    std::printf("  LFO: %.3f Hz (law %.3f), sweep %.2f octaves\n", hz, double(filt::rateHz(60)), hi - lo);
    CHECK(std::fabs(hz / double(filt::rateHz(60)) - 1.0) < 0.03);
    CHECK_NEAR(hi - lo, 4.0, 0.25);
}

namespace {
// The integrator gain after `blocks` blocks of a sine at amp, from a rig.
double gAfter(Rig& rg, const EffectSettings& s, float amp, int blocks) {
    float l[kN], r[kN];
    static int t = 0;
    for (int b = 0; b < blocks; ++b) {
        for (uint32_t i = 0; i < kN; ++i, ++t) l[i] = amp * std::sin(0.06f * float(t)), r[i] = -l[i];
        rg.run(s, true, l, r);
    }
    return double(rg.st().g);
}
void envTest(uint8_t mod, double octSign) {
    // Cutoff 30 (241 Hz), Depth 100 (4 octaves), Rate 40 (release ~73 ms).
    const EffectSettings s = set(filt::kLp, 30, 30, mod, 40, 100);
    const double base = tanG(filt::cutoffHz(30));
    const double full = tanG(filt::cutoffHz(30) * std::pow(2.0, 4.0 * octSign));
    Rig rg;
    const double quiet = gAfter(rg, s, 0.0f, 10);
    const double quick = gAfter(rg, s, 0.5f, 2);   // 2 ms attack: two octaves within two blocks
    const double loud = gAfter(rg, s, 0.6f, 40);   // past half scale: the full depth
    const double soft = gAfter(rg, s, 0.25f, 40);   // a quarter of full scale: half the depth
    const double half = tanG(filt::cutoffHz(30) * std::pow(2.0, 2.0 * octSign));
    const double back = gAfter(rg, s, 0.0f, int(10.0 * filt::releaseS(40) * kFs / kN));
    std::printf("  %s: quiet %.4f (%.4f), loud %.4f (%.4f), soft %.4f (%.4f), back %.4f\n", filt::kModName[mod],
                quiet, base, loud, full, soft, half, back);
    CHECK(std::fabs(quiet / base - 1.0) < 0.01);
    CHECK(std::fabs(loud / full - 1.0) < 0.03);
    CHECK(std::fabs(soft / half - 1.0) < 0.12);
    CHECK(octSign > 0 ? quick > base * 4.0 : quick < base / 4.0);
    CHECK(std::fabs(back / base - 1.0) < 0.01);
}
}  // namespace

TEST(filt_env_up_opens_with_level) { envTest(filt::kEnvUp, 1.0); }

TEST(filt_env_down_closes_with_level) { envTest(filt::kEnvDn, -1.0); }

TEST(filt_silence_in_silence_out) {
    for (uint8_t mod = 0; mod < 3; ++mod) {
        const EffectSettings s = set(filt::kLp, 55, 30, mod, 40, 100);
        // Fresh: exact zeros.
        Rig rg;
        Buf L(50 * kN, 0.0f), R(L);
        rg.runAll(s, L, R);
        bool zero = true;
        for (size_t i = 0; i < L.size(); ++i) zero = zero && L[i] == 0.0f && R[i] == 0.0f;
        CHECK(zero);
        CHECK(rg.filtersZero());
        // After a burst: exact zeros and zero filter memory within 400 blocks, and it stays so.
        uint32_t z = 3;
        float l[kN], r[kN];
        for (int b = 0; b < 20; ++b) {
            for (uint32_t i = 0; i < kN; ++i) l[i] = 0.8f * va::lcg(z), r[i] = 0.8f * va::lcg(z);
            rg.run(s, true, l, r);
        }
        int quietAt = -1;
        bool stays = true;
        for (int b = 0; b < 500; ++b) {
            std::memset(l, 0, sizeof l);
            std::memset(r, 0, sizeof r);
            rg.run(s, true, l, r);
            bool q = rg.filtersZero();
            for (uint32_t i = 0; i < kN; ++i) q = q && l[i] == 0.0f && r[i] == 0.0f;
            if (q && quietAt < 0) quietAt = b;
            if (!q && quietAt >= 0) stays = false;
        }
        std::printf("  %s: silent %d blocks after a burst\n", filt::kModName[mod], quietAt);
        CHECK(quietAt >= 0 && quietAt <= 400);
        CHECK(stays);
    }
}

namespace {
float steadyStep(const EffectSettings& s, bool on) {
    Rig rg;
    Buf L = sine(220.0, 0.4f, 60 * kN), R = neg(L);
    rg.runAll(s, L, R, on);
    return maxStep(L, 30 * kN, 60 * kN);
}
void noClick(const EffectSettings& a, bool onA, const EffectSettings& b, bool onB, const char* what) {
    Rig rg;
    const int blocks = 60, at = 40;
    Buf L = sine(220.0, 0.4f, size_t(blocks) * kN), R = neg(L);
    for (int k = 0; k < blocks; ++k)
        rg.run(k < at ? a : b, k < at ? onA : onB, L.data() + size_t(k) * kN, R.data() + size_t(k) * kN);
    const float sw = maxStep(L, size_t(at) * kN - 1, size_t(at + 2) * kN);
    const float ref = std::fmax(steadyStep(a, onA), steadyStep(b, onB));
    if (!(sw <= 1.25f * ref + 0.01f)) std::printf("  %s: step %.4f, steady %.4f\n", what, sw, ref);
    CHECK(sw <= 1.25f * ref + 0.01f);
}
}  // namespace

TEST(filt_on_off_and_slammed_params_do_not_click) {
    const EffectSettings d = effectDefaults(FX);
    noClick(d, false, d, true, "on");
    noClick(d, true, d, false, "off");
    noClick(with(d, 1, 0), true, with(d, 1, 100), true, "cutoff up");
    noClick(with(d, 1, 100), true, with(d, 1, 0), true, "cutoff down");
    noClick(with(d, 2, 0), true, with(d, 2, 100), true, "reso up");
    noClick(with(d, 2, 100), true, with(d, 2, 0), true, "reso down");
    noClick(with(d, 5, 0), true, with(d, 5, 100), true, "depth");
    noClick(with(d, 4, 0), true, with(d, 4, 100), true, "rate");
    for (uint8_t a = 0; a < 3; ++a)
        for (uint8_t b = 0; b < 3; ++b)
            if (a != b) noClick(with(d, 3, a), true, with(d, 3, b), true, "mod");
}

TEST(filt_type_change_does_not_click) {
    for (uint8_t reso : {30, 100})
        for (uint8_t a = 0; a < 3; ++a)
            for (uint8_t b = 0; b < 3; ++b)
                if (a != b) noClick(set(a, 40, reso), true, set(b, 40, reso), true, "type");
}

TEST(filt_off_fades_out_then_passes_bit_for_bit) {
    Rig rg;
    float l[kN], r[kN], l0[kN], r0[kN];
    auto fill = [&](int b) {
        for (uint32_t i = 0; i < kN; ++i)
            l[i] = l0[i] = 0.3f * std::sin(0.03f * float(b * int(kN) + int(i))), r[i] = r0[i] = -l[i];
    };
    const EffectSettings s = with(effectDefaults(FX), 1, 20);   // dark: the wet differs from the dry
    for (int b = 0; b < 20; ++b) {
        fill(b);
        CHECK(rg.run(s, true, l, r));
    }
    fill(20);
    CHECK(!rg.run(s, false, l, r));
    CHECK(std::fabs(l[kN - 1] - l0[kN - 1]) < 0.02f);
    CHECK(std::memcmp(l, l0, sizeof l) != 0);
    CHECK(rg.filtersZero());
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

TEST(filt_random_settings_stay_bounded) {
    Rig rg;
    uint32_t x = 11;
    float l[kN], r[kN];
    EffectSettings s{};
    float peak = 0;
    bool finite = true;
    for (int b = 0; b < 4000; ++b) {
        if (b % 30 == 0) {
            x = x * 1664525u + 1013904223u;
            s = set(uint8_t((x >> 3) % 3), uint8_t((x >> 6) % 101), uint8_t((x >> 13) % 101), uint8_t((x >> 20) % 3),
                    uint8_t((x >> 9) % 101), uint8_t((x >> 24) % 101));
        }
        for (uint32_t i = 0; i < kN; ++i) l[i] = va::lcg(x), r[i] = -l[i];
        rg.run(s, (b / 100) % 4 != 3, l, r);
        for (uint32_t i = 0; i < kN; ++i) {
            finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
            peak = std::fmax(peak, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
        }
    }
    std::printf("  random: peak %.2f\n", peak);
    CHECK(finite);
    CHECK(peak <= 8.0f);
}

TEST(filt_denormals) {
    auto clean = [](const Buf& x) {
        for (float v : x)
            if (!std::isfinite(v) || std::fpclassify(v) == FP_SUBNORMAL) return false;
        return true;
    };
    // The slow decays (a low or resonant cutoff) are where a tail would sit in
    // the subnormals; each mode.
    for (uint8_t mod = 0; mod < 3; ++mod)
        for (const EffectSettings& s : {set(filt::kLp, 55, 30, mod, 40, 50), set(filt::kLp, 0, 100, mod, 100, 100),
                                        set(filt::kBp, 20, 100, mod, 0, 30)}) {
            Rig rg;
            uint32_t z = 9;
            Buf L(100 * kN), R(L.size());
            for (size_t i = 0; i < L.size(); ++i) L[i] = 8.0f * va::lcg(z), R[i] = 8.0f * va::lcg(z);
            for (size_t i = 0; i < L.size(); i += 7) L[i] = R[i] = (i & 8) ? 1e6f : -1e6f;
            rg.runAll(s, L, R);
            CHECK(clean(L) && clean(R));
            // A resonant 8 Hz filter takes ~24 s to decay from 1e6 to 1e-20.
            Buf tl(12000 * kN, 0.0f), tr(tl.size(), 0.0f);
            tl[5] = 1e-30f;
            rg.runAll(s, tl, tr);
            CHECK(clean(tl) && clean(tr));
            CHECK(tl.back() == 0.0f && tr.back() == 0.0f);
            CHECK(rg.filtersZero());
        }
}

TEST(filt_non_finite_input_recovers) {
    const float poison[3] = {std::nanf(""), INFINITY, 3e38f};
    for (float p : poison)
        for (uint8_t mod = 0; mod < 3; ++mod)
            for (uint8_t reso : {0, 100}) {
                Rig rg;
                const EffectSettings s = set(filt::kLp, 55, reso, mod, 40, 50);
                Buf L = sine(220.0, 0.5f, 20 * kN), R = neg(L);
                L[5 * kN + 17] = p;
                rg.runAll(s, L, R);
                bool ok = true;
                for (size_t i = 7 * kN; i < L.size(); ++i) ok = ok && std::isfinite(L[i]) && std::isfinite(R[i]);
                CHECK(ok);
                const float* f = reinterpret_cast<const float*>(rg.state);
                for (uint32_t i = 0; i < FX.stateBytes() / 4; ++i) CHECK(std::isfinite(f[i]));
            }
}

// Golden hash (host build, -ffp-contract=off): every Type and Mod, Cutoff,
// Reso, Rate and Depth moving over a tone pair, then Off. Update only for an
// intended change of the sound.
TEST(filt_golden_hash) {
    Rig rg;
    Buf l = sine(330.0, 0.5f, 180 * kN), r = sine(523.0, 0.4f, l.size());
    for (size_t i = 0; i < l.size(); ++i) l[i] += 0.5f * r[i], r[i] -= 0.3f * l[i];
    for (int b = 0; b < 180; ++b) {
        const EffectSettings s = set(uint8_t((b / 20) % 3), uint8_t(20 + (b * 7) % 81), uint8_t((b / 10) % 2 ? 90 : 30),
                                     uint8_t((b / 60) % 3), uint8_t(b < 100 ? 70 : 30), uint8_t(b < 140 ? 60 : 20));
        rg.run(s, b < 170, l.data() + size_t(b) * kN, r.data() + size_t(b) * kN);
    }
    const uint64_t got = fnv(l, r);
    std::printf("  FILT golden: %016llx\n", (unsigned long long)got);
    CHECK_EQ(got, uint64_t(0xdf5ebb06fdf81445ull));
}

TEST(filt_module_offers_the_effect) {
    mod::IModule& m = mod::filterModule();
    CHECK_STR(m.info().id, "FILT");
    CHECK(m.info().caps & mod::kCapEffect);
    CHECK(m.effect(0) == &filt::gFilterEffect);
    CHECK(m.effect(1) == nullptr);
    CHECK(m.masterInsert() == nullptr);
}
