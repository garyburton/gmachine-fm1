# Spike 001 — RESULT: VALIDATED

Date: 2026-12-16  
Source: d0pe1/md-one `dsp/mi` (MIT Braids + fm1_braids adapter, 44.1 kHz tables)

## Evidence
`./render_subset out` → `RESULT ok=13 fail=0`

| shape | peak | rms | 
|-------|------|-----|
| csaw | 32056 | 15167 |
| morph | 32766 | 31075 |
| saw_sub | 32768 | 11348 |
| saw_sync | 24576 | 9926 |
| fm | 32765 | 23079 |
| saw_swarm | 32767 | 5190 |
| plucked | 24489 | 3865 |
| harmonics | 29472 | 6986 |
| kick | 32767 | 5532 |
| snare | 31116 | 2441 |
| cymbal | 23546 | 5223 |
| struck_drum | 19714 | 4105 |
| struck_bell | 21509 | 2103 |

WAVs in `out/`. Link needs `core_id_host.c` (md-one host shim).

## Next (product, not throwaway)
1. Vendor MIT `braids/` + `stmlib/` + `fm1_braids` (+ regenerated resources) into `app/` (or `app/mi/`).
2. Spike 002: TRIG panel K1 = per-step MIDI note; Euclid still places ON/OFF.
3. PRESET 2 = pitched subset; PRESET 3 = Braids drums; ALGO selects shape within preset.
