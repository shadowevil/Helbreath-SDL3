## Seasonal snow: design, the snow painter, client ground snow and roof caps

### Client

**Added**

- Ground snow (HB-0905): a port of the snow painter's look (`snow_core.h`, `snow_look.*`, `snow_field.*`, `in_game_screen_snow.cpp`), baked per chunk on worker threads from the hold the grass bake writes; `in_game_screen::snow_depth()` is the single plug for the server's depth. Measured Debug `render_snow` p50 ~0.8 ms, p99 ~1.6 ms.
- Grass under snow: blades are cut to half in light snow and buried in deep snow, and light-snow blades are frosted 25% toward the snow colour.
- New "Snow intensity" Graphics setting, saved to `client.json` (lang keys `settings.row_snow_intensity`, `settings.hint_snow_intensity`).
- Snow caps (HB-0905 phase 5, `snow_caps.*`): objects past their cap threshold draw a baked snow cap matching the painter (per-face shading, eave lips, raised top), composited on a worker per depth step, sun angle and look; unused textures drop after 600 frames. Measured Debug at the church: frame p50 3.40 ms vs 3.36 ms. The snow tint moved to `snow_look.h`, shared by ground snow and caps, with seven cap look settings at the painter's defaults. Animated objects, own-sheet trees, ground-layer objects and HD frames get no cap yet; per-step upload cost is HB-0909.
- `src/tools/snow_painter/export_caps.py`: bakes `painted_snow_caps.json` and each object's art into `data/snow_caps.bin` (HBSC v1, little-endian; per cap: display id, art size, crop rect, bank shade, reserved flags 0; per px alpha + threshold byte, 0 = never capped; per capped px rim, face, relief, two slopes, eave) in `general.hba`. Bake cost measured: 1028 3.7-5.3 s, all three caps 4.4-7.2 s, 5.3 MB. A cap with no painted px on its art is skipped instead of failing the export.
- Snow drifts (HB-0905): objects stand in a front drift (rounded crest, domes at pillar feet) drawn right after the object in its depth slot, and a feathered bank in the ground snow, from a new baked table `data/snow_bases.bin` in `general.hba` (HBSB v1: header magic, u16 version, u16 count, u8 strip rows up 41 / down 2; per entry u16 display id, u16 art w/h, u8 bank shade, u8 flags, u16 column count; per column u16 x, i16 bottom row, 44 bytes of wall light, 0 = no art). Bake measured: 2.07 s, 666 entries, 3.1 MB raw; worker composites 0.3-4.1 ms; no measurable Debug frame change at the church. Caps and drifts now share one edge routine, `snow_edge.h`. Stumps and HD art get no drift; review follow-ups are HB-0911.
- Server snow in the client (HB-0905): ground snow, caps and drifts follow the server's per-map snow depth from `map_weather`, glided over 8 s; bakes read a stepped copy refreshed at most once a second, the first value on a new map snaps, and a push for another map waits for the warp. A large GM jump re-bakes about 8 times on the way (Debug frames spike to 60-100 ms at 2560x1080 during a `/snow` glide; HB-0907 / HB-0909).
- Snowfall: when `snow_falls` is 1, precipitation draws as the approved painter's flakes (`weather_snowfall.cpp`, a port of `snowfall.js`: glints, sway, flutter, spirals, gusts, see-through near flakes), drifting down-left with the world's wind like rain; 900 flakes per Mpx x precipitation x (0.25 + 0.75 x Snow intensity); off-screen flakes whose landing point leaves the view re-spawn over it. No rain sound bed, no drops on water and no lightning flashes while it snows (thunder still plays). New flake atlas `sprites/snowflakes/00` (53x79, 48 frames) in `general.hba`. Measured Debug: 432 flakes cost at most ~0.2 ms p50, within drift; Release unmeasured.
- Snow trails (HB-0905 phase 4, `snow_marks.*`, `snow_walkers.*`): every player, NPC and creature in the entity list leaves footprints below depth 0.35 and parted trails at or above it, refilling over 5 s; marks live in 32 px blocks and only disturbed blocks are repainted, at most 16 a frame shared fairly (oldest due first, 4 kept for fading steps and restores), with fixed caps (2048 texel blocks, oldest dropped; 4096 live blocks). Measured Debug at 1024x768, depth 1.0, ~20 walking slimes: total frame p50 4.34 -> 6.18 ms; Release unmeasured.
- Sinking: walkers sink into deep snow by depth, scaled to each sprite's leg band (body and worn gear, never weapon or shield), clipped at the sink line with a soft snow lip and a slight subtractive shade fading upward; the body shadow is cast from the snow surface.
- Step-down risers shade softly at every sun angle (`step_shade` 0.1) with a narrow sun-independent band at each step edge (`step_edge_px` 10, `step_edge_shade` 0.08), identical in the painter's `snow_layer.js`.
- Snow look: the compiled defaults are the user's approved painter preset "1st" instead of the painter's base, so a build without the dev look file draws the approved snow.
- Debug only (`DEF_CLAUDE_TESTING`): agent state reports `snow.caps` (loaded, caps, textures, pending, last build, banks, bases, lips, lip cost, `lip_rows`) `snow.marks` (blocks, painted, paint_ms, kept_kib) and `snow.look` (whether the painter look file was read, plus the cap look values); "Snow depth" and "Precipitation" sliders that override the server only while above 0 (lang keys `settings.row_debug_precipitation`, `settings.hint_debug_precipitation`); and a look-file parser for painter presets.

