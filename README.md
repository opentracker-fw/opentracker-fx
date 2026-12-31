# opentracker-fx

Effect modules for [OpenTracker](https://github.com/sandlbn/polyend-tracker-re) 3.x, the open-source firmware for the
original Polyend Tracker.

| Module | Id | What it does |
|---|---|---|
| `modules/chorus` | CHOR | stereo master-bus chorus: rate, depth, width (L/R LFO offset), mix |
| `modules/tape` | TAPE | master-bus tape effect: drive (saturation), head-loss high cut, wow and flutter, mix |
| `modules/dirt` | DIRT | master-bus drive / bitcrush: Soft / Hard / Fold / Asym shapers, Bits 4..16, sample-rate hold 1..32, Tone, Mix |
| `modules/lofi` | LOFI | chip DAC / speaker master insert: Bits 4..16 with a Ladder character, a sample-and-hold Rate 32 .. 4 kHz, Speaker shapes (TV, Handheld, Monitor), Mono, Mix |
| `modules/echo` | ECHO | tempo-synced dub echo: 1/32 .. 1/2 of the song tempo, feedback, low cut, tone, ping-pong, duck, mix; a 32 KB half-rate line in the SDRAM (`ModuleHost::sdram()`) |
| `modules/bbd` | BBDC | classic BBD chorus: Chorus Off / I (0.5 Hz, 2.0..5.0 ms) / II (0.8 Hz, 1.5..5.5 ms), mix, width, tone |
| `modules/phaser` | PHSR | synth slot insert (effect PHAS): Mode Classic (4 stages, 140 Hz .. 2.4 kHz, a sweep that lingers low) / 80s (8 stages, 90 Hz .. 4.2 kHz, smooth sweep), Rate 0.05..8 Hz, Depth, Feedback, Spread, Mix |
| `modules/tremolo` | TREM | synth slot insert (effect TREM): Mode Level / Pan (constant power) / Both, Rate 0.1..20 Hz, Depth, Shape Sine / Tri / Square (2 ms edges) |
| `modules/bitcrush` | CRSH | synth slot insert (effect CRSH): Shape Hard / Soft, Crush (16 .. 4 bits), Down (hold 1..32 frames), Mix |
| `modules/overdrive` | ODST | two synth slot inserts with anti-aliased clippers. Overdrive (effect OVDR): Voice Tight / Full / Fat (the lows split off at 320 / 180 / 110 Hz and stay clean), Drive 0..36 dB into a biased soft clipper (even and odd harmonics), Tone 720 Hz .. 13 kHz, Level, Mix. Distortion (effect DIST): Type Crunch / Scoop (mid dip) / Lead, Drive 6..48 dB into a hard clipper (odd harmonics), Tone (low / high band balance), Level, Mix |
| `modules/filter` | FILT | synth slot insert (effect FILT, "Filter"): a resonant state-variable filter, Type LP / BP / HP, Cutoff 40 Hz .. 16 kHz, Reso (Q 0.5 .. 10), Mod LFO (0.05..10 Hz) / Env Up / Env Dn (an envelope follower on the input, release 20..500 ms) moving the cutoff by up to Depth (4 octaves) |
| `modules/compressor` | COMP | synth slot insert (effect COMP, "Compress"): a stereo-linked feed-forward compressor with a soft knee, Mode Clean / Punch (slow attack: the start of a note comes through) / Glue (mean-square detector, wide knee), Thresh 0..-48 dB, Ratio 1..20, Attack 0.3..100 ms, Release 20..1000 ms, Makeup 0..+24 dB |
| `modules/ringfold` | RING | two synth slot inserts. Ring Mod (effect RING, "RingMod"): the input times a Sine / Tri / Square carrier, Freq 2 Hz .. 4.1 kHz, Spread (L/R carriers up to 2 % apart), AM (ring to amplitude modulation), Mix. Wavefold (effect FOLD, "Wavefold"): an anti-aliased triangle wave folder, Shape Tri / Sine, Fold 1..16 x, Bias (even harmonics), Tone 1..16 kHz, Level, Mix |

A build profile in the core lists modules by path relative to `MODULES_DIR`, so a profile can
take synths from `opentracker-synths` and effects from here, for example
`{ id = "TAPE", path = "../opentracker-fx/modules/tape" }`.

Module rules (core `src/core/modules/module.h`, API major 1): no static constructors, no heap,
audio code follows `audio/inserts.h` (no allocation, I/O or locks in `process`). Tests in
`tests/` are built and run by the core's `make host-test`.

License: MIT (LICENSE). Contains no Polyend code.
