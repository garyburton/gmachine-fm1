# Spike 001 — Braids host render (GMACHINE subset)

## Hypothesis
md-one's MIT Braids adapter + 44.1 kHz tables can render our pitched + drum subset on host with real energy.

## Shapes
Pitched: CSAW, MORPH, SAW_SUB, SAW_SYNC, FM, SAW_SWARM, PLUCKED, HARMONICS  
Drums: KICK, SNARE, CYMBAL, STRUCK_DRUM, STRUCK_BELL

## Kill if
Any shape peak < ~800 after Strike (drums) / 2s sustain (pitched), or won't link.

## Build
Uses scratch checkout of d0pe1/md-one `dsp/mi` (MIT). Not vendored into app yet.
