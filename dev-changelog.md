## Player statistics (server)

Design: `.claude/design/plans/player_statistics.md`. Ticket HB-0794. Built as the "ledger", renamed to statistics before merge (user, 2026-10-30).

### Server

**Added**
- HB-0794: `player_statistics` (new). One file per character, `<assets>/data/statistics/players/<character_id>.json` (tab JSON, `format` 1), holding:
  - `character_created_at`;
  - `lifetime` totals;
  - the open `session`;
  - `recent_sessions`, newest first, capped by the live `statistics.sessions_kept` (default 5).
- HB-0794 counters: 36 stats (`statistic`) and 8 per-id tables (`statistic_table`: kills / damage / deaths by creature, item uses, spells cast, gathered, crafted, seconds per map), each counted with an O(1) tap where the outcome is final.
  - Kills count for the credited player only.
  - Experience counts what was banked from play.
  - Mail counts once the database accepts the letter.
  - Play time accrues on the steady clock and the per-map seconds sum to it.
  - Rates are derived, never stored.
- HB-0794 writes: the tick keeps only the unflushed delta. The writer thread folds it into lifetime and session in one atomic rewrite, every live `statistics.flush_seconds` (default 60), at logout and at shutdown (after the script state drain).
- HB-0794 crash safety:
  - a leftover session closes at the next entry as of its last flush;
  - a replayed close is a no-op;
  - each connection closes only its own session.
- HB-0794 unreadable or mismatched files:
  - a file that cannot be read keeps that session in memory and is never overwritten;
  - a broken file, or one whose `character_created_at` differs from the database (an id reused after a reset), moves aside to `.broken.json` / `.broken1.json` / ..., never over an earlier one.
- HB-0794 boot sweep: removes the files of deleted characters. It is skipped when the characters read fails, or when it finds none while files exist.
- `atomic_file_writer` (new): the tmp-then-rename writer thread lifted out of `script_state`, now shared by the script state and the statistics.
- Self-tests for:
  - the taps;
  - session close, replayed close and crash close;
  - the kept cap and play time;
  - the sweep and its guards;
  - broken and reused-id files;
  - the second-connection guard.
  - the statistics wire, the `map_roster` codec and the cache count;
  - the view (written totals plus the unflushed change, play time not moving the revision, a landed read reported once);
  - the subscription (rate limit, change-only pushes, close, a refused value, the logout reset).
  The world self-test passes (`world_self_test_verify.py`).
- HB-0794 wire: `statistics_request` (0x023B, client to server, u8 subscribe: 1 tab open, 0 closed, anything else logged and ignored) and `statistics_snapshot` (0x023C, owner only): a session block then a lifetime block, zero values left out, each table its 200 highest rows, at most 64 stats and 9 tables per block. The stat and table ids moved to `shared/game/statistics.h`.
- HB-0794 pushes: opening the tab sends a snapshot at once (at most one per interval however often it is opened); then one bundled pass every live `statistics.push_seconds` (default 10, range 1-60) pushes only to tabs whose counts changed. Play time alone is not a change: the client moves the time itself. Closing the tab, logging out, disconnecting or leaving the world ends the pushes and resets what was sent.
- HB-0794 values are current with no file I/O on the tick: the writer hands the lifetime it read at world entry back through a locked queue, and the tick adds what it has handed over and what it has not. A character whose file cannot be read still sees this session's counts.
- HB-0799: migration 0173 adds 16 statue props to `gameobjects` (ids 1063-1078, display ids 1281-1296, category 3): the gods Aresien and Eldiniel, one object per facing (s, se, e, ne, n, nw, w, sw), each with a blocking (0,0) `gameobject_footprints` tile like the 1999 statues 303/311/324. Migration 0174 places them on `travelerzone` in one diagonal line from (120,51) to (135,66). Migration 0175 respaces them to a (-3,+3) line from (126,37) to (81,82), two clear tiles apart, and gives each a plus-shaped footprint (adds (1,0), (-1,0), (0,1), (0,-1)); every footprint tile is open ground clear of other objects, teleports and the start spawn, and no two statues' footprints touch. Migration 0176 then deletes those 16 spawns again (user, 2026-10-30): the catalog rows and footprints stay, for re-placing with the HB-0802 dialog. Migration 0177 authors the user's dev Object Editor placements: five ground-pad types `gameobjects` 1079-1083 (display ids 1297-1301, category 3, no footprint, color_id NULL) and 17 spawns (11 travelerzone statues and pads, 1 afarm, 5 aresdencity pads, several on teleport sources and one on aresdencity spawn point 1, accepted because they block nothing). Migration 0178 (HB-0805) replaces 8,443 tiled flower-bed decal piece spawns with 1,557 whole ground-layer bed objects on 18 maps: 52 types `gameobjects` 1084-1135 (display ids 1537-1588, category 4 decal, no footprint, color_id NULL); piece deletes keyed by (map internal_name, gameobject_id, x, y), never spawn id; the 171 flower, leaf and tree spawns on bed tiles stay. Migration 0179 authors the user's dev Object Editor edits on elvinecity and efarm: 7 spawns placed (five type-1079 pads, one on an efarm teleport source; types 155 and 335 by the city wall), 13 removed and 1 moved, keyed by (map, type, tile); the gameobject 44 footprint is replaced by the edited 77 tiles. The fence placements (display ids 154 and 696) were rejected by the user and left out.
- New world-enter cache resource `map_roster` (30): every map's id and raw internal name (the `loc_map` key), so the client can name a map it only knows by id.

