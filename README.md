# Gmachine FM-1

Euclidean drum machine for the **M-VAVE FM-1**, built on
[**fm1-base**](https://github.com/charlesvestal/fm1-base)
(`base/`, git submodule).

**First features:** 10 synthesized drum voices (DSP taken from
[zoomy-fm1](https://github.com/garyburton/zoomy-fm1) — **no samples or kits**)
plus a per-voice Euclidean sequencer `E(k,n)` with rotation and swing.

> **Status:** host tests + device `0.1.0` package + web emu built.
> Live site: <https://garyburton.github.io/gmachine-fm1/>
> (emu: <https://garyburton.github.io/gmachine-fm1/emu/>).
> **Not flashed to hardware yet.** Before any install: full flash backup
> with M-Flasher; never erase `0x0–0x3FFF`.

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
| **ALGO** | selected voice |
| **PRESET / K1** | Euclidean *k* (pulses) |
| **K2** | *n* (steps, ≤16 in v1) |
| **K3** | rotation |
| **K4** | swing |
| **SEQ** | LIVE ↔ GRID |
| **EDIT** | re-roll Euclidean for voice |
| **GLO** | clear |
| **SAVE** | store settings |
| Keys | LIVE: pads 0–9 · GRID: toggle steps |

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
