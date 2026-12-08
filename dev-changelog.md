## Seasonal snow: design, the snow painter preview and snowflake art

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
- `src/tools/snowflake_art/`: generates 6 snowflake variants (branched stars and clumps) at 12/6/3/1 px into `build/snowflakes/`, as sprites, an atlas and JSON.

Summary: Snow design spec plus two new PM tools, the snow painter preview with its cap editor and the snowflake art generator; no game code changed yet (2026-12-08)
