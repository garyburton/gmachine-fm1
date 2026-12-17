# GMACHINE

Euclidean drum + Braids synth for the M-VAVE FM-1.

## Install

Browser installer (Chrome/Edge + USB) or:
`./build.sh --install`

Back up flash with M-Flasher first. Never erase `0x0–0x3FFF`.

## Controls

| Control | Action |
|---|---|
| PLAY | run / stop |
| SELECT | BPM (SEQ/LIVE); **EDIT** param page; **ENV** destination amp/filter/pitch |
| SEQ | LIVE ↔ SEQ (exits EDIT / ENV / LFO / FILTER / TRIG) |
| PRESET | **engine for current track**: ANA → FM → Braids pitched → Braids drums |
| ENV | sticky **ADSR** page (shape + K1–4 = A/D/S/R; LED sticky) |
| LFO | sticky **LFO** page (RATE / DEPTH stubs; LED sticky) |
| SEL | sticky **FILTER** (CUTOFF · RES · MODE LP/BP/HP) — per track, all engines |
| EDIT | sticky **tone / FM / Braids Timbre·Color** params (LED sticky) |
| K1–K4 | SEQ: k / n / rot / swing · EDIT: tone · ENV: A/D/S/R · LFO: rate/depth · FILTER: cut/res/mode · **TRIG: pitch** |
| GLO | noop alone; **hold a step + GLO** clears that step’s parameter locks |
| SAVE | store settings |
| OCT− / OCT+ | **LIVE**: track count −/+ (min 1, max 8) · **SEQ** when n>16: step page 1 / 2 |
| ALGO | drum **kind** / Braids **shape** on the current track |
| Black keys | **track select** 1…8 left→right (may expand `n_tracks`). Sticky LED = current track |
| White keys | audition current voice; SEQ LEDs = step bank; hold a step for p-locks / TRIG |

### ALGO kinds

**ANA / FM:** Kick · Snare · CH · OH · Tom L · Tom M · Tom H · Crash · Ride · Clap

**Braids pitched:** CSAW · MORPH · SAW SUB · SAW SYNC · FM · SAW SWARM · PLUCKED · HARMONICS

**Braids drums:** KICK · SNARE · CYMBAL · STRUCK DRUM · STRUCK BELL

## Sound edit

**FILTER** (SEL) — sticky per-track multimode filter (stmlib Svf): **CUTOFF · RES · MODE** (LP/BP/HP).
Applies after the voice on every engine (ANA/FM/Braids). Not part of EDIT recipes.

**EDIT** — engine-aware params for the selected track.
ANA/FM: page 1 starts **LEVEL · …** tone/FM recipe (no CUTOFF/RES here — use FILTER).
Braids: **LEVEL · TIMBRE · COLOR** (MI per-shape names).
Braids (pitched or drums): **one page** — **LEVEL** plus the model’s **TIMBRE** and **COLOR** under their MI names (e.g. SAW SUB → SHAPE · SUB; KICK → DECAY · BRIGHT). ALGO still picks the shape/model.
**SELECT** pages groups of 4. Changing a param auditions when
stopped; silent while playing (LEVEL still live-applies; Braids TIMBRE/COLOR push live too). Press the same button again or SEQ to leave.

**ENV** — ADSR shape for the selected destination. K1–K4 = A / D / S / R.
**SELECT** scrolls **AMP** (wired amp envelope) → **FILTER** → **PITCH** (stored + light hooks).
Amp is a one-shot A→D→R. ENV knobs reshape while a note is sounding.

**LFO** — RATE / DEPTH (stored stubs until LFO DSP is wired).

## Sequencer

Up to **8 tracks** (boot **4**: track 1 = Kick E(4,16); tracks 2–4 empty). Each track is an independent lane: its own steps, engine (ANA/FM/Braids), kind/shape, and per-step pitch.
**LIVE** lists tracks; **OCT±** change the count. **Black keys** select the active
track (default current = track 1); **ALGO** sets that track’s kind/shape. SEQ geometry edits the current track.
New tracks start empty (k=0) — raise **k** to hear them. Free-running clock; no shared bar gaps.

When **n > 16**, whites are a bank: page 1 = 0–15, page 2 = 16…n−1. Playing
auto-follows the playhead; stopped uses OCT± (**OCT−** / **OCT+** LEDs). Hits
bright; empty in-range steps dim.

### Parameter locks

Elektron-style, per track, up to **3** locks per step:

1. SEQ mode — hold any in-range **white** step (ON or OFF).
2. Open **EDIT**, **ENV**, **LFO**, or **FILTER**.
3. Turn **K1–K4** — locks whatever those knobs control now (`LOCK …`).
4. **Hold step + GLO** clears that step’s locks (`UNLOCK`).

ON steps apply locks around the hit then restore the track base. OFF steps act
like Elektron lock trigs: no sound, but params bake into the track for following
hits. SEQ Euclid knobs (k / n / rot / swing) are never p-locked.

### TRIG pitch

Long-press an **ON** white step opens **TRIG**. **K1 = PITCH** (MIDI note 0–127,
default 48 / C3) for that step — used by Braids engines. K2 NUDGE / K3 PROB are stubs.

## Sound

Presets on the **PRESET** knob (per current track):

- **Drums ANA** — Tone.js / zoomy recipes: MembraneSynth kick/toms, NoiseSynth
  snare/hats, MetalSynth stand-in crash, 2-op FM ride.
- **Drums FM** — dedicated 2-op FM set (MetalSynth-ish hats/cymbals; FM membrane
  kicks/toms; FM+noise snare/clap). EDIT exposes RATIO / INDEX / COLOR / FB.
- **Braids** — Mutable Instruments Braids pitched subset (MIT, fixed-point via md-one adapter).
- **BR DRUMS** — Braids drum models (kick/snare/cymbal/struck).

Chrome ink / playhead: cyan `#67E8F9`; accents pink `#FAB2EB`.

No samples. Voices: kick, snare, hats, toms, crash, ride, clap + Braids shapes.
