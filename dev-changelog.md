## The towns are rebuilt from whole buildings, both art stores are re-minted, and the sky, movement and item tooltips all read better

### SQL

**Fixed**

- `database::apply_migrations` (`src/shared/db/database.cpp`) tests `migrations_dir.empty()` before `is_directory`, treating an empty path as an explicit opt-out for a caller that is not that database's migration authority and logging it at debug instead of warning; the login server's boot log no longer carries a blank-path `migrations directory not found` warning for world.db.
- A `day_cycle_seconds` large enough to push a phase past 65535s clamps with a logged warning instead of wrapping silently.

**Changed**

- A non-empty `migrations_dir` that does not resolve to a directory still warns unchanged, so a genuine deployment fault stays loud; both cases still return true and still open the database. The `database::open` doc comment documents the two "no migrations applied" cases separately.
- `world.db` migration `0044` re-points all 50,724 `gameobjects.object_id` values onto the re-minted numbering (1..1462 -> 1..1015, order preserved), applied as 1,015 explicit pairs in a staging table joined by one `UPDATE` so downward id shifts cannot collide; `old_id PRIMARY KEY` and `new_id UNIQUE` enforce injectivity at apply time.

**Added**

- `0044` carries before/after `CHECK` guards that abort the migration if any placement holds an unmapped id or lands outside 1..1015, rolling the whole file back rather than leaving a half-remapped world. Proven non-vacuous against four injected faults.

- `world.db` migration `0045` places the 16 rebuilt buildings as single game objects (display ids 1014-1030), deriving each anchor from that plot's collision footprint and falling back to the art rectangle only where no footprint survived; `0046` places the 5 types `0045` held back.
- `world.db` migrations `0047`-`0052` each nudged one or two placements onto their plots, one sighting per migration - the intermediate guesses the append-only rule forces a by-eye loop to record as facts.
- `world.db` migration `0053` carries the settled placements: 32 moves and 2 removals, every row naming both the tile it starts on and the tile it ends on, so it matches exactly and cannot re-resolve onto a neighbour. Guards pin the block size, both maps and bounds, one-and-only-one match per line, and a full before/after diff of the plane; verified by replaying `0001`-`0052` into a clean database and reproducing the tuned world row for row, and proven non-vacuous against three injected faults (a moved row, a missing removal, a second application). 0.06s, against `0049`'s 12s.
- The two removals in `0053` delete art-rect and split-cluster phantoms - `1018 aresden (270,106)` and `(44,94)` - each stood in front of before being listed.

**Removed**

- `world.db` migration `0043` deletes the 2,317 sliced-building object placements from `gameobjects` (447 display_ids across 27 building sprites), leaving 50,724 rows. The originals remain recoverable from the untouched `0005` seed.

### Server (login/world)

**Added**

- `world_clock` carries `day_seconds` and `night_seconds`, the real duration of each day-night phase, so the client can advance the clock locally between pushes instead of snapping on each one.
- `shared/game/day_cycle.h` defines the day-night parameterization once (`day_phase_start`, `day_phase_end`, `day_phase_span`, `night_phase_span`, `clock_time_scale_max`, `is_day_phase`) for both sides; `sky_service::wire_phase_durations()` exposes both phase durations in u16 wire form, derived and clamped once at construction.

**Changed**

- `world_clock` payload grows 2 -> 6 bytes, so a client reading the old field set fails deserialization rather than misparsing; both sides land in this change set.
- `sky_service` reads the phase boundaries from the shared header instead of its own copies, and both `world_clock` build sites source their durations from one accessor so they cannot drift.

### Client

**Fixed**

