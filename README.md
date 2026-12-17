# GMACHINE (gmachine-fm1)

Euclidean multi-track drum + Braids synth for the **M-VAVE FM-1**, built on
[**fm1-base**](https://github.com/charlesvestal/fm1-base) (`base/`, git submodule).

**Current:** **0.5.2** on Pages — 4-track boot, ANA/FM drums, Braids pitched + Braids drums, SEL FILTER (stmlib Svf),
Elektron-style p-locks, TRIG pitch. DSP from [zoomy-fm1](https://github.com/garyburton/zoomy-fm1)
(Tone.js recipes) + Mutable Instruments **Braids** (MIT) — **no samples**.

> Live: <https://garyburton.github.io/gmachine-fm1/> ·
> emu <https://garyburton.github.io/gmachine-fm1/emu/> · install `FM-1_43000501`.
> Host tests green. **Not flashed** until you say so. Before install: M-Flasher backup;
> never erase `0x0–0x3FFF`.

## Build & test

```bash
git submodule update --init --recursive
base/tools/setup_toolchain.sh          # once (Linux x86-64); emsdk separate for --web
./build.sh --host                      # host simulator
./build.sh --web --release 0.5.2       # browser emulator
./build.sh --release 0.5.2             # device → app/build/gmachine-0.5.2.fwsc
bash tests/run_tests.sh                # core + host script expects
```

## Controls (summary)

| Control | Action |
|---|---|
| **PLAY** | run / stop |
| **SELECT** | BPM · EDIT page · ENV destination |
| **SEQ** | LIVE ↔ SEQ (exits EDIT / ENV / LFO / TRIG) |
| **PRESET** | engine for **current track**: ANA → FM → Braids pitched → Braids drums |
| **ALGO** | drum **kind** / Braids **shape** on current track |
| **EDIT** | sticky tone/FM, or Braids **LEVEL + TIMBRE/COLOR** (MI names per shape) |
| **ENV** | sticky ADSR (K1–4 = A/D/S/R) |
| **LFO** | RATE / DEPTH stubs |
| **K1–K4** | SEQ: k / n / rot / swing · EDIT/ENV/LFO as above · TRIG: pitch |
| **GLO** | noop alone; **hold step + GLO** clears that step’s p-locks |
| **SAVE** | store settings |
| **OCT±** | LIVE: track count · SEQ when n>16: step page |
| Blacks | **track select** 1…8 (sticky LED = current track) |
| Whites | audition / SEQ step bank; hold for p-locks; long-press ON → TRIG |

Full detail: [`app/docs/MANUAL.md`](app/docs/MANUAL.md).

## Layout

```
app/            firmware (fm1-base app contract)
  app.c/app.h   panel, settings, MIDI, screen
  gm_core.*     DSP + multi-track Euclidean sequencer
  euclid.*      Bjorklund pattern engine
  mi/           Braids (MIT) + C bridge / shims
base/           fm1-base submodule (+ felucca-bsp)
tests/          core unit tests + host expects
docs/           RESEARCH.md (FM-1 landscape)
build.sh        device / host / web / install wrapper
```

## Licence

MPL-2.0 (app). Platform: fm1-base / felucca-bsp (MPL-2.0). Drum recipes from zoomy-fm1.
Braids oscillator: MIT (Émilie Gillet), adapted via md-one pattern.
