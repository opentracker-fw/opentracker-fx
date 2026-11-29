// ODST Overdrive (OVDR) and Distortion (DIST) effects (opentracker-fx
// modules/overdrive): the settings tables; a fresh Off instance leaves the
// bus untouched; unity level at the defaults and across Drive for every
// Voice / Type; the Level law; silence in, silence out; no DC; Overdrive has
// even and odd harmonics, Distortion odd only; Overdrive's lows stay clean;
// Tone goes dark to bright (and Scoop dips the mids); the ADAA clipper aliases
// less than the plain curve and stays clean at tiny levels; switching and
// slammed settings do not click; Off fades out and then passes the bus bit for
// bit; random settings stay bounded; no denormals; the golden hashes; the
// module offers both effects.
#include "test.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <vector>

#include "audio/synth_engine.h"
#include "audio/va_dsp.h"
#include "modules/module.h"
#include "overdrive.h"

using namespace ot;
using namespace ot::audio;

namespace ot {
namespace mod {
IModule& overdriveModule();
}  // namespace mod
}  // namespace ot

namespace {
constexpr uint32_t kN = kBlock;
constexpr double kFs = double(kSampleRate);
constexpr int kFft = 8192;
constexpr double kPi = 3.14159265358979323846;
using Buf = std::vector<float>;
IEffect& OD = odst::gOverdriveEffect;
IEffect& DS = odst::gDistortionEffect;
IEffect* const kBoth[2] = {&OD, &DS};

bool isOd(const IEffect& fx) { return &fx == &OD; }

struct Rig {
    IEffect& fx;
    alignas(8) uint8_t state[kEffectStateMax] = {};
    alignas(8) uint8_t work[kEffectWorkMax] = {};
    explicit Rig(IEffect& f) : fx(f) {}
    bool run(const EffectSettings& s, bool on, float* l, float* r) {
        return fx.process(state, fx.workBytes() ? work : nullptr, s, on, l, r, kN);
    }
    void runAll(const EffectSettings& s, Buf& L, Buf& R, bool on = true) {
        for (size_t b = 0; b + kN <= L.size(); b += kN) run(s, on, L.data() + b, R.data() + b);
    }
    // The filter memory is all zero (the gains are not).
    bool filtersZero() const {
        const float* f = reinterpret_cast<const float*>(isOd(fx) ? static_cast<const void*>(state) : work);
        const int n = isOd(fx) ? 10 : 14;
        for (int i = 0; i < n; ++i)
            if (f[i] != 0.0f) return false;
        return true;
    }
};

// Voice / Type, Drive, Tone, Level, Mix.
EffectSettings set(uint8_t v0, uint8_t drive, uint8_t tone, uint8_t level = 50, uint8_t mix = 100) {
    return EffectSettings{{v0, drive, tone, level, mix, 0}};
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
Buf saw(double hz, float amp, size_t frames) {
    Buf x(frames);
    for (size_t i = 0; i < frames; ++i) {
        const double p = hz * double(i) / kFs;
        x[i] = float(amp * (2.0 * (p - std::floor(p)) - 1.0));
    }
    return x;
}
double binHz(int bin) { return double(bin) * kFs / double(kFft); }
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

// The level change (dB) of fx at s on x (left; the right gets -x), measured
// after `warm` blocks.
double levelDb(IEffect& fx, const EffectSettings& s, const Buf& x, int warm = 60) {
    Rig rg(fx);
    Buf L = x, R = neg(x);
    rg.runAll(s, L, R);
    const size_t a = size_t(warm) * kN;
    return dB(0.5 * (rms(L, a, L.size()) + rms(R, a, R.size())) / rms(x, a, x.size()));
}

// Magnitudes of bins 0 .. kFft / 2 of x[from, from + kFft) (radix 2, no window:
// a bin-exact periodic signal).
std::vector<double> spectrum(const Buf& x, size_t from) {
    std::vector<std::complex<double>> a(kFft);
    for (int i = 0; i < kFft; ++i) a[size_t(i)] = x[from + size_t(i)];
    for (int i = 1, j = 0; i < kFft; ++i) {
        int bit = kFft >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[size_t(i)], a[size_t(j)]);
    }
    for (int len = 2; len <= kFft; len <<= 1) {
        const std::complex<double> w = std::polar(1.0, -2.0 * kPi / len);
        for (int i = 0; i < kFft; i += len) {
            std::complex<double> wk = 1.0;
            for (int k = 0; k < len / 2; ++k) {
                const std::complex<double> u = a[size_t(i + k)], v = a[size_t(i + k + len / 2)] * wk;
                a[size_t(i + k)] = u + v;
                a[size_t(i + k + len / 2)] = u - v;
                wk *= w;
            }
        }
    }
    std::vector<double> m(kFft / 2 + 1);
    for (int i = 0; i <= kFft / 2; ++i) m[size_t(i)] = std::abs(a[size_t(i)]);
    return m;
}
// The steady spectrum of fx at s on a bin-exact sine (64 warm blocks, left).
std::vector<double> response(IEffect& fx, const EffectSettings& s, int bin, float amp) {
    Rig rg(fx);
    const size_t warm = 64 * kN;
    Buf L = sine(binHz(bin), amp, warm + kFft), R = neg(L);
    rg.runAll(s, L, R);
    return spectrum(L, warm);
}
// Harmonic k of a spectrum relative to the fundamental at `bin` (dBc).
double hDbc(const std::vector<double>& m, int bin, int k) { return dB(m[size_t(k * bin)] / m[size_t(bin)]); }

// Energy in the bins that are not harmonics of `bin` (aliases: a bin-exact
// periodic signal puts every product on a bin), relative to the harmonics (dB).
double aliasDb(const std::vector<double>& m, int bin) {
    double h = 0, a = 0;
    for (int i = 1; i < kFft / 2; ++i) {
        const double p = m[size_t(i)] * m[size_t(i)];
        if (i % bin == 0) h += p;
        else a += p;
    }
    return 10.0 * std::log10(a / h);
}

float maxStep(const Buf& x, size_t from, size_t to) {
    float m = 0;
    for (size_t i = from + 1; i < to; ++i) m = std::fmax(m, std::fabs(x[i] - x[i - 1]));
    return m;
}

// The plain (no ADAA) chain at steady settings, Mix 100: the reference the ADAA
// clipper is measured against.
float cubic(float u) { return u > 1.0f ? 2.0f / 3.0f : (u < -1.0f ? -2.0f / 3.0f : u - u * u * u / 3.0f); }
Buf plainOd(const Buf& x, uint8_t voice, uint8_t drive, uint8_t tone, uint8_t level) {
    const odst::VoiceSet& vs = odst::kVoiceSet[voice];
    const float g = odst::odDrive(drive), aS = va::onePole(vs.fS), aD = va::onePole(20.0f);
    const float aT = va::onePole(odst::odToneHz(tone));
    const float P = odst::levelGain(level) * odst::makeUp(g, vs.q, vs.k), Q = odst::levelGain(level) * vs.B;
    const float b = odst::kBias, fb = cubic(b);
    float low = 0, dc = 0, lt = 0;
    Buf y(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        low += aS * (x[i] - low);
        float c = cubic(g * (x[i] - low) + b) - fb;
        dc += aD * (c - dc);
        c -= dc;
        lt += aT * (c - lt);
        y[i] = P * lt + Q * low;
    }
    return y;
}
Buf plainDs(const Buf& x, uint8_t type, uint8_t drive, uint8_t tone, uint8_t level) {
    const odst::TypeSet& ts = odst::kTypeSet[type];
    const float g = odst::dsDrive(drive), t = float(tone) * 0.01f;
    const float aP = va::onePole(ts.fP), aD = va::onePole(20.0f), aF = va::onePole(ts.fF);
    const float aA = va::onePole(ts.fA), aB = va::onePole(ts.fB);
    const float lo = 0.2f + 1.6f * (1.0f - t), hi = 0.2f + 1.6f * t;
    const float P = odst::levelGain(level) * odst::makeUp(g, ts.q, ts.k);
    float pl = 0, dc = 0, lf = 0, la = 0, lb = 0;
    Buf y(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        pl += aP * (x[i] - pl);
        const float u = g * (x[i] - ts.D * pl);
        float c = u > 1.0f ? 1.0f : (u < -1.0f ? -1.0f : u);
        dc += aD * (c - dc);
        c -= dc;
        lf += aF * (c - lf);
        la += aA * (lf - la);
        lb += aB * (lf - lb);
        y[i] = P * (lo * la + hi * (lf - lb));
    }
    return y;
}

// Brightness of a signal: the RMS of its first difference over its RMS.
double brightness(const Buf& y, size_t from) {
    double d = 0, s = 0;
    for (size_t i = from + 1; i < y.size(); ++i) {
        d += double(y[i] - y[i - 1]) * (y[i] - y[i - 1]);
        s += double(y[i]) * y[i];
    }
    return std::sqrt(d / s);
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

TEST(odst_settings_table) {
    CHECK_STR(OD.id(), "OVDR");
    CHECK_STR(OD.name(), "Overdrv");
    CHECK_STR(DS.id(), "DIST");
    CHECK_STR(DS.name(), "Distort");
    const char* odLabels[5] = {"Voice", "Drive", "Tone", "Level", "Mix"};
    const char* dsLabels[5] = {"Type", "Drive", "Tone", "Level", "Mix"};
    const uint8_t odDef[5] = {odst::kFull, 40, 60, 50, 100}, dsDef[5] = {odst::kCrunch, 50, 50, 50, 100};
    for (IEffect* fx : kBoth) {
        CHECK(std::strlen(fx->name()) <= 8);
        CHECK_EQ(fx->paramCount(), 5);
        CHECK(fx->stateBytes() <= kEffectStateMax);
        CHECK(fx->workBytes() <= kEffectWorkMax);
        CHECK(fx->tailFrames() == 40 * kBlock);
        for (int i = 0; i < 5; ++i) {
            const EffectParam& p = fx->param(i);
            CHECK_STR(p.label, isOd(*fx) ? odLabels[i] : dsLabels[i]);
            CHECK(std::strlen(p.label) <= 11);
            CHECK(p.max <= 100);
            CHECK_EQ(int(p.def), int(isOd(*fx) ? odDef[i] : dsDef[i]));
            CHECK((p.names != nullptr) == (i == 0));   // the first is an enum (the Insert page puts Off before it)
            if (i > 0) CHECK_EQ(int(p.max), 100);
        }
        CHECK_EQ(int(fx->param(0).max), 2);
    }
    char t[16];
    OD.valueText(0, 0, t, sizeof t);
    CHECK_STR(t, "Tight");
    OD.valueText(0, 1, t, sizeof t);
    CHECK_STR(t, "Full");
    OD.valueText(0, 2, t, sizeof t);
    CHECK_STR(t, "Fat");
    DS.valueText(0, 0, t, sizeof t);
    CHECK_STR(t, "Crunch");
    DS.valueText(0, 1, t, sizeof t);
    CHECK_STR(t, "Scoop");
    DS.valueText(0, 2, t, sizeof t);
    CHECK_STR(t, "Lead");
    CHECK_EQ(OD.workBytes(), 0u);
    CHECK(DS.workBytes() > 0);
    // The laws.
    CHECK_NEAR(odst::odDrive(0), 1.0f, 1e-4f);
    CHECK_NEAR(dB(odst::odDrive(100)), 36.0, 0.05);
    CHECK_NEAR(dB(odst::dsDrive(0)), 6.0, 0.05);
    CHECK_NEAR(dB(odst::dsDrive(100)), 48.0, 0.05);
    CHECK_NEAR(odst::odToneHz(0), 720.0f, 1.0f);
    CHECK_NEAR(odst::odToneHz(100), 720.0f * std::pow(2.0f, 4.2f), 20.0f);
    CHECK(odst::levelGain(50) == 1.0f);
    CHECK(odst::levelGain(100) == 4.0f);
    CHECK(odst::levelGain(0) == 0.0f);
}

TEST(odst_fresh_off_leaves_the_bus_untouched) {
    for (IEffect* fx : kBoth) {
        Rig rg(*fx);
        float l[kN], r[kN], l0[kN], r0[kN];
        for (uint32_t i = 0; i < kN; ++i) l[i] = l0[i] = std::sin(0.01f * float(i)), r[i] = r0[i] = -l[i];
        CHECK(!rg.run(effectDefaults(*fx), false, l, r));
        CHECK(std::memcmp(l, l0, sizeof l) == 0);
        CHECK(std::memcmp(r, r0, sizeof r) == 0);
    }
}

TEST(odst_unity_level_at_defaults) {
    for (IEffect* fx : kBoth) {
        const double s = levelDb(*fx, effectDefaults(*fx), sine(220.0, 0.5f, 200 * kN));
        const double w = levelDb(*fx, effectDefaults(*fx), saw(220.0, 0.5f, 200 * kN));
        std::printf("  %s defaults: sine %+.2f dB, saw %+.2f dB\n", fx->id(), s, w);
        CHECK(std::fabs(s) <= 1.0);
        CHECK(std::fabs(w) <= 2.5);
    }
}

TEST(odst_level_tracks_across_drive) {
    const Buf x = sine(220.0, 0.5f, 160 * kN);
    for (IEffect* fx : kBoth)
        for (uint8_t v = 0; v < 3; ++v) {
            double lo = 1e9, hi = -1e9;
            std::printf("  %s %-6s", fx->id(), fx->param(0).names[v]);
            for (int d = 0; d <= 100; d += 10) {
                const double g = levelDb(*fx, with(with(effectDefaults(*fx), 0, v), 1, uint8_t(d)), x, 40);
                std::printf(" %+5.2f", g);
                lo = std::fmin(lo, g);
                hi = std::fmax(hi, g);
            }
            std::printf("\n");
            CHECK(lo >= -1.5 && hi <= 1.5);
        }
}

TEST(odst_level_param_law) {
    const Buf x = sine(220.0, 0.5f, 120 * kN);
    for (IEffect* fx : kBoth) {
        const double ref = levelDb(*fx, effectDefaults(*fx), x);
        for (uint8_t v : {10, 25, 75, 100}) {
            const double g = levelDb(*fx, with(effectDefaults(*fx), 3, v), x);
            CHECK_NEAR(g - ref, dB(std::pow(double(v) / 50.0, 2.0)), 0.01);
        }
        // Level 0 mutes: exact zeros once the dry has faded out.
        Rig rg(*fx);
        Buf L = x, R = neg(x);
        rg.runAll(with(effectDefaults(*fx), 3, 0), L, R);
        bool zero = true;
        for (size_t i = kN; i < L.size(); ++i) zero = zero && L[i] == 0.0f && R[i] == 0.0f;
        CHECK(zero);
    }
}

TEST(odst_silence_in_silence_out) {
    for (IEffect* fx : kBoth) {
        // Fresh: exact zeros.
        Rig rg(*fx);
        Buf L(50 * kN, 0.0f), R(L);
        rg.runAll(with(effectDefaults(*fx), 1, 100), L, R);
        bool zero = true;
        for (size_t i = 0; i < L.size(); ++i) zero = zero && L[i] == 0.0f && R[i] == 0.0f;
        CHECK(zero);
        CHECK(rg.filtersZero());
        // After a burst: exact zeros and zero filter memory within 400 blocks, and it stays so.
        uint32_t s = 3;
        float l[kN], r[kN];
        for (int b = 0; b < 20; ++b) {
            for (uint32_t i = 0; i < kN; ++i) l[i] = 0.8f * va::lcg(s), r[i] = 0.8f * va::lcg(s);
            rg.run(with(effectDefaults(*fx), 1, 100), true, l, r);
        }
        int quietAt = -1;
        bool stays = true;
        for (int b = 0; b < 500; ++b) {
            std::memset(l, 0, sizeof l);
            std::memset(r, 0, sizeof r);
            rg.run(with(effectDefaults(*fx), 1, 100), true, l, r);
            bool z = rg.filtersZero();
            for (uint32_t i = 0; i < kN; ++i) z = z && l[i] == 0.0f && r[i] == 0.0f;
            if (z && quietAt < 0) quietAt = b;
            if (!z && quietAt >= 0) stays = false;
        }
        std::printf("  %s silent %d blocks after a burst\n", fx->id(), quietAt);
        CHECK(quietAt >= 0 && quietAt <= 400);
        CHECK(stays);
    }
}

TEST(odst_no_dc) {
    // A 220.5 Hz sine and a zero-mean 10 % pulse (period 200 frames); the mean
    // over 110 periods after 0.5 s.
    const size_t frames = 344 * kN, from = 22000, to = 44000;
    Buf sn = sine(kFs / 200.0, 0.5f, frames), pulse(frames);
    for (size_t i = 0; i < frames; ++i) pulse[i] = (i % 200) < 20 ? 0.9f : -0.1f;
    for (IEffect* fx : kBoth)
        for (uint8_t v = 0; v < 3; ++v)
            for (uint8_t d : {uint8_t(fx->param(1).def), uint8_t(100)})
                for (const Buf* x : {&sn, &pulse}) {
                    Rig rg(*fx);
                    Buf L = *x, R = neg(*x);
                    rg.runAll(with(with(effectDefaults(*fx), 0, v), 1, d), L, R);
                    double ml = 0, mr = 0;
                    for (size_t i = from; i < to; ++i) ml += L[i], mr += R[i];
                    ml /= double(to - from);
                    mr /= double(to - from);
                    CHECK(std::fabs(ml) < 1e-3 && std::fabs(mr) < 1e-3);
                }
}

TEST(odst_overdrive_has_even_and_odd_harmonics) {
    const std::vector<double> m = response(OD, effectDefaults(OD), 41, 0.5f);
    std::printf("  OVDR defaults: H2 %.1f dBc, H3 %.1f dBc\n", hDbc(m, 41, 2), hDbc(m, 41, 3));
    CHECK(hDbc(m, 41, 2) > -40.0);
    CHECK(hDbc(m, 41, 3) > -40.0);
}

TEST(odst_distortion_is_odd_only) {
    for (uint8_t t = 0; t < 3; ++t) {
        const std::vector<double> m = response(DS, with(effectDefaults(DS), 0, t), 41, 0.5f);
        std::printf("  DIST %-6s: H2 %.1f, H3 %.1f, H4 %.1f dBc\n", odst::kTypeName[t], hDbc(m, 41, 2),
                    hDbc(m, 41, 3), hDbc(m, 41, 4));
        CHECK(hDbc(m, 41, 3) > -20.0);
        CHECK(hDbc(m, 41, 2) < -60.0);
        CHECK(hDbc(m, 41, 4) < -60.0);
    }
}

TEST(odst_overdrive_lows_stay_clean) {
    // 60 Hz + 1 kHz (bins 11 and 186) at Drive 100, Full: the 60 Hz comes
    // through at the Level's gain (Level 50: 0 dB).
    Rig rg(OD);
    const size_t warm = 64 * kN;
    Buf x = sine(binHz(11), 0.3f, warm + kFft), hi = sine(binHz(186), 0.3f, warm + kFft);
    for (size_t i = 0; i < x.size(); ++i) x[i] += hi[i];
    Buf L = x, R = neg(x);
    rg.runAll(set(odst::kFull, 100, 60), L, R);
    const double g = dB(spectrum(L, warm)[11] / spectrum(x, warm)[11]);
    std::printf("  OVDR Full Drive 100: 60 Hz %+.2f dB\n", g);
    CHECK(std::fabs(g) <= 1.0);
}

TEST(odst_tone_sweeps_dark_to_bright) {
    const Buf x = saw(220.0, 0.5f, 80 * kN);
    for (IEffect* fx : kBoth)
        for (uint8_t v = 0; v < 3; ++v) {
            double last = 0;
            for (int t = 0; t <= 100; t += 10) {
                Rig rg(*fx);
                Buf L = x, R = neg(x);
                rg.runAll(with(with(effectDefaults(*fx), 0, v), 2, uint8_t(t)), L, R);
                const double b = brightness(L, 40 * kN);
                CHECK(b > last);
                last = b;
            }
        }
    // Scoop at Tone 50 (small signal, Drive 0): the response over 300 Hz .. 5 kHz
    // is lowest near 800 Hz, at least 5 dB under the treble at 3.2 kHz.
    auto gainAt = [](double hz) { return levelDb(DS, set(odst::kScoop, 0, 50), sine(hz, 1e-3f, 120 * kN)); };
    double lo = 1e9, at = 0;
    for (double hz = 300.0; hz < 5000.0; hz *= 1.06) {
        const double g = gainAt(hz);
        if (g < lo) lo = g, at = hz;
    }
    const double dip = gainAt(3200.0) - lo;
    std::printf("  DIST Scoop: dip %.1f dB at %.0f Hz\n", dip, at);
    CHECK(at > 550.0 && at < 1200.0);
    CHECK(dip >= 5.0);
}

TEST(odst_aliasing_on_a_high_sine) {
    // Bin 777 (4.18 kHz) at 0.5, Drive 100: the energy off the harmonics.
    const size_t warm = 64 * kN;
    const Buf x = sine(binHz(777), 0.5f, warm + kFft);
    const double od = aliasDb(response(OD, with(effectDefaults(OD), 1, 100), 777, 0.5f), 777);
    const double ds = aliasDb(response(DS, with(effectDefaults(DS), 1, 100), 777, 0.5f), 777);
    const double odPlain = aliasDb(spectrum(plainOd(x, odst::kFull, 100, 60, 50), warm), 777);
    const double dsPlain = aliasDb(spectrum(plainDs(x, odst::kCrunch, 100, 50, 50), warm), 777);
    std::printf("  aliases: OVDR %.1f dB (plain %.1f), DIST %.1f dB (plain %.1f)\n", od, odPlain, ds, dsPlain);
    CHECK(od <= -22.0 && ds <= -22.0);
    CHECK(odPlain - od >= 9.0);
    CHECK(dsPlain - ds >= 9.0);
    // Measured (host): OVDR -24.1 dB (plain -14.8), DIST -27.3 dB (plain -13.3).
    CHECK_NEAR(od, -24.1, 0.3);
    CHECK_NEAR(ds, -27.3, 0.3);
    CHECK_NEAR(odPlain, -14.8, 0.3);
    CHECK_NEAR(dsPlain, -13.3, 0.3);
}

TEST(odst_adaa_small_signal_is_clean) {
    // 1e-4 at Drive 100 (bin 186, 1 kHz): THD + N.
    for (IEffect* fx : kBoth) {
        // The curve's own low harmonics (Overdrive's bias gives an H2 near -60 dBc
        // here) are not ADAA noise: H2 and H3 are left out.
        const std::vector<double> m = response(*fx, with(effectDefaults(*fx), 1, 100), 186, 1e-4f);
        double n = 0;
        for (int i = 1; i < kFft / 2; ++i)
            if (i != 186 && i != 2 * 186 && i != 3 * 186) n += m[size_t(i)] * m[size_t(i)];
        const double thdn = 10.0 * std::log10(n / (m[186] * m[186]));
        std::printf("  %s 1e-4 at Drive 100: N %.1f dB (H2 %.1f dBc)\n", fx->id(), thdn, hDbc(m, 186, 2));
        CHECK(thdn < -80.0);
    }
}

namespace {
// The largest sample step of the 220 Hz sine through fx at s (on / off), steady.
float steadyStep(IEffect& fx, const EffectSettings& s, bool on) {
    Rig rg(fx);
    Buf L = sine(220.0, 0.4f, 60 * kN), R = neg(L);
    rg.runAll(s, L, R, on);
    return maxStep(L, 30 * kN, 60 * kN);
}
// The largest step across a switch from a to b, against the warm references.
void noClick(IEffect& fx, const EffectSettings& a, bool onA, const EffectSettings& b, bool onB, const char* what) {
    Rig rg(fx);
    const int blocks = 60, at = 40;
    Buf L = sine(220.0, 0.4f, size_t(blocks) * kN), R = neg(L);
    for (int k = 0; k < blocks; ++k)
        rg.run(k < at ? a : b, k < at ? onA : onB, L.data() + size_t(k) * kN, R.data() + size_t(k) * kN);
    const float sw = maxStep(L, size_t(at) * kN - 1, size_t(at + 2) * kN);
    const float ref = std::fmax(steadyStep(fx, a, onA), steadyStep(fx, b, onB));
    if (!(sw <= 1.25f * ref + 0.01f)) std::printf("  %s %s: step %.4f, steady %.4f\n", fx.id(), what, sw, ref);
    CHECK(sw <= 1.25f * ref + 0.01f);
}
}  // namespace

TEST(odst_on_off_and_slammed_params_do_not_click) {
    for (IEffect* fx : kBoth) {
        const EffectSettings d = effectDefaults(*fx);
        noClick(*fx, d, false, d, true, "on");
        noClick(*fx, d, true, d, false, "off");
        noClick(*fx, with(d, 1, 0), true, with(d, 1, 100), true, "drive up");
        noClick(*fx, with(d, 1, 100), true, with(d, 1, 0), true, "drive down");
        noClick(*fx, with(d, 2, 0), true, with(d, 2, 100), true, "tone");
        noClick(*fx, with(d, 3, 0), true, with(d, 3, 100), true, "level");
        noClick(*fx, with(d, 4, 0), true, with(d, 4, 100), true, "mix");
        for (uint8_t a = 0; a < 3; ++a)
            for (uint8_t b = 0; b < 3; ++b)
                if (a != b) noClick(*fx, with(with(d, 1, 100), 0, a), true, with(with(d, 1, 100), 0, b), true, "voice");
    }
}

TEST(odst_off_fades_out_then_passes_bit_for_bit) {
    for (IEffect* fx : kBoth) {
        Rig rg(*fx);
        float l[kN], r[kN], l0[kN], r0[kN];
        auto fill = [&](int b) {
            for (uint32_t i = 0; i < kN; ++i)
                l[i] = l0[i] = 0.3f * std::sin(0.03f * float(b * int(kN) + int(i))), r[i] = r0[i] = -l[i];
        };
        for (int b = 0; b < 20; ++b) {
            fill(b);
            CHECK(rg.run(effectDefaults(*fx), true, l, r));
        }
        // The first Off block fades the wet out (its last frame back at the dry)
        // and ends the instance; then the bus passes bit for bit.
        fill(20);
        CHECK(!rg.run(effectDefaults(*fx), false, l, r));
        CHECK(std::fabs(l[kN - 1] - l0[kN - 1]) < 0.02f);
        CHECK(std::memcmp(l, l0, sizeof l) != 0);
        CHECK(rg.filtersZero());
        for (int b = 21; b < 24; ++b) {
            fill(b);
            CHECK(!rg.run(effectDefaults(*fx), false, l, r));
            CHECK(std::memcmp(l, l0, sizeof l) == 0);
            CHECK(std::memcmp(r, r0, sizeof r) == 0);
        }
        // On again: a fresh start.
        fill(24);
        CHECK(rg.run(effectDefaults(*fx), true, l, r));
        CHECK(std::fabs(l[0] - l0[0]) < 0.02f);
    }
}

TEST(odst_random_settings_stay_bounded) {
    for (IEffect* fx : kBoth) {
        Rig rg(*fx);
        uint32_t x = 11;
        float l[kN], r[kN];
        EffectSettings s{}, prev{};
        float peak = 0, peakUnity = 0;
        bool finite = true;
        for (int b = 0; b < 2000; ++b) {
            prev = s;
            if (b % 30 == 0) {
                x = x * 1664525u + 1013904223u;
                s = set(uint8_t((x >> 3) % 3), uint8_t((x >> 6) % 101), uint8_t((x >> 13) % 101),
                        uint8_t((x >> 20) % 101), uint8_t((x >> 9) % 101));
                if (b == 0) prev = s;
            }
            for (uint32_t i = 0; i < kN; ++i) l[i] = va::lcg(x), r[i] = -l[i];
            rg.run(s, (b / 100) % 4 != 3, l, r);
            float pk = 0;
            for (uint32_t i = 0; i < kN; ++i) {
                finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
                pk = std::fmax(pk, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
            }
            peak = std::fmax(peak, pk);
            if (s.v[3] <= 50 && prev.v[3] <= 50) peakUnity = std::fmax(peakUnity, pk);
        }
        std::printf("  %s random: peak %.2f, at Level <= 50 %.2f\n", fx->id(), peak, peakUnity);
        CHECK(finite);
        CHECK(peak <= 10.0f);
        CHECK(peakUnity <= 2.6f);
    }
}

TEST(odst_denormals) {
    auto clean = [](const Buf& x) {
        for (float v : x)
            if (!std::isfinite(v) || std::fpclassify(v) == FP_SUBNORMAL) return false;
        return true;
    };
    for (IEffect* fx : kBoth)
        for (uint8_t d : {0, 100}) {
            Rig rg(*fx);
            const EffectSettings s = with(effectDefaults(*fx), 1, d);
            // Hot noise with extremes, then a tiny impulse in silence.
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
            CHECK(rg.filtersZero());
        }
}

namespace {
bool subnormal(float v) { return std::fpclassify(v) == FP_SUBNORMAL; }
// Any filter memory or gain of the rig subnormal or not finite.
bool stateUnclean(const Rig& rg) {
    const float* f = reinterpret_cast<const float*>(rg.state);
    const float* w = reinterpret_cast<const float*>(rg.work);
    const int ns = int(rg.fx.stateBytes() / 4), nw = int(rg.fx.workBytes() / 4);
    for (int i = 0; i < ns; ++i)
        if (subnormal(f[i]) || !std::isfinite(f[i])) return true;
    for (int i = 0; i < nw; ++i)
        if (subnormal(w[i]) || !std::isfinite(w[i])) return true;
    return false;
}
}  // namespace

// A burst of every length 20 blocks + 0..399 frames, then silence: no
// subnormal ever reaches the output or the state while the filters decay.
TEST(odst_no_subnormals_while_decaying) {
    for (IEffect* fx : kBoth) {
        const EffectSettings s = isOd(*fx) ? set(odst::kFull, 100, 60) : with(effectDefaults(*fx), 1, 100);
        int bad = 0;
        for (int phase = 0; phase < 400; ++phase) {
            Rig rg(*fx);
            uint32_t z = uint32_t(77 + phase);
            const size_t burst = 20 * kN + size_t(phase);
            bool dirty = false;
            float l[kN], r[kN];
            for (int b = 0; b < 260; ++b) {
                for (uint32_t i = 0; i < kN; ++i) {
                    const size_t at = size_t(b) * kN + i;
                    l[i] = at < burst ? 0.8f * va::lcg(z) : 0.0f;
                    r[i] = at < burst ? 0.8f * va::lcg(z) : 0.0f;
                }
                rg.run(s, true, l, r);
                for (uint32_t i = 0; i < kN; ++i) dirty = dirty || subnormal(l[i]) || subnormal(r[i]);
                dirty = dirty || stateUnclean(rg);
                if (size_t(b) * kN > burst && rg.filtersZero()) break;
            }
            bad += dirty ? 1 : 0;
        }
        std::printf("  %s subnormal phases: %d of 400\n", fx->id(), bad);
        CHECK_EQ(bad, 0);
    }
}

// After a hard cut at Level 100 the output is silent by tailFrames().
TEST(odst_tail_covers_a_hard_cut) {
    for (IEffect* fx : kBoth) {
        float worst = 0;
        for (uint8_t v = 0; v < 3; ++v)
            for (uint8_t d : {0, 100}) {
                Rig rg(*fx);
                const size_t cut = 40 * kN, tail = fx->tailFrames();
                Buf L = sine(110.0, 0.5f, cut + tail + 2 * kN), R = neg(L);
                for (size_t i = cut; i < L.size(); ++i) L[i] = R[i] = 0.0f;
                rg.runAll(set(v, d, fx->param(2).def, 100), L, R);
                worst = std::fmax(worst, std::fmax(std::fabs(L[cut + tail]), std::fabs(R[cut + tail])));
            }
        std::printf("  %s at the tail's end after a cut: %.2g\n", fx->id(), double(worst));
        CHECK(worst < 1e-5f);
    }
}

// A NaN, an Inf or a huge sample does not latch the insert: the output is
// finite again within two blocks.
TEST(odst_non_finite_input_recovers) {
    const float poison[3] = {std::nanf(""), INFINITY, 3e38f};
    for (IEffect* fx : kBoth)
        for (float p : poison)
            for (uint8_t d : {0, 100}) {
                Rig rg(*fx);
                const EffectSettings s = with(effectDefaults(*fx), 1, d);
                Buf L = sine(220.0, 0.5f, 20 * kN), R = neg(L);
                L[5 * kN + 17] = p;
                rg.runAll(s, L, R);
                bool ok = true;
                for (size_t i = 7 * kN; i < L.size(); ++i) ok = ok && std::isfinite(L[i]) && std::isfinite(R[i]);
                CHECK(ok);
                CHECK(!stateUnclean(rg));
            }
}

// Golden hashes (host build, -ffp-contract=off): every Voice / Type, Drive,
// Tone, Level and Mix moving over a tone pair, then Off. Update only for an
// intended change of the sound.
TEST(odst_golden_hash) {
    uint64_t got[2];
    for (int e = 0; e < 2; ++e) {
        IEffect& fx = *kBoth[e];
        Rig rg(fx);
        Buf l = sine(330.0, 0.5f, 160 * kN), r = sine(523.0, 0.4f, l.size());
        for (size_t i = 0; i < l.size(); ++i) l[i] += 0.5f * r[i], r[i] -= 0.3f * l[i];
        for (int b = 0; b < 160; ++b) {
            const EffectSettings s = set(uint8_t((b / 20) % 3), uint8_t(20 + (b * 7) % 81), uint8_t((b / 10) % 2 ? 80 : 30),
                                         uint8_t(b < 100 ? 50 : 70), uint8_t(b < 140 ? 100 : 50));
            rg.run(s, b < 150, l.data() + size_t(b) * kN, r.data() + size_t(b) * kN);
        }
        got[e] = fnv(l, r);
        std::printf("  %s golden: %016llx\n", fx.id(), (unsigned long long)got[e]);
    }
    CHECK_EQ(got[0], uint64_t(0xfa8bb28bd25b56fbull));
    CHECK_EQ(got[1], uint64_t(0xb26d5c10949e1c4full));
}

TEST(odst_module_offers_the_effects) {
    mod::IModule& m = mod::overdriveModule();
    CHECK_STR(m.info().id, "ODST");
    CHECK(m.info().caps & mod::kCapEffect);
    CHECK(m.effect(0) == &odst::gOverdriveEffect);
    CHECK(m.effect(1) == &odst::gDistortionEffect);
    CHECK(m.effect(2) == nullptr);
    CHECK(m.masterInsert() == nullptr);
}