- The day-night sky no longer advances in discrete 2-second jumps on each `world_clock` push: `t` advances every frame at the current phase's real rate, so sun position, day curve, shaft strength and shaft/cloud colour move continuously at any cycle length. A 5-second day previously jumped `t` by 0.200 per push; a 60fps frame now moves 0.00167.
- The midnight wrap is walked in the unwrapped `0.75 -> 1.25` coordinate and folded back, removing the stall/jump a two-stretch night would produce.
- Entities and the local player no longer pop forward a fraction of a tile when a step begins before the previous step's slide has finished rendering; the new slide starts from the current sub-tile position.
- An action change mid-step (a flinch, a stop, a death) no longer snaps the sprite onto its destination tile - `camera::entity_render_center` previously returned the raw logical tile for any non-moving entity, so the pop was up to a FULL tile.
- A slide interrupted by a one-shot action now finishes instead of freezing when that action ends.
- `wait_for`'s journal trail defaulted to seq 0, replaying the whole retained ring, so a reply could time out while its own trail showed matching events recorded long before the wait registered.
- `wait_for`'s trail drain consumed the journal's `dropped` counter, so with the MCP error tap live an explicit `journal_drain` reported `dropped: 0` after real eviction - measured 83 evictions reported as 0.

**Added**

- `in_game_screen::advance_world_clock` paces `t` phase by phase against `day_seconds`/`night_seconds`, holding through any phase with no configured length; `apply_world_clock` folds each push in as a correction - shortest signed distance on the circle, eased over 0.5s under `clock_resync_seconds` (2.0s of world time), snapped above it, and snapped unconditionally on a phase disagreement.
- Bounded catch-up on the render slide: a lagging entity keeps the step's nominal duration and so travels proportionally faster, settling at `1/f` tiles per slide; `slide_snap_distance_tiles` (2.0, Chebyshev) snaps beyond that, capping catch-up at 2x gait.
- `src/client/pivot_reload.{h,cpp}`, entirely inside `DEF_CLAUDE_TESTING`: a 500ms mtime poll of `stage/client/data` re-reads sprite pivots from the `.hba` in place, plus a `reload_pivots` bridge command, so a pivot edit is visible without a restart. Release builds contain none of it.
- `journal_drain_accounting` (`consume` / `observe`) on `agent_journal::drain`; side reads report the drop count without clearing it. `scan_from` on every `wait_for` reply, and `raw` on drain and wait replies.

**Changed**

- Item tooltip enlarged 25%: text post-scales (name 0.82 -> 1.025, stats 0.74 -> 0.925, description 0.72 -> 0.90) and content-box metrics (padding 8/6 -> 10/8, gaps 4 -> 5 and 16 -> 20, wrap 170 -> 213, cap 240 -> 300) scale together via one `tooltip_readability_scale` factor and a `constexpr enlarged_metric()` helper. Cursor offset and corner radius deliberately unscaled.
- `journal_drain` and `wait_for` trail replies collapse each run of consecutive events with identical channel, type and data into one row carrying `count`, `seq_last` and `t_ms_last`; a run of one serializes exactly as before. Coalescing happens at reply serialization only, so `max` still counts raw events and cursor semantics are unchanged. `journal_default_drain_max` 512 -> 1000.
- `entity` render slide moved to a fractional origin on its own clock, independent of the action clock; `camera::entity_render_center` gates on `is_sliding()`. Client-visual only - the server never reads the slide.
- `light_cycle_day_start`/`light_cycle_day_end` are now aliases of the shared `day_phase_start`/`day_phase_end` instead of a second declaration.
- Re-minted the tile store in `tiles.hba`: 43,581 -> 40,390 cells across 44 -> 41 sheets, repacked so `tile_sheet_cell_of` arithmetic still lands correctly. Re-minted the object store: 1,462 -> 1,015 cells across 6 -> 4 sheets, rects and pivots carried over unchanged. Verified cell-by-cell against the final archive: 41,405/41,405 pixel-exact, zero pivot or size mismatches.
- Remapped the `tile_ids` arrays in `data/tiles_{carnival,christmas,day_of_dead,easter,halloween}.json` (8,350 ids) through the new numbering, preserving array order since position is the overlay cell index.
- Remapped the surviving `data/light_emitters.json` entries to the new display ids (1014 -> 585, 724 -> 481).

**Removed**

- Dropped `sprites/tiles2/19..21`, `sprites/objects/04` and `05`, empty after the cull; `tiles.hba` shrank 80.7 MB -> 70.3 MB.
- Dropped the 7 `data/light_emitters.json` entries whose display ids referenced culled building art, so lamp lights cannot bind to unrelated surviving objects.
- The function-local `time_scale_max` in the `world_clock` handler, in favour of the shared constant.