**Fixed**

- Snow bake review fixes: the worker pool is created lazily on the first bake, held chunks are dropped with the field, the bake key carries the grass masks, glint art loading cannot throw out of the frame, and glint keys are bounds-checked.

### Server

**Added**

- Season snow (HB-0905, `snow_season.*` in the sky service): each map's snow depth follows the season by the server's local date (Nov-Feb eased hold level and storm cap per `snow.md` sect. 3), builds up only while it snows (weather >= `snowfall_weather`), settles back to the hold over hours and melts at `melt_per_day` when the hold falls; a restored or GM-set depth counts as settled snow unless a storm was still falling. Downtime is not caught up.
- `map_weather` (0x00D1) appends `snow_depth` (u8, depth x 255) and `snow_falls` (u8, 1 = precipitation falls as snow); an older, shorter message still parses. All three send sites use one helper; a depth push goes out only when the byte changes, at most once per `push_min_seconds` per map, one message per player per map per tick. Players inside buildings now get their town's weather pushes.
- Live config block `sky.snow.*`: `hold_light` 0.30, `hold_deep` 0.65, `deep_ramp_days` 7, `storm_cap_light` 0.25, `storm_cap_deep` 0.30, `snowfall_weather` 0.15, `heavy_weather` 0.75, `build_up_hours` 2, `settle_hours` 4, `melt_per_day` 0.1, `ease_depth` 0.05, `push_min_seconds` 15, `save_min_seconds` 60.
- Snow depth is saved to `hb_gamedata.season_map_state` through the background write queue (upsert on `map_id`), at most once a minute per map, at once after `/snow`, and flushed on clean shutdown.
- GM commands: `/snow <0..1>`, `/snow --clear`, bare `/snow` names the depth; `/season --date YYYY-MM-DD` previews the season on another date for this server run, `/season --off` returns to the real date, bare `/season` names it. Chat switch words (HB-0910): `--on`/`--true`/`--off`/`--false` bind only to a command's sole visible boolean named `state` or `force` (new shared `chat_switch_target`, case-insensitive), so `/snow --on` no longer clears the snow and `/season --on` no longer drops the date override; `/snow`, `/season`, `/weather`, `/holiday`, `/spawn`, `/unban` and `/baninfo` refuse them; client completion offers them only where the parser accepts them; new self-test case in `check_dash_flags`.
- GM `/weather <0..1>`, `/weather --clear`, bare `/weather` (id 27, role 50): sets or reads a map's weather level through `sky_service::force_weather_level` (the level picks its weather band), resolves a building to its town's sky, and uses the usual weather push.

### SQL

**Added**

