// FILT Filter (see filter.h).
#include "filter.h"

#include <cmath>

#include "audio/audio_tables.h"
#include "audio/va_dsp.h"

namespace ot {
namespace audio {
namespace filt {

const char* const kTypeName[kTypes] = {"LP", "BP", "HP"};
const char* const kModName[kMods] = {"LFO", "Env Up", "Env Dn"};

namespace {
float unit(uint8_t v) { return float(v > 100 ? 100 : v) * 0.01f; }
// One out-of-line copy of the fast 2^x for the laws and the per-block values.
__attribute__((noinline)) float exp2n(float x) { return va::fastExp2(x); }
// One-pole low-pass coefficient for hz (va::onePole through exp2n).
float pole(float hz) { return 1.0f - exp2n(-2.0f * va::kPi * hz * va::kInvFs * va::kLog2e); }
}  // namespace

float cutoffHz(uint8_t v) { return 40.0f * exp2n(8.643856f * unit(v)); }    // x 400
float resoK(uint8_t v) { return 2.0f * exp2n(-4.321928f * unit(v)); }      // x 1/20
float rateHz(uint8_t v) { return 0.05f * exp2n(7.643856f * unit(v)); }     // x 200
float releaseS(uint8_t v) { return 0.02f * exp2n(4.643856f * unit(v)); }   // x 25
float depthOct(uint8_t v) { return 4.0f * unit(v); }
float passGain(float k) { return k >= 0.5f ? 1.0f : std::sqrt(k + k); }

namespace {

constexpr float kSane = 1e6f;      // filter memory beyond this (or not finite): reset
constexpr float kAttackS = 0.002f;
constexpr float kEnvFull = 2.0f;   // follower x this = the share of Depth (half scale: all of it)
constexpr float kEnvFloor = 1e-5f;  // follower below this (-100 dB): 0
// Cutoff (not its modulation) glides per block toward the setting: a time
// constant of ~15 ms (a slammed Cutoff sweeps instead of stepping).
constexpr float kCutGlide = 0.18f;

// A value ramped across the block: start and per-frame step.
struct Ramp {
    float v, d;
};
inline Ramp ramp(float from, float to, float inv) { return Ramp{from, (to - from) * inv}; }

uint8_t pct(const EffectSettings& s, int i) { return s.v[i] > 100 ? 100 : s.v[i]; }

struct Block {
    Ramp g, k, dry, cL, cB, cH;   // integrator gain, k, 1 - wet, wet x the outputs
};

// Both channels of a block: the SVF with g and k moving per sample (h by one
// Newton step), out = dry x + cL lp + cB bp + cH hp.
void filterBlock(float* l, float* r, uint32_t n, Inst& st, const Block& b) {
    float a1 = st.s1[0], a2 = st.s2[0], b1 = st.s1[1], b2 = st.s2[1];
    float g = b.g.v, k = b.k.v, dry = b.dry.v, cL = b.cL.v, cB = b.cB.v, cH = b.cH.v;
    const float dg = b.g.d, dk = b.k.d, ddry = b.dry.d, dcL = b.cL.d, dcB = b.cB.d, dcH = b.cH.d;
    float h = va::svfH(g, k);
    for (uint32_t i = 0; i < n; ++i) {
        g += dg;
        k += dk;
        dry += ddry;
        cL += dcL;
        cB += dcB;
        cH += dcH;
        h = va::svfHNext(h, g, k);
        const float kg = k + g;
        {
            const float x = l[i];
            const float hp = (x - kg * a1 - a2) * h;
            const float v1 = g * hp, bp = v1 + a1;
            a1 = bp + v1;
            const float v2 = g * bp, lp = v2 + a2;
            a2 = lp + v2;
            l[i] = dry * x + (cL * lp + cB * bp + cH * hp);
        }
        {
            const float x = r[i];
            const float hp = (x - kg * b1 - b2) * h;
            const float v1 = g * hp, bp = v1 + b1;
            b1 = bp + v1;
            const float v2 = g * bp, lp = v2 + b2;
            b2 = lp + v2;
            r[i] = dry * x + (cL * lp + cB * bp + cH * hp);
        }
    }
    a1 = va::flush(a1), a2 = va::flush(a2), b1 = va::flush(b1), b2 = va::flush(b2);
    // A NaN / Inf (or absurd) input would latch: that channel starts over.
    if (!(std::fabs(a1) + std::fabs(a2) <= kSane)) a1 = a2 = 0.0f;
    if (!(std::fabs(b1) + std::fabs(b2) <= kSane)) b1 = b2 = 0.0f;
    st.s1[0] = a1, st.s2[0] = a2, st.s1[1] = b1, st.s2[1] = b2;
}

// The follower over the block: per-sample peak of the mean of |l| and |r|,
// a fast attack and the Rate's release. Returns its value at the block end.
float follow(const float* l, const float* r, uint32_t n, float env, float aR) {
    const float aA = pole(1.0f / (2.0f * va::kPi * kAttackS));
    for (uint32_t i = 0; i < n; ++i) {
        const float a = 0.5f * (std::fabs(l[i]) + std::fabs(r[i]));
        env += (a > env ? aA : aR) * (a - env);
    }
    return env >= kEnvFloor && env <= kSane ? env : 0.0f;   // tiny, not finite (or absurd): 0
}

}  // namespace

const EffectParam& FilterEffect::param(int i) const {
    static const EffectParam kParams[6] = {
        {"Type", kTypes - 1, kLp, kTypeName}, {"Cutoff", 100, 55, nullptr}, {"Reso", 100, 30, nullptr},
        {"Mod", kMods - 1, kLfo, kModName},   {"Rate", 100, 40, nullptr},   {"Depth", 100, 50, nullptr},
    };
    return kParams[i < 0 || i > 5 ? 0 : i];
}

uint32_t FilterEffect::tailFrames() const { return 64 * kBlock; }

// The per-block part is small next to the sample loop: built for size.
__attribute__((optimize("Os"))) bool FilterEffect::process(void* state, void* work, const EffectSettings& s, bool on,
                                                           float* l, float* r, uint32_t n) {
    (void)work;
    Inst& st = *static_cast<Inst*>(state);
    if (!on && st.wet <= 0.0f) {   // faded out (or fresh): the bus passes untouched
        if (st.g != 0.0f) st = Inst{};
        return false;
    }
    if (n == 0) return true;
    const uint8_t type = s.v[0] < kTypes ? s.v[0] : kTypes - 1;
    const uint8_t mod = s.v[3] < kMods ? s.v[3] : kMods - 1;
    const float depth = depthOct(pct(s, 5));
    float oct;
    if (mod == kLfo) {
        st.env = 0.0f;
        float ph = st.ph + rateHz(pct(s, 4)) * (float(n) / kSampleRate);
        ph -= float(int(ph));
        st.ph = ph >= 0.0f && ph < 1.0f ? ph : 0.0f;
        oct = depth * va::sinePar(st.ph);
    } else {
        st.env = follow(l, r, n, st.env, pole(1.0f / (2.0f * va::kPi * releaseS(pct(s, 4)))));
        const float e = st.env * kEnvFull;
        oct = (mod == kEnvUp ? depth : -depth) * (e < 1.0f ? e : 1.0f);
    }
    const float cutT = 8.643856f * 0.01f * float(pct(s, 1));   // octaves over 40 Hz
    if (st.g == 0.0f) st.cut = cutT;
    st.cut += (cutT - st.cut) * kCutGlide;
    if (!(std::fabs(st.cut - cutT) > 1e-4f)) st.cut = cutT;
    // va::svfG(40, cut + oct): the corner held within 8 Hz .. 0.45 fs.
    const float fc = va::clampf(40.0f * exp2n(st.cut + oct), 8.0f, 0.45f * kSampleRate);
    const float gT = va::tanPade(va::kPi * fc * va::kInvFs), kT = resoK(pct(s, 2));
    const float wetT = on ? 1.0f : 0.0f, q = passGain(kT);
    const float cLT = type == kLp ? q : 0.0f, cBT = type == kBp ? q + kT : 0.0f, cHT = type == kHp ? q : 0.0f;
    if (st.wet == 0.0f && st.g == 0.0f) {   // fresh: start at the settings, the wet fading in
        st.g = gT;
        st.k = kT;
        st.cL = cLT;
        st.cB = cBT;
        st.cH = cHT;
    }
    const float inv = 1.0f / float(n);
    const Block b = {ramp(st.g, gT, inv),
                     ramp(st.k, kT, inv),
                     ramp(1.0f - st.wet, 1.0f - wetT, inv),
                     ramp(st.wet * st.cL, wetT * cLT, inv),
                     ramp(st.wet * st.cB, wetT * cBT, inv),
                     ramp(st.wet * st.cH, wetT * cHT, inv)};
    filterBlock(l, r, n, st, b);
    if (!on) {   // faded out: the next block passes untouched, a later On starts fresh
        st = Inst{};
        return false;
    }
    st.wet = wetT;
    st.g = gT;
    st.k = kT;
    st.cL = cLT;
    st.cB = cBT;
    st.cH = cHT;
    return true;
}

FilterEffect gFilterEffect;

}  // namespace filt
}  // namespace audio
}  // namespace ot
