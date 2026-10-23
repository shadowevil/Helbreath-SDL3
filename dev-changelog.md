## Fishing arrives as a new profession, with a bobber you strike at the right moment

### SQL

**Added**
- `hb_world` data migration 0131_fishing_profession adds `professions` row 3 `fishing` (kind 2, skill_max 100), its lang key `profession.fishing.name`, `items.profession_id = 3` for item 13 `fishing_pole`, and `npc_offerings` 4111 (kind 9 trainer, creature 53, profession 3); 0132 is its hash line.
- 0133_fishing_pole_in_shop adds `shop_items` 372 (shop 1, item 13, 100 gold), with 0134 as its hash lines.

### Server (login/world)

**Added**
- New `world_runtime_fishing.cpp` and `fishing_rules.h`: an authoritative per-session `fishing_job` stepped on the 20 Hz tick. It validates the cast, rolls the hidden fish from drop table 8 at cast time, climbs the 1999-style catch chance per 500 ms tick, plays nibbles and the real pull, opens a mastery-scaled strike window with a 0.25 s latency allowance, lands the catch through the shared `grant_item` path, wears the rod one durability per catch, and grants fishing mastery.
- Five new wire messages, 0x0230-0x0234: `fishing_cast_request` (u64 rod guid, i16 world px x/y), `fishing_strike_request` (u16 event_seq), `fishing_cancel_request`, `fishing_state` (S->owner, immediate) and `fishing_bobbers` (S->viewers, bundled per tick, split at 255). They are declared with explicit ids before the gated `agent_flags` block, so Debug and Release ids match.
- Notice codes 56 `fishing_not_water`, 57 `fishing_out_of_range` (outside the `attack_reach_tiles` circle) and 58 `fishing_bag_full` (a roll-independent `catch_table_fits_bag` check). A refused cast sends the notice alone, reusing 49, 48 and 7.
- Lines are interrupted by moving, a real hit, a swing, a cast, death, a warp, the rod leaving the bag or a recast (`world_runtime_movement/combat/casting/death/sessions.cpp`).
- Casts are dropped silently by a 0.5 s flood guard that starts on every attempt, and by `fishing_busy` (a station lock, an object window or an NPC conversation), which is also checked in `step_fishing` and at the strike.
- `event_seq` is session-wide and never 0. It wraps 65535 -> 1, and `fishing_seq_issued` (window 0x8000) drops strikes on seqs never issued.
- Viewers get a bobber for a line already out when its owner appears (`note_bobber_on_appear`, `world_runtime_streaming.cpp`).
- `world_runtime_self_test_fishing.cpp` covers the cast, the refusals, the seq wrap, busy, the interrupts, the catch, wear, mastery, and five consecutive catches taking distinct guids, each in its own atomic unit; the world self-test is 3158/3158.

### Client

**Added**
- `in_game_screen_fishing.cpp` drives the client side of the loop:
  - Using the rod arms a cast mode that ignores land clicks; Esc or right-click exits.
  - A water click within range casts; the client refuses an aim out of range or too close to the bank itself.
  - Striking is a click on the bobber or the new rebindable Space action in a Professions section of the keybindings.
  - The rod disarms when a station, object window, NPC conversation or shop opens, or when the rod leaves the bag.
  - Every feedback line goes to the status feed from 16 new `lang.json` keys in `general.hba`.
- `fishing_bobber.{h,cpp}` draws the 15x22 bobber (new `tiles.hba` entry `sprites/fishing/bobber`, pivot 0,0) after the water pass and under sprites, with the part below the waterline at 0.22 alpha through a per-frame clip; it also handles the dips and the full pull under, and draws viewer bobbers from `fishing_bobbers`.
- A label above your own bobber reads "Esc to cancel", then "Click to catch" during the pull; it is cached and rebuilt only when its text, state or scale changes.
- `water_fish` lures a nearby visible ambient fish to the bobber, as cosmetics only.
- Debug-only bridge support behind `DEF_CLAUDE_TESTING`: `hb_get_state.fishing` (the line, the seq and `viewers[].under`), fishing journal events, and `hb_fishing_auto_strike`.