- `hb_gamedata.season_map_state` (HB-0905): id PK, `map_id` UNIQUE (FK to `hb_world.maps`, ON DELETE CASCADE, cross-schema key X34), `snow_depth` real 0..1 (CHECK), `snowing_since` int64 unix seconds (NULL = not snowing), `updated_at` int64.
- World data migration 0228 seeds the GM `/snow` (id 25) and `/season` (id 26) chat commands (role 50, admin), their 4 parameters and 21 enUS strings; content sha256 f17fa3c3... measured from a fresh chain.
- World data migration 0230 drops the stale "(or --on)" from the `/spawn --modifiers` help text (HB-0910); content sha256 56ff1563... measured from a fresh chain.
- World data migration 0229 seeds the GM `/weather` chat command (id 27, role 50, admin), its 2 parameters and 10 enUS strings; content sha256 d63a6300... measured from a fresh chain.

### Project

**Added**

- `.claude/design/plans/snow.md` (HB-0905): the seasonal snow spec covering season and snowfall, ground snow by grass, the step-down and thin blanket, caps, object drifts with one soft-volume rule for every snow edge, trails and footprints, snowfall, the blue hue and glints, and the intensity setting; the user's reference images are in `plans/snow/`.
- `src/tools/snow_painter/` (port 18570): a local preview of snow on real maps with real 2D sprites composed like the client (layer rules, appearance tints, animation timing), creature wanderers and snowfall, plus look presets in `bin/client/dev/snow_look.local.json` under the grass look writer rule.
- Snow painter: trails and footprints take each walker's leg band from its sprite frames (body and worn gear only, never weapon or shield), with client-like tile-to-tile movement, sinking scaled to the sprite's legs and a `trail_feather` edge slider.
- Snow painter: snowflakes land on a chosen point like the client's rain and float down with sway, flutter, spirals and gusts; near flakes are see-through (0.35-0.55 opacity) with strong glints.
- Snow painter: a settled blanket hides grass under snow, frosting light-snow blades 25% toward the snow colour, and the stone and path step-down has a `step_feather` soft fringe.
- Snow painter: objects stand in a soft front drift (a rounded crest capped at 14 art px, pillar-foot domes, a feathered bank that widens with depth) through one shared `edgeStrip` routine that also draws cap overhangs and the raised cap top.
- Snow painter: caps are opaque under full cover, shaded by the art's broad lit and shadow planes with a faint blue tint, with a `cap_thickness` slider and a per-object `bank_shade` stored in `painted_snow_caps.json`.
- Snow painter cap editor: rebuilt on the grass painter layout, with zoom, pan, Fit/1:1, Brush/Wand/Snap, Softness and Strength, a live Rendered/Values/Art preview with a depth scrubber, undo/redo, a saved badge, and a world view that jumps to the picked object's placements.
- Snow painter: the game view follows the cap editor's zoom and pan on the focused placement (`CapsEditor.region()`, `followClip()`), clamped between 160x120 and 2048 px, with a remembered "Follow editor" toggle.
- Snow painter cap editor: a server-side Suggest (`cap_suggest.py`, route `/api/caps/suggest`) tells roofs from walls per art, canopy tops and prop ledges with smoothed boundaries and no box cuts, and a Roof pick (Shift+click, `/api/caps/pick`, at most 12 distinct clicks) grows a roof plane from clicked points; picks apply over the current mask as one undo entry and never revert later edits. The feature cache holds at most 4 arts / ~3 M px, is keyed on the art PNG's hash, builds once under concurrent requests, and numpy, Pillow and `cap_suggest` load lazily (503 if missing; the painter itself still needs scipy through the grass painter's modules). The 1028 church cap is painted.
- Snow painter caps: every roof face keeps its brightness relative to its neighbours (the art's light on half-res cells through a masked median and an edge-preserving bilateral smooth, the cap's own range remapped into the snow's), replacing the two-plane split; the cap height field is lowered (1.2 px over 24 px, darkening capped at 3%) with a separate vertical eave roll, and has its own repaint margin so region repaints match full renders.
- `db_migrate_verify.py` agrees cross-schema key X34 (`season_map_state.map_id` -> `hb_world.maps`).
- `src/tools/snowflake_art/`: generates 6 snowflake variants (branched stars and clumps) at 12/6/3/1 px into `build/snowflakes/`, as sprites, an atlas and JSON.

Summary: Snow design spec, the snow painter preview with its cap editor, the snowflake art generator, client ground snow baked per chunk behind a single depth plug, and baked roof caps (2026-12-08)
