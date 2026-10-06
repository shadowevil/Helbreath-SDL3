## Glowing teleports, centred popups and a bug-fix sweep: shop refusals explained, live object reloads, and a round of interface fixes

### Server (login/world)

**Fixed**
- A duplicate world entry is answered `already_in_game` instead of `server_error`, through the new internal `preload_result::already_in_game` (5), which login maps to `enter_game_result::already_in_game` (HB-0329).
- Every shop sell refusal sends an action notice (`not_sellable` / `item_gone`) and logs a `shop audit ... REFUSED` line naming the reason, and `validate_shop_action` logs which refusal fired for buy, buy-back and repair; a stale shop request closes the client's window with `npc_interact_end` (HB-0133).
- The potion heal log reports the HP actually applied beside the rolled amount (HB-0136).
- `pick_spawn_tile` falls back to a uniform pick among the rectangle's usable tiles, then the anchor and rings, so walled dungeon spawners fill at boot; a real shortfall logs how many are left for the respawn timer (HB-0279).
- A config reload no longer logs a no-op `X -> X [live]` for a key taken back after a refusal, and `N key(s) applied` counts only real changes (HB-0318).
- A spell can no longer fizzle at any INT: the release roll's INT term only adds to the mastery stand-in (`spell_success_chance`), where INT below 50 used to fail casts (INT 26 had 88%); the roll stays at the target click, never the wind-up, ready for INT and skill later (user ruling); self-test `self_test_spell_success_chance` pins INT 12/26/50 (12 is the lowest spell requirement) at 100% over 10,000 seeded rolls each (HB-0261).

**Added**
- A `gameobjects` content-reload group (`gameobjects`, `gameobject_use_rules`, `gameobject_dialog`, `gameobject_footprints`): a live edit re-applies footprints on every map, rebuilds region maps only where blocking moved, re-streams re-skinned objects and ends object windows whose type stopped being usable; it is refused when it would drop a placed type or block a teleport source or spawn point (HB-0330, HB-0334).
- Self-tests for the reload group, the login refusal mapping, the spawn fallback and the config diff.
- The world server refuses a step inside the post-action move hold with `move_reject_reason::action_recovery` (10); the hold runs from a swing's end (accepted attack arrival + `attack_swing_ms`), a cast resolving, or any cast cancel (hit, fizzle, request, re-arm, warp, death), with a 50 ms skew tolerance (`move_hold_skew_tolerance_seconds`, sized from 989 measured steps; hold retuned to 100 ms); self-test `self_test_post_action_move_hold` (19 checks) (HB-0354).
- Shared: `post_action_move_hold_seconds = 0.10` in `entity_action.h`, the one constant client and server read for the hold (HB-0354).

**Changed**
- Cache resources 7 and 8 are built from the server's applied object catalog (`cache_service::supply_structure`) and pushed after each swap, instead of a second database read, so the client always matches the server's blocking (HB-0334).
- The game-object type catalog moved from `map_service` into a new `gameobject_catalog` class.
- `world_runtime.cpp` split into 22 translation units by responsibility (sessions, movement, streaming, combat, casting, statuses, shops, ...), a byte-for-byte move; its object drops from 86% to 22% of MSVC's Debug section limit (HB-0263).
- Runtime map lookups in `map_service`, `sky_service` and the world runtime go by integer map id (an id index; teleports carry `dest_map_id`; `label_of(id)` names a map for logs and the three wire strings, filled when sent); `sky_service` walks maps in ascending id order so weather draws are deterministic; Release tick time flat (0.031 -> 0.028 ms at 100 bots) (HB-0251).
- The critical strike's default reach (`combat.hand.crit_attack_range`) is 3 tiles instead of 2; the tracked `worldserver.json` is regenerated to match (user ruling, HB-0367).
- `handle_move` cancels an armed cast before the stagger check, so a step sent mid-cast cancels it and is refused by the hold it starts; `cancel_cast` / `handle_spell_cancel` take the request time (HB-0354).
- 74 one-line `case` / `default` statements in `cache_service.cpp`, `chat_log.cpp`, `world_runtime_casting.cpp` and `world_runtime_death.cpp` put each statement on its own line (HB-0364).
- Shared: `direction_deltas` in `direction.h` is the one N..NW step table; `direction_delta()` and the `pathfinding.cpp` neighbour loops read it, and `path_neighbour_count/dx/dy` are gone; an A/B harness gave identical paths and no measurable `find_path` cost in Debug or Release (HB-0364).
- `service_util.h` and the shared `damage.h`, `localization.h` and `spell_magnitude.h` are in their VS projects and filters (HB-0370).
- Pass-throughs removed (`creature_activity::list_for_save`, the version build-text helpers); `socket_wait_set::clear`, `payload_writer::write_u8`, `rng::seed` and the `world_link` take/abandon wrappers stay as the only access to private state (HB-0370).
- Duplicated lambdas folded into named functions: `read_tile_position` / `read_npc_offering` in `protocol.cpp` (same reads, same order, wire bytes unchanged), one `by_id` comparator in `cache_service.cpp`, `aspect_parent_lookup` in `spell_service`, and the test-only `write_test_file` and `self_test_tick` (HB-0370).
- The login server's unseeded-cache and cache-load-failed warnings (and their comments) say clients show no archetype presets and stats are allocated by hand, now that the client's built-in presets are gone (HB-0369).