- 1999 fishing sounds through `event_sounds.json` names:
  - the strike plays `button_click` (E14);
  - a catch plays `success` (E23), `fishing_success` (E17) and the cheer by sex (C21/C22);
  - a loss plays `failure` (E24);
  - a new `fishing_cast_splash` (`sounds.hba` `spell/fishing_cast_splash.ogg`) is a positional one-shot when a bobber lands, for the owner and for viewers.
- One shared `play_profession_result` (`in_game_screen_audio.cpp`) plays the 1999 item-upgrade result for menu-type professions: E23 plus the cheer, or E24. Cooking's succeeded/failed use it, and fishing's catch/loss share it; mining does not.
- A seamless `cooking_loop` (`sounds.hba` `interface/cooking_loop.ogg`) plays while a cook runs. `hold_cooking_loop` owns it and stops it on finish, cancel, window close, death, warp and disconnect.
- Campfires (gameobject 1038) carry a positional `ambient_campfire_crackle` loop on the ambiance channel. It is bound in the new `sounds.hba` `data/object_sounds.json` and driven per frame by `update_object_loops` within hearing reach; it stops on burn-out, removal, warp and disconnect.
- Learning a profession plays `mastery_gain` (`handle_profession_learn_result`).
- Rain on water (HB-0727): `rain_at` in `water_shader.h` is a hashed drop field (splash, crown, ring and dip, with a slight bend of the ripple).
  - Rings shrink to fit near the shore and draw on water only.
  - The field follows `weather_system::rain01()` through `water_pass.rain`/`rain_time` (packed into `fish.y`/`fish.z`).
  - It is absent when the water shader is off.
  - Measured on Debug: frame p50 3.03 -> 3.72 ms in heavy rain, mostly the existing rain streaks; `render_map` 0.919 -> 0.926 ms.

**Changed**
- Armed fishing uses the item-target reticle (`cursor_frame_select_item`), as dye and placement do (`in_game_screen_interaction.cpp`).
- `client_config.cpp`, `client_logistics.cpp` and `object_shadows.cpp` write authored JSON through `hb::shared::config::dump_authored_json`, in binary (tabs, LF).
- 26 JSON entries in effects, entities, general, items, sounds and tiles `.hba` were re-indented to tabs by bracket depth, with comments kept, no empty lines and LF; the data is parse-identical. `items.json` was double-spaced CRLF.
- The tap-marker ring is lifted into `ground_ring.{h,cpp}`, and the ground-item label plate into `world_label.{h,cpp}`, so the bobber can reuse both; the existing visuals are unchanged.
- `is_fishing_rod` is one shared helper in `item_use_state.h`.

**Fixed**
- `fishing_bobbers` buffers and replays with the AOI across a warp.
- A lost connection drops the line, the bobbers and any held notice without sending a cancel.
- `update_fishing` runs from `update()`, no longer from the render pass.
- Escape while typing goes to chat.
- An interrupted notice is held 0.25 s and dropped on death.
- Only server refusals clear the recast quiet window, so a replace shows no stray "line reeled in" and a real interruption is never hidden.

### Project

**Changed**
- `hb::shared::config::json_indent_spaces` is replaced by `json_indent_width`/`json_indent_char` and `dump_authored_json()` (`shared/util/config.h`). Every C++ authored-JSON writer (config defaults, the commented config template, `entity_registry`, `script_state`, `script_settings`) writes tabs in binary (LF), and the config self-test asserts it; the world self-test passes 3159/3159.
- Python JSON file writers use `indent="\t"` and `newline="\n"`: `hb_driver` `client_files`/`common`, `test_accounts`, `npc_builder` bake/serve/tint_drafts, `bake_fish`, `item_atlas_editor`, `verify_servers` and `frame_namer`.
- `bin/server/worldserver.json` is regenerated (the tracked copy was stale) and `loginserver.json` re-indented; both now use tabs.
- New binding rules in `CLAUDE.md`: the authored-JSON format, the item-target cursor for targeted items, and git as the backup for clean tracked files.

**Added**
- `agent_mcp.py` gains `hb_fishing_auto_strike`; README and `smoke_test.py` are updated.
- `ui-kit.md` and `ui-kit/layout-pieces.md` list `ground_ring` and `world_label`.

Summary: Adds fishing as profession 3 end to end: world data migrations 0131-0134, the server fishing loop with protocol 0x0230-0x0234 and its self-tests, and the client cast mode, bobber, label, strike key and viewer bobbers, plus Debug-only bridge tooling. (2026-10-22)
