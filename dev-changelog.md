## Faster snow painter

### Client

**Fixed**

- Snowfall is gated on the map having a sky (`map_light::cycle`): indoor and dungeon maps no longer set `snowing()`, so no flake art load or `snow_light` per frame there and the indoor rain bed is no longer muted by an outdoor snowfall (ground snow was already gated, `in_game_screen_snow.cpp`).

### Project

**Fixed**

- Snow painter (HB-0915): painting no longer stalls. The game view repaints only the touched columns (full height plus the relief reach) and adopts the editor's whole render when depth and look match, instead of a whole-cap redraw every 250 ms; the leftover push after a stroke is gone; four inner routines are faster with bit-identical arithmetic (about 31% less per whole render). Measured on display id 1028: per-push 240 -> 30-45 ms, stroke release 510-720 -> 260-400 ms, long stroke main-thread 3.8 -> 1.3 s; saved data and every view pixel verified identical to the old code. The cap cache key now includes the light (theta, sun, shade), so a patch never mixes two lightings.
- Snow caps painted for the Aresden buildings (display ids 1014-1020, 1022, 1023, 1025, 1026, 1030; 1028 repainted) in `src/tools/snow_painter/painted_snow_caps.json` baked by `export_caps.py` into `general.hba` `data/snow_caps.bin` (15 caps, 22.4 MB raw, 26 s bake; 1028 the costliest at 3.6 s / 4.2 MB) with `data/snow_bases.bin` refreshed (666 bases, 3.1 MB, 2.2 s); entry bytes verified identical after save.
- Snow painter and `export_caps` (HB-0916) resolve object art as the client does: `data/object_art.json` first (own sheets: mailbox 1031/1032, trees, rocks, campfire), then the stride cell, with the client's table validation (id 0, duplicates, bad sprite paths, typed values, nlohmann-style comments) and per-id stride fallback for a missing sprite or short sheet; opt-in `USE_OBJECT_ART` in the shared `footprint_data.py`, so the grass, light and footprint tools keep their caches and behaviour byte for byte. Capped ids 387 and 1014-1030 are not on the table, so `snow_caps.bin` is unchanged.
- Snow painter hides the 22 indoor and dungeon maps (`data/map_environments.json` `indoor_maps` / `dungeon_maps` in `tiles.hba`, extracted once per archive write; on a failed read it warns and lists every map) and refuses them in `/api/map` / `/api/atlas`.
- Snow cap for 1024 (the Elvine twin of 1025, same 801x1042 art bar the faction emblem): a copy of 1025's mask and bank shade 0.20, painter data only until the next bake.

Summary: The snow painter paints without lag.