### Project

**Changed**

- All three components moved to 0.0.2-alpha in `src/shared/util/version.h` on user approval (`sql_release` and `server_release` from 0.0.1-alpha; `client_release` was already there). The server bump reflects the `world_clock` wire-format change.
- Re-minted both registries (`reference/analysis/map_data/`): tile 43,581 -> 40,390, object 1,462 -> 1,015, both dense and 1-based, matching the archive repack.
- Rewrote all 79 compiled maps: 1,740,694 tile cells renumbered, content hashes recomputed and verified from disk. Highest tile id in use lands exactly on the store size.
- Swapped the four town/farm maps for the stripped versions, removing 6,304 of 7,546 building-floor cells; the remainder is road and courtyard paving that stays.
- `gen_object_shadow_table.ps1` and `gen_object_tree_table.ps1` repointed at `reference\analysis\map_data\` - both still read the `docs\` path that died in the 2026-07-08 reorg and would have thrown on their next run. The shadow generator's hardcoded `$flatOverrides` remapped to `@(268, 282, 493)`; its other 24 ids were obj242/243/244, culled with the building art. Both tables regenerated: 1,016 entries, 588 casters, 42 trees.
- `bin/client/client.json` untracked and ignored - nothing authors it, so it left the tree permanently dirty and swept one machine's settings into every commit.
- `initial_prompt.txt` names the harness background-task pipeline for `dev_servers.ps1` and records that the task's stdout stays empty and a stale `supervisor.pid` outlives a dead supervisor.
- `CLAUDE.md` screenshot hygiene is a hard 20MB cap with no exemption for shot-heavy tasks, per user rule.
- `.claude/agents/test.md` requires a "harness gaps" section on every report, and carries the no-sustained-mouse-down blind spot alongside Alt and spell-cast.
- `claude_docs/agent_bridge_playbook.md`: section 3b on the journal (the filtered-drain cursor trap, the output cap, the missing regex filter, `hb_journal_config` unable to read back, and the pump only running once a host subscribes), section 8's fixture kit, and section 3's note that arrow keys do not move the player.
- `src/tools/agent_mcp/agent_mcp.py`: pump `JOURNAL_DRAIN_MAX` 256 -> 1000, `format_event` renders a coalesced run as `xN ->{t_ms_last}ms`, and `hb_journal_drain`'s description documents the new fields and the cursor trap.
- `src/tools/agent_mcp/README.md` documents the six journal tools it omitted entirely, plus the channel list, the coalesced row shape and the cursor traps; its limitations list gains no-drag, arrow-keys, the unusable `hb_wait_for` event condition and the absence of any sky or sub-tile surface.
- `design/plans/agent_bridge_streaming.md` documents the coalesced-run envelope and why `count` is authoritative.
- Audited `hb-mapworkshop` (separate repo, read-only) against the re-mint: the object palette enumerates from the archive so the new ids need no list update, the selftest measures object extents at left 530 / top 662 / right 604 / bottom 544 matching the centred-pivot frames, and the chunk composer derives its gather margin from that measurement rather than a constant. Not yet confirmed by eye in the GUI.

**Added**

- `design/bugs/`, one file per confirmed defect that is not being fixed now, with a `README.md` stating what earns a file and that the file is deleted when the bug is fixed. Holds `0001` (a lost world connection is silent once you are in the world - `pump()`'s liveness result is read only in the `connecting` phase) and `0002` (the object draw range is ~3 tiles too short for centred-pivot buildings, so anchors just off screen do not draw).
- Seeded the `Botfighter` test character with the 9-item `probehero` kit; it shipped empty, which made every item-facing bridge check unverifiable.

Summary: the sliced buildings are gone from the four town and farm maps and back as 16 whole game objects placed by eye across two towns and a farm, both art stores re-minted to reclaim the vacated ids (tiles 43,581 -> 40,390, objects 1,462 -> 1,015, `tiles.hba` down 10.4 MB), with the day-night clock, entity movement, item tooltips and the agent-bridge journal all improved alongside. (2026-09-04)
