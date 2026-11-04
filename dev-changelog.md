## Regen as a share of the pool, an HP pause in combat, one spell request at a time, new class presets, and the 1999 special items

### SQL

**Added**
- hb_world `0203_special_items.sql` (release 0.4.5-alpha; HB-0856 to HB-0863): the 18 approved 1999 special items (ids 287-304), effects 216-226, creature category 1 `demon` (member creature 37), chat command 17 `abilityready`, and 52 localization rows. Schema model: item_effects kinds 34-42, `creature_category_id` and `cooldown_ms` on effects, `creature_categories` / `creature_category_members`, `items.glow` after `color_id` (DEV booted once with `--reorder-columns`).

**Changed**
- hb_world `0202_battlemage_and_support_presets.sql` (HB-0855): the battlemage preset is now str 2 / vit 2 / int 3 / mag 3 and support vit 2 / int 2 / mag 2 / spi 4; the other presets are unchanged. Numbered after the 0201 baseline, so existing and fresh schemas both get the rows.

### Server (login/world)

**Fixed**
- `handle_spell_arm` drops an arm request that arrives while an earlier cast is still winding up (armed, not released, before `cast_resolve_seconds` minus the timing tolerance), before `cancel_cast`; no reply is sent (HB-0851). World self-test step 7 of the arm-time-cost test covers it.

**Added**
- Item effects 34-42 (HB-0857 to HB-0863): half-health strike, status on hit, untouchable, attacker weapon break, Blood max-HP cut, day / night damage bonus, creature-category damage percent, melee reach; a startup check refuses bad rows. Melee and arrow apply them in the E.11 order; a shot a full Arrow Protection ward stops counts as refused (no floor, status or break).
- Special ability timeline: request 0x0247 and state 0x0248 (worn -> cooling 1200 s -> ready -> active 60 s -> expired), requests closer than 250 ms dropped, a 1 s sweep, notices 80-84. One ability item worn at a time: a second is refused (notice 83), extras move to the bag at entry or a content reload (notice 84); the starter equip follows the same rule.
- `items.glow` on the item cache, `worn_glow` appended to `entity_appeared` / `entity_equipment_updated`, creature categories on the creatures cache, effect cache rows 20 -> 26 bytes (`cooldown_ms`, `creature_category_id`).
- GM command `/abilityready [--player Name]` (chat command id 17).
- World self-tests `self_test_special_items_wire` and `self_test_special_items` (E.1-E.12, S.6); the ranged, GM-mode and affix wire tests take the new row sizes. World self-test PASSED 3878/3878.
- HP regen's countdown freezes for `combat.regen.hp.combat_pause_seconds` (3 s) after dealing or taking damage, damage over time included, then resumes where it stopped (HB-0852). Combat state is set in the two `apply_health_delta` overloads; an id-only source resolves to a player only below `creature_guid_base`, and `other` deliveries (potion, GM heal, debug kill) never count. MP and SP never pause.

**Changed**
- Passive regen is a share of the pool (HB-0853): each tick is a fixed wait (HP 15 s, MP 20 s, SP 8 s) restoring max x (interval / refill time) +/- `tick_variety_percent`, and the refill time moves linearly from `empty_to_full_seconds` at Spirit 10 to `empty_to_full_seconds_max_spirit` at the Spirit cap (HP 220 -> 180 s, MP 200 -> 180 s, SP 120 s flat; variety 15 / 50 / 50). The old interval/amount weight maps are removed.
- The fractional remainder of a tick is carried per pool per session and dropped at max; `recovery_percent_of` is the single entry point for worn recovery bonuses (0 until HB-0846). A `player_on_regen` refusal is not returned to the carry.
- Max HP / MP / SP weights re-tuned: max_hp {level 3, str 2, vit 4}, max_mp {int 0.75, level 3, mag 4, spi 1}, max_sp {agi 0.5, dex 0.15, level 1.5, str 0.5, vit 0.025}.
- The config block is `items { inventory_max, ground { per_tile_max, lifetime_ms, owner_protect_ms } }`, replacing `ground_items.*` (`inventory_item_max` -> `items.inventory_max`, the C++ member too) (HB-0854).
- `bin/server/worldserver.json` regenerated from the new exe; it also gains the HB-0840 keys `attack_swing_floor_ms` and `weapon_poison_tick_ms`, which the tracked file had missed.
- World self-tests: `self_test_regen_share_model` (pinned numbers, Spirit blend, variety bounds, recovery multiplier, carry, the authored max-pool weights) and `self_test_regen_combat_pause` (freeze and resume, a fight after a long gap, repeated blows, a dead player, MP/SP unpaused, pause 0) replace the weight-map test.

### Client

**Added**
- Bindable `special_ability` key, default Page Up (Home stays safe mode), sending 0x0247; 0x0248 and notices 80-84 drive a cooldown indicator above the HUD bar built on the new UI-kit piece `draw_cooldown_slot` (`ui_cooldown_slot.*`, `ui-kit/cooldown-slot.md`).
- Worn weapon / armour glow on the world sprite (red / green / blue, a 0..25 triangle pulse, never in the inventory), from `items.glow` for own gear and `worn_glow` for others.
- Melee reach from effect kind 42 in `attack_in_reach`; a swing effect named by an items.json display's `effect` field (display 274 `storm_blade`).
- Tooltip lines for kinds 34-42, an "On activate" lead and the ability cooldown; 13 new lang keys.

**Fixed**
- Spamming a spell from a hotkey or the spell book sends one arm request until the first one is wound up: `arm_spell` returns early while `cast_request_in_flight()`, with a 1.5 s answer window (`cast_arm_answer_seconds`) (HB-0851). Measured in game: 15 presses in 0.5 s and 15 book clicks in 0.5 s each sent one `spell_arm_request`.

### Project

**Added**
- Forge "Affix Store" tab (`working/forge/affix_forge/`, `local_forge.py` `--seed-affix-stores`): seeds the affix stores read-only from hb_world, edits roll chances as proposals, shows each entry's exact effective chance under the rarest-first rule, solves roll chances from wanted effective chances, simulates rolls and builds hand-off text. A reseed keeps only user-edited chances.
- `dev_servers.py --reorder-columns` passes `--reorder-columns` to the first start only, like `--allow-destructive-schema`.
- `.claude/design/plans/special_items_contracts.md`: the agreed special-items contract with the PM rulings.
- `.claude/design/plans/special_items_1999.md`: what the 18 approved 1999 special items did, with source lines, and the user's decisions (HB-0856 to HB-0863).

Summary: Percent-of-max regen with an HP combat pause, the spell-arm spam gate on both sides, the items config block, two presets re-authored, the Forge Affix Store tab, and the 18 1999 special items with their abilities, glow and reach; HB-0846 / HB-0850 mana affixes are decided but not built yet. (2026-11-04)