**Changed**
- HB-0795: the DEV test spawn list (`stage/server/dev/test_spawns.json`) is empty; the crossroads training dummy is gone. Creature 101 stays in `hb_world`, so `/spawn training_dummy` still works for tests.
- HB-0796 cache ledger: `cache_ledger_request` 0x00CA (client to server, string locale) and `cache_ledger` 0x00CB (server to client: served locale, u8 count, {u16 resource, u64 FNV-1a 64 hash}) list every cache resource the server serves; both servers answer, the world adds `chat_commands` at the session's own hash. An unknown locale falls back to the default in both the ledger and the sync, so they always agree. Readers refuse over-cap counts, bad or repeated ids and truncation.
- HB-0796 pushes are per locale: `cache_service` returns a per-locale map of updates (structure updates in every list, the default locale always included, localized ones in their own); each world session gets its served locale's list (`client_session::cache_locale`). Self-tests cover the wire, the ledger against the sync bytes, the fallback, two-locale lists and per-session routing.
- `max_cache_resources` comes from the `cache_resource` enum (trailing `id_end`, 30 today) instead of a fixed 32. Cache handshake and batch messages naming more resources than exist are refused on read and throw on send, never silently clipped. The world, login and client resource lists are checked against it at compile time; the client's full list must name every resource exactly once.

### Client

