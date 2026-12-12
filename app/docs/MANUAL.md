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
| SELECT | BPM (SEQ/LIVE); **param page** while EDIT / ENV |
| SEQ | LIVE ↔ SEQ (exits EDIT / ENV / LFO) |
| PRESET | **engine preset**: Drums ANA ↔ Drums FM (more presets later) |
| ENV | sticky **envelope** page for current voice (DECAY; LED sticky) |
| LFO | sticky **LFO** page (RATE / DEPTH stubs; LED sticky) |
| EDIT | sticky **tone** params for current voice (no DECAY; LED sticky) |
| K1–K4 | SEQ: k / n / rot / swing · EDIT/ENV/LFO: page params |
| GLO | clear current voice pattern |
| SAVE | store settings |
| OCT− / OCT+ | when stopped and **n>16**: step page 1 / page 2 |
| ALGO | track (v1: track 1 only) |
| Black keys | assign drum voice to track 1 (LED sticky; pattern follows). Auditions when stopped; silent switch while playing |
| White keys | audition current voice; SEQ LEDs = step bank |

### Black keys (left → right)

Kick · Snare · CH · OH · Tom L · Tom M · Tom H · Crash · Ride · Clap  
(11th black unused)

## Sound edit

**EDIT** — tone params for the selected voice (LEVEL / PITCH / CLICK / …).
**DECAY** lives on **ENV**, not EDIT. **SELECT** pages groups of 4. Changing a
param auditions when stopped; silent while playing (LEVEL/DECAY still reshape
the sounding note). Press the same button again or SEQ to leave.

**ENV** — envelope params (DECAY). **LFO** — RATE / DEPTH (stored stubs until
LFO DSP is wired).

## Sequencer

v1 is **one track**. The SEQ screen draws Euclidean geometry for the **selected
voice**. Track length **n** is that voice’s loop — free-running clock, no shared
bar gaps.

When **n > 16**, whites are a bank: page 1 = 0–15, page 2 = 16…n−1. Playing
auto-follows the playhead; stopped uses OCT± (**OCT−** / **OCT+** LEDs). Hits
bright; empty in-range steps dim.

## Sound

Presets on the **PRESET** knob (first two):

- **Drums ANA** — Tone.js / zoomy recipes: MembraneSynth kick/toms, NoiseSynth
  snare/hats, MetalSynth stand-in crash, 2-op FM ride.
- **Drums FM** — dedicated 2-op FM set (MetalSynth-ish hats/cymbals; FM membrane
  kicks/toms; FM+noise snare/clap).

More non-drum engines will land as later presets.

Chrome ink / playhead: cyan `#67E8F9`; accents pink `#FAB2EB`.

No samples. Voices: kick, snare, hats, toms, crash, ride, clap.
