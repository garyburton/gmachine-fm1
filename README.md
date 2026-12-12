# Gmachine FM-1

Euclidean drum machine for the **M-VAVE FM-1**, built on
[**fm1-base**](https://github.com/charlesvestal/fm1-base)
(`base/`, git submodule).

**Current:** Euclidean SEQ + dual drum engines (ENV Analogue / LFO FM),
black-key voice select. DSP from [zoomy-fm1](https://github.com/garyburton/zoomy-fm1)
Tone.js recipes (Analogue) plus a dedicated 2-op FM set — **no samples**.

> **Status:** `0.3.1` on Pages. Host tests green.
> Live: <https://garyburton.github.io/gmachine-fm1/> ·
> emu <https://garyburton.github.io/gmachine-fm1/emu/>.
> **Not flashed.** Before install: M-Flasher backup; never erase `0x0–0x3FFF`.

## Build & test

```bash
git submodule update --init --recursive
base/tools/setup_toolchain.sh          # once (Linux x86-64)
./build.sh                             # device: app/build/gmachine.fwsc
./build.sh --host                      # host simulator
./build.sh --web                       # browser emulator → GitHub Pages later
tests/run_tests.sh                     # core unit tests (+ host sim if ready)
```

## Controls (v1)

| Control | Action |
|---|---|
| **PLAY** | run / stop |
| **SELECT** | BPM |
| **SEQ** | LIVE ↔ SEQ (Euclidean geometry) |
| **ENV** | Analogue engine |
| **LFO** | FM engine |
| **K1** | pulses *k* |
| **K2** | length / total steps *n* (1–32) |
| **K3** | rotation |
| **K4** | swing |
| **EDIT** | reset current voice → E(4,16) |
| **GLO** | clear |
| **SAVE** | store settings |
| **OCT±** | step page when n>16 (stopped) |
| Blacks | voice select (sticky LED) |
| Whites | audition / SEQ step bank |

## Layout

```
app/            firmware (fm1-base app contract)
  app.c/app.h   panel, settings, MIDI, screen
  gm_core.*     pure-C DSP + Euclidean sequencer (host-testable)
  euclid.*      Bjorklund pattern engine
base/           fm1-base submodule (+ felucca-bsp)
tests/          test_core.c, run_tests.sh
docs/           RESEARCH.md (FM-1 landscape)
build.sh        device / host / web / install wrapper
```

## Licence

MPL-2.0 (app). Platform: fm1-base / felucca-bsp (MPL-2.0). Synth voice
recipes adapted from zoomy-fm1.