**Added**
- HB-0794: a Statistics tab on Character Info (`statistics_view`): a This session / Lifetime switch (default This session), four summary tiles (time played, experience, gold gained, tiles walked, with per-hour rates derived on the client), a section dropdown (General, Bestiary, Combat, Spells, Items, Economy, Professions, Travel) and a scrolling list. Table rows sort highest first with names from the content cache (`#<id>` when unknown); Bestiary rows get a thin bar.
- HB-0794: `statistics_request` goes out only when the tab is shown or hidden; the latest snapshot is kept in memory only. Time played syncs server to client once per login (anchored on the existing server clock) and advances locally; nothing is sent back.
- `content_cache::map_name_of(map_id)` from the new `map_roster`; Travel rows resolve id -> raw name -> `loc_map`.
- UI kit: `draw_stat_tile` / `stat_tile_height` / `stat_tile_style` in `ui_layout.h`, with its catalogue entry.
- UI kit tab strip (every tabbed dialog): tight label padding (5 px a side, was 12), so Character Info's four tabs fit its frame. When tabs still exceed the width, left / right arrows (kit stepper studs) and the mouse wheel over the tab row slide a viewport of whole tabs, one tab per step, centred between the arrows; an arrow hides at its end, an out-of-view selection scrolls into view, and hidden tabs' unread counts ride on the arrow on their side. Hidden tabs report `visible=false` to the agent bridge; the arrows report as `tab_previous` / `tab_next`.
- HB-0787: a character's profile (`data/profiles/<name>.json`) is written on its first entry, not only at the first spell-slot change.
- HB-0787 phase 2: per-character window layout in the profile (`layout` key): places of the inventory, character sheet, spell book, skills, chat and minimap, which of those were open, and the chat log size. Saved silently, restored at world entry.
- `dialog_manager` reports placements through a sink on open, close and the end of a move or resize (never per frame); fixed windows are remembered too. `dialog_geometry`, `chat_log_width` and `chat_log_height` are removed from client.json (no migration).
- HB-0796: the client reads the cache ledger at login and world entry and fetches, in one sync request, only resources whose file is missing or whose bytes do not hash to its name. Cache files are named `<fnv1a_64 of content>.bin`; the guid names, hand-written `cache_resources` lists and the startup disk load are gone (a failed login-phase request shows character select without presets).
- HB-0796: replacing a cache file deletes the old one unless another resource shares it or a ledger seen this process names it; a sweep after the world ledger removes old guid files and 16-hex files no ledger names, nothing else. An unreadable ledger still sends the entry claim; none within 20 s fails entry; a late ledger is ignored. `content_cache::self_test` (once per process, own folder) covers the check, naming, shared and two-phase files and the sweep.
- HB-0797 / HB-0798: the Helbreath: Silent Gods logo (the ringed art: wordmark over the blue-to-red ring), a new family sheet `sprites/ui/logo/00` in `general.hba` (cropped to its alpha>0 box, Lanczos on premultiplied RGBA, soft alpha kept, to 1350x561: 1350 = 300 logical x 4.5, its width at the largest offered window height 2160, so every window only downscales; frame rect 0,0,1350,561; 300x125 logical in `ui_frame_sizes`) and a `ui_widgets::logo` slot. New kit helper `game_logo_rect` / `draw_game_logo` (`game_logo.h`) places it in output pixels, centred, scaled by window height and drawn through the sharp resampler, so every front-end screen that calls it shows it at the same spot; the main menu and loading screen do.
- HB-0799: new sheet `sprites/objects/05` in `tiles.hba`: 16 single-facing statue frames (Aresien frames 0-7, Eldiniel 8-15; display id = 1281 + frame), the source art scaled whole by 0.90 (Lanczos on premultiplied alpha, alpha cut at 128) so the angled base spans 64-70 px (about 2 tiles), stray specks cleaned, sheet 630x290. Pivots put each base's ground centre on its anchor tile's centre. The user's authored shadows for display ids 1281-1296 (length 0.6, squash 2.8, strength 0.65) are merged into `data/object_shadows.json` in `tiles.hba`; the dev overlay is cleared. Display ids 1046-1280 stay unused (the client maps them to sheet 04, which has 21 frames).
- `sprites/objects/05` frames 16-20 (display ids 1297-1301): five flat ground pads (`working/pad.png`, `pad_2.png`, `big_pad.png` native; `pad_5.png`, `pad_6.png` downscaled to about 233x169, Lanczos on premultiplied alpha, alpha cut 128), alpha-cropped, each pivot putting the image's centre pixel on the anchor tile's centre; frames 16, 19 and 20 then take the user's Object Editor pivot nudges ((-106,-46), (-100,-73), (-99,-76)).
- HB-0802 (DEF_CLAUDE_TESTING): Object Editor Place tab: a virtualised card grid of every object art the client can draw (display id under each card, art fitted nearest-neighbour). A card arms a faded ghost on the tile under the cursor, and a world click makes a client-only dev placement (`dev/object_placements.local.json`, keyed by display id). Dev placements draw, block a seen type's footprint, cast shadows, take part in walk-behind, carry a "Not authored" label and never reach the server (reserved id range; use and strike refuse them). One the server streams at the same tile is marked authored and its dev copy removed. Esc / right-click / Stop disarm (only over the world); Remove last skips authored entries.
- HB-0802: the Place tab has a row for the picked object: Move (ghost follows the cursor, click to set, Esc / right-click cancels), Remove and Revert. On a dev placement they edit its entry; on a server object they write a client-only override to `dev/object_spawn_overrides.local.json` (map, display_id, streamed tile; `removed` or `to_x`/`to_y`), re-applied whenever the object streams in (a moved object stands and blocks at its new tile, a removed one is hidden). An override applies to the first object with that art on that tile only; a file with a repeated key is rejected and left untouched; a moved object keeps its override through a felled re-send. Moved / removed server objects are labelled "not authored", a removed one shows as a faint red ghost while the editor is on. In the editor a click picks whichever object is drawn on top. A failed save keeps its message on the status line. Agent state reports the pick, the move and every override; `pick_move` / `pick_remove` / `pick_revert` are bridge widgets.
- HB-0806 (DEF_CLAUDE_TESTING): the Object Editor Footprint tab edits by display id for every object, server objects included: it writes only `dev/object_display_footprints.local.json` and re-blocks every object of that art live; the placement ghost follows the edited art footprint. The type-keyed `dev/object_footprints.local.json` is no longer written: its entries fold into the display file as their types stream in (a conflict keeps both and warns), and once every entry is resolved and the display file is saved it is renamed to `.folded` (never deleted or overwritten). Audit: 0 of 1111 display ids have types that disagree on footprint.
- HB-0803: ground draw layer for map objects: `data/object_draw_layers.json` in `tiles.hba` (`{"layers":[{"display_id" | "ids":[first,last], "layer":"ground"|"sorted"}]}`, unlisted ids sort) marks display ids "ground"; those draw right after the ground and grass tint, under every character, object and effect, cast no shadow, never occlude, and lose picks to sorted objects. The five pads (1297-1301) are seeded ground. Grass: the art is marked into the depth stamp like a dropped item, so no blade draws over it, cut at the art's edge; only tiles the art fully covers lose their roots, so no tile edge shows. No shader change; Debug frame cost within noise (measured).
- HB-0803 (DEF_CLAUDE_TESTING): the Pivot tab's "Draws on the ground" toggle for the armed or picked display id, live, saved to `dev/object_draw_layers.local.json` in the archive's format.
- Grass spring-back is 1.5x faster: `grass_presses::spring_back_seconds` 0.8 -> 0.53 (user, 2026-10-30); the 0.5 s hold is unchanged.
- HB-0805: tiled flower beds baked into whole objects: 52 frames in the new `tiles.hba` sheet `sprites/objects/06` (display ids 1537-1588; display id N = sheet (N-1)/256, frame (N-1)%256): 19 single 1999 stamps and 33 compounds of overlapping stamps, composited pixel-exact from the `maptiles1` decal pieces, pivots keeping each bed on its original pixels. `data/object_draw_layers.json` flags 1537-1588 ground.
- HB-0802: not-authored dev placements get a display-id footprint (`dev/object_display_footprints.local.json`, `{"version":1,"objects":[{"display_id","tiles":[[dx,dy]],"base"}]}`), which takes precedence over the seen-type fallback for blocking, the ghost and tab outlines and walk-behind; the Footprint tab edits it live on a dev placement ("Art N (not authored)", Revert art), never touching server objects; Clear all empties both footprint files. `object_footprint_overrides` takes a `footprint_key` (gameobject or display), one model for both files (type-keyed on-disk format unchanged). Dev placements carry `dev_placed` and their own walk-behind cache entries. Statue art 1281-1296 is seeded with the plus footprint of types 1063-1078.
- HB-0802: Object Editor Pivot tab: nudges the pivots of the last armed card's display id, else the picked object's, live through the pivot-reload calls; Save writes `dev/object_pivots.local.json`, re-applied at screen entry and after a bridge pivot reload. Agent state reports `pivot.source`.
- HB-0802: UI kit: `row_list` gains columns (`set_columns`, `columns_for`) and `visible_items()` and walks only visible rows; `fit_inside` (`ui_math.h`) is shared by the item icons and the art cards. The campfire ghost draw is a shared helper; the objects sprite-group name is one constant in `screen.h`.
- HB-0800: `sprites/objects/04` frame 1's rect ran 9 rows past its art into frame 8; its height is trimmed to 823 (no pixels lost, every index and pivot unchanged).
- UI kit segmented control: `segment_widths::selected_wide` format, where the selected segment takes the larger share (3 to 2) and the divider slides to the new pick. The Statistics This session / Lifetime switch uses it.
- UI kit thin progress bar: no rim on a bar too thin for rim plus fill, so the fill shows.
- 59 lang keys (`charsheet.tab.statistics`, `statistics.*`) in `general.hba`.

### Tooling

**Added**
- `DEF_CLAUDE_TESTING` bridge command `set_tab_width_cap {width?}` (at least 200 px; omit to lift) and its MCP tool `hb_set_tab_width_cap`, to exercise tab overflow with today's dialogs.
- `src/tools/scripts/statistics_tool.py` (read-only) has three commands:
  - `show <id> [--sessions]`: one character with stat names and per-hour rates;
  - `mart [--out]`: every character rolled up into world totals, per-id usage and per-character rates (the data mart);
  - `verify`: format, kills-by-creature against total kills, and seconds-by-map against seconds played.

**Changed**
- `deploy_assets.py` mirrors `stage/server/data` with `/XD statistics`, so a deploy never copies over or purges the runtime-written statistics.
