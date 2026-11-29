// ODST: two drive effects as per-instance effects (OpenTracker 3.x effect
// module, id ODST, "Overdrive"), for the synth slot inserts.
//
// Overdrive (effect OVDR, "Overdrv"): the input splits at a corner (Voice)
// into lows and highs. The highs take the Drive gain (0..36 dB) into a biased
// cubic soft clipper (u - u^3 / 3, flat at +-2/3 beyond +-1; a 0.30 bias
// gives even harmonics), a 20 Hz DC block and a one-pole Tone low-pass
// (720 Hz .. 13 kHz); the lows join again clean (Voice: Tight 320 Hz x 0.5,
// Full 180 Hz x 1.0, Fat 110 Hz x 1.4), so bass notes keep their weight at
// any Drive.
//
// Distortion (effect DIST, "Distort"): a pre low-shelf cut (Type), the Drive
// gain (6..48 dB) into a hard clipper (+-1, odd harmonics only), a 20 Hz DC
// block, a fizz low-pass and a two-band tone: a low band and a high band
// whose balance is Tone. Type sets the shelf, the band corners and the fizz:
// Crunch 150 Hz / 800 Hz (flat at Tone 50) / 8 kHz, Scoop 250 Hz / 400 and
// 1600 Hz (a mid dip near 800 Hz) / 7 kHz, Lead 500 Hz / 1 kHz / 5 kHz.
//
// Both: the clipper runs first-order antiderivative anti-aliasing (ADAA1:
// the mean of the curve between two samples, from its antiderivative), a
// make-up gain sqrt((q / g)^2 + k^2) holds the level across Drive, Level
// (50 = 0 dB, 100 = +12 dB, 0 mutes) and a dry / wet Mix. Gains and the wet
// amount ramp across the block from the last block's values (no click on a
// slammed setting); a Voice / Type change swaps the filter corners. Off fades
// the wet out over one block and returns false from that block already (as
// Dirt's Drive effect; the host still plays the faded block), then passes the
// bus through untouched. The filters are flushed at block end (none decays
// alone through the subnormals), and a channel whose filter memory turns
// non-finite (a NaN / Inf input) starts over at the next block.
// Overdrive keeps its filters in the state (no work memory); Distortion's
// filters are its work memory. Our own design; textbook techniques.
#pragma once

#include <cstdint>

#include "audio/inserts.h"

namespace ot {
namespace audio {
namespace odst {

enum Voice : uint8_t { kTight = 0, kFull, kFat, kVoices };
enum Type : uint8_t { kCrunch = 0, kScoop, kLead, kTypes };
extern const char* const kVoiceName[kVoices];
extern const char* const kTypeName[kTypes];

// The clipper with ADAA1 (false: the plain curve, cheaper).
constexpr bool kAdaa = true;
constexpr float kBias = 0.30f;   // Overdrive's clipper bias

// Overdrive per Voice: split corner (Hz), clean-low gain, make-up q / k (q / k
// fitted for a flat level across Drive on a 220 Hz sine).
struct VoiceSet {
    float fS, B, q, k;
};
constexpr VoiceSet kVoiceSet[kVoices] = {
    {320.0f, 0.5f, 1.75f, 0.52f},   // Tight
    {180.0f, 1.0f, 1.0f, 0.42f},    // Full
    {110.0f, 1.4f, 0.95f, 0.445f},  // Fat
};
// Distortion per Type: shelf corner (Hz) and depth, tone corners (Hz), fizz
// corner (Hz), make-up q / k (fitted as Overdrive's).
struct TypeSet {
    float fP, D, fA, fB, fF, q, k;
};
constexpr TypeSet kTypeSet[kTypes] = {
    {150.0f, 0.70f, 800.0f, 800.0f, 8000.0f, 0.93f, 0.35f},    // Crunch
    {250.0f, 0.85f, 400.0f, 1600.0f, 7000.0f, 1.55f, 0.45f},   // Scoop
    {500.0f, 0.90f, 1000.0f, 1000.0f, 5000.0f, 2.19f, 0.33f},  // Lead
};

// The laws of the settings (values 0..100).
float odDrive(uint8_t v);    // Overdrive gain, 0..36 dB
float dsDrive(uint8_t v);    // Distortion gain, 6..48 dB
float odToneHz(uint8_t v);   // Overdrive Tone low-pass corner
float levelGain(uint8_t v);  // (v / 50)^2
float makeUp(float g, float q, float k);

// Overdrive's state (all zero = fresh). Per channel: the split low-pass, the
// clipper's last input w1 (= u1 - bias) and antiderivative G1 (= F(u1) -
// F(bias)), the DC block and the Tone low-pass; then the ramped gains the
// last block ended on.
struct OdInst {
    float low[2], w1[2], G1[2], dc[2], lt[2];
    float wet, g, P, Q;
};
// Distortion's state: the ramped gains and amounts the last block ended on.
struct DsInst {
    float wet, g, P, aLo, aHi, D;
};
// Distortion's work memory, per channel: shelf low-pass, clipper's last input
// and antiderivative, DC block, fizz, the two tone low-passes.
struct DsWork {
    float pl[2], u1[2], F1[2], dc[2], lf[2], la[2], lb[2];
};
static_assert(sizeof(OdInst) <= kEffectStateMax, "Overdrive state");
static_assert(sizeof(DsInst) <= kEffectStateMax, "Distortion state");
static_assert(sizeof(DsWork) <= kEffectWorkMax, "Distortion work");

class OverdriveEffect final : public IEffect {
public:
    const char* id() const override { return "OVDR"; }
    const char* name() const override { return "Overdrv"; }
    uint32_t stateBytes() const override { return sizeof(OdInst); }
    int paramCount() const override { return 5; }
    const EffectParam& param(int i) const override;
    uint32_t tailFrames() const override;   // the 20 Hz DC block settles (40 blocks)
    bool process(void* state, void* work, const EffectSettings& s, bool on, float* l, float* r,
                 uint32_t n) override;
};
extern OverdriveEffect gOverdriveEffect;

class DistortionEffect final : public IEffect {
public:
    const char* id() const override { return "DIST"; }
    const char* name() const override { return "Distort"; }
    uint32_t stateBytes() const override { return sizeof(DsInst); }
    uint32_t workBytes() const override { return sizeof(DsWork); }
    int paramCount() const override { return 5; }
    const EffectParam& param(int i) const override;
    uint32_t tailFrames() const override;   // the 20 Hz DC block settles (40 blocks)
    bool process(void* state, void* work, const EffectSettings& s, bool on, float* l, float* r,
                 uint32_t n) override;
};
extern DistortionEffect gDistortionEffect;

}  // namespace odst
}  // namespace audio
}  // namespace ot
