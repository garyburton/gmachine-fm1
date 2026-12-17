# GMACHINE Braids spike plan

## Product (agreed)

- Euclid still places trigs.
- **PRESET 2 — Synth (Braids pitched subset):** CSAW, MORPH, SAW SUB, SYNC, FM, SAW SWARM, PLUCKED, HARMONICS. ALGO = shape.
- **PRESET 3 — Braids drums:** KICK, SNARE, HAT/CYM, STRUCK DRUM, STRUCK BELL. ALGO = model.
- **Pitch:** long-press ON white → TRIG; **K1 = MIDI note** per step. Store magic **GM0E**.

## Spikes

| # | Spike | Validates | Risk |
|---|-------|-----------|------|
| 001 | braids-host-render | Host renders CSAW+drums | **VALIDATED** (13/13) |
| 002 | trig-pitch-ui | TRIG K1 sets note; play uses it | **DONE** in product (host tests) |
| 003 | preset-wire | PRESET 2/3 selectable | **DONE** in product (host tests) |

Vendored under `app/mi/` (MIT). Host `./build.sh --host` + `tests/run_tests.sh` PASS.
Uncommitted — ask before commit / Pages / flash. Device pi32v2 Braids link still unverified.
