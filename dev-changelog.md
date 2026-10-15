## Cleanup and bug fixes: bag limit, per-shop buy-back, durability deltas, a unified attack circle and data-driven content

### SQL
- Added: world 0093 adds 15 1999 dyes plus Dye (Clear) as items 116-131 (consumable 3/3, sold at `marta_shop` for 100), item effects 51-66 of the new kind 11 `dye_item`, and the 1999 armour colours as `appearance_colors` usage 6 ids 7-21 (Add/Subtract); 0094 gives each dye potion a luminance tint, usage 6 ids 22-36 (HB-0597).
- Changed: `items.recolor` is renamed `is_dyable` in place (`renamed_from`), restated by baseline 0092; `is_dyable` is 1 on every wearable except hero gear, the Santa Costume, necklaces and rings (HB-0597).
- Added: `hb_gamedata` `ground_items.color_id` and `buyback_history.color_id` keep a dyed copy's colour through a drop or a sale (HB-0603).
- Added: world 0091 adds the GM commands `createitem` (`chat_commands` 4) and `removeitem` (5) with their parameters and strings; `chat_command_parameters.value_kind` allows 10 `held_item_ref`, and `chat_command_log_items` gains `direction` (0 created, 1 removed) (HB-0593).
- Added: world 0088 adds `action_timings` (player and creature-default frame period, frames per direction, loop flag) and `hair_styles`, seeded with the former code constants; 0089's header records that 0088's stated content hash was wrong (HB-0544, HB-0594).
- Removed: world 0090 retires creatures `black_bear` (106) and `dire_wolf` (109) and their names (HB-0598); 0087/0089 and player 0004 add and then retire a temporary test sword, so no item content changes net (HB-0589, HB-0592).
- Added: world 0085 adds creatures 106-109 (`black_bear`, `black_cat`, `black_widow_spider`, `dire_wolf`, display 84-87), each a copy of its 1999 tier creature (hellhound, cat, skeleton, hellhound), with no spawn rows (HB-0586), and the GM `/spawn` command as `chat_commands` id 3 with its parameters and strings (HB-0587).
- Changed: world 0086 sets every shop's `buy_rate` to 500, 1999's half sell-back (HB-0588).
- Changed: world 0084 sets every older item with a 1999 namesake (ids 2-70) to its 1999 value, dice, defense and durability (lowest variant), prices the Wizard Hat and Cap from the 1999 shop list, and reprices every gold listing to its item's value; hero gear keeps its 25 kill tokens (HB-0585).
- Added: world 0084 gives the wand line its 1999 MS number as `mana_save` (new `item_effects` 49 and 50), with new items 112-114 (Advanced Magic Wand MS20/MS30, Magic Wand MS10) at `gandalf_wizard_goods`; item 96 becomes a +20% upgrade of item 95 (HB-0585).
- Added: world 0083 seeds the 42 Item Forge draft items (ids 69, 71-111) with their 1999 Item.cfg price, lifespan, dice damage (min X+Z, max X*Y+Z) and defense, their enUS names, and 35 gold listings mapped from the 1999 shops to `tom_smithy`, `marta_shop` and `gandalf_wizard_goods`; the five new bows fire arrows (`ammo_sub_type` 11) (HB-0584).
- Removed: world 0081 deletes the Training Dummy's `creature_spawns` row, which moves to the DEV test spawns file (HB-0582); 0080-0082 also add and then remove two test creatures, so no creature content changes net (HB-0583).
- Removed: world 0081 deletes every placed mailbox (`gameobject_spawns` whose type has `dialog_id` 1); the mailbox types, dialogs and footprints stay (HB-0581).
- Changed: the world data README lists 0077 through 0083.
- Added: world 0076 is a new baseline that renames `spells.cast_range_tiles` to `area_radius_tiles` in place via `renamed_from`; the CHECK is kept, and no destructive boot is needed (HB-0548).
- Added: world 0077 marks the gold item `item_sub_type` 33 ("gold"), selected by name and type, and states its post-apply content sha256 header (HB-0468).
- Changed: the buy-back table is keyed per shop, and the old shared rows are dropped (HB-0538).

