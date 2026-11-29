// ODST Overdrive / Distortion (see overdrive.h).
#include "overdrive.h"

#include <cmath>
#include <cstring>

#include "audio/audio_tables.h"
#include "audio/va_dsp.h"

namespace ot {
namespace audio {
namespace odst {

const char* const kVoiceName[kVoices] = {"Tight", "Full", "Fat"};
const char* const kTypeName[kTypes] = {"Crunch", "Scoop", "Lead"};

float odDrive(uint8_t v) { return va::fastExp2(5.9795f * 0.01f * float(v > 100 ? 100 : v)); }
float dsDrive(uint8_t v) { return va::fastExp2(0.9966f + 6.976f * 0.01f * float(v > 100 ? 100 : v)); }
float odToneHz(uint8_t v) { return 720.0f * va::fastExp2(4.2f * 0.01f * float(v > 100 ? 100 : v)); }
float levelGain(uint8_t v) {
    const float x = float(v > 100 ? 100 : v) * (1.0f / 50.0f);
    return x * x;
}
float makeUp(float g, float q, float k) {
    const float a = q / g;
    return std::sqrt(a * a + k * k);
}

namespace {

constexpr float kDcHz = 20.0f;
constexpr float kSane = 1e6f;   // filter memory beyond this (or not finite): reset

// The clippers as seen by the ADAA kernel: the curve f, its antiderivative F,
// where the flat parts begin (kHi / kLo) and their values (kTop / kBot).
//
// Overdrive: f(u) = u - u^3 / 3 inside +-1, +-2/3 beyond, taken around the bias
// b: the kernel's input is w = u - b and its curve f(b + w) - f(b) (no static
// offset), with F(b + w) - F(b) as its antiderivative, both written as
// polynomials in w (no cancellation near w = 0: silence in, exact zeros out).
struct Soft {
    static constexpr float b = kBias;
    static constexpr float fb = b - b * b * b / 3.0f;            // f(b)
    static constexpr float Fb = b * b / 2.0f - b * b * b * b / 12.0f;   // F(b)
    static constexpr float kHi = 1.0f - b, kLo = -1.0f - b;
    static constexpr float kTop = 2.0f / 3.0f - fb, kBot = -2.0f / 3.0f - fb;
    static float f(float w) {
        const float u = b + w;
        if (u >= 1.0f) return kTop;
        if (u <= -1.0f) return kBot;
        return w * ((1.0f - b * b) - w * (b + w * (1.0f / 3.0f)));
    }
    static float F(float w) {
        const float u = b + w;
        if (u > 1.0f || u < -1.0f) return (2.0f / 3.0f) * std::fabs(u) - (0.25f + Fb);
        return w * (fb + w * (0.5f * (1.0f - b * b) - w * (b / 3.0f + w * (1.0f / 12.0f))));
    }
};
// Distortion: clamp to +-1; F = u^2 / 2 inside, |u| - 1/2 beyond.
struct Hard {
    static constexpr float kHi = 1.0f, kLo = -1.0f, kTop = 1.0f, kBot = -1.0f;
    static float f(float u) { return u > 1.0f ? 1.0f : (u < -1.0f ? -1.0f : u); }
    static float F(float u) {
        const float a = std::fabs(u);
        return a > 1.0f ? a - 0.5f : 0.5f * u * u;
    }
};

// One ADAA1 sample: the mean of f between the last input and this one, from
// F; flat when both sit on the same flat part; the curve at the midpoint when
// the step is too small for the difference quotient.
template <class C>
inline float adaa(float u, float& u1, float& F1) {
    if (!kAdaa) return C::f(u);
    const float Fu = C::F(u);
    float y;
    if (u >= C::kHi && u1 >= C::kHi) {
        y = C::kTop;
    } else if (u <= C::kLo && u1 <= C::kLo) {
        y = C::kBot;
    } else {
        const float du = u - u1;
        y = std::fabs(du) > 1e-3f ? (Fu - F1) / du : C::f(0.5f * (u + u1));
    }
    u1 = u;
    F1 = Fu;
    return y;
}

// A value ramped across the block: start and per-frame step.
struct Ramp {
    float v, d;
};
inline Ramp ramp(float from, float to, float inv) { return Ramp{from, (to - from) * inv}; }

uint8_t pct(const EffectSettings& s, int i) { return s.v[i] > 100 ? 100 : s.v[i]; }

// --- Overdrive ------------------------------------------------------------------

struct OdBlock {
    float aS, aD, aT;
    Ramp g, dry, wP, wQ;   // Drive, 1 - wet, wet x P, wet x Q
};

// One channel of a block: out = dry x + (wet P) lt + (wet Q) low.
void odChannel(float* x, uint32_t n, OdInst& st, int c, const OdBlock& k) {
    float low = st.low[c], w1 = st.w1[c], G1 = st.G1[c], dc = st.dc[c], lt = st.lt[c];
    float g = k.g.v, dry = k.dry.v, wP = k.wP.v, wQ = k.wQ.v;
    const float dg = k.g.d, ddry = k.dry.d, dwP = k.wP.d, dwQ = k.wQ.d;   // in registers (x may alias k)
    const float aS = k.aS, aD = k.aD, aT = k.aT;
    for (uint32_t i = 0; i < n; ++i) {
        g += dg;
        dry += ddry;
        wP += dwP;
        wQ += dwQ;
        const float in = x[i];
        low += aS * (in - low);
        float y = adaa<Soft>(g * (in - low), w1, G1);
        dc += aD * (y - dc);
        y -= dc;
        lt += aT * (y - lt);
        x[i] = dry * in + (wP * lt + wQ * low);
    }
    low = va::flush(low), w1 = va::flush(w1), G1 = va::flush(G1), dc = va::flush(dc), lt = va::flush(lt);
    // Upstream silent: the Tone low-pass would decay alone through the
    // subnormals next block; it ends here too.
    if (low == 0.0f && w1 == 0.0f && dc == 0.0f) lt = 0.0f;
    // A NaN / Inf (or absurd) input would latch: that channel starts over.
    if (!(std::fabs(low) + std::fabs(w1) + std::fabs(G1) + std::fabs(dc) + std::fabs(lt) <= kSane))
        low = w1 = G1 = dc = lt = 0.0f;
    st.low[c] = low, st.w1[c] = w1, st.G1[c] = G1, st.dc[c] = dc, st.lt[c] = lt;
}

// --- Distortion -----------------------------------------------------------------

struct DsBlock {
    float aP, aD, aF, aA, aB;
    Ramp g, gD, dry, wLo, wHi;   // Drive, Drive x shelf depth, 1 - wet, wet P aLo, wet P aHi
};

// One channel of a block: out = dry x + (wet P aLo) la + (wet P aHi) (lf - lb).
void dsChannel(float* x, uint32_t n, DsWork& w, int c, const DsBlock& k) {
    float pl = w.pl[c], u1 = w.u1[c], F1 = w.F1[c], dc = w.dc[c], lf = w.lf[c], la = w.la[c], lb = w.lb[c];
    float g = k.g.v, gD = k.gD.v, dry = k.dry.v, wLo = k.wLo.v, wHi = k.wHi.v;
    const float dg = k.g.d, dgD = k.gD.d, ddry = k.dry.d, dwLo = k.wLo.d, dwHi = k.wHi.d;   // (x may alias k)
    const float aP = k.aP, aD = k.aD, aF = k.aF, aA = k.aA, aB = k.aB;
    for (uint32_t i = 0; i < n; ++i) {
        g += dg;
        gD += dgD;
        dry += ddry;
        wLo += dwLo;
        wHi += dwHi;
        const float in = x[i];
        pl += aP * (in - pl);
        float y = adaa<Hard>(g * in - gD * pl, u1, F1);
        dc += aD * (y - dc);
        y -= dc;
        lf += aF * (y - lf);
        la += aA * (lf - la);
        lb += aB * (lf - lb);
        x[i] = dry * in + (wLo * la + wHi * (lf - lb));
    }
    pl = va::flush(pl), u1 = va::flush(u1), F1 = va::flush(F1), dc = va::flush(dc);
    lf = va::flush(lf), la = va::flush(la), lb = va::flush(lb);
    // Upstream silent: the fizz and tone low-passes would decay alone through
    // the subnormals next block; they end here too.
    if (pl == 0.0f && u1 == 0.0f && dc == 0.0f) lf = la = lb = 0.0f;
    // A NaN / Inf (or absurd) input would latch: that channel starts over.
    if (!(std::fabs(pl) + std::fabs(u1) + std::fabs(F1) + std::fabs(dc) + std::fabs(lf) + std::fabs(la) +
              std::fabs(lb) <=
          kSane))
        pl = u1 = F1 = dc = lf = la = lb = 0.0f;
    w.pl[c] = pl, w.u1[c] = u1, w.F1[c] = F1, w.dc[c] = dc, w.lf[c] = lf, w.la[c] = la, w.lb[c] = lb;
}

}  // namespace

// --- Overdrive ------------------------------------------------------------------

const EffectParam& OverdriveEffect::param(int i) const {
    static const EffectParam kParams[5] = {
        {"Voice", kVoices - 1, kFull, kVoiceName}, {"Drive", 100, 40, nullptr}, {"Tone", 100, 60, nullptr},
        {"Level", 100, 50, nullptr},               {"Mix", 100, 100, nullptr},
    };
    return kParams[i < 0 || i > 4 ? 0 : i];
}

uint32_t OverdriveEffect::tailFrames() const { return 40 * kBlock; }

// The per-block part is small next to the channel loops: built for size.
__attribute__((optimize("Os"))) bool OverdriveEffect::process(void* state, void* work, const EffectSettings& s, bool on, float* l, float* r,
                              uint32_t n) {
    (void)work;
    OdInst& st = *static_cast<OdInst*>(state);
    if (!on && st.wet <= 0.0f) {   // faded out (or fresh): the bus passes untouched
        if (st.g != 0.0f) st = OdInst{};
        return false;
    }
    if (n == 0) return true;
    const VoiceSet& vs = kVoiceSet[s.v[0] < kVoices ? s.v[0] : kVoices - 1];
    const float gT = odDrive(pct(s, 1)), L = levelGain(pct(s, 3));
    const float PT = L * makeUp(gT, vs.q, vs.k), QT = L * vs.B;
    const float wetT = on ? float(pct(s, 4)) * 0.01f : 0.0f;
    if (st.wet == 0.0f && st.g == 0.0f) {   // fresh: start at the settings, the wet fading in
        st.g = gT;
        st.P = PT;
        st.Q = QT;
    }
    const float inv = 1.0f / float(n);
    const OdBlock k = {va::onePole(vs.fS),
                       va::onePole(kDcHz),
                       va::onePole(odToneHz(pct(s, 2))),
                       ramp(st.g, gT, inv),
                       ramp(1.0f - st.wet, 1.0f - wetT, inv),
                       ramp(st.wet * st.P, wetT * PT, inv),
                       ramp(st.wet * st.Q, wetT * QT, inv)};
    odChannel(l, n, st, 0, k);
    odChannel(r, n, st, 1, k);
    if (!on) {   // faded out: the next block passes untouched, a later On starts fresh
        st = OdInst{};
        return false;
    }
    st.wet = wetT;
    st.g = gT;
    st.P = PT;
    st.Q = QT;
    return true;
}

// --- Distortion -----------------------------------------------------------------

const EffectParam& DistortionEffect::param(int i) const {
    static const EffectParam kParams[5] = {
        {"Type", kTypes - 1, kCrunch, kTypeName}, {"Drive", 100, 50, nullptr}, {"Tone", 100, 50, nullptr},
        {"Level", 100, 50, nullptr},              {"Mix", 100, 100, nullptr},
    };
    return kParams[i < 0 || i > 4 ? 0 : i];
}

uint32_t DistortionEffect::tailFrames() const { return 40 * kBlock; }

__attribute__((optimize("Os"))) bool DistortionEffect::process(void* state, void* work, const EffectSettings& s, bool on, float* l, float* r,
                               uint32_t n) {
    DsInst& st = *static_cast<DsInst*>(state);
    if (!work) return false;
    DsWork& w = *static_cast<DsWork*>(work);
    if (!on && st.wet <= 0.0f) {   // faded out (or fresh): the bus passes untouched
        if (st.g != 0.0f) {
            st = DsInst{};
            std::memset(&w, 0, sizeof w);
        }
        return false;
    }
    if (n == 0) return true;
    const TypeSet& ts = kTypeSet[s.v[0] < kTypes ? s.v[0] : kTypes - 1];
    const float gT = dsDrive(pct(s, 1)), t = float(pct(s, 2)) * 0.01f;
    const float aLoT = 0.2f + 1.6f * (1.0f - t), aHiT = 0.2f + 1.6f * t;
    const float PT = levelGain(pct(s, 3)) * makeUp(gT, ts.q, ts.k);
    const float wetT = on ? float(pct(s, 4)) * 0.01f : 0.0f;
    if (st.wet == 0.0f && st.g == 0.0f) {   // fresh: start at the settings, the wet fading in
        st.g = gT;
        st.P = PT;
        st.aLo = aLoT;
        st.aHi = aHiT;
        st.D = ts.D;
    }
    const float inv = 1.0f / float(n);
    const DsBlock k = {va::onePole(ts.fP),
                       va::onePole(kDcHz),
                       va::onePole(ts.fF),
                       va::onePole(ts.fA),
                       va::onePole(ts.fB),
                       ramp(st.g, gT, inv),
                       ramp(st.g * st.D, gT * ts.D, inv),
                       ramp(1.0f - st.wet, 1.0f - wetT, inv),
                       ramp(st.wet * st.P * st.aLo, wetT * PT * aLoT, inv),
                       ramp(st.wet * st.P * st.aHi, wetT * PT * aHiT, inv)};
    dsChannel(l, n, w, 0, k);
    dsChannel(r, n, w, 1, k);
    if (!on) {   // faded out: the next block passes untouched, a later On starts fresh
        st = DsInst{};
        std::memset(&w, 0, sizeof w);
        return false;
    }
    st.wet = wetT;
    st.g = gT;
    st.P = PT;
    st.aLo = aLoT;
    st.aHi = aHiT;
    st.D = ts.D;
    return true;
}

OverdriveEffect gOverdriveEffect;
DistortionEffect gDistortionEffect;

}  // namespace odst
}  // namespace audio
}  // namespace ot
