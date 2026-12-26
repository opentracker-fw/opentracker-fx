// RING Ring Mod / Wavefold (see ringfold.h).
#include "ringfold.h"

#include <cmath>

#include "audio/audio_tables.h"
#include "audio/va_dsp.h"

namespace ot {
namespace audio {
namespace ringfold {

const char* const kWaveName[kWaves] = {"Sine", "Tri", "Square"};
const char* const kShapeName[kShapes] = {"Tri", "Sine"};

namespace {
float unit(uint8_t v) { return float(v > 100 ? 100 : v) * 0.01f; }
// One out-of-line copy of the fast 2^x for the laws and the per-block values.
__attribute__((noinline)) float exp2n(float x) { return va::fastExp2(x); }
// One-pole low-pass coefficient for hz (va::onePole through exp2n).
float pole(float hz) { return 1.0f - exp2n(-2.0f * va::kPi * hz * va::kInvFs * va::kLog2e); }
}  // namespace

float carrierHz(uint8_t v) { return 2.0f * exp2n(11.001408f * unit(v)); }   // x 2050
float spreadFrac(uint8_t v) { return 0.02f * unit(v); }
float foldGain(uint8_t v) { return exp2n(4.0f * unit(v)); }
float biasOf(uint8_t v) { return 0.5f * unit(v); }
float toneHz(uint8_t v) { return 1000.0f * exp2n(4.0f * unit(v)); }
float levelGain(uint8_t v) {
    const float x = unit(v) * 2.0f;
    return x * x;
}

namespace {

// The carriers at phase p (0..1), each +1 at a quarter cycle.
template <int kW>
inline float wave(float p) {
    if (kW == kTri) {   // 0 at p = 0, +1 at 1/4, -1 at 3/4
        float q = p + 0.75f;
        q -= q >= 1.0f ? 1.0f : 0.0f;
        return 4.0f * __builtin_fabsf(q - 0.5f) - 1.0f;
    }
    const float s = va::sinePar(p);
    return kW == kSquare ? va::tanhR(4.0f * s) : s;
}

constexpr float kUMax = 252.0f;  // the fold's input is held within this (and a NaN at its bottom)

// The triangle fold's period, reduced: r = u + 1 in [0, 4), for |u| <= kUMax
// (the floor by truncation of a positive number: no rounding of r itself).
inline float reduce(float u) {
    const float r = u + 1.0f;
    return r - 4.0f * (float(int(r * 0.25f + 64.0f)) - 64.0f);
}
// The fold and its antiderivative (zero at 0) for |u| <= kUMax: u and
// u^2 / 2 inside +-1; per period (r - 1)^2 / 2 on the rising half and
// 1 - (r - 3)^2 / 2 on the falling one.
inline float foldU(float u) {
    if (__builtin_fabsf(u) <= 1.0f) return u;
    const float r = reduce(u);
    return r < 2.0f ? r - 1.0f : 3.0f - r;
}
inline float foldIntU(float u) {
    if (__builtin_fabsf(u) <= 1.0f) return 0.5f * u * u;
    const float r = reduce(u);
    const float d = r < 2.0f ? r - 1.0f : r - 3.0f;
    return r < 2.0f ? 0.5f * d * d : 1.0f - 0.5f * d * d;
}
inline float held(float u) { return __builtin_fabsf(u) <= kUMax ? u : (u > 0.0f ? kUMax : -kUMax); }

}  // namespace

float carrier(int w, float p) {
    return w == kTri ? wave<kTri>(p) : (w == kSquare ? wave<kSquare>(p) : wave<kSine>(p));
}
float fold(float u) { return foldU(held(u)); }
float foldInt(float u) { return foldIntU(held(u)); }

namespace {

constexpr float kDcHz = 20.0f;
constexpr float kSane = 1e6f;    // filter memory beyond this (or not finite): reset

// A value ramped across the block: start and per-frame step.
struct Ramp {
    float v, d;
};
inline Ramp ramp(float from, float to, float inv) { return Ramp{from, (to - from) * inv}; }

uint8_t pct(const EffectSettings& s, int i) { return s.v[i] > 100 ? 100 : s.v[i]; }

// --- Ring Mod -------------------------------------------------------------------

struct RingBlock {
    Ramp incL, incR, P, A;   // carrier increments; out = x (P + A c)
};

template <int kW>
void ringBlock(float* l, float* r, uint32_t n, RingInst& st, const RingBlock& k) {
    float pl = st.ph[0], pr = st.ph[1], il = k.incL.v, ir = k.incR.v, P = k.P.v, A = k.A.v;
    const float dil = k.incL.d, dir = k.incR.d, dP = k.P.d, dA = k.A.d;
    for (uint32_t i = 0; i < n; ++i) {
        il += dil;
        ir += dir;
        P += dP;
        A += dA;
        pl += il;
        pl -= pl >= 1.0f ? 1.0f : 0.0f;
        pr += ir;
        pr -= pr >= 1.0f ? 1.0f : 0.0f;
        l[i] *= P + A * wave<kW>(pl);
        r[i] *= P + A * wave<kW>(pr);
    }
    st.ph[0] = pl, st.ph[1] = pr;
}

// --- Wavefold -------------------------------------------------------------------

struct FoldBlock {
    float aD;
    Ramp aT, g, b, sb, wet, dry;   // sb: the bias through the shape (taken off)
};

template <int kSh>
inline float shape(float t) {
    return kSh == kShSine ? t * (1.5f - 0.5f * t * t) : t;
}

// One sample of one channel: the fold with ADAA1 (the mean of the fold between
// the last input and this one, from the antiderivative; the plain mean inside
// +-1; the fold at the midpoint when the step is too small for the quotient),
// the shape less the bias's own offset, the DC block and the Tone low-pass.
template <int kSh>
__attribute__((always_inline)) inline float foldSample(float in, float g, float b, float sb, float aD, float aT,
                                                       float& u1, float& F1, float& dc, float& lt) {
    float u = g * in + b, y, Fu;
    if (!kAdaa) {
        y = foldU(held(u));
        Fu = 0.0f;
    } else if (__builtin_fabsf(u) <= 1.0f && __builtin_fabsf(u1) <= 1.0f) {
        y = 0.5f * (u + u1);
        Fu = 0.5f * u * u;
    } else {
        u = held(u);   // a NaN at the bottom
        Fu = foldIntU(u);
        const float du = u - u1;
        y = __builtin_fabsf(du) > 1e-3f ? (Fu - F1) / du : foldU(0.5f * (u + u1));
    }
    u1 = u;
    F1 = Fu;
    y = shape<kSh>(y) - sb;
    dc += aD * (y - dc);
    y -= dc;
    lt += aT * (y - lt);
    return lt;
}

// The end of a block for one channel: flushed, and started over when not finite.
void foldEnd(FoldInst& st, int c, float u1, float F1, float dc, float lt) {
    dc = va::flush(dc), lt = va::flush(lt), u1 = va::flush(u1), F1 = va::flush(F1);
    // Upstream settled: the Tone low-pass would decay alone through the
    // subnormals next block; it ends here too.
    if (dc == 0.0f && std::fabs(lt) < 1e-10f) lt = 0.0f;
    // A NaN / Inf (or absurd) input would latch: that channel starts over.
    if (!(std::fabs(u1) + std::fabs(F1) + std::fabs(dc) + std::fabs(lt) <= kSane)) u1 = F1 = dc = lt = 0.0f;
    st.u1[c] = u1, st.F1[c] = F1, st.dc[c] = dc, st.lt[c] = lt;
}

// Both channels of a block: out = dry x + wet lt.
template <int kSh>
void foldBlock(float* l, float* r, uint32_t n, FoldInst& st, const FoldBlock& k) {
    float u1l = st.u1[0], F1l = st.F1[0], dcl = st.dc[0], ltl = st.lt[0];
    float u1r = st.u1[1], F1r = st.F1[1], dcr = st.dc[1], ltr = st.lt[1];
    float g = k.g.v, b = k.b.v, sb = k.sb.v, wet = k.wet.v, dry = k.dry.v, aT = k.aT.v;
    const float dg = k.g.d, db = k.b.d, dsb = k.sb.d, dwet = k.wet.d, ddry = k.dry.d, daT = k.aT.d;
    const float aD = k.aD;
    for (uint32_t i = 0; i < n; ++i) {
        aT += daT;
        g += dg;
        b += db;
        sb += dsb;
        wet += dwet;
        dry += ddry;
        const float xl = l[i], xr = r[i];
        l[i] = dry * xl + wet * foldSample<kSh>(xl, g, b, sb, aD, aT, u1l, F1l, dcl, ltl);
        r[i] = dry * xr + wet * foldSample<kSh>(xr, g, b, sb, aD, aT, u1r, F1r, dcr, ltr);
    }
    foldEnd(st, 0, u1l, F1l, dcl, ltl);
    foldEnd(st, 1, u1r, F1r, dcr, ltr);
}

}  // namespace

// --- Ring Mod -------------------------------------------------------------------

const EffectParam& RingEffect::param(int i) const {
    static const EffectParam kParams[5] = {
        {"Wave", kWaves - 1, kSine, kWaveName}, {"Freq", 100, 50, nullptr}, {"Spread", 100, 0, nullptr},
        {"AM", 100, 0, nullptr},                {"Mix", 100, 100, nullptr},
    };
    return kParams[i < 0 || i > 4 ? 0 : i];
}

__attribute__((optimize("Os"))) bool RingEffect::process(void* state, void* work, const EffectSettings& s, bool on,
                                                         float* l, float* r, uint32_t n) {
    (void)work;
    RingInst& st = *static_cast<RingInst*>(state);
    if (!on && st.live == 0.0f) {   // faded out (or fresh): the bus passes untouched
        if (st.wet != 0.0f || st.am != 0.0f) st = RingInst{};
        return false;
    }
    if (n == 0) return true;
    const int w = s.v[0] < kWaves ? s.v[0] : kWaves - 1;
    const float f = carrierHz(pct(s, 1)) * (1.0f / kSampleRate), sp = spreadFrac(pct(s, 2));
    const float ilT = f * (1.0f - sp), irT = f * (1.0f + sp), amT = float(pct(s, 3)) * 0.01f;
    const float wetT = on ? float(pct(s, 4)) * 0.01f : 0.0f;
    if (st.live == 0.0f) {   // fresh: start at the settings, the wet fading in
        st.inc[0] = ilT;
        st.inc[1] = irT;
        st.am = amT;
        st.live = 1.0f;
    }
    const float inv = 1.0f / float(n);
    const RingBlock k = {ramp(st.inc[0], ilT, inv), ramp(st.inc[1], irT, inv),
                         ramp(1.0f - st.wet + 0.5f * st.wet * st.am, 1.0f - wetT + 0.5f * wetT * amT, inv),
                         ramp(st.wet * (1.0f - 0.5f * st.am), wetT * (1.0f - 0.5f * amT), inv)};
    if (w == kTri) ringBlock<kTri>(l, r, n, st, k);
    else if (w == kSquare) ringBlock<kSquare>(l, r, n, st, k);
    else ringBlock<kSine>(l, r, n, st, k);
    if (!on) {   // faded out: the next block passes untouched, a later On starts fresh
        st = RingInst{};
        return false;
    }
    st.inc[0] = ilT;
    st.inc[1] = irT;
    st.am = amT;
    st.wet = wetT;
    return true;
}

// --- Wavefold -------------------------------------------------------------------

const EffectParam& FoldEffect::param(int i) const {
    static const EffectParam kParams[6] = {
        {"Shape", kShapes - 1, kShTri, kShapeName}, {"Fold", 100, 40, nullptr},  {"Bias", 100, 0, nullptr},
        {"Tone", 100, 70, nullptr},                 {"Level", 100, 50, nullptr}, {"Mix", 100, 100, nullptr},
    };
    return kParams[i < 0 || i > 5 ? 0 : i];
}

uint32_t FoldEffect::tailFrames() const { return 40 * kBlock; }

__attribute__((optimize("Os"))) bool FoldEffect::process(void* state, void* work, const EffectSettings& s, bool on,
                                                         float* l, float* r, uint32_t n) {
    (void)work;
    FoldInst& st = *static_cast<FoldInst*>(state);
    if (!on && st.live == 0.0f) {   // faded out (or fresh): the bus passes untouched
        if (st.g != 0.0f) st = FoldInst{};
        return false;
    }
    if (n == 0) return true;
    const int sh = s.v[0] < kShapes ? s.v[0] : kShapes - 1;
    const float gT = foldGain(pct(s, 1)), bT = biasOf(pct(s, 2)), mix = float(pct(s, 5)) * 0.01f;
    const float wetT = on ? mix * levelGain(pct(s, 4)) : 0.0f, dryT = on ? 1.0f - mix : 1.0f;
    const float aTT = pole(toneHz(pct(s, 3)));
    if (st.live == 0.0f) {   // fresh: start at the settings (the fold resting at the bias), the wet fading in
        st.g = gT;
        st.b = bT;
        st.wet = 0.0f;
        st.dry = 1.0f;
        st.aT = aTT;
        st.u1[0] = st.u1[1] = bT;
        st.F1[0] = st.F1[1] = foldInt(bT);
        st.live = 1.0f;
    }
    const float inv = 1.0f / float(n);
    const bool sine = sh == kShSine;
    const FoldBlock k = {pole(kDcHz),
                         ramp(st.aT, aTT, inv),
                         ramp(st.g, gT, inv),
                         ramp(st.b, bT, inv),
                         ramp(sine ? shape<kShSine>(st.b) : st.b, sine ? shape<kShSine>(bT) : bT, inv),
                         ramp(st.wet, wetT, inv),
                         ramp(st.dry, dryT, inv)};
    if (sine) foldBlock<kShSine>(l, r, n, st, k);
    else foldBlock<kShTri>(l, r, n, st, k);
    if (!on) {   // faded out: the next block passes untouched, a later On starts fresh
        st = FoldInst{};
        return false;
    }
    st.g = gT;
    st.b = bT;
    st.wet = wetT;
    st.dry = dryT;
    st.aT = aTT;
    return true;
}

RingEffect gRingEffect;
FoldEffect gFoldEffect;

}  // namespace ringfold
}  // namespace audio
}  // namespace ot
