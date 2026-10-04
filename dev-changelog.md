## New fonts, sharper interface art, solid buildings you can walk behind, a usable mailbox, and live server settings

### SQL

**Added**
- `hb_world.items.max_stack` carries `CHECK (max_stack = -1 OR max_stack BETWEEN 1 AND 32767)`: -1 is unlimited (gold), the upper bound is the client cache's int16 (HB-0282).
- `hb_world.gameobjects` is the object-type catalog (unique display_id, category, footprint_reviewed) and placements move to `gameobject_spawns`; baseline 0006 restates all content in the new shape (1,032 types, 50,794 placements) and before_schema 0007 empties the old placements (HB-0321).
- `hb_world.gameobject_use_rules` and `gameobject_dialog`; world data migration 0009 makes the two mailbox types usable from 3 tiles and places a pair at default (132,38)/(136,38) (HB-0326).
- `hb_world.gameobject_footprints(gameobject_id, dx, dy)`, filled by world data migrations 0010-0013 (each a whole-table replace generated from the footprint editor's JSON): 0010 the drafts (4,602 tiles), 0011 the anchor rule for thin props (4,688, HB-0337), 0012 the mailboxes block their tile (4,690), 0013 the user's hand review (117 entries reviewed, 111 types changed, 4,853 tiles over 473 types).
- Every post-baseline data migration states its after-content hash (`-- content sha256:`), and the world data README requires it (HB-0331).

**Changed**
- World model fingerprint is now `18106a970521bced` (was `4eb3e75c35c4f54a`); an existing `hb_world` takes the CHECK as one additive statement on an ordinary boot, with no data migration and no destructive opt-in.
- `extract_world_seed.py` covers the catalog, use-rule and dialog tables, splits the old placement table and gains `--exclude-rows`.

### Server (login/world)

**Fixed**
- A syntax error in `worldserver.json` no longer makes the world run on all defaults: the file is refused with the file and line named.
- A wrong-typed config value no longer throws out of the parsers; it is reported by key and the whole config is refused.
- Unknown config keys now warn in every block, not only `combat`.
- A shop buy, buy-back or pickup no longer mints one row over the item's `max_stack`; `grant_item` fills under-max stacks first and splits the leftover into rows of at most `max_stack`, and pickup now goes through it (HB-0282).
- New bag rows wrap the placement fan every 25 rows (`next_bag_slot`) instead of walking off the chest.
- A bag larger than the inventory snapshot's 256-row bound logs an error naming the character and the rows dropped, instead of clamping silently.
- A config reload refused for a type or range fault now still logs the same file's unknown-key warnings, ahead of the refusal (`config_reloader::poll`; self-test case added, HB-0285).
- Bare-hand damage changes reach connected clients; raising points-per-level or max level can no longer lock a character out (HB-0312); a corpse levelled by a curve change is not healed.

**Added**
- One key table (`world_key_table()` in `src/server/world_config.h/.cpp`, mechanism in `src/shared/util/config.h/.cpp`) holds every key's default, unit, range, reload class and description, and drives validation, the diff log and the generated comments.
- Hot reload of `worldserver.json`: a 2 s time/size poll with a one-poll debounce and content hash, a tick-boundary swap, and one `config: key: old -> new [class]` line per changed key; a bad file is refused whole and the running config kept.
- An untracked `worldserver.local.json` / `loginserver.local.json` override layered over the tracked file (`bin/server/*.local.json` in `.gitignore`).
- `--write-default-config <file>` on both servers writes the commented template.
- A refused config at boot exits with code 78.
- Keys `creatures.attack_min_seconds`, `attack_variance_ms`, `wander_stay_chance`, `sleep_grace_seconds`, `activation_view_percent`, `respawn_jitter_ms`, `players.arrival_grace_seconds`, `combat.durability.weapon_wear_per_hit`, `armor_wear_per_hit`, `combat.death.revive_hp_fraction`, `experience.creature_defense_softness`, `experience.level_up_full_heal`, `chat.rate_period_seconds`, `chat.rate_burst` and `sim_report_seconds`, each seeded with the constant it replaces.
- Global creature factors `creatures.damage_factor` (live), `creatures.health_factor` and `creatures.respawn_rate_factor` (new spawns and new countdowns only), 1.0 being the authored value.
- Creature HP regeneration from the template's `regen_time` / `regen_percent` / `regen_tick`, behind the live switch `creatures.regen_enabled`; summons and corpses never regenerate; damage or a held target restarts the wait and `regen_percent` is a fraction of max HP (user rulings, HB-0283).
- Lowering `combat.stat_caps.per_stat`, `.total` or `experience.max_level` below what a character holds is refused per key on reload.
- `bag_intake_of`, `bag_slots_used`, `row_slots`, `stack_cap` and `self_grant_slots_wanted`: the one slot rule every way into the bag asks, with `bag_tops_up_at` as the single switch for topping up a stack while at or over the limit.
- Partial pickup: what fits is taken and the ground stack keeps its instance id with a reduced quantity (`ground_row_update`, re-streamed as vanish + appear).
- `log_bags_over_limit`: lowering the bag limit is accepted and logs each entered character over it.
- `self_test_bag_slots` (27 checks) and a bag-limit range/reload check in `self_test_world_config`.
- `world_rules` (0x00F8) is sent after `world_enter_response` and after any reload that changes it; `shop.buyback_markup`, `repair_rate` and `max_buy_quantity` keys with shared per-mille maths (`shared/game/shop.h`) (HB-0311).
- World-entry stat enforcement: over cap, under 10 or over-spent resets to all 10s with every earned point unspent, saved, with a `stat enforcement:` warning; never refused.
- The world loads the object catalog at boot and resolves each placement through it (`shared/game/gameobject.h` `gameobject_category`).
- Object interaction: `object_interact_request` / `object_dialog_open` / `object_dialog_close_request` / `object_dialog_end` (0x00F9-0x00FC), gated by Chebyshev range, min level, faction, carried item and a per-player per-object cooldown; notice codes 24 wrong_faction and 25 item_required; an open object window ends on step-away, warp, death, close request or an NPC conversation; cache resource 8 `gameobject_interactions` (HB-0326).
- Placed objects block their footprint tiles: `map_service` sets the runtime-only `map_flags::object_blocked` (0x10) per placement before the region map, through shared ref-counted `apply/remove/clear_object_footprint(s)` (`shared/game/object_footprint.h`); boot refuses a footprint over a teleport source or spawn point; cache resource 7 `object_footprints` is served (HB-0321).
- `gameobject_category_extents` / `gameobject_stream_radius_tiles` with static_asserts and `map_service::objects_streamed_to` (HB-0340).
- Self-tests for the object wire format, use-rule gates, footprints (apply/overlap/remove, blob round trip, boot refusal) and served resources 7 and 8.

**Changed**
- `bin/server/worldserver.json` and `loginserver.json` are generated, `//`-commented, all-defaults files; the dev values moved to `worldserver.local.json`.
- `world_runtime` takes one `world_config`; the tuning constants it replaced are gone from the header.
- The login server validates its config against a key table (all restart class) and refuses a file with no `password_pepper`.
- The 19 client-mirrored keys are logged as needing a restart on reload and are not applied until the client push message exists.
- `ground_items.inventory_item_max` counts slots, not quantity: a stack is one slot up to `max_stack`, worn pieces count, gold takes none; range 1..1800, still live.
- The self-grant spell gate, the impact grant, shop buy and buy-back refuse whole when the grant does not fit in slots.
- The 19 client-mirrored keys reload live (pools, hunger, level table, sky re-derived after the swap, then pushed); a shop-rate change closes open shops; `world_enter_response` drops 11 rule fields; entry clamps hunger and settles levels under the current curve; stat total max is derived as min(80 + ppl x (max_level - 1), 7 x per-stat cap).
- `object_appeared` carries the catalog `gameobject_id` (16 bytes).
- `map_data::is_blocked` includes object footprints (step validation, NPC A*, region maps, spawns, landings), and `load_map` refuses a `.map` carrying the runtime-only bit.
- Map objects stream per category (view half-extent 13 + category art extent + 3: building 37, prop 29, tree 28, decal 16 tiles; was a flat 30, then 35 under HB-0339); an interactive object streams at least to its use range; streaming volume measured down 30-70% on dense maps (HB-0340).

**Removed**
- `default_config()` in both servers, and `unknown_combat_keys` with its `combat`-only warning (the key table supersedes them).
- `bag_item_load` (the quantity sum).
- `combat.stat_caps.total`, `reload_class::deferred` and `spell_beat_step_fallback_ms` (HB-0314).

### Client

**Fixed**
- Map objects cull by their art rect against the world view (+32 px margin) instead of the anchor's radial distance, so large buildings no longer pop in late (HB-0340).
- A character behind a large building's front wall is hidden by it, through a per-tile-column walk-behind depth test (HB-0341).
- The exp-bar label stays inside the window (HB-0304); action cells show their pressed frame while held (HB-0305); closable dialogs start their content below the close housing (HB-0306); a bottom-docked minimap rests on the action bar's real top.
- Esc cancels drop-confirm, quantity, shop-confirm, settings Keep/Revert and resurrection-offer modals; a failed world entry shows a bold Character Select button naming the reason; a password change waits for the server's confirmation; the Keep/Revert countdown cannot fire after an answer (HB-0316).
- Sharp-resampled UI sizes stay cached until their sprite exceeds its 32 MiB budget instead of dropping after 300 idle frames, and the resampler splits its passes across an owned `std::jthread` pool (identical output): first-open dialog frames 37-43 ms -> 23-27 ms in Debug, and the user reports Release smooth (HB-0349).
- The object-shadow contact-hardening blur reads a summed-area table (bit-identical), and `hb_probe` reads the occluder back only when a stamp was drawn that frame (HB-0346).

**Added**
- Font overhaul (HB-0275): faces `fancy` (Black Chancery), `combat` (Niramit Bold, three combat tiers), `overlay_small` (Gulim Latin subset), `digits` (Open Sans Bold) and `general` / `general_bold` (Wine Tahoma), all smooth-rendered and pinned per density; emboldened shadowed draws; the fonts are vendored under `external/fonts/` with their licence texts.
- `sharp_resampler` (Lanczos-3 reduce, nearest whole-number enlarge, Catmull-Rom otherwise) resizes UI art once to its exact on-screen pixels and draws it 1:1 unfiltered; `data/ui_frame_sizes.json` holds per-frame size overrides (HB-0295).
- UI kit: `draw_eight_slice`, `draw_checkbox` (Material Icons glyph, one ink per state), `toggle::set_enabled`, `draw_kit_button` primary/secondary roles with bold primary labels, an overlay OK button and a 5 s Cancel on every waiting popup (HB-0295, HB-0316).
- HD stance button with hover and Alt-critical overlays (HB-0288); minimap coordinates tab (HB-0289, HB-0292); 8-slice gold info-panel trim (HB-0290).
- `world_rules` (0x00F8) handled in any phase; shop rates pushed into the shop dialog; the level-up window bounded by the pushed caps (HB-0311).
- Mailbox interaction: click or walk-to-use within use_range, `mailbox_dialog` with a bold Close, an object hover cursor derived from (action, action_kind) with the new envelope cursor frame 12, and interactive objects drawn 25% brighter under the mouse (HB-0326).
- Object footprints from cache resource 7 are set on `object_appeared` and cleared on vanish or map change, so click-to-move routes around objects (HB-0321).
- Walk-behind: an occluder stamp written only by large objects (137 types) through a column shader, per-type column rows derived from the footprint cache, and a character test shader; shadow casters stay listed while their shadow can reach the view (HB-0341, HB-0340).
- See-through bubble: occluder art fades per pixel in an ellipse around the local player's drawn layers (whole to 32 px, smoothstep feather 48 px, fixed strength 0.6, eased 0.15 s) through a `bubble_fade` shader, triggered by CPU alpha sampling over the body mask; hidden characters inside it draw faintly (HB-0342).
- DEF_CLAUDE_TESTING: the `frame_timing` recorder (19 sections, 13 first-use counters), probe blocks `frame_times`, `walk_behind`, `bubble` and `tile_blocking`, and journal channels `perf.frame` and `render.bubble` plus walk-behind and footprint records.

**Changed**
- general.hba UI sheets repacked with the user's re-authored art (2 px extrusion); the action cells were re-imported as the art was revised (HB-0310); front-end backdrops are resampled sharp instead of LINEAR; the big map is a wide parchment panel.
- Every checkbox draws through `draw_checkbox`, and the kit checkbox glyph is a third smaller.
- Ground items and labels cull by tile against the view plus a 4-tile margin; the object draw distance first grew by 5 tiles (HB-0339), then moved to art-rect culling.
- The stamp targets share one begin/end path and the custom shaders one create/state/bind path.

**Removed**
- The decorative damage-numbers setting, `hud_status_area`, the `world.location` lang key, ui_kit checkbox frames 73-74, the big map feather overlay, the `smooth_backdrops` LINEAR path and the client object render radius.

### Project

**Added**
- `src/tools/scripts/server_config.ps1`, the comment-tolerant, override-aware config reader for the PowerShell tools, with a `-SelfTest`.
- `src/tools/footprint_editor/` (object footprint authoring) and `src/tools/scripts/gen_object_footprints_migration.py` (byte-reproducible footprint migrations with a base-hash check and `--note`) (HB-0321).
- `src/tools/map_footprint_strip/` clears the maps' own blocked bit under object art on tiles blocked at every placement, skipping water, decals, edges and region joins; 39 of 79 stage maps stripped (HB-0321).
- Hooks A1 (sharp scaling) and P1 (popup buttons), log-only.

**Changed**
- `dev_servers.ps1` logs `CONFIG REFUSED` on exit code 78 and exits without restarting the pair.
- `db_schemas.ps1`, `dev_servers.ps1`, `extract_world_seed.py` and `hb_driver` (`common.py` `read_server_config`, `player_db.py`) read the layered, commented config.
- `server-tuning.md`, `environment.md` sect. 3 and `worldserver_config_audit.md` describe the two-file layout, the reload classes and exit 78.
- `decisions/item-systems.md`, `worldserver_config_audit.md` and two dev fixture comments describe the slot rule; `plans/inventory_limit.md` is the HB-0282 plan.
- `world_boot_verify` step 5 checks the newest data migration's content hash from the baseline onward (HB-0331).
- The upstream Niramit OFL text replaces the composed one, and the third-party notices are regenerated (HB-0287).
- `renderer-contract.md` (walk-behind, bubble), `camera-zoom.md`, `plans/object_footprints.md`, `plans/font_overhaul.md` and the UI-kit standard describe the new systems.

Summary: the font overhaul and the HB-0295 UI remaster (sharp resampler, re-authored art, popup buttons), the world config as a validated hot-reloaded key table with pushed client rules, the object catalog with footprints, interactions (mailbox) and per-category streaming, walk-behind and see-through shaders in the client, and frame-time fixes; SQL world data migrations 0006-0013. (2026-10-04)