### Server (login/world)
- Added: `use_item_on_item_request` (0x0209) dyes an owned, dyeable bag or worn item: colour write and dye spend in one atomic unit, worn pieces broadcast, same-colour and other refusals free (notice codes 43-46); a plain use of a dye is ignored; boot refuses a dye effect that is not 0 or an item colour (HB-0597).
- Added: `player_items.color_id` loads and travels as a trailing u16 on `inventory_item` (29 -> 31 bytes), worn pieces broadcast the copy's colour, `item_cache_row` carries `is_dyable`, and the colour survives drop/pickup and sale/buy-back (HB-0597, HB-0603).
- Added: GM `/createitem <item> [amount] [player] [force]` grants to an online player within the bag limit (force: up to 1.5x), and `/removeitem <player> <item> [amount]` takes bag and worn rows lowest guid first; `chat_value_query` (0x0207) / `chat_value_options` (0x0208) feed the GM's dropdown with a player's held items, role-gated and rate-limited; audit rows record a direction (HB-0593).
- Added: cache resource `animation` (23), served at boot by world and login, carries the player and creature action timings and the hair style count from `hb_world`; both servers refuse to boot without a valid table, and a restart retunes it (HB-0544).
- Fixed: stance changes are accepted while staggered or mid-swing, a request inside the 0.25 s flood interval is held and applied instead of dropped, and a stale attack can no longer override an explicit stance change (HB-0591).
- Fixed: shop self-tests price sales through the live `sale_offer` (HB-0596).
- Added: GM `/spawn <creature> <amount> [modifiers]` places up to 50 real creatures near the GM that never respawn or save, keeping 10% of the map's creature room free; modifiers roll only when asked (HB-0587).
- Added: `shop_sell_offers` (0x0206) pushes the open shop's exact per-unit offer for every bag item; one shared `shop_sale_unit_offer` prices both the offer and the sale: value x `buy_rate`, x remaining durability for gear, /2 on goods for travelers, then city tax; 0-durability gear is refused, and shops accept any `buy_rate` 0-1000 (HB-0588).
- Added: a test spawns file (`stage/server/dev/test_spawns.json` -> `bin/server/dev`, JSON with comments) places the training dummy by creature and map name, with a per-spawn wander override. It loads only in Debug builds (`DEF_CLAUDE_TESTING`) on the DEV channel, so Release, TEST, PROD and the demo never read it (HB-0582).
- Changed: the creatures reload fingerprint includes the test spawns file, and a creatures reload retires the live test-spawn creatures so they respawn from the new entries (HB-0582).
- Fixed: retiring a living creature (a reload's test-spawn swap, or the clear-creatures world control) frees its spawn's slot, so the spawn refills after its delay (HB-0582).
- Added: world self-test `self_test_test_spawns` covers bad entries, the wander override, reload on a file edit, and respawn after a swap (HB-0582).
- Changed: the bag limit is the config `inventory_item_max`; equipped items count toward it, currency takes no slot, and existing bags may hold up to 1.5x the limit (clamped 200..1694) but cannot pick up more (HB-0282).
- Changed: buy-back keeps a configurable number of sales per player per shop, and the oldest sale drops off (HB-0537, HB-0538).
- Fixed: a shop buy whose later currency charge fails no longer leaves gold charged (HB-0531).
- Changed: the currency item is found from data (`item_sub_type` 33) through `item_service::gold_item_id()`; the world refuses to boot unless exactly one gold row exists (HB-0468).
- Added: durability changes send a per-row delta, message 0x00AB, batched per player per tick, instead of resending the whole inventory on every wear tick (HB-0335).
- Changed: creature and player attacks share one 15-tile circle; creature spell bands use the circle's whole-tile gap, swing bands stay Chebyshev, and `max_cast_tiles` derives from `attack_reach_tiles` (HB-0415).
- Fixed: `attack_band` returns an unholdable band for an unknown spell id instead of dereferencing null (HB-0415).
- Removed: the unused creature crit columns' loading (HB-0383).
- Changed: a character whose saved position is invalid logs in at its home town or beginner zone instead of being refused, and the position row is rewritten (`position_row_overwrite` upsert) (HB-0483).
- Changed: login PBKDF2 verify and hash run on a `password_worker` thread with a bounded queue of 16; requests park per session and finish on the tick, replies keep request order, a full queue or a failed job answers `server_error`, and worker answers are kept per session (HB-0138).
- Added: a COMMIT slower than 1 s logs a warning in every build (HB-0270).
- Fixed: `cache_sync_response` is split into parts under the 48 KiB payload cap, so a client with no cache no longer has its ~75 KB answer dropped at world entry; a single resource over the cap is logged by id (HB-0555).
- Changed: the world server logs every local config override, with secrets redacted.
- Fixed: a buy-back costs exactly the sale price; a sale pays the shown price x quantity and the town treasury takes the remainder via `deposit_town_gold`; `shop_service::load` refuses any `buy_rate` other than 1000, and the `shop.buyback_markup` config key is removed (HB-0564).
- Fixed: a shop's faction restriction is checked on buy, sell, buy-back, buy-back list and repair, not only at open, through one `shop_access_allowed` helper (HB-0532).
- Fixed: `shop_service` refuses to boot on a `shop_item_costs` amount outside the int range at either end (HB-0533).
- Changed: `wake_creatures_near` reads the tile index (`tile_index::for_each_within`) instead of walking the map roster, in roster order so wake rolls are unchanged; a self-test compares it with the old scan on a crowd of sleepers (HB-0269).
- Added: the status cache row carries a trailing u16 `arrow_protection_pct` from the arrow damage-type modifier; the status blob reader rejects a blob it does not consume exactly (HB-0380).
- Added: self-tests for the password worker, the cache sync split, unknown creature spells and the shared attack circle.
- Added: `self_test_entry_recall_round_trip` runs preload and world entry twice against a scripted store: each recall rewrites the position row once and the next login is not recalled; plus valid, inactive-map and home-equals-start cases, with the `map_service::self_test_set_active` seam (HB-0483).
- Changed: releases for this branch are client 0.5.4, server 0.4.2 and sql 0.3.1 (alpha).

### Client
- Added: dye target mode: using a dye arms 1999's item-select reticle (cursor frame 10, centre-anchored) and a prompt; a click on the front bag or paper-doll item sends the dye, Esc or right-click cancels, modals and other windows take priority, and death or a map change cancels; tooltips show the dye's colour (HB-0597).
- Changed: bag icons and drag images draw each copy's own colour (HB-0597).
- Added: the command palette lists a player's held items for `held_item_ref` parameters via `chat_value_query`, with loading / not online / denied rows that cannot be picked; a failed command fills its reason's arguments (HB-0593).
- Changed: the hair style count and animation timings come from the `animation` cache resource, with the old constants as defaults until it arrives (HB-0544).
- Fixed: Tab flips from the last requested stance while it is in flight and settles on the server's answer; holding Tab no longer repeats (HB-0591).
- Fixed: Falchion and the Frostmourne test sword were missing from the heavy swing-sound list (HB-0590).
- Changed: the entity registry accepts gaps in display ids (HB-0598).
- Added: two creature sheet sets (`black_cat`, `black_widow_spider`) in `entities.hba` as display 85-86 (HB-0586); `black_bear` (84) and `dire_wolf` (87) were added and later removed (HB-0598).
- Changed: a bag item's tooltip and the Sell confirm show the open shop's exact offer, with no price when no shop is open; shop stock and buy-back tooltips show the buy price (HB-0588).
- Changed: creature sprites and their shadow casters decode once instead of on every use (HB-0173).
- Changed: the paper-doll slot layout lives in `items.hba` data instead of a code table (HB-0469).
- Changed: NPC portrait slots load from `general.hba` `data/npc_portraits.json` instead of a code table; a slot with no art is dropped with a warning (HB-0541).
- Changed: the shop wallet counts gold through the cached gold item id, guarded against a missing gold row (HB-0468).
- Added: durability delta 0x00AB updates single rows in place (HB-0335).
- Added: action bar buttons show a kit hover tooltip naming what they open (six `world.tooltip.*` lang keys), hidden during a modal, drag or held press (HB-0423).
- Added: a shop purchase plays the item pickup sound once its items arrive, through a pending-purchase queue capped at 8 that drops refused buys (HB-0558).
- Fixed: double-clicking a bag item with a shop open sells it through the shop's drop path (confirm, quantity picker, refusals) instead of equipping or using it (HB-0566).
- Added: the Arrow Protection tooltip binds `{arrow_protection_pct}` (HB-0380).
- Fixed: shop repair takes max durability from the item instance; `default_max_durability` is removed (HB-0543).
- Changed: cape, weapon and bow depth by facing and the equip layer ranks load from `entities.hba` `data/player_layers.json`; a hair sheet size mismatch warns at load (HB-0544).
- Changed: pinned fonts bake on first draw or measure and a scale change only marks them for rebake; corrupt face data stays fatal at load, a failed bake draws nothing (HB-0387).
- Added: a data-driven particle emitter system (`particle_emitter.h/.cpp`, `effects.hba` `data/particle_emitters.json`, integer ids); pet sparks are its first emitters (HB-0449).
- Changed: safe attack mode toggles on Home or right-click on the combat button instead of Ctrl+A, and its refusal notice no longer names a key (HB-0426).
- Added: entities with the berserk status show a 'Berserked' nameplate line (HB-0433).
- Changed: Skills tab placeholders read as real content (HB-0534).

### Project
- Changed: the Item Forge offers every game colour, the `is_dyable` field and effect kind 11, and lists the 16 dyes; `forge_drift.py` compares `is_dyable` (HB-0597).
- Changed: `extract_world_seed.py` orders `action_timings` and `hair_styles` (HB-0544).
- Changed: `world_boot_verify.ps1` waits for both servers to serve and hold, so `-Configuration Release` can pass; Release checks the INFO map total instead of Debug-only lines (HB-0140).
- Fixed: `backup.ps1 restore` stamps restored files with the current time so MSBuild recompiles them (HB-0232).
- Changed: hooks round 5 (HB-0373): W2/W3 read shell escapes, continuations, brace expansion, wrappers and nested code, deny untokenizable deletes and writes, deny `..` in absolute delete targets, judge commands over 128 KB from raw text, cap deny messages, and drop a quadratic cost; replay shows no new denies.
- Added: the Item Forge edits `faction_restriction`, and `forge_drift.py` compares it.
- Added: hook rules WK1 (database magic values) and PT1 (player text) installed log-only (HB-0381).
- Added: `embed_shaders.py` regenerates the light shader strings and DXIL/SPIR-V arrays from `src/client/shaders/*.hlsl`, with pinned dxc versions and a `--check` mode (HB-0343).
- Added: the NPC builder authors draft item tints with a live preview and exports them as a migration proposal (HB-0567).
- Changed: the review gate: simple fixes (a few lines, one place, obvious intent) need no review.

Summary: Bag limits with equipped items, per-shop buy-back, durability deltas, one shared attack circle, gold, portraits and animation timings from data, 1999 item values and half sell-back, dyes, GM item and spawn commands, always-on stance switching, password hashing off the login tick, split cache sync at world entry, action bar tooltips and hardened hooks. (2026-10-15)
