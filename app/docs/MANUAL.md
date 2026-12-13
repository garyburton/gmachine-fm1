# GMACHINE

Euclidean drum machine for the M-VAVE FM-1.

## Install

Browser installer (Chrome/Edge + USB) or:
`./build.sh --install`

Back up flash with M-Flasher first. Never erase `0x0–0x3FFF`.

## Controls

| Control | Action |
|---|---|
| PLAY | run / stop |
| SELECT | BPM (SEQ/LIVE); **EDIT** param page; **ENV** destination amp/filter/pitch |
| SEQ | LIVE ↔ SEQ (exits EDIT / ENV / LFO) |
| PRESET | **engine for current track**: Drums ANA ↔ Drums FM |
| ENV | sticky **ADSR** page (shape + K1–4 = A/D/S/R; LED sticky) |
| LFO | sticky **LFO** page (RATE / DEPTH stubs; LED sticky) |
| EDIT | sticky **tone / FM** params for current voice (LED sticky) |
| K1–K4 | SEQ: k / n / rot / swing · EDIT: tone · ENV: A/D/S/R · LFO: rate/depth |
| GLO | noop alone; **hold a step + GLO** clears that step’s parameter locks |
| SAVE | store settings |
| OCT− / OCT+ | **LIVE**: track count −/+ (min 1, max 8) · **SEQ** when n>16: step page 1 / 2 |
| ALGO | drum **kind** on the current track (Kick…Clap) |
| Black keys | **track select** 1…8 left→right (may expand `n_tracks`). Sticky LED = current track |
| White keys | audition current voice; SEQ LEDs = step bank; hold a step for p-locks / TRIG |

### ALGO drum kinds (order)

Kick · Snare · CH · OH · Tom L · Tom M · Tom H · Crash · Ride · Clap

## Sound edit

**EDIT** — tone / FM params for the selected voice. Page 1 always starts
**LEVEL · CUTOFF · RES · …** (CUTOFF/RES drive a resonant LPF; kick default CUTOFF 48).
**SELECT** pages groups of 4. Changing a param auditions when
stopped; silent while playing (LEVEL still live-applies). Press the same button again or SEQ to leave.

**ENV** — ADSR shape for the selected destination. K1–K4 = A / D / S / R.
**SELECT** scrolls **AMP** (wired amp envelope) → **FILTER** → **PITCH** (stored + light hooks).
Amp is a one-shot A→D→R. ENV knobs reshape while a note is sounding.

**LFO** — RATE / DEPTH (stored stubs until LFO DSP is wired).

## Sequencer

Up to **8 tracks** (boot **4**: track 1 = Kick E(4,16); tracks 2–4 empty). Each track is an independent lane: its own steps, ANA/FM
engine, drum voice **kind**, and synth voice (two tracks may both be Kick).
**LIVE** lists tracks; **OCT±** change the count. **Black keys** select the active
track (default current = track 1); **ALGO** sets that track’s drum kind. SEQ geometry edits the current track.
New tracks start empty (k=0) — raise **k** to hear them. Free-running clock; no shared bar gaps.

When **n > 16**, whites are a bank: page 1 = 0–15, page 2 = 16…n−1. Playing
auto-follows the playhead; stopped uses OCT± (**OCT−** / **OCT+** LEDs). Hits
bright; empty in-range steps dim.

### Parameter locks

Elektron-style, per track, up to **3** locks per step:

1. SEQ mode — hold any in-range **white** step (ON or OFF).
2. Open **EDIT**, **ENV**, or **LFO**.
3. Turn **K1–K4** — locks whatever those knobs control now (`LOCK …`).
4. **Hold step + GLO** clears that step’s locks (`UNLOCK`).

ON steps apply locks around the hit then restore the track base. OFF steps act
like Elektron lock trigs: no sound, but params bake into the track for following
hits. SEQ Euclid knobs (k / n / rot / swing) are never p-locked.

Long-press an **ON** white step (without turning a knob) opens the TRIG dialog stub.

## Sound

Presets on the **PRESET** knob (first two):

- **Drums ANA** — Tone.js / zoomy recipes: MembraneSynth kick/toms, NoiseSynth
  snare/hats, MetalSynth stand-in crash, 2-op FM ride.
- **Drums FM** — dedicated 2-op FM set (MetalSynth-ish hats/cymbals; FM membrane
  kicks/toms; FM+noise snare/clap). EDIT exposes RATIO / INDEX / COLOR / FB.

More non-drum engines will land as later presets.

Chrome ink / playhead: cyan `#67E8F9`; accents pink `#FAB2EB`.

No samples. Voices: kick, snare, hats, toms, crash, ride, clap.
