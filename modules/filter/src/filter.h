// FILT: a resonant filter with a modulated cutoff as a per-instance effect
// (OpenTracker 3.x effect module, id FILT, "Filter"), for the synth slot
// inserts.
//
// A state-variable filter (TPT, two trapezoidal integrators, low-, band- and
// high-pass at once) per channel. Type picks the output: low-pass, band-pass
// or high-pass. Cutoff 40 Hz .. 16 kHz on a log scale; Reso the damping (k
// 2 .. 0.1, Q 0.5 .. 10), the low- and high-pass outputs taken down by up to
// 7 dB at high Reso so the peak stays in bounds; the band-pass output gets
// that gain plus k (its peak 1 + gain / k: +3.5 dB at Reso 0, +7 dB at 30,
// +15 dB at 100), so a broadband part keeps its level through it. Mod moves
// the cutoff by up to Depth (0 .. 4 octaves):
//   LFO:    a sine, up and down around Cutoff, at Rate 0.05 .. 10 Hz;
//   Env Up: an envelope follower on the input level (2 ms attack, Rate sets
//           the release 20 .. 500 ms) opens the filter above Cutoff;
//   Env Dn: the same closes it below Cutoff.
// The follower runs per sample over the block before it is filtered and its
// value at the block's end sets the block's cutoff (half full scale reaches
// the full Depth). The Cutoff setting glides to a new value (~15 ms), the
// modulation does not. The integrator gain moves per sample across the block
// from the last block's value (h follows by one Newton step a sample); the
// output mix (Type, Reso compensation) and the on / off amount ramp across the
// block, so a Type change or a slammed setting does not click. Off fades the wet out
// over one block and returns false from that block already, then passes the
// bus through untouched. The filter memory is flushed at block end (no
// subnormal decay) and a channel whose memory turns non-finite (a NaN / Inf
// input) starts over. Our own design; textbook techniques.
#pragma once

#include <cstdint>

#include "audio/inserts.h"

namespace ot {
namespace audio {
namespace filt {

enum Type : uint8_t { kLp = 0, kBp, kHp, kTypes };
enum Mod : uint8_t { kLfo = 0, kEnvUp, kEnvDn, kMods };
extern const char* const kTypeName[kTypes];
extern const char* const kModName[kMods];

// The laws of the settings (values 0..100).
float cutoffHz(uint8_t v);    // 40 Hz .. 16 kHz, exponential
float resoK(uint8_t v);       // SVF k (2 x damping): 2 .. 0.1, exponential
float rateHz(uint8_t v);      // LFO 0.05 .. 10 Hz, exponential
float releaseS(uint8_t v);    // follower release 0.02 .. 0.5 s, exponential
float depthOct(uint8_t v);    // 0 .. 4 octaves
float passGain(float k);      // low- / high-pass output gain at k: min(1, sqrt(2k))

// One instance's state (all zero = fresh): the filter memory per channel, the
// follower, the LFO phase (0..1), the gliding cutoff (octaves over 40 Hz),
// then the integrator gain, k, the output mix (low / band / high) and the wet
// amount the last block ended on.
struct Inst {
    float s1[2], s2[2];
    float env, ph, cut;
    float g, k, cL, cB, cH, wet;
};
static_assert(sizeof(Inst) <= kEffectStateMax, "Filter state");

class FilterEffect final : public IEffect {
public:
    const char* id() const override { return "FILT"; }
    const char* name() const override { return "Filter"; }
    uint32_t stateBytes() const override { return sizeof(Inst); }
    int paramCount() const override { return 6; }
    const EffectParam& param(int i) const override;
    uint32_t tailFrames() const override;   // the resonance rings out (64 blocks)
    bool process(void* state, void* work, const EffectSettings& s, bool on, float* l, float* r,
                 uint32_t n) override;
};
extern FilterEffect gFilterEffect;

}  // namespace filt
}  // namespace audio
}  // namespace ot
