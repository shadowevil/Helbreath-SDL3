## Cleanup and bug fixes: bag limit, per-shop buy-back, durability deltas, a unified attack circle and data-driven content

### SQL
- Added: world 0076 is a new baseline that renames `spells.cast_range_tiles` to `area_radius_tiles` in place via `renamed_from`; the CHECK is kept, and no destructive boot is needed (HB-0548).
- Added: world 0077 marks the gold item `item_sub_type` 33 ("gold"), selected by name and type, and states its post-apply content sha256 header (HB-0468).
- Changed: the buy-back table is keyed per shop, and the old shared rows are dropped (HB-0538).

### Server (login/world)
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
- Added: self-tests for the password worker, the cache sync split, unknown creature spells and the shared attack circle.
- Added: `self_test_entry_recall_round_trip` runs preload and world entry twice against a scripted store: each recall rewrites the position row once and the next login is not recalled; plus valid, inactive-map and home-equals-start cases, with the `map_service::self_test_set_active` seam (HB-0483).
- Changed: releases for this branch are client 0.5.4, server 0.4.2 and sql 0.3.1 (alpha).

### Client
- Changed: creature sprites and their shadow casters decode once instead of on every use (HB-0173).
- Changed: the paper-doll slot layout lives in `items.hba` data instead of a code table (HB-0469).
- Changed: NPC portrait slots load from `general.hba` `data/npc_portraits.json` instead of a code table; a slot with no art is dropped with a warning (HB-0541).
- Changed: the shop wallet counts gold through the cached gold item id, guarded against a missing gold row (HB-0468).
- Added: durability delta 0x00AB updates single rows in place (HB-0335).
- Added: action bar buttons show a kit hover tooltip naming what they open (six `world.tooltip.*` lang keys), hidden during a modal, drag or held press (HB-0423).
- Added: a shop purchase plays the item pickup sound once its items arrive, through a pending-purchase queue capped at 8 that drops refused buys (HB-0558).
- Changed: Skills tab placeholders read as real content (HB-0534).

### Project
- Changed: `world_boot_verify.ps1` waits for both servers to serve and hold, so `-Configuration Release` can pass; Release checks the INFO map total instead of Debug-only lines (HB-0140).
- Fixed: `backup.ps1 restore` stamps restored files with the current time so MSBuild recompiles them (HB-0232).
- Changed: hooks round 5 (HB-0373): W2/W3 read shell escapes, continuations, brace expansion, wrappers and nested code, deny untokenizable deletes and writes, deny `..` in absolute delete targets, judge commands over 128 KB from raw text, cap deny messages, and drop a quadratic cost; replay shows no new denies.
- Added: the Item Forge edits `faction_restriction`, and `forge_drift.py` compares it.
- Changed: the review gate: simple fixes (a few lines, one place, obvious intent) need no review.

Summary: Bag limits with equipped items, per-shop buy-back, durability deltas, one shared attack circle, gold and portraits from data, password hashing off the login tick, split cache sync at world entry, action bar tooltips and hardened hooks. (2026-10-14)
