## Map names: readable internal and display names; maps load by header name (HB-0758)

### Client

**Changed**
- HB-0758: maps load by the internal name in the `.map` header. `world_assets` scans `data/maps` once at startup through the shared `map_repository` (magic and version checked, a duplicate name is fatal), and `map_file_path` is gone. A name with no map logs one warning and leaves the map unready (`in_game_screen::abandon_world_map`), and the character-select prefetch skips quietly.
- HB-0758: `tiles.hba:data/map_environments.json` (36 indoor and 7 dungeon maps), `sounds.hba:data/music.json` (prefixes rewritten; all 80 maps keep their track) and the 47 `minimaps.hba` groups plus their 188 frame manifests use the new internal names. The grass seed is a hash of the name, so every map's grass pattern reshuffles once (accepted).

- HB-0765: click-to-move never refuses. A click on a blocked or unreachable tile walks to the nearest reachable tile (ties go nearer the player, then ring order), and teleports are still never crossed or stepped on unless clicked. Where only a pad would get nearer, the walk stops at the nearest pad-free tile (verdict `teleport_avoided`, replacing `teleport_refused`). `path_plan::refused`, `refuse_move`, the `move_refused` journal event and the `refused` walk outcome are removed, and a Debug `path_planner_self_test()` is added: 19 checks, run with the pre-check on and off, covering a wall, a full tie in ring order, a goal behind a pad, onto a pad, a route around a pad, a start on a pad, a goal outside the map, the player's own tile, standing on the nearest tile, and the verdicts. Measured cause: every wall tile near a door pad was a dead click.
- HB-0764: the Christmas and Carnival shop overlays (`sprites/tiles_christmas/00-01`, `sprites/tiles_carnival/00-01` in `tiles.hba`) take the user's re-authored art, `christmas_shop_new.png` and `carnival_shop.png`: 535 of 537 cells changed in each, 1:1. The layout was measured against the base tiles: floors 410/411/413/412 as TL/TR/BL/BR, the same order as the warehouse. Ids and frames are unchanged.

**Added**
- HB-0759: the tile set gains 3,551 tiles from the 1999 paks (`maptiles1`, `Structures1`, `maptiles5`, `Tile462-473`), ids 40433..43983, appended so no existing id moves; `tiles.hba` gains sheets `tiles2/19..21`, and `tiles2/18` is repacked to the standard 1000-frame grid (its 432 frames unchanged). The reference registry `working/reference/analysis/map_data/tile_registry.json` matches. This lets the archived maps Lost, Asgarde, Qusmarsh and Stadium convert; they are not in the game's map set.

### Server

**Changed**
- HB-0758: `starting_map_name` is `travelerzone`. The faction home towns have their own constants, `aresden_home_map_name` / `elvine_home_map_name` (`aresdencity` / `elvinecity`, in `shared/game/spawn.h`), instead of reusing the faction-name strings as map names; without this, revive and city-hall citizenship would have lost their towns. The self-tests and `stage/server/dev/test_spawns.json` use the new names, and the world self-test passes 3340/3340.

- HB-0767: revive follows the 1999 rule as the user amended it. Aligned players revive in their Hall of Rebirth (`arevivalzone` / `erevivalzone`) at any level; a citizen who dies on the enemy city map (`aresdencity` / `elvinecity`) revives in that city's jail (`ajail` / `ejail`), locked for 180 s; travelers revive at `travelerzone`; Recall still goes to the home city. While locked, pads and Recall are refused with `notice_code::map_locked` (59). The sentence lives in `hb_player.character_jail`, counts down only while online, rides the player save and logout, is restored on login and is deleted on release. `jail_status` (0x0239, `u32 remaining_seconds` + `u8 phase`: 0 locked, 1 releasing) goes to the jailed player only. The jails have no pads, so on expiry the row is deleted, `jail_status{5, releasing}` is sent and 5 s later the player is warped to their home town (the Recall destination); a logout in those 5 s, or a login on a jail map with no live sentence, lands in the home town. Every 5 s a locked player found off their jail map (a GM warp) is returned to it with the time unchanged and the timer re-sent; a GM warp no longer frees a prisoner. A new self-test `revive_jail` covers revive targets, the lock, the release countdown and warp, the return check and `place_entry` placement; the async-preload test now expects 4 reads.

