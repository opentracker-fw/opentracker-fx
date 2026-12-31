// COMP Compressor (see compressor.h).
#include "compressor.h"

#include <cstring>

#include "audio/audio_tables.h"
#include "audio/va_dsp.h"

namespace ot {
namespace audio {
namespace comp {

const char* const kModeName[kModes] = {"Clean", "Punch", "Glue"};

namespace {
float unit(uint8_t v) { return float(v > 100 ? 100 : v) * 0.01f; }
// One out-of-line copy of the fast 2^x for the laws and the per-block values.
__attribute__((noinline)) float exp2n(float x) { return va::fastExp2(x); }
}  // namespace

float threshDb(uint8_t v) { return -48.0f * unit(v); }
float ratio(uint8_t v) {
    const float u = unit(v);
    return 1.0f + 19.0f * u * u;
}
float attackS(uint8_t v) { return 0.0003f * exp2n(8.380822f * unit(v)); }   // x 1000 / 3
float releaseS(uint8_t v) { return 0.02f * exp2n(5.643856f * unit(v)); }    // x 50
float makeupDb(uint8_t v) { return 24.0f * unit(v); }

namespace {
// The curve with 1 - 1 / ratio and 1 / (2 knee) worked out.
inline float curve(float over, float slope, float halfKnee, float inv2Knee) {
    if (over <= -halfKnee) return 0.0f;
    if (over >= halfKnee) return slope * over;
    const float u = over + halfKnee;
    return slope * u * u * inv2Knee;
}
}  // namespace

float reductionDb(float x, float th, float ratio, float knee) {
    return curve(x - th, 1.0f - 1.0f / ratio, 0.5f * knee, 0.5f / knee);
}

float log2Fast(float x) {
    uint32_t b;
    std::memcpy(&b, &x, 4);
    const float e = float(int32_t((b >> 23) & 0xFFu) - 127);
    b = (b & 0x007FFFFFu) | 0x3F800000u;
    float m;
    std::memcpy(&m, &b, 4);   // 1 <= m < 2
    const float t = m - 1.5f;   // log2(m) about 1.5 (least squares, within 1.5e-5)
    return e + (0.58495050f +
                t * (0.96182123f + t * (-0.31974910f + t * (0.14171816f + t * (-0.080010877f + t * 0.043928628f)))));
}

namespace {

constexpr float kDbPerLog2 = 6.0205999f;   // 20 log10(2)
constexpr float kLevelMin = 1e-6f;         // the detector reads at least -120 dB ...
constexpr float kLevelMax = 16.0f;         // ... and at most +24 dB (an Inf / huge input)
constexpr float kGrFloor = 1e-3f;          // a reduction below this (dB): 0
// Silence releases no slower than 80 ms (subCoef(0.08)): 48 dB reach the
// floor in ~0.9 s, inside the tail, so a note after a pause does not start
// ducked. Silence is the detector at -60 dB or below (the mean-square
// floor); below -54 dB every mode's target is 0 (lowest threshold -48 dB,
// widest half knee 6 dB), so only the release speed changes there.
constexpr float kSilentRelease = 0.0045230f;
constexpr float kSilentDb = -59.9f;

uint8_t pct(const EffectSettings& s, int i) { return s.v[i] > 100 ? 100 : s.v[i]; }

// The per-update coefficient of a time constant t (s) over kSub frames.
float subCoef(float t) { return 1.0f - exp2n(-float(kSub) * va::kLog2e / (t * kSampleRate)); }

// The detector level of a run of frames (linear; peak, or the mean square
// as a peak for a sine).
template <bool kMs>
float level(const float* l, const float* r, uint32_t m) {
    float a = 0.0f;
    for (uint32_t i = 0; i < m; ++i) {
        if (kMs) {
            const float x = l[i] * l[i], y = r[i] * r[i];
            a += x > y ? x : y;
        } else {
            const float x = __builtin_fabsf(l[i]), y = __builtin_fabsf(r[i]);
            const float p = x > y ? x : y;
            a = p > a ? p : a;   // a NaN reads as nothing
        }
    }
    if (kMs) a = 2.0f * a / float(m);
    a = a > kLevelMin ? a : kLevelMin;
    return a < kLevelMax * (kMs ? kLevelMax : 1.0f) ? a : kLevelMax * (kMs ? kLevelMax : 1.0f);
}

// The gain applied to frames [0, m): from g0 to g1, linearly.
__attribute__((always_inline)) inline void apply(float* l, float* r, uint32_t m, float g0, float g1) {
    const float d = (g1 - g0) * (m == kSub ? 1.0f / float(kSub) : 1.0f / float(m));
    float g = g0;
    for (uint32_t i = 0; i < m; ++i) {
        g += d;
        l[i] *= g;
        r[i] *= g;
    }
}

struct Block {
    float th, slope, halfKnee, inv2Knee, aA, aR;   // the curve and the time constants
    float mk0, mk1, w0, w1;       // Makeup (dB) and the wet amount, block start / end
};

// The block in 16-frame runs: the level, the curve, the smoothing, the gain
// ramped over the run; the reduction and the gain it ends on go to st.
void compBlock(float* l, float* r, uint32_t n, Inst& st, const Block& k, bool ms) {
    const uint32_t subs = (n + kSub - 1) / kSub;
    const float invSubs = 1.0f / float(subs);
    float gr = st.gr, g = st.g;
    float eff = (1.0f - k.w0) + k.w0 * g;   // the gain the dry / wet mix applies
    for (uint32_t j = 0; j < subs; ++j) {
        const uint32_t at = j * kSub, m = n - at < kSub ? n - at : kSub;
        const float xDb = ms ? 0.5f * kDbPerLog2 * log2Fast(level<true>(l + at, r + at, m))
                             : kDbPerLog2 * log2Fast(level<false>(l + at, r + at, m));
        const float t = curve(xDb - k.th, k.slope, k.halfKnee, k.inv2Knee);
        const float aR = xDb < kSilentDb && k.aR < kSilentRelease ? kSilentRelease : k.aR;
        gr += (t > gr ? k.aA : aR) * (t - gr);
        if (gr < kGrFloor) gr = 0.0f;
        const float f = float(j + 1) * invSubs;
        const float mk = k.mk0 + (k.mk1 - k.mk0) * f, w = k.w0 + (k.w1 - k.w0) * f;
        g = exp2n((mk - gr) * (1.0f / kDbPerLog2));
        const float e1 = (1.0f - w) + w * g;
        apply(l + at, r + at, m, eff, e1);
        eff = e1;
    }
    st.gr = gr;
    st.g = g;
}

}  // namespace

const EffectParam& CompressorEffect::param(int i) const {
    static const EffectParam kParams[6] = {
        {"Mode", kModes - 1, kClean, kModeName}, {"Thresh", 100, 50, nullptr}, {"Ratio", 100, 40, nullptr},
        {"Attack", 100, 50, nullptr},            {"Release", 100, 40, nullptr}, {"Makeup", 100, 20, nullptr},
    };
    return kParams[i < 0 || i > 5 ? 0 : i];
}

// One second of silence in whole blocks (silence releases within it).
constexpr uint32_t kTailFrames = uint32_t((kSampleRate + float(kBlock) - 1.0f) / float(kBlock)) * kBlock;
uint32_t CompressorEffect::tailFrames() const { return kTailFrames; }

__attribute__((optimize("Os"))) bool CompressorEffect::process(void* state, void* work, const EffectSettings& s,
                                                               bool on, float* l, float* r, uint32_t n) {
    (void)work;
    Inst& st = *static_cast<Inst*>(state);
    if (!on && st.wet <= 0.0f) {   // faded out (or fresh): the bus passes untouched
        if (st.g != 0.0f) st = Inst{};
        return false;
    }
    if (n == 0) return true;
    const ModeSet& ms = kModeSet[s.v[0] < kModes ? s.v[0] : kModes - 1];
    const float th = threshDb(pct(s, 1)), ra = ratio(pct(s, 2)), mkT = makeupDb(pct(s, 5));
    const float att = attackS(pct(s, 3));
    const float aA = subCoef(att > ms.attackMinS ? att : ms.attackMinS), aR = subCoef(releaseS(pct(s, 4)));
    const float wetT = on ? 1.0f : 0.0f;
    if (st.wet == 0.0f && st.g == 0.0f) {   // fresh: the wet fades in
        st.gr = 0.0f;
        st.mk = mkT;
        st.g = exp2n(mkT * (1.0f / kDbPerLog2));
    }
    const Block k = {th, 1.0f - 1.0f / ra, 0.5f * ms.kneeDb, 0.5f / ms.kneeDb, aA, aR, st.mk, mkT, st.wet, wetT};
    compBlock(l, r, n, st, k, ms.meanSquare);
    if (!on) {   // faded out: the next block passes untouched, a later On starts fresh
        st = Inst{};
        return false;
    }
    st.mk = mkT;
    st.wet = wetT;
    return true;
}

CompressorEffect gCompressorEffect;

}  // namespace comp
}  // namespace audio
}  // namespace ot
