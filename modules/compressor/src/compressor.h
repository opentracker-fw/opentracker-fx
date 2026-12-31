// COMP: a compressor as a per-instance effect (OpenTracker 3.x effect module,
// id COMP, "Compress"), for the synth slot inserts.
//
// Feed-forward, stereo-linked (one gain for both channels, so the image stays
// put), worked out in decibels every 16 frames (8 times a block): the
// detector level of the 16 frames (the larger channel's peak; Glue: the
// mean square, scaled so a sine reads its peak), a soft-knee static curve
// (above Thresh 0 .. -48 dB the level rises 1 / Ratio, Ratio 1 .. 20 on a
// square law) gives the wanted gain reduction, which follows with the Attack
// (0.3 .. 100 ms) or Release (20 .. 1000 ms) time constant; the gain, Makeup
// (0 .. +24 dB) included, ramps over the 16 frames.
// Mode sets the character:
//   Clean: 6 dB knee, peak detector, attack from 0.3 ms;
//   Punch: 3 dB knee, peak detector, attack no faster than 10 ms (the start
//          of a note comes through before the gain comes down);
//   Glue:  12 dB knee, mean-square detector, attack from 3 ms.
// Makeup ramps across the block; the on / off amount too: Off fades over one
// block and returns false from that block already, then passes the bus
// through untouched. The reduction is bounded (the detector reads at most
// +24 dB, a NaN reads as nothing) and ends at 0 below 0.001 dB; silence
// (the detector at -60 dB or below) releases no slower than 80 ms, so the
// reduction is gone before the 1 s tail ends and the host stops the insert.
// Our own design; textbook techniques.
#pragma once

#include <cstdint>

#include "audio/inserts.h"

namespace ot {
namespace audio {
namespace comp {

enum Mode : uint8_t { kClean = 0, kPunch, kGlue, kModes };
extern const char* const kModeName[kModes];

constexpr uint32_t kSub = 16;   // frames per gain update

struct ModeSet {
    float kneeDb, attackMinS;
    bool meanSquare;
};
constexpr ModeSet kModeSet[kModes] = {
    {6.0f, 0.0003f, false},   // Clean
    {3.0f, 0.010f, false},    // Punch
    {12.0f, 0.003f, true},    // Glue
};

// The laws of the settings (values 0..100).
float threshDb(uint8_t v);    // 0 .. -48 dB
float ratio(uint8_t v);       // 1 + (v / 100)^2 x 19
float attackS(uint8_t v);     // 0.3 .. 100 ms, exponential
float releaseS(uint8_t v);    // 20 .. 1000 ms, exponential
float makeupDb(uint8_t v);    // 0 .. +24 dB
// The static curve: the gain reduction (dB, >= 0) at a detector level xDb.
float reductionDb(float xDb, float thDb, float ratio, float kneeDb);
// log2 of x > 0 (within 2e-5).
float log2Fast(float x);

// One instance's state (all zero = fresh): the gain reduction (dB), the
// linear gain (Makeup included), the Makeup (dB) and the wet amount the last
// block ended on.
struct Inst {
    float gr, g, mk, wet;
};
static_assert(sizeof(Inst) <= kEffectStateMax, "Compressor state");

class CompressorEffect final : public IEffect {
public:
    const char* id() const override { return "COMP"; }
    const char* name() const override { return "Compress"; }
    uint32_t stateBytes() const override { return sizeof(Inst); }
    int paramCount() const override { return 6; }
    const EffectParam& param(int i) const override;
    uint32_t tailFrames() const override;   // the gain recovers through silence (1 s in whole blocks)
    bool process(void* state, void* work, const EffectSettings& s, bool on, float* l, float* r,
                 uint32_t n) override;
};
extern CompressorEffect gCompressorEffect;

}  // namespace comp
}  // namespace audio
}  // namespace ot
