// RING Ring Mod (RING) and Wavefold (FOLD) effects (opentracker-fx
// modules/ringfold): the settings tables and laws; a fresh Off instance
// leaves the bus untouched; a sine carrier gives the sum and difference
// tones, AM keeps the input, Spread offsets the two carriers, the square
// carrier's aliases stay low; the fold passes small signals at unity, its
// harmonics grow with Fold, Bias adds even harmonics, no DC, the ADAA fold
// aliases less than the plain one, the Level law; silence in, silence out;
// switching and slammed settings do not click; Off fades out and then passes
// the bus bit for bit; random settings stay bounded; no denormals; a NaN /
// Inf input does not latch; the golden hashes; the module offers both.
#include "test.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <vector>

#include "audio/synth_engine.h"
#include "audio/va_dsp.h"
#include "modules/module.h"
#include "ringfold.h"

using namespace ot;
using namespace ot::audio;

namespace ot {
namespace mod {
IModule& ringfoldModule();
}  // namespace mod
}  // namespace ot

namespace {
constexpr uint32_t kN = kBlock;
constexpr double kFs = double(kSampleRate);
constexpr int kFft = 8192;
constexpr double kPi = 3.14159265358979323846;
using Buf = std::vector<float>;
IEffect& RG = ringfold::gRingEffect;
IEffect& FD = ringfold::gFoldEffect;
IEffect* const kBoth[2] = {&RG, &FD};

bool isRing(const IEffect& fx) { return &fx == &RG; }

struct Rig {
    IEffect& fx;
    alignas(8) uint8_t state[kEffectStateMax] = {};
    explicit Rig(IEffect& f) : fx(f) {}
    bool run(const EffectSettings& s, bool on, float* l, float* r) { return fx.process(state, nullptr, s, on, l, r, kN); }
    void runAll(const EffectSettings& s, Buf& L, Buf& R, bool on = true) {
        for (size_t b = 0; b + kN <= L.size(); b += kN) run(s, on, L.data() + b, R.data() + b);
    }
    const ringfold::FoldInst& fold() const { return *reinterpret_cast<const ringfold::FoldInst*>(state); }
    // The filter memory is all zero (Wavefold; Ring Mod has none).
    bool filtersZero() const {
        if (isRing(fx)) return true;
        const ringfold::FoldInst& f = fold();
        return f.dc[0] == 0.0f && f.dc[1] == 0.0f && f.lt[0] == 0.0f && f.lt[1] == 0.0f;
    }
};

EffectSettings with(EffectSettings s, int i, uint8_t v) {
    s.v[i] = v;
    return s;
}
// Ring Mod: Wave, Freq, Spread, AM, Mix.
EffectSettings ring(uint8_t wave, uint8_t freq, uint8_t spread = 0, uint8_t am = 0, uint8_t mix = 100) {
    return EffectSettings{{wave, freq, spread, am, mix, 0}};
}
// Wavefold: Shape, Fold, Bias, Tone, Level, Mix.
EffectSettings fold(uint8_t shape, uint8_t f, uint8_t bias = 0, uint8_t tone = 70, uint8_t level = 50,
                    uint8_t mix = 100) {
    return EffectSettings{{shape, f, bias, tone, level, mix}};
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
double binHz(int bin) { return double(bin) * kFs / double(kFft); }
double rms(const Buf& x, size_t from, size_t to) {
    double s = 0;
    for (size_t i = from; i < to; ++i) s += double(x[i]) * x[i];
    return std::sqrt(s / double(to - from));
}
double dB(double g) { return 20.0 * std::log10(g); }

// The amplitude of a tone at hz in x[from, from + len) (Hann window).
double toneAmp(const Buf& x, size_t from, size_t len, double hz) {
    std::complex<double> acc = 0;
    double wsum = 0;
    for (size_t i = 0; i < len; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * double(i) / double(len));
        acc += w * double(x[from + i]) * std::polar(1.0, -2.0 * kPi * hz * double(i) / kFs);
        wsum += w;
    }
    return 2.0 * std::abs(acc) / wsum;
}

// Magnitudes of bins 0 .. kFft / 2 of x[from, from + kFft); window: none
// (a bin-exact periodic signal) or Blackman-Harris.
std::vector<double> spectrum(const Buf& x, size_t from, bool window = false) {
    std::vector<std::complex<double>> a(kFft);
    for (int i = 0; i < kFft; ++i) {
        double w = 1.0;
        if (window) {
            const double t = 2.0 * kPi * double(i) / double(kFft);
            w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
        }
        a[size_t(i)] = w * double(x[from + size_t(i)]);
    }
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
double hDbc(const std::vector<double>& m, int bin, int k) { return dB(m[size_t(k * bin)] / m[size_t(bin)]); }
// Energy off the harmonics of `bin` relative to the harmonics (dB).
double aliasDb(const std::vector<double>& m, int bin) {
    double h = 0, a = 0;
    for (int i = 1; i < kFft / 2; ++i) {
        const double p = m[size_t(i)] * m[size_t(i)];
        if (i % bin == 0) h += p;
        else a += p;
    }
    return 10.0 * std::log10(a / h);
}
// Total harmonic distortion of a response (dB re the fundamental).
double thdDb(const std::vector<double>& m, int bin) {
    double h = 0;
    for (int k = 2; k * bin < kFft / 2; ++k) h += m[size_t(k * bin)] * m[size_t(k * bin)];
    return 10.0 * std::log10(h / (m[size_t(bin)] * m[size_t(bin)]));
}
double levelDb(IEffect& fx, const EffectSettings& s, const Buf& x, int warm = 60) {
    Rig rg(fx);
    Buf L = x, R = neg(x);
    rg.runAll(s, L, R);
    const size_t a = size_t(warm) * kN;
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

// The plain (no ADAA) fold chain at steady settings, Shape Tri, Mix 100.
Buf plainFold(const Buf& x, uint8_t f, uint8_t bias, uint8_t tone, uint8_t level) {
    const float g = ringfold::foldGain(f), b = ringfold::biasOf(bias), L = ringfold::levelGain(level);
    const float aD = va::onePole(20.0f), aT = va::onePole(ringfold::toneHz(tone));
    float dc = 0, lt = 0;
    Buf y(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        float c = ringfold::fold(g * x[i] + b) - b;
        dc += aD * (c - dc);
        c -= dc;
        lt += aT * (c - lt);
        y[i] = L * lt;
    }
    return y;
}
}  // namespace

TEST(ring_settings_table) {
    CHECK_STR(RG.id(), "RING");
    CHECK_STR(RG.name(), "RingMod");
    CHECK_STR(FD.id(), "FOLD");
    CHECK_STR(FD.name(), "Wavefold");
    const char* rLabels[5] = {"Wave", "Freq", "Spread", "AM", "Mix"};
    const uint8_t rDef[5] = {ringfold::kSine, 50, 0, 0, 100};
    const char* fLabels[6] = {"Shape", "Fold", "Bias", "Tone", "Level", "Mix"};
    const uint8_t fDef[6] = {ringfold::kShTri, 40, 0, 70, 50, 100};
    for (IEffect* fx : kBoth) {
        const bool rm = isRing(*fx);
        CHECK(std::strlen(fx->name()) <= 8);
        CHECK_EQ(fx->paramCount(), rm ? 5 : 6);
        CHECK(fx->stateBytes() <= kEffectStateMax);
        CHECK_EQ(fx->workBytes(), 0u);
        CHECK(fx->tailFrames() == (rm ? 0u : 40 * kBlock));
        for (int i = 0; i < fx->paramCount(); ++i) {
            const EffectParam& p = fx->param(i);
            CHECK_STR(p.label, rm ? rLabels[i] : fLabels[i]);
            CHECK(std::strlen(p.label) <= 11);
            CHECK(p.max <= 100);
            CHECK_EQ(int(p.def), int(rm ? rDef[i] : fDef[i]));
            CHECK((p.names != nullptr) == (i == 0));   // the first is an enum (the Insert page puts Off before it)
            if (i > 0) CHECK_EQ(int(p.max), 100);
        }
        CHECK_EQ(int(fx->param(0).max), rm ? 2 : 1);
    }
    char t[16];
    const char* waves[3] = {"Sine", "Tri", "Square"};
    for (uint8_t v = 0; v < 3; ++v) {
        RG.valueText(0, v, t, sizeof t);
        CHECK_STR(t, waves[v]);
    }
    FD.valueText(0, 0, t, sizeof t);
    CHECK_STR(t, "Tri");
    FD.valueText(0, 1, t, sizeof t);
    CHECK_STR(t, "Sine");
    // The laws.
    CHECK_NEAR(ringfold::carrierHz(0), 2.0f, 1e-3f);
    CHECK_NEAR(ringfold::carrierHz(100), 4100.0f, 5.0f);
    CHECK(ringfold::spreadFrac(0) == 0.0f);
    CHECK_NEAR(ringfold::spreadFrac(100), 0.02f, 1e-6f);
    CHECK_NEAR(ringfold::foldGain(0), 1.0f, 1e-4f);
    CHECK_NEAR(ringfold::foldGain(100), 16.0f, 1e-3f);
    CHECK(ringfold::biasOf(0) == 0.0f);
    CHECK_NEAR(ringfold::biasOf(100), 0.5f, 1e-6f);
    CHECK_NEAR(ringfold::toneHz(0), 1000.0f, 0.5f);
    CHECK_NEAR(ringfold::toneHz(100), 16000.0f, 10.0f);
    CHECK(ringfold::levelGain(50) == 1.0f);
    CHECK(ringfold::levelGain(100) == 4.0f);
    CHECK(ringfold::levelGain(0) == 0.0f);
    // The fold: identity inside +-1, mirrored at the edges, period 4; its
    // antiderivative continuous and periodic.
    for (float u : {-1.0f, -0.3f, 0.0f, 0.7f, 1.0f}) CHECK(ringfold::fold(u) == u);
    CHECK_NEAR(ringfold::fold(1.5f), 0.5f, 1e-6f);
    CHECK_NEAR(ringfold::fold(3.0f), -1.0f, 1e-6f);
    CHECK_NEAR(ringfold::fold(-2.5f), 0.5f, 1e-6f);
    CHECK_NEAR(ringfold::fold(9.2f), ringfold::fold(1.2f), 1e-5f);
    CHECK(ringfold::foldInt(0.0f) == 0.0f);
    CHECK_NEAR(ringfold::foldInt(4.0f), 0.0f, 1e-6f);
    for (float u = -7.0f; u < 7.0f; u += 0.37f) {
        const float h = 1e-3f;
        CHECK_NEAR((ringfold::foldInt(u + h) - ringfold::foldInt(u - h)) / (2.0f * h), ringfold::fold(u), 2e-3f);
    }
    // The carriers: +-1 peaks, the sine's and the triangle's zero at 0.
    for (int w = 0; w < 3; ++w) {
        CHECK_NEAR(ringfold::carrier(w, 0.25f), 1.0f, 2e-3f);
        CHECK_NEAR(ringfold::carrier(w, 0.75f), -1.0f, 2e-3f);
    }
    CHECK(ringfold::carrier(ringfold::kSine, 0.0f) == 0.0f);
    CHECK(ringfold::carrier(ringfold::kTri, 0.0f) == 0.0f);
}

TEST(ring_fresh_off_leaves_the_bus_untouched) {
    for (IEffect* fx : kBoth) {
        Rig rg(*fx);
        float l[kN], r[kN], l0[kN], r0[kN];
        for (uint32_t i = 0; i < kN; ++i) l[i] = l0[i] = std::sin(0.01f * float(i)), r[i] = r0[i] = -l[i];
        CHECK(!rg.run(effectDefaults(*fx), false, l, r));
        CHECK(std::memcmp(l, l0, sizeof l) == 0);
        CHECK(std::memcmp(r, r0, sizeof r) == 0);
    }
}

TEST(ring_sine_gives_sum_and_difference) {
    // 1 kHz through a sine carrier at Freq 60: the input gone, its sum and
    // difference with the carrier at half its level each.
    const double fc = ringfold::carrierHz(60), f1 = 1000.0;
    Rig rg(RG);
    const Buf x = sine(f1, 0.5f, 400 * kN);
    Buf L = x, R = neg(x);
    rg.runAll(ring(ringfold::kSine, 60), L, R);
    const size_t a = 10 * kN, len = 300 * kN;
    const double s = toneAmp(L, a, len, f1 + fc), d = toneAmp(L, a, len, f1 - fc), c = toneAmp(L, a, len, f1);
    std::printf("  carrier %.1f Hz: sum %.4f, difference %.4f, input %.2g\n", fc, s, d, c);
    CHECK_NEAR(s, 0.25, 0.005);
    CHECK_NEAR(d, 0.25, 0.005);
    CHECK(c < 1e-3);
    // Nothing else of note: the rest of the energy under -40 dB.
    CHECK(std::fabs(rms(L, a, a + len) * rms(L, a, a + len) - (s * s + d * d) / 2.0) < 1e-3 * (s * s + d * d));
}

TEST(ring_am_keeps_the_carrier) {
    // AM 100: x 0.5 (1 + carrier): the input at half level, the side tones at a quarter.
    const double fc = ringfold::carrierHz(60), f1 = 1000.0;
    Rig rg(RG);
    const Buf x = sine(f1, 0.5f, 400 * kN);
    Buf L = x, R = neg(x);
    rg.runAll(ring(ringfold::kSine, 60, 0, 100), L, R);
    const size_t a = 10 * kN, len = 300 * kN;
    const double s = toneAmp(L, a, len, f1 + fc), d = toneAmp(L, a, len, f1 - fc), c = toneAmp(L, a, len, f1);
    std::printf("  AM: input %.4f, sum %.4f, difference %.4f\n", c, s, d);
    CHECK_NEAR(c, 0.25, 0.003);
    CHECK_NEAR(s, 0.125, 0.003);
    CHECK_NEAR(d, 0.125, 0.003);
    // AM 50: the input at 0.75 x 0.5, the side tones at 0.375 x 0.5 / 2.
    Rig r2(RG);
    Buf L2 = x, R2 = neg(x);
    r2.runAll(ring(ringfold::kSine, 60, 0, 50), L2, R2);
    CHECK_NEAR(toneAmp(L2, a, len, f1), 0.125, 0.003);
    CHECK_NEAR(toneAmp(L2, a, len, f1 + fc), 0.1875, 0.003);
}

TEST(ring_spread_offsets_the_channels) {
    // A constant input: the output is the carrier itself; its frequency per
    // channel from the zero crossings.
    for (uint8_t sp : {0, 50, 100}) {
        Rig rg(RG);
        Buf L(800 * kN, 0.5f), R(L);
        rg.runAll(ring(ringfold::kSine, 70, sp), L, R);
        auto hz = [](const Buf& x) {
            int first = -1, last = -1, n = 0;
            for (size_t i = 10 * kN; i < x.size(); ++i)
                if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
                    const int at = int(i);
                    if (first < 0) first = at;
                    last = at;
                    ++n;
                }
            return double(n - 1) * kFs / double(last - first);
        };
        const double fl = hz(L), fr = hz(R), fc = ringfold::carrierHz(70), f = double(ringfold::spreadFrac(sp));
        std::printf("  Spread %d: L %.2f Hz, R %.2f Hz (carrier %.2f)\n", sp, fl, fr, fc);
        CHECK(std::fabs(fl / (fc * (1.0 - f)) - 1.0) < 2e-3);
        CHECK(std::fabs(fr / (fc * (1.0 + f)) - 1.0) < 2e-3);
    }
}

TEST(ring_square_carrier_aliasing_bounded) {
    // The carrier alone (a constant input) at the top Freq: a square's
    // harmonics past Nyquist fold back below the fundamental; the softened
    // square keeps them 38 dB down, a hard square would not.
    Rig rg(RG);
    const size_t warm = 8 * kN;
    Buf L(warm + kFft, 0.5f), R(L);
    rg.runAll(ring(ringfold::kSquare, 100), L, R);
    const double fc = ringfold::carrierHz(100);
    Buf hard(L.size());
    for (size_t i = 0; i < hard.size(); ++i) {
        const double p = fc * double(i) / kFs;
        hard[i] = (p - std::floor(p)) < 0.5 ? 0.5f : -0.5f;
    }
    auto below = [&](const Buf& x) {
        const std::vector<double> m = spectrum(x, warm, true);
        double lo = 0, all = 0;
        for (int i = 3; i < kFft / 2; ++i) {
            const double p = m[size_t(i)] * m[size_t(i)];
            all += p;
            if (binHz(i) < 0.8 * fc) lo += p;
        }
        return 10.0 * std::log10(lo / all);
    };
    const double soft = below(L), hd = below(hard);
    std::printf("  under the carrier: square %.1f dB, hard square %.1f dB\n", soft, hd);
    CHECK(soft < -38.0);
    CHECK(hd - soft > 15.0);
}

TEST(fold_unity_below_the_first_fold) {
    // Fold 0, Bias 0, a 0.5 sine: Tri passes at unity (the Tone low-pass and
    // the ADAA's half-sample mean take a little off the top), Sine at 1.5 x
    // less its cubic.
    const Buf x = sine(220.0, 0.5f, 120 * kN);
    const double tri = levelDb(FD, fold(ringfold::kShTri, 0, 0, 100), x);
    std::printf("  Tri at Fold 0: %+.3f dB\n", tri);
    CHECK(std::fabs(tri) < 0.08);
    Rig rg(FD);
    Buf L = sine(binHz(41), 0.5f, 64 * kN + kFft), R = neg(L);
    rg.runAll(fold(ringfold::kShTri, 0, 0, 100), L, R);
    const std::vector<double> m = spectrum(L, 64 * kN);
    CHECK(thdDb(m, 41) < -80.0);
}

TEST(fold_harmonics_grow_with_fold) {
    // A 0.5 sine: the spectral centroid (in harmonics) climbs with Fold; no
    // fold at Fold 20 (gain 1.74), odd harmonics only (no Bias).
    double last = 0.0;
    for (uint8_t f : {20, 40, 60, 80, 100}) {
        const std::vector<double> m = response(FD, fold(ringfold::kShTri, f, 0, 100), 41, 0.5f);
        double num = 0, den = 0;
        for (int k = 1; k * 41 < kFft / 2; ++k) {
            const double p = m[size_t(k * 41)] * m[size_t(k * 41)];
            num += double(k) * p;
            den += p;
        }
        const double c = num / den;
        std::printf("  Fold %d: centroid %.2f harmonics, THD %.1f dB, H2 %.1f dBc\n", f, c, thdDb(m, 41), hDbc(m, 41, 2));
        CHECK(c > last);
        CHECK(hDbc(m, 41, 2) < -60.0);
        if (f == 20) CHECK(thdDb(m, 41) < -80.0);
        last = c;
    }
    CHECK(last > 8.0);
}

TEST(fold_bias_adds_even_harmonics) {
    for (uint8_t sh = 0; sh < 2; ++sh) {
        const std::vector<double> m0 = response(FD, fold(sh, 50, 0, 100), 41, 0.5f);
        const std::vector<double> m1 = response(FD, fold(sh, 50, 60, 100), 41, 0.5f);
        std::printf("  %s: H2 at Bias 0 %.1f dBc, at Bias 60 %.1f dBc\n", ringfold::kShapeName[sh], hDbc(m0, 41, 2),
                    hDbc(m1, 41, 2));
        CHECK(hDbc(m0, 41, 2) < -60.0);
        CHECK(hDbc(m1, 41, 2) > -25.0);
    }
}

TEST(fold_no_dc) {
    const size_t frames = 344 * kN, from = 22000, to = 44000;
    const Buf sn = sine(kFs / 200.0, 0.5f, frames);
    for (uint8_t sh = 0; sh < 2; ++sh)
        for (uint8_t f : {0, 40, 100})
            for (uint8_t b : {0, 50, 100}) {
                Rig rg(FD);
                Buf L = sn, R = neg(sn);
                rg.runAll(fold(sh, f, b), L, R);
                double ml = 0, mr = 0;
                for (size_t i = from; i < to; ++i) ml += L[i], mr += R[i];
                ml /= double(to - from);
                mr /= double(to - from);
                CHECK(std::fabs(ml) < 1e-3 && std::fabs(mr) < 1e-3);
            }
}

TEST(fold_adaa_aliases_less_than_plain) {
    // Bin 777 (4.18 kHz) at 0.5, Fold 60 / 100, Tone 100: the energy off the harmonics.
    const size_t warm = 64 * kN;
    const Buf x = sine(binHz(777), 0.5f, warm + kFft);
    for (uint8_t f : {60, 100}) {
        const double a = aliasDb(response(FD, fold(ringfold::kShTri, f, 0, 100), 777, 0.5f), 777);
        const double p = aliasDb(spectrum(plainFold(x, f, 0, 100, 50), warm), 777);
        std::printf("  Fold %d aliases: ADAA %.1f dB, plain %.1f dB\n", f, a, p);
        CHECK(p - a >= 6.0);
    }
}

TEST(fold_level_param_law) {
    const Buf x = sine(220.0, 0.5f, 120 * kN);
    const double ref = levelDb(FD, effectDefaults(FD), x);
    for (uint8_t v : {10, 25, 75, 100}) {
        const double g = levelDb(FD, with(effectDefaults(FD), 4, v), x);
        CHECK_NEAR(g - ref, dB(std::pow(double(v) / 50.0, 2.0)), 0.01);
    }
    Rig rg(FD);
    Buf L = x, R = neg(x);
    rg.runAll(with(effectDefaults(FD), 4, 0), L, R);
    bool zero = true;
    for (size_t i = kN; i < L.size(); ++i) zero = zero && L[i] == 0.0f && R[i] == 0.0f;
    CHECK(zero);
}

TEST(ring_silence_in_silence_out) {
    for (IEffect* fx : kBoth)
        for (uint8_t b : {0, 100}) {
            const EffectSettings s = isRing(*fx) ? ring(ringfold::kSquare, 80, 50, b) : fold(ringfold::kShSine, 100, b);
            Rig rg(*fx);
            Buf L(50 * kN, 0.0f), R(L);
            rg.runAll(s, L, R);
            bool zero = true;
            for (size_t i = 0; i < L.size(); ++i) zero = zero && L[i] == 0.0f && R[i] == 0.0f;
            CHECK(zero);
            CHECK(rg.filtersZero());
            uint32_t z = 3;
            float l[kN], r[kN];
            for (int k = 0; k < 20; ++k) {
                for (uint32_t i = 0; i < kN; ++i) l[i] = 0.8f * va::lcg(z), r[i] = 0.8f * va::lcg(z);
                rg.run(s, true, l, r);
            }
            int quietAt = -1;
            bool stays = true;
            for (int k = 0; k < 500; ++k) {
                std::memset(l, 0, sizeof l);
                std::memset(r, 0, sizeof r);
                rg.run(s, true, l, r);
                bool q = rg.filtersZero();
                for (uint32_t i = 0; i < kN; ++i) q = q && l[i] == 0.0f && r[i] == 0.0f;
                if (q && quietAt < 0) quietAt = k;
                if (!q && quietAt >= 0) stays = false;
            }
            std::printf("  %s (bias / AM %d): silent %d blocks after a burst\n", fx->id(), b, quietAt);
            CHECK(quietAt >= 0 && quietAt <= 400);
            CHECK(stays);
        }
}

namespace {
float steadyStep(IEffect& fx, const EffectSettings& s, bool on) {
    Rig rg(fx);
    Buf L = sine(220.0, 0.4f, 60 * kN), R = neg(L);
    rg.runAll(s, L, R, on);
    return maxStep(L, 30 * kN, 60 * kN);
}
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

TEST(ring_on_off_and_slammed_params_do_not_click) {
    {
        const EffectSettings d = ring(ringfold::kSine, 40);   // a low carrier: steps would show
        noClick(RG, d, false, d, true, "on");
        noClick(RG, d, true, d, false, "off");
        noClick(RG, with(d, 1, 0), true, with(d, 1, 60), true, "freq");
        noClick(RG, with(d, 2, 0), true, with(d, 2, 100), true, "spread");
        noClick(RG, with(d, 3, 0), true, with(d, 3, 100), true, "am up");
        noClick(RG, with(d, 3, 100), true, with(d, 3, 0), true, "am down");
        noClick(RG, with(d, 4, 0), true, with(d, 4, 100), true, "mix");
    }
    const EffectSettings d = effectDefaults(FD);
    noClick(FD, d, false, d, true, "on");
    noClick(FD, d, true, d, false, "off");
    noClick(FD, with(d, 1, 0), true, with(d, 1, 100), true, "fold up");
    noClick(FD, with(d, 1, 100), true, with(d, 1, 0), true, "fold down");
    noClick(FD, with(d, 2, 0), true, with(d, 2, 100), true, "bias");
    noClick(FD, with(d, 3, 0), true, with(d, 3, 100), true, "tone");
    noClick(FD, with(d, 4, 0), true, with(d, 4, 100), true, "level");
    noClick(FD, with(d, 5, 0), true, with(d, 5, 100), true, "mix");
    noClick(FD, with(with(d, 1, 100), 0, 0), true, with(with(d, 1, 100), 0, 1), true, "shape");
    noClick(FD, with(with(d, 1, 100), 0, 1), true, with(with(d, 1, 100), 0, 0), true, "shape");
}

TEST(ring_off_fades_out_then_passes_bit_for_bit) {
    for (IEffect* fx : kBoth) {
        Rig rg(*fx);
        float l[kN], r[kN], l0[kN], r0[kN];
        auto fill = [&](int b) {
            for (uint32_t i = 0; i < kN; ++i)
                l[i] = l0[i] = 0.3f * std::sin(0.03f * float(b * int(kN) + int(i))), r[i] = r0[i] = -l[i];
        };
        const EffectSettings s = isRing(*fx) ? ring(ringfold::kSine, 30) : effectDefaults(FD);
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
}

TEST(ring_random_settings_stay_bounded) {
    for (IEffect* fx : kBoth) {
        Rig rg(*fx);
        uint32_t x = 11;
        float l[kN], r[kN];
        EffectSettings s{};
        float peak = 0;
        bool finite = true;
        for (int b = 0; b < 3000; ++b) {
            if (b % 30 == 0) {
                x = x * 1664525u + 1013904223u;
                s = EffectSettings{{uint8_t((x >> 3) % (isRing(*fx) ? 3 : 2)), uint8_t((x >> 6) % 101),
                                    uint8_t((x >> 13) % 101), uint8_t((x >> 20) % 101), uint8_t((x >> 9) % 101),
                                    uint8_t((x >> 24) % 101)}};
            }
            for (uint32_t i = 0; i < kN; ++i) l[i] = va::lcg(x), r[i] = -l[i];
            rg.run(s, (b / 100) % 4 != 3, l, r);
            for (uint32_t i = 0; i < kN; ++i) {
                finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
                peak = std::fmax(peak, std::fmax(std::fabs(l[i]), std::fabs(r[i])));
            }
        }
        std::printf("  %s random: peak %.2f\n", fx->id(), peak);
        CHECK(finite);
        CHECK(peak <= (isRing(*fx) ? 1.0f : 8.0f));
    }
}

TEST(ring_denormals) {
    auto clean = [](const Buf& x) {
        for (float v : x)
            if (!std::isfinite(v) || std::fpclassify(v) == FP_SUBNORMAL) return false;
        return true;
    };
    for (IEffect* fx : kBoth)
        for (uint8_t v : {0, 100}) {
            Rig rg(*fx);
            const EffectSettings s = with(effectDefaults(*fx), 1, v);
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
            const float* f = reinterpret_cast<const float*>(rg.state);
            for (uint32_t i = 0; i < fx->stateBytes() / 4; ++i) CHECK(std::fpclassify(f[i]) != FP_SUBNORMAL);
        }
}

TEST(ring_non_finite_input_recovers) {
    const float poison[3] = {std::nanf(""), INFINITY, 3e38f};
    for (IEffect* fx : kBoth)
        for (float p : poison)
            for (uint8_t v : {0, 100}) {
                Rig rg(*fx);
                const EffectSettings s = with(effectDefaults(*fx), 1, v);
                Buf L = sine(220.0, 0.5f, 20 * kN), R = neg(L);
                L[5 * kN + 17] = p;
                rg.runAll(s, L, R);
                bool ok = true;
                for (size_t i = 7 * kN; i < L.size(); ++i) ok = ok && std::isfinite(L[i]) && std::isfinite(R[i]);
                CHECK(ok);
                const float* f = reinterpret_cast<const float*>(rg.state);
                for (uint32_t i = 0; i < fx->stateBytes() / 4; ++i) CHECK(std::isfinite(f[i]));
            }
}

// Golden hashes (host build, -ffp-contract=off): every Wave / Shape and every
// setting moving over a tone pair, then Off. Update only for an intended
// change of the sound.
TEST(ring_golden_hash) {
    uint64_t got[2];
    for (int e = 0; e < 2; ++e) {
        IEffect& fx = *kBoth[e];
        Rig rg(fx);
        Buf l = sine(330.0, 0.5f, 160 * kN), r = sine(523.0, 0.4f, l.size());
        for (size_t i = 0; i < l.size(); ++i) l[i] += 0.5f * r[i], r[i] -= 0.3f * l[i];
        for (int b = 0; b < 160; ++b) {
            const EffectSettings s = {{uint8_t((b / 20) % (e ? 2 : 3)), uint8_t(20 + (b * 7) % 81),
                                       uint8_t((b / 10) % 2 ? 80 : 30), uint8_t(b < 100 ? 40 : 70),
                                       uint8_t(b < 140 ? 60 : 30), uint8_t(b < 120 ? 100 : 50)}};
            rg.run(s, b < 150, l.data() + size_t(b) * kN, r.data() + size_t(b) * kN);
        }
        got[e] = fnv(l, r);
        std::printf("  %s golden: %016llx\n", fx.id(), (unsigned long long)got[e]);
    }
    CHECK_EQ(got[0], uint64_t(0x45495dc7e1a2b8d9ull));
    CHECK_EQ(got[1], uint64_t(0x65c115a6c2fe91c5ull));
}

TEST(ring_module_offers_the_effects) {
    mod::IModule& m = mod::ringfoldModule();
    CHECK_STR(m.info().id, "RING");
    CHECK(m.info().caps & mod::kCapEffect);
    CHECK(m.effect(0) == &ringfold::gRingEffect);
    CHECK(m.effect(1) == &ringfold::gFoldEffect);
    CHECK(m.effect(2) == nullptr);
    CHECK(m.masterInsert() == nullptr);
}
