// RING: ring modulation and wave folding as per-instance effects (OpenTracker
// 3.x effect module, id RING, "Ring Mod"), for the synth slot inserts.
//
// Ring Mod (effect RING, "RingMod"): the input times an internal carrier
// (Wave: sine, triangle, or a square softened from 4 x the sine so its
// harmonics fall off fast), Freq 2 Hz .. 4.1 kHz on a log scale; Spread pulls
// the left carrier down and the right one up by up to 2 % (the two sides
// beat); AM blends ring modulation (the input gone, its sum and difference
// with the carrier left) into amplitude modulation (x 0.5 (1 + carrier): the
// input stays); Mix blends the dry input back. A phase per channel; the
// carrier frequency, the AM and the wet amount ramp across the block.
//
// Wavefold (effect FOLD, "Wavefold"): the input times Fold (1 .. 16 x, on a
// log scale) plus Bias (0 .. 0.5: even harmonics) folds back into -1 .. 1 at
// each edge (a triangle fold; Shape Sine rounds it with 1.5 t - 0.5 t^3),
// with first-order antiderivative anti-aliasing (the mean of the fold between
// two samples, from its piecewise quadratic antiderivative after reducing the
// input to one period; the fold at the midpoint when the step is too small),
// the bias's own offset taken off, then a 20 Hz DC block, a one-pole Tone
// low-pass (1 .. 16 kHz), Level (50 = 0 dB, 100 = +12 dB, 0 mutes) and Mix.
// Below the first fold (Fold 0, Bias 0, a signal within +-1) Tri passes the
// input at unity. Gains and the Tone coefficient ramp across the block from
// the last block's values.
//
// Both: Off fades the wet out over one block and returns false from that
// block already, then passes the bus through untouched; Wavefold's filters
// are flushed at block end and a channel whose memory turns non-finite (a
// NaN / Inf input) starts over. Our own design; textbook techniques.
#pragma once

#include <cstdint>

#include "audio/inserts.h"

namespace ot {
namespace audio {
namespace ringfold {

enum Wave : uint8_t { kSine = 0, kTri, kSquare, kWaves };
enum Shape : uint8_t { kShTri = 0, kShSine, kShapes };
extern const char* const kWaveName[kWaves];
extern const char* const kShapeName[kShapes];

// The fold with ADAA1 (false: the plain fold, cheaper).
constexpr bool kAdaa = true;

// The laws of the settings (values 0..100).
float carrierHz(uint8_t v);   // 2 Hz .. 4.1 kHz, exponential
float spreadFrac(uint8_t v);  // 0 .. 0.02
float foldGain(uint8_t v);    // 1 .. 16, exponential
float biasOf(uint8_t v);      // 0 .. 0.5
float toneHz(uint8_t v);      // 1 .. 16 kHz, exponential
float levelGain(uint8_t v);   // (v / 50)^2
// The carriers at phase p (0..1), and the triangle fold and its
// antiderivative (zero at 0).
float carrier(int wave, float p);
float fold(float u);
float foldInt(float u);

// Ring Mod's state (all zero = fresh): the carrier phase and increment per
// channel, then the AM, the wet amount (Mix x on / off) the last block ended
// on, and whether it ran.
struct RingInst {
    float ph[2], inc[2];
    float am, wet;
    float live;   // 1: it ran
};
// Wavefold's state: per channel the fold's last input and antiderivative,
// the DC block and the Tone low-pass; then what the last block ended on:
// Fold, Bias, the wet (Mix x Level x on / off), the dry and the Tone
// coefficient; and whether it ran.
struct FoldInst {
    float u1[2], F1[2], dc[2], lt[2];
    float g, b, wet, dry, aT;
    float live;   // 1: it ran
};
static_assert(sizeof(RingInst) <= kEffectStateMax, "Ring Mod state");
static_assert(sizeof(FoldInst) <= kEffectStateMax, "Wavefold state");

class RingEffect final : public IEffect {
public:
    const char* id() const override { return "RING"; }
    const char* name() const override { return "RingMod"; }
    uint32_t stateBytes() const override { return sizeof(RingInst); }
    int paramCount() const override { return 5; }
    const EffectParam& param(int i) const override;
    bool process(void* state, void* work, const EffectSettings& s, bool on, float* l, float* r,
                 uint32_t n) override;
};
extern RingEffect gRingEffect;

class FoldEffect final : public IEffect {
public:
    const char* id() const override { return "FOLD"; }
    const char* name() const override { return "Wavefold"; }
    uint32_t stateBytes() const override { return sizeof(FoldInst); }
    int paramCount() const override { return 6; }
    const EffectParam& param(int i) const override;
    uint32_t tailFrames() const override;   // the 20 Hz DC block settles (40 blocks)
    bool process(void* state, void* work, const EffectSettings& s, bool on, float* l, float* r,
                 uint32_t n) override;
};
extern FoldEffect gFoldEffect;

}  // namespace ringfold
}  // namespace audio
}  // namespace ot
