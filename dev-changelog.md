## Faster snow painter

### Project

**Fixed**

- Snow painter (HB-0915): painting no longer stalls. The game view repaints only the touched columns (full height plus the relief reach) and adopts the editor's whole render when depth and look match, instead of a whole-cap redraw every 250 ms; the leftover push after a stroke is gone; four inner routines are faster with bit-identical arithmetic (about 31% less per whole render). Measured on display id 1028: per-push 240 -> 30-45 ms, stroke release 510-720 -> 260-400 ms, long stroke main-thread 3.8 -> 1.3 s; saved data and every view pixel verified identical to the old code. The cap cache key now includes the light (theta, sun, shade), so a patch never mixes two lightings.
- Snow caps painted for the Aresden buildings (display ids 1014-1020, 1022, 1023, 1025, 1026, 1030; 1028 repainted) in `src/tools/snow_painter/painted_snow_caps.json` baked by `export_caps.py` into `general.hba` `data/snow_caps.bin` (15 caps, 22.4 MB raw, 26 s bake; 1028 the costliest at 3.6 s / 4.2 MB) with `data/snow_bases.bin` refreshed (666 bases, 3.1 MB, 2.2 s); entry bytes verified identical after save.

Summary: The snow painter paints without lag.