### Client (HB-0767)

**Added**
- The `jail_status` handler: the jailed player's own "Jail m:ss" countdown, drawn above their head with the world-label helpers, resynced per message, ticked locally and hidden at 0, on a map change or when dead. The `map_locked` notice goes to the status feed, `jail_status` is named in the packet journal, and lang keys `world.jail.timer` and `world.notice.map_locked` are added. Phase 1 (releasing) shows `world.jail.release` ("Leaving jail in {0}") in the same place, counting down to the release warp.

### SQL (HB-0767)

**Added**
- `hb_player.character_jail` (`character_id` PK, cascading with the character; `map_id`, a real key to `hb_world.maps` (X25, NO ACTION); `remaining_seconds` >= 0): one row per jailed character, absent when free. It is built from the model in `player_model.cpp`, and `db_migrate_verify.py` passes all 10 steps.

### Tools

**Changed**
- HB-0758: `path_bench`, `grass_timing`, `map_timing` and `load_probe` find maps through `src/tools/common/map_lookup.h` (`find_map_file`, via `map_repository`; a miss exits non-zero, with no `<name>.map` fallback). Their defaults are now `travelerzone` / `afarm`.
- HB-0758: `hbm_file.py` gains `read_header_name` / `index_maps` (magic and version checked, duplicates rejected), used by the water, grass and light painters, the footprint editor (with a `layout_map_id` fallback) and `render_walkability`. Self-tests, `verify_servers.py`, `world_boot_verify.py` and `painted_tiles.json` provenance use the new names.

### Maps

**Changed**
- HB-0758: all 58 `.map` files are renamed to `<new_name>.map`, with the header name rewritten; only the 32 name bytes changed.

**Added**
- `stage/shared/maps/{aremidl,aremidr,elvmidl,elvmidr}.map` (HB-0760): converted from the archived 2.02 `.amd` through the tile registry (scratch converter, verified tile-for-tile against maze, middled1n and icebound); the 1999 blocking under their 180 objects is stripped per placement (79 tiles, `map_footprint_strip.py --per-placement`).

### SQL

**Added**
- `0153_mid_maps.sql` (HB-0760): maps aremidl, aremidr, elvmidl, elvmidr (official 2.02 roads; 2.03 server configs) become the roads between each town's two Middle Land exits and the Middle Land: rows, enUS names ("Aresden West Road" etc.), spawn points, creature limits (100, the curve C floor), the roads' own pads (24/32/32/32 tiles), and 180 object spawns from the 1999 `.amd` object layers. No creature spawns yet.

**Changed**
- `0155_map_renames.sql` (HB-0758): all 80 maps get readable internal names and enUS display names (user's table, 2026-10-28). It renames `maps.internal_name` (joined by name) and the `map.<name>.name` localization keys for every locale, and sets the enUS text. It was tested twice on a throwaway schema and is idempotent. `dev/player_chat_faction_fixture.sql` uses the new names.
- 0153 reroutes the eight direct town <-> Middle Land pads through the matching road; arrivals in the towns and the Middle Land are unchanged.
- `0154_middle_dungeon_farm_links.sql` (HB-0760): the Middleland Dungeon (`middled1n`) links the two farms, as in the 3.82 configs: Elvine Farm gains its 5 entrance pads (138-140, 205-207), and the dungeon's exits lead to Elvine Farm (133,205) and Aresden Farm (75,68) instead of the towns.

**Removed**
- `0152_retire_duplicate_fightzones.sql`: fightzone2, 3 and 9 (duplicates of fightzone1, user ruling 2026-10-28: one arena layout is enough) are removed with their name, creature-limit and spawn-point rows; `hb_gamedata.sky_state` rows go by cascade. 76 maps remain.
