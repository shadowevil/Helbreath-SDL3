# agent bridge playbook sect. 4 - coordinates (READ THIS)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before your first mouse call, and again whenever a click lands in the wrong place. The most expensive mistake in this area. Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

Three spaces:
- **window / output pixels** - what a screenshot shows (1920x1080 by default here).
- **logical UI** - 480 tall; **640** wide for menus, **`ui_width` (~853 at 16:9)** in-world (it widens
  to fill the window). Every `event.x/y` the game handles is in this space.
- **world tile** - the map grid, e.g. `(141,35)`.

The mouse tools take `space`:
- **`space:"window"`** = the x,y are output pixels read off a screenshot; the bridge runs them through
  the renderer's `window_to_logical` (identical to real input). **Use this in-world** - you click what
  you see, and the logical width is not 640 there.
- **default (logical)** = pass logical coords directly. Fine for menus (their logical space is a clean
  640x480 - the known coordinates in section 6 are logical).

Under `space:"window"` the coords are the pixel you measured off a **screenshot**, which is captured at
the render OUTPUT resolution. The bridge maps them with `output_to_logical` (output size + logical
presentation rect), so it is correct even under **high-DPI**: the window is created HIGH_PIXEL_DENSITY,
so on a scaled display the screenshot is LARGER than the window's point size - always measure and click
in screenshot pixels and it just works. (Real human mouse input uses a separate window-point path.)
Since 2026-10-05 (HB-0352) `hb_screenshot` captures the WHOLE output on every screen, menus included; before, a
pillarboxed menu captured only its 4:3 view, so window-corner UI (the version stamp) never appeared.

**`hb_probe {x,y,space}` verifies + aims.** It returns the resolved `logical` coord, the `output_size`
vs `window_size` (the DPI factor - equal on a 1:1 display, output larger when scaled), `ui_width`, and
in-world the `world_tile`, the picked `entity_id` (always) with `creature_id` alongside it ONLY when
the pick is not a player, the `player_tile`, `combat_stance`, and whether
the point hits the HUD / stance button. Probe before clicking to confirm you are aimed at the right
tile/creature (or the right button). Screen centre always maps to the player's own tile.

**What a click here would reach (batch 1, 2026-10-05).** The in-world probe always reports `front {kind,
owner}` - the surface a click at that point hits first - and, when that is not the world, `covered_by` (the
owner, e.g. `dialog:inventory`; the in-world screen's own is `screen:in_game`); the MCP reply then adds a
`COVERED` line. Kinds: `world`, `screen`, `window`, `modal`, `minimap`, `big_map`, `action_bar`, `npc_bar`,
`shop_lock`, `dead` (and `widget`, in a `hb_click_widget` reply). It also always reports
`on_self_sprite` (a pixel-perfect hit on the player's own art: a click there is on the player) and
`self_hides_pick`. **Do not aim by `self_hides_pick`: it is true on ANY ground nothing else contests**, and means
something only beside a picked entity; `on_self_sprite` is the field that says the player's art is under the
point. It is the pixel-accurate hit only: a click's own-sprite box is wider, so the probe also reports
**`on_self_box`** (true where a ground click would pick up instead of moving: the generous box, one tile wide and 52
px up, or the foot tile) and **`self_box`** (that box as `logical` / `window` `{x,y,w,h}` plus `foot_tile`; also in
`hb_get_state` in the world). Trust `on_self_box`, not `on_self_sprite`, to ask "would this click be a pickup".
The `hb_click`, `hb_mouse_down` and `hb_click_widget` replies end `-> consumed by <kind> <owner>`
(`hb_mouse_up` does not report), read BEFORE the click lands, so a window the click closes still names itself.
The reply is compact by default; `full:true` brings back `bubble`, `teleport_smoke`, `minimap_view`, `walk_behind`
and `ground_fields`.

**`frame_times` (HB-0349) - where a frame's time went.** `hb_probe {frame_times:true}` adds the client's
frame-time report, on any screen (the MCP drops it otherwise). It covers a measurement WINDOW: frames since the
`perf.frame` channel was last turned on, so `hb_journal_config {channels:{"perf.frame":false}}` then `true`
starts a fresh one (`window.open`, `first_frame`, `frames`, `truncated` if the 32768-frame ring dropped its
start). It reports `mean_fps`, `over_budget` (frames past the 16.7 ms budget), `missed_period` (past 25 ms),
`work_over_budget`, `sections_ms` (p50 / p99 / max for `total`, `work` and each section: `events`, `update`,
`network`, `render` and its `render_*` parts, `present`, `pacing`, ...), `marks_total` (first-use work:
`art_rect_measures`, `row_derivations`, `gpu_state_creates`, `textures_created`, `sharp_resamples`, ...) and
`worst[]`, the 12 worst frames with their section and mark breakdown. A frame over 20 ms also journals
`perf.frame/frame_spike`. The probe's own GPU readback is excluded (`bridge_heavy_frames_excluded`). Read it after
a fixed route, and measure Debug AND Release before naming a cause (`performance_measurement.md`).

**Camera is player-locked:** a fixed screen pixel maps to a DIFFERENT tile once the player moves. Do
NOT reuse a screen coordinate across moves - re-`hb_probe` or re-screenshot each time. (Spamming a
fixed pixel chases a scrolling target and walks past things.) To reach a tile or an entity you do not need a pixel
at all: `hb_walk_to` and `hb_click_entity` (sect. 3c) resolve it in the client, and `hb_tile_to_screen` gives the
exact pixel of a tile when a test needs to click one.

**The tile pitch is not 32 logical px square:** measured 34 x 25.5 at `ui_width` 853 (2026-09-30). Do not measure
or calibrate it to aim: `hb_tile_to_screen` reports a tile's pixel and whether a click there round-trips to it
(`hb_driver`'s `world.aim_tile` still probes, for the flows that click).

## Gotchas

*Moved here from sect. 7 (HB-0703): the camera-lock and HUD-click gotchas.*

- **Camera-locked coordinates.** See above - do not reuse a screen pixel between moves; resolve the tile or
  entity again (`hb_tile_to_screen`, `hb_entities`) or skip the pixel (`hb_walk_to`, `hb_click_entity`).
- **HUD clicks are consumed** before world commands; a click just outside a button falls through to the
  world (probe reports `on_hud` / `on_stance_button` so you can tell). **The hit region is far wider
  than the visible panel** - measured 2026-09-06 at `ui_width` 853, window (672,900) and (300,990)
  both probe `on_hud:true` and silently swallow a world click, while (200,1000) - lower AND further
  left - does not. The chat overlay counts as HUD. Practically: **probe before every world click
  below roughly y=780 output px**, or a move batch does nothing and says nothing.