### Client

**Fixed**
- Character select draws Start and Delete Character disabled, and ignores them, when the selected slot is empty (HB-0104).
- Bag stack counts draw in a pass after every item sprite, so an overlapping item never covers a count (HB-0105).
- Switch Character refreshes the session's character summary (map, level, worn gear) from in-world state, so the card and the Start prefetch show the current map (HB-0178).
- Resolution labels name 16:10 and the 21:9 family from a named-ratio table matched within a tolerance (HB-0184).
- A display revert re-seeds the Refresh Rate dropdown (HB-0187).
- The big map close X stays armed across mouse moves between press and release, so a real click closes it (HB-0189).
- The dropdown option list draws opaque through `ui_colors::dropdown_popup_fill` (HB-0215).
- Settings System values right-align with `font::measure_text_drawn`, matching the UI-scale snapped run width (HB-0297).
- The action-bar scale is capped to the width that fits `renderer::ui_width()` (HB-0299).
- Remote players re-time their melee swing from `world_rules.attack_swing_ms` on `entity_appeared` and on every rules push (HB-0315).
- `hb_screenshot` refuses while no frame is rendered (minimized) and `hb_get_state` reports `frame_rendered` (HB-0118).
- `hb_click_widget` refuses a widget whose centre another window, a modal or the action bar would take, and `hb_widgets` reports it as `covered_by` (HB-0122).
- Every popup and alert (connection lost, drop and shop confirms, quantity, revive, resurrect offer, entering, stat allocate, the display confirm) sits on the exact centre of the whole window, counting the title plate above the panel and the UI-scale pivot shift (HB-0106).
- The front-end message and waiting overlay centres on `ui_width() x ui_height()` instead of a hardcoded 640x480, header counted (HB-0106).
- A character standing in front of a large object's nearer column, on a row before the object's anchor (east of the Elvine Blacksmith door), now sorts after the object, with the per-column walk-behind test deciding each pixel; it was drawn whole behind the building (HB-0355).
- Teleport haze, glow and mote blooms over a large object follow the same per-tile column-front-row rule (ties in front) on the day pass and the night light layer, so the Blacksmith's door glow shows in front of it (HB-0355).
- A left or right release clears the world's held-button state before any window can consume it (`in_game_screen::release_held_button`), so a press whose release a window took no longer leaves the player auto-walking toward the cursor (HB-0362).
- The big map consumes a left release only when it owned the press (close X held or a pan), instead of every release on screen (HB-0362).
- Holding Alt shows the critical overlay on the stance button in peace stance too, matching the attack code (user ruling 2026-10-05) (HB-0366).
- One movement gate (cast, swing, hit reaction, post-action hold) sits before the only `send_move_request`, so every step waits; a ground click during a swing, a cast or a hit reaction is ignored instead of walking mid-swing or replacing the path (HB-0354).
- After a swing ends or a cast resolves or is cancelled, no step is sent for `game::post_action_move_hold_seconds` (100 ms, retuned from 250 after the hand test); a button held through the action (aim and charging presses count) walks once the hold passes, and a held attack keeps its 600 ms cadence (HB-0354).
- The client stagger is timed from the hit packet instead of the visual impact, and a `staggered` or `action_recovery` reject keeps the goal and re-paths once the timer clears (3 retries in a row, reset on a confirm) instead of ending the walk (HB-0354).
- Damage readouts read `-N pts` (was `-Npts`) through the named `damage_readout_suffix`; heals stay `+N`; the centring and splash-column measures follow the text (user ruling).

**Added**
- Critical (Alt) strikes flash a field of thin static sparks along the whole attacker-to-target line for every observer, hit or miss: GO / FLASH / FADE (`travel_ms` / `hold_ms` / `fade_ms`, 140/120/140), sparks aimed at and drifting into the target, the fade sweeping from attacker to target, per-tile density (`critical_static`, `in_game_screen_critical_static.cpp`) (HB-0365).
- The critical-strike static caches each strike's random values instead of re-seeding per spark per frame, and draws each spark (path plus forks) in one batched `draw_quads_additive` call; hash-identical draws, in-game CPU per strike frame 1.23 -> 0.49 ms (Debug), harness Release 523 -> 100 us at 6 tiles (HB-0365).
- The depth-test light shader uses a bounded pool of 64 render states, so a new light row no longer forces an SDL batch flush (HB-0365).
- The client's pre-entry fallback critical reach is 3, matching the server default (HB-0367).
- `data/critical_static.json` in `general.hba` tunes counts, density, intensity, `hot_mix`, spread, drift, taper, front widths, timing and the light (needs a client restart); a `render_strike_static` frame-time section and a `critical_static` probe block (HB-0365).
- `static_electricity` roots arcs through `static_roots` (the body ellipse, verified draw-identical, or a target-aimed segment field) and `static_spec` gains `strikes` (0 = the body's endless crackle); the static readers moved to shared `tuning_json.{h,cpp}` and the arc cap is 96 (HB-0365).
- The new-account screen states the password length limit (`account.password_hint`) (HB-0107).
- Kit `draw_kit_button_disabled` with `ui_colors::button_disabled_tint` / `button_label_disabled`.
- `hb_probe` reports a picked entity's `action`, and `swing_seconds` for players (testing builds only).
- `dialog::center_in_window`, `dialog::is_popup` and `content_box_header_rise`: one shared popup placement; the manager re-centres popups on a window, UI-scale or panel-size change and no longer restores a popup's remembered position (HB-0106).
- `draw_version_stamp` (`version_stamp.h/.cpp`), the single version-stamp draw: regular general face at half the body size, rounded up to a whole output-pixel size, baked at exactly that size and drawn 1:1 at integer pixels through the new `font::draw_text_pixels`; 80% opacity, shadow kept, output-space bottom-left; the main menu and loading screen call it (HB-0352).
- `hb_screenshot` captures the whole output on every screen; menus used to capture only the 4:3 view (testing builds only, HB-0352).
- Teleport tiles show a faint haze and a glow built from per-tile round falloffs with noise-warped edges, so a group reads as an organic patch and never as tile squares; the glow's rim and inner bright patches move with two drifting layers of shader noise, drawn on the ground (day) and into the light layer (night); fields rebuild only when the teleport set changes (`teleport_smoke.h/.cpp`, HB-0348).
- Teleport motes have a lifecycle: born still on the ground inside a tile, growing in to their brightest with a soft round ground bloom, then rising and dimming to nothing; each adds a no-shadow ground light at night through the existing light list; 0.3 per tile per second, capped at 160 (HB-0348).
- `data/teleport_smoke.json` in `general.hba` holds every tuning value (colour, edge warp, haze, glow spill/motion/shimmer, mote timings, bloom, light, speed, cap), with built-in defaults for missing keys (HB-0348).
- Click-to-move treats teleport tiles as blocked unless one is the clicked goal, and refuses the click when the only route crosses a teleport (journal `move_refused`, reason `teleport_route`) (HB-0348).
- `hb_probe` reports the teleport look's fields, motes, mote lights, blooms and glow draws; frame timing gains a `render_smoke` row (testing builds only).
- The `asset_ids.h` info-panel trim comment no longer calls the silver trim "gold".
- Bridge `get_state` reports `spawned`, `sky_time01`, `map` (id, name, light, weather levels), `map_id`, `modal_open` and the open `windows`; the font-cache fields are gone (HB-0126, testing builds only).
- Bridge probe reports `front` / `covered_by` and always `on_self_sprite` / `self_hides_pick`; click, mouse_down and click_widget replies carry `consumed_by`, and a click taken by anything but the world or a menu journals `ui.window/click_consumed` (HB-0128, HB-0347).
- `audio.sound` journals `music_start` / `music_stop` with track id and reason; `state.map` journals `weather_changed` (HB-0179).
- `entity_moved` / `entity_stopped` moved to their own `state.entity.motion` channel; `window_closed` reports `via:"esc"` for Escape; bridge screenshots draw the cursor at the injected mouse position (HB-0121, HB-0319).
- Bridge `entities` lists streamed players, NPCs, creatures and ground items, each with a click point verified against `pick_at` and its `click_action` or `blocked_by` (HB-0121, HB-0127); `tile_to_screen` projects a map tile through the render camera (testing builds only).
- Bridge `walk_to` walks to a same-map tile through `issue_move_to`, obeying the teleport refusal; every walk order, plain click-to-move included, journals `walk_started` then one `walk_arrived` or `walk_stopped {reason}` on `state.player` (HB-0103).
- Bridge `set_time_of_day` freezes the client's sky and lighting time and ignores world-clock pushes until "off"; `get_state` reports `sky_time_override` (HB-0319).
- Probe `on_self_box` and a `self_box` rect expose the click-on-self box; journal reads and `wait_for` accept `object_id` and `message_contains`; `widget_click` journals `click_consumed` with the widget id.
- Bridge widgets: inventory and character-sheet slots report as `slot` rows (`slot`, `item_id`, `quantity`); the in-game Settings window lists every control of its page with values, dropdown options and slider track/thumb rects, and rows scrolled out of view report `visible:false` (HB-0124, HB-0158).
- Bridge `set_audio {master_muted?, master?, music?, effects?, persist?}` and `get_state.audio`, live on any screen and saved only with `persist`; `get_state.memory` reports working set, commit and the clip, tile-sheet and minimap cache sizes (HB-0181, HB-0180).
- Journal: login and character-select traffic on `net.packet` (`socket:"login"`) with `connect_failed` / `request_failed`; world `packet_in` carries `read_us` and `read_to_drain_us`; `ui.screen` markers `screen_active`, `first_frame_presented` and `world_ready`; `message_contains` also matches a `text` field (HB-0100, HB-0101, HB-0159).
- The packet message-name table moved from `world_connection` into a shared `packet_journal` module; `process_memory` reads process memory (testing builds only).
- `has_server_ping` is cleared when the world connection is closed on purpose (logout, character switch, leave to menu), so Settings no longer shows a stale ping.
- `object_front_rows::in_front`, the one per-tile depth comparison shared by the draw sort (`in_game_screen::raise_over_large_objects`) and the teleport smoke; a group straddling a column front bakes subset fields once (cap 8 per group, cost logged) (HB-0355).
- Journal `state.player` `move_gated {reason, remaining_ms, source}` and `move_hold_started {after, hold_ms}` (testing builds only, HB-0354).
- Probe `walk_behind.player_sort`: the local player's draw key, its index and the large objects drawn after it (testing builds only, HB-0355).
- Bridge `get_state` reports `hp`, `hp_max`, `mp`, `mp_max` and `armed_spell` {id, name, display_id, state}; `state.player` journals `status_started` / `status_refreshed` / `status_ended` (remaining_ms, duration_s) and `object_use_pending` / `object_use_pending_cleared` with the reason, through one `set_pending_object_use` setter (testing builds only, HB-0361).
- An NPC answer node's authored back choice reports as widget `npc_dialogue.back`, never `npc_dialogue.choiceN`; `sound_refused out_of_range` folds per sound id into one event per second carrying `count` and `window_ms`, the first still journalled at once (testing builds only, HB-0361).

**Changed**
- `world.notice.level_too_low` reworded neutrally, since object use shares the code (HB-0332).
- `entergame.failed_already_in_game` tells the player to retry once the other session ends (HB-0329).
- HUD level badge (frame 34, now 64x64), player marker (frame 33, now 38x58) and the eight info-trim slices (10, 37-43, re-cut at their recovered rects) re-imported into `hud_set` in `general.hba` from the user's re-upscaled art; seats unchanged (HB-0301).
- Per-popup `center_in` calls removed in favour of the manager (HB-0106).
- Cone, bearing, status-bolt and teleport-smoke maths use shared `angles.h` constants (`radians_per_degree`, `degrees_per_radian`, `full_circle_degrees`, `half_circle_degrees`) instead of per-file copies (HB-0238).
- `sdl_renderer`'s additive, subtractive, max and screen wrappers share one `draw_blended` helper and one once-only unsupported-blend warning (HB-0114).
- The big-map default title, quantity range hint, server-time and resolution read-outs and the resolution dropdown label come from five new lang keys instead of literals (HB-0185).
- Stale comments corrected: the Escape routing note in `in_game_screen_input.cpp`, `debug_legacy_ambient`, the `status_overlays.h` doc pointer, the `debug_blit_depth` legend and a displaced `render_quad` comment (HB-0193, HB-0195).
- Debug-only perf.frame marks `blend_additive` / `blend_subtractive` / `blend_lighten` / `blend_screen` count each `draw_blended` call, so a probe shows which blend a frame drew with; a harness proved the merged wrappers emit the same SDL call sequence as before at +1-7 ns per call (HB-0114).
- `in_game_screen.cpp` split into 20 translation units by responsibility (spells, spell book, network, input, HUD, world draw, lighting, occlusion, overlays, movement, interaction, items, shop, objects, dialogs, audio, debug overlays, the testing bridge), a byte-for-byte move with no header change; the core keeps `update()` and `render()` (HB-0108).
- `tiles.hba` object sheets 01-03 record their logical size equal to the atlas (01 height 1781 -> 1773, 02 1868 -> 1772, 03 1022x2047 -> 2041x4581); pixels and frames byte-identical (HB-0328).
- 180 one-line `case` / `default` statements in 17 client files put each statement on its own line: 136 returns in 13 files, then 44 `stmt; break;` forms in the notice, free-cam, spell-book and status-visual switches; none remain in `src` (HB-0364).
- The `chat_overlay` and `npc_dialogue_bar` callbacks are `m_` members; the pass-throughs `dialog_manager::close(id)` and `doll::update` are gone in favour of `close_by_id` and `subject().advance` (HB-0369).
- Duplicated lambdas folded into named functions: `journal_micros`, `read_shadow` / `write_shadow` / `assign_preset` in `settings_catalog.cpp`, `player_renderer::draw_faded_layers` and `in_game_screen::journal_map_changed` (HB-0369).
- The FPS readout, damage-number wording, client version stamp and character-sheet attack speed come from `lang.json` (`world.fps_*`, `world.damage_readout`, `menu.version_stamp`, `charsheet.attack_speed_value`); the settings screen's resolution reuses `settings.value_resolution`; the window title, built before `lang.json` loads, is the named `application::window_title_format` (HB-0369).
- `in_game_screen`'s four effect and spell light loops fold into `draw_layer_lights<layer>` (HB-0115).
- New `client_config.h/.cpp`: named JSON parse flags and `parse_with_comments` (19 sites), one `save_section` read-modify-write for the game, graphics and sound settings, and `name_table` enum helpers so each client.json enum's names are spelled once (HB-0191).
- `player_renderer` and the character sheet use `item_catalog::model_group_prefix` and `no_frame` instead of restating them (HB-0192); `spell_text` and `item_text` share `lang::localized` / `lang::inject`, and `settings_catalog.cpp` case returns sit on their own lines (HB-0260).
- The character-select glow draws through `draw_eight_slice`, which with `sprite::draw_tiled` takes an optional tint; `ui_widgets::select_glow_frames` names the frame order (HB-0293).
- `cover_fit.h` is listed in `client.vcxproj` and its filters (HB-0237); `light_emitters::find_tile` / `any_tile_lights` and `sound_manager::device_ready` carry a no-caller-yet note (HB-0113).

**Removed**
- The duplicated version-stamp constants and draw code in `main_menu_screen` and `loading_screen`, and the stamp's gauge-digit face (HB-0352).
- Unused client symbols `entry_level_dy` / `level_below_centre`, `creature_name_color`, `parchment_ink`, `parchment_value_ink`, `item_catalog::get_by_model` and its `by_model` index, `map_environment::listed_count` and `dialog_manager::is_registered` (HB-0113).
- `player_renderer::equipment_group_prefix` and the hand-rolled `character_select_screen::draw_select_glow` (HB-0192, HB-0293).
- 72 dead `lang.json` keys in `general.hba` (retired test screens, FPS cap, 175/200% UI scale, 19 old character-sheet keys, 8 misc); 534 keys remain (HB-0111).
- The character-create screen's built-in `fallback_presets` archetype table, a copy of the `hb_world` seed: presets come only from the content cache, and an empty cache shows no preset buttons with stats allocated by hand (HB-0369).

### Project

**Fixed**
- `gen_object_tree_table.ps1` and `gen_object_shadow_table.ps1` read `working/reference/analysis/map_data/object_registry.json`; the old `reference/` path no longer exists (HB-0323).
- `gen_object_shadow_table.ps1` / `gen_object_tree_table.ps1` emit a 2-line header and no trailing blank line; both tables regenerated, identical apart from the comment (HB-0214).
- `formatting-and-naming.md` records two user-ruled exceptions: a table-only `.cpp` may keep its tables at file scope, and a type may stay private to its `.cpp` to keep heavy or platform headers out of widely included files (HB-0243).
- `placed-lights.md` marks the screen-merged pool history superseded: live pools draw additively and the screen/max blends are dormant (HB-0114).
- `load_probe` sizes its reject counters through `move_reject_reason::action_recovery`, so the new reason is no longer counted as `map_unavailable` (HB-0354).
- `dialog-base-and-routing.md` names `inventory_panel::render_item_tooltip` (HB-0194).
- Hook W2 treats a single-quoted word as literal, so `'...$d...'` no longer reads as a variable; a `-LiteralPath` first value may carry a wildcard; colon-glued values, escaped double quotes and PowerShell smart quotes withdraw the exemption; replay over 234,661 real commands drops exactly one hit, the HB-0172 command (HB-0172).
- Hook `excerpt()` is linear instead of quadratic on long commands with many hits: 5.58 s -> 0.02 s for 4,000 excerpts of a 203 KB line; self-test 1,251 cases, reviewed twice (HB-0353).
- `.claude/agents/test.md` says Alt is injected with `hb_modifiers {alt:true}` (HB-0347), and the playbook's character-created step uses `hb_click_widget overlay.ok` (HB-0102 leftover).
- `wire-data-logging.md` records the `lang.json` placeholder ruling: positional (`std::vformat`) and named (`lang::inject`) are both allowed, chosen for what keeps the message understandable; translated fragments are never concatenated.
- Docs accuracy sweep (working rules): `database_versioning.md` gives the real boot order, before_schema migrations first and then the schema pass that takes the DEV `__pd_` copy, and says to take a `db_snapshot.ps1` save before a row-rewriting before_schema migration (HB-0324). It also corrects the 0008 data baseline and the parser and `probe` locations. `environment.md`, `team_workflow.md`, `tickets.md` and `documentation_standards.md` lose stale line cites after the file splits, and gain the 240 s player-save interval, `tickets.py import`, ticket release 1.2.2, the untracked `working/` rule, G1 and W2's single-quote rule.
- `performance_measurement.md` pins measurement runs to the P-cores (logical 0-11, mask `0xFFF`, found via `GetSystemCpuSetInformation`) and runs `map_timing` with its cwd under `build/map_timing`; the two stray `map_timing.log` files are deleted (HB-0166).
- Docs accuracy sweep (standards and tools):
  - the playbook, `ui-kit.md` and `window-resolution-ui.md` get current file and line references;
  - the Workbench MCP guide gets the drifted tool arguments;
  - the standards get the `log::initialize` signature, `font_combat`, the sqlite/paktool retirements, the C21 hook range and the five `general.hba` data entries;
  - the playbook gains "No spell fizzles yet" (HB-0261).
- Docs accuracy sweep (design): `effects/schema.md` matches the client loaders. The effects.json alpha blend is spelled `blend`, the beam leader is `flicker_ms` x `flashes`, `scatter` needs `enabled`, the per-layer key scopes are listed, and the "still needs code" list is updated. `decisions.md` and the effects index have current pointers and status. `spell_system.md` and `skills.md` record the fizzle ruling.

**Added**
- agent_mcp `hb_widgets` rows show `[COVERED by <owner>]` (HB-0122).
- agent_mcp: `hb_batch` / `hb_parallel` return screenshot images (cap 4) and every text block of a step (HB-0119); `hb_wait_for` takes `trail` (default last 10) (HB-0125); `hb_clients` no longer re-registers a stale `c1` and names who holds a port (HB-0120).
- agent_mcp: `hb_screenshot` gains `scale` (Lanczos), `region`, `format`, `quality`, `path`, `inline` with Pillow optional; `hb_probe` replies compact by default (`full`, `frame_times` flags) with a COVERED line; click replies print `consumed_by`.
- agent_mcp: MCP `hb_flow` refuses unknown keys, accepts hyphenated names and runs inside `hb_batch` (calibration cached per connection); `hb_journal_drain` refuses unknown keys; `hb_journal_config` is batchable.
- agent_mcp: new `hb_entities`, `hb_click_entity`, `hb_tile_to_screen`, `hb_walk_to` (optional wait for arrive/stop) and `hb_set_time_of_day`, all batchable; `hb_wait_for` / `hb_journal_drain` accept `object_id` and `message_contains` (HB-0103, HB-0121, HB-0319).
- hb_driver: walks are judged by the client's `walk_started` / `walk_arrived` / `walk_stopped` events matched on goal; tile aiming uses `tile_to_screen` instead of ~40 calibration probes; `step` falls back to `walk_to` when the click-on-self box blocks the click (HB-0347).
- agent_mcp: `hb_set_audio` (batchable); `hb_get_state` folds `audio` and `memory` into one line each (`raw:true` for JSON); `hb_widgets` shows slot, slider, dropdown and hidden-row fields and refuses clicks on scrolled-out rows; the README tool table lists every tool (HB-0181, HB-0124, HB-0158).
- hb_driver: logged-in `mute` / `unmute` use `set_audio` (no logout); `wait_walk` no longer takes `player_moved` as arrival while a walk is open, so single steps are judged by walk events; `step` falls back to `walk_to` only for the click-on-self box (`walk_fallback` forces it); `time_entry` reports the `world_ready` markers; the `hb_flow walk_to` flow is retired for `hb_walk_to` (HB-0159).
- hb_driver: overlay messages dismissed via `overlay.ok` by name (HB-0327); `click_tile` / `step` judge walks by progress, report `ended` / `moves` / `tiles_short` and refuse covered targets (HB-0347); `wait_spawned` honours `spawned`; `hb_flow.py` resolves relative paths and proves a logged-in launch's mute from `client.json` (HB-0217).
- agent_mcp: `switch` / `logout` flows take `proof_file`, `name`, `save_timeout` and write the logout-save proof (shared with the CLI via `player_db.logout_proof_around`); `hb_wait_for max_events` (1..500) collects N event matches, the rest read from the journal, reporting `k of N` on timeout; `hb_screenshot burst` / `interval_ms` (2..30 frames, every frame saved, at most 4 returned, 20 MB cap checked before and after the first frame); new `hb_cast_at {object_id, spell}` arms through the spell book, clicks the entity's live point and reports `consumed_by` plus the cast events (HB-0361).
- `tickets.md` sect. 5: a ticket nobody is actively working on goes back to TODO (user rule).
- `ui-kit.md` sect. 14: popups sit dead centre of the whole window (user rule, 2026-10-05).
- Bridge docs brought up to batch 1: the playbook (one-connection rule, `hb_flow` strictness, probe `front` / `covered_by`, `consumed_by`, new journal events, `hb_wait_for` ANY semantics, debug toggle keys, `frame_times`), `test.md`, `environment.md` (Remove-Item protected paths) and a batch-1 section in `agent-test-harness.md` (HB-0160, HB-0182); batch 2 adds playbook sect. 3c (entities, click-by-id, walk_to, tile_to_screen, time override), the walk events, the click-on-self box and retires the north-target, calibration and NPC-probe gotchas; batches 3-4 add widget ids for slots and Settings rows, `hb_set_audio`, the audio and memory state lines, the login-socket journal, the screen markers and the narrowed `step` fallback.
- Hook G1 (log-only, `RULES.md` sect. 31): logs a git command that would put a `working/` path back in the index (forced add, `update-index --add`, `git mv` into it, checkout/restore/reset from a revision), after `working/` was untracked (user rule, 2026-10-06); 0 hits replaying 30,142 past calls; reviewed.
- Hook W2 withdraws its single-quote exemption on ANSI-C `$'...'`, `$"`, escaped quotes and any quote opening mid-word, in Bash and PowerShell; self-test 1,391 cases, replay identical to the previous install; remaining review nits in HB-0372.
- Hook P2 (log-only, `RULES.md` sect. 30): flags a popup placed against the view height, hand-rolled centring, or a missing or false `is_popup()`; waiver `// centre-ok: <why>` needs a reason. Self-test 948 cases, reviewed twice.
- Hooks P1, P2 and A1 share one waiver parser (`hooklib/waiver.py`): a waiver is a real line comment leading with `<marker>: <reason>`, on the line or in an unbroken run of up to 3 comment lines above; a bare marker, a blank reason or a marker inside a string no longer waives; inline `python -c` scripts are anchored to the python command, with Bash and PowerShell quote escapes; a line of only comments continues a waiver run. Self-test 1072 cases, reviewed.
- Bridge docs for HB-0361: the playbook (`proof_file` on logout/switch, `max_events`, burst screenshots, `hb_cast_at`, the hp/mp/`armed_spell` state, status and object-use events, `sound_refused` folding, `npc_dialogue.*` ids, the loading screen is reachable with `--start-screen loading`), `test.md` (casting via `hb_cast_at`, timers from the journal) and an HB-0361 section in `agent-test-harness.md`; 34 MCP tools.
- `version_display.md`: the client version stamp section (one draw, placement, face, size, opacity) (HB-0352).

**Changed**
- Audit of the 117 open tickets against the merged dev: closed what was fixed, duplicated or built with evidence; corrected summaries, severities and owners; every open ticket carries one type tag (bug, feature, cleanup, docs, performance, tooling), with `feature` added to `tags.json`.

**Removed**
- The 157 JSON sidecars left in `stage/shared/maps` (156 identical to `working/reference/analysis/map_data`, plus the unread `map_patterns.json`), archived to `working/reference/historical/stage_map_sidecars_2026-10-04.zip` and verified (HB-0322).

Summary: ticket audit plus a bug sweep - server shop refusals, spawn fill, config diff logging and a live `gameobjects` reload group with server-built resources 7/8; client teleport glow and motes with teleport-avoiding click-to-move, window-centred popups, pixel-exact version stamp, re-imported HUD art, character select, bag counts, settings, big map, action bar and remote swing fixes; bridge batch 1 (state, probe, click and journal readouts) and harness strictness; a shared hook waiver parser and hook P2; stale tool paths and retired map sidecars cleaned up. (2026-10-05)
