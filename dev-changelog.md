## Regen as a share of the pool, an HP pause in combat, one spell request at a time, new class presets, and the 1999 special items

### SQL

**Added**
- hb_world `0206_mana_and_recovery_affixes.sql` (0.4.5-alpha; HB-0846): attributes 10 `mana_converting` (prefix, classes 22 = armor | shield | boots) and 11-13 `health_recovery` / `mana_recovery` / `stamina_recovery` (suffix, classes 22); effects 227-242 (kinds 43-46, on_equip); affixes 105-120 (converting v1-7 = 1-7%, each recovery v1-3 = 7 / 14 / 21%); v2-v3 recovery rows narrowed to armor | shield by the new `affixes.item_classes`, so boots carry v1 only. Names and descriptions in localization; no store entries.
- World model: `item_effects.kind` widened to 1..46, `affix_attributes.item_classes` to 1..31 (old bounds retired); new nullable `affixes.item_classes` (NULL = the attribute's classes, else a non-empty subset).
- hb_world `0204_reset_command.sql` (0.4.5-alpha): GM command `/reset <stat|mastery|profession|level> [--player Name]` (chat command 18), its two parameters and eleven enUS strings (HB-0866).
- hb_gamedata `special_ability_timers` (model only; character_id PK with FK to player.characters ON DELETE CASCADE, `active_until_unix_ms` / `ready_at_unix_ms` BIGINT NOT NULL DEFAULT 0; no row = ready) (HB-0868).
- `ck_item_effects_value_range_by_kind` now requires value >= 1 for kinds 35 and 41 (HB-0867).
- hb_world `0203_special_items.sql` (release 0.4.5-alpha; HB-0856 to HB-0863): the 18 approved 1999 special items (ids 287-304), effects 216-226, creature category 1 `demon` (member creature 37), chat command 17 `abilityready`, and 52 localization rows. Schema model: item_effects kinds 34-42, `creature_category_id` and `cooldown_ms` on effects, `creature_categories` / `creature_category_members`, `items.glow` after `color_id` (DEV booted once with `--reorder-columns`).

**Changed**
- hb_world `0205_agile_one_affix.sql` (0.4.5-alpha; HB-0850): Agile is one affix (5, price multiplier 371); affixes 52-63 and effects 163-174 removed (store entries by cascade; carried copies revert to the base item). Freed ids are not reused.
- hb_world `0202_battlemage_and_support_presets.sql` (HB-0855): the battlemage preset is now str 2 / vit 2 / int 3 / mag 3 and support vit 2 / int 2 / mag 2 / spi 4; the other presets are unchanged. Numbered after the 0201 baseline, so existing and fresh schemas both get the rows.

### Server (login/world)

**Added (HB-0846)**
- Item effect kinds 43-46 (`damage_to_mana`, `health_recovery_percent`, `mana_recovery_percent`, `stamina_recovery_percent`; `item_effect_last` 46) and affix class bit 16 `boots` (sub-type 31; set 31). World and login both read `affixes.item_classes` and refuse a set that is empty or outside the attribute's (`affix_classes_fault`).
- Mana Converting: `apply_health_delta` returns min(worn sum, `combat.damage_to_mana_cap_pct` 13, live) % of a surviving melee / arrow / spell blow's actual HP loss as MP, +1 for a spell hit (own spells included, as 1999).
- Recovery affixes fill `recovery_percent_of`: each HP / MP / SP regen tick x (1 + worn recovery %).
- Self-test `mana recovery` (profile sums, funnel, cap, regen carry, Agile lookup and the seeded prices) plus catalog and class checks; the regen hook test checks the adjusted `base_amount`. World self-test PASSED on fresh verify schemas.

**Fixed**
- `handle_spell_arm` drops an arm request that arrives while an earlier cast is still winding up (armed, not released, before `cast_resolve_seconds` minus the timing tolerance), before `cancel_cast`; no reply is sent (HB-0851). World self-test step 7 of the arm-time-cost test covers it.

**Added**
- Item effects 34-42 (HB-0857 to HB-0863): half-health strike, status on hit, untouchable, attacker weapon break, Blood max-HP cut, day / night damage bonus, creature-category damage percent, melee reach; a startup check refuses bad rows. Melee and arrow apply them in the E.11 order; a shot a full Arrow Protection ward stops counts as refused (no floor, status or break).
- Special ability timeline: request 0x0247 and state 0x0248 (worn -> cooling 1200 s -> ready -> active 60 s -> expired), requests closer than 250 ms dropped, a 1 s sweep, notices 80-84. One ability item worn at a time: a second is refused (notice 83), extras move to the bag at entry or a content reload (notice 84); the starter equip follows the same rule.
- HB-0869: a trailing u8 `ability_aura` (0 none, 1 attack, 2 protect) on `entity_appeared` / `entity_equipment_updated`, sent to viewers and the wearer when a window starts or ends, re-sent to the wearer at login and warp; new state cause 7 `restored` for an entry or reload resend; `items.glow` widened to a glow id 0-255 (`item_glow_id_max`, model CHECK too).
- `items.glow` on the item cache, `worn_glow` appended to `entity_appeared` / `entity_equipment_updated`, creature categories on the creatures cache, effect cache rows 20 -> 26 bytes (`cooldown_ms`, `creature_category_id`).
- GM command `/abilityready [--player Name]` (chat command id 17); it clears both the active window and the cooldown, worn or not (HB-0868).
- The special ability timer belongs to the character and persists in `hb_gamedata.special_ability_timers` (Unix ms): read at entry, written on activation, deleted by `/abilityready`. Equip, swap and entry never start or restart the cooldown, offline time counts, and a stored row is capped to the worn effect's lifetime and cooldown (HB-0868).
- Taking off, swapping, changing or breaking the ability item while its window is active ends the window at once; the cooldown still runs from the original end and re-wearing never revives it, entering with nothing worn included (user ruling 2026-11-04, as 1999; HB-0868).
- A broken worn ability item holds the one-ability slot and its request answers notice 7; boot refuses a kind 35 or 41 effect with value below 1; ticket numbers in comments fixed (Blood HB-0863, day/night HB-0860) (HB-0867).
- GM `/reset <stat|mastery|profession|level> [--player Name]` (chat command 18, HB-0866): one `world_runtime::gm_reset` undoes one kind of progress in one atomic unit and re-sends the matching packets. stat = every stat 10, every earned point unspent; mastery = all 0; profession = all unlearned (an active brew is interrupted); level = level 1, 0 exp and the stat reset.
- Max-pool weight maps (`combat.max_hp`, `max_mp`, `max_sp`, and `hit.dodge`, which shares the term list) accept a flat `base` term added before flooring (default 0); the max_sp default gains `base: 9`, so level 1 with every stat 10 has 22 max SP, as 1999 (HB-0865). `worldserver.json` regenerated.
- World self-tests `self_test_special_items_wire` and `self_test_special_items` (E.1-E.12, S.6); the ranged, GM-mode and affix wire tests take the new row sizes. World self-test PASSED 3899/3899 (with the HB-0865 / 0866 / 0867 / 0868 checks).
- HP regen's countdown freezes for `combat.regen.hp.combat_pause_seconds` (3 s) after dealing or taking damage, damage over time included, then resumes where it stopped (HB-0852). Combat state is set in the two `apply_health_delta` overloads; an id-only source resolves to a player only below `creature_guid_base`, and `other` deliveries (potion, GM heal, debug kill) never count. MP and SP never pause.

**Changed**
- Passive regen is a share of the pool (HB-0853): each tick is a fixed wait (HP 15 s, MP 20 s, SP 8 s) restoring max x (interval / refill time) +/- `tick_variety_percent`, and the refill time moves linearly from `empty_to_full_seconds` at Spirit 10 to `empty_to_full_seconds_max_spirit` at the Spirit cap (HP 220 -> 180 s, MP 200 -> 180 s, SP 120 s flat; variety 15 / 50 / 50). The old interval/amount weight maps are removed.
- The fractional remainder of a tick is carried per pool per session and dropped at max; `recovery_percent_of` is the single entry point for worn recovery bonuses (0 until HB-0846). A `player_on_regen` refusal is not returned to the carry.
- Max HP / MP / SP weights re-tuned: max_hp {level 3, str 2, vit 4}, max_mp {int 0.75, level 3, mag 4, spi 1}, max_sp {agi 0.5, dex 0.15, level 1.5, str 0.5, vit 0.025}.
- The config block is `items { inventory_max, ground { per_tile_max, lifetime_ms, owner_protect_ms } }`, replacing `ground_items.*` (`inventory_item_max` -> `items.inventory_max`, the C++ member too) (HB-0854).
- `bin/server/worldserver.json` regenerated from the new exe; it also gains the HB-0840 keys `attack_swing_floor_ms` and `weapon_poison_tick_ms`, which the tracked file had missed.
- HB-0873, damage as 1999: weapons (melee and the bow's own roll) roll `damage_dice` dice plus a flat part derived from the post-affix range (`game::make_damage_dice_shape` / `roll_damage_dice` in `affix.h`: sides = span / dice + 1, flat = min - dice, any remainder to one die, so the range is unchanged but bell-shaped). Melee is multiplied by `1 + STR * combat.str_damage_per_point` (0.002 = 1999's STR/500, live), replacing `combat.str_damage_bonus_max` and HB-0775's ramp to +100% at the cap. Bare hands roll 1d(STR / `combat.hand.str_per_damage_side` 12), at least `combat.hand.damage_floor` 1, with no STR multiplier, replacing `combat.hand.base_damage.min/max`. Arrows, falloff and the AGI bow bonus are unchanged. `world_rules` fields renamed in place: `str_damage_bonus_per_mille` -> `str_damage_ppm_per_point` (2000), `hand_damage_min/max` -> `hand_damage_floor` / `hand_str_per_damage_side`. New self-test `self_test_damage_dice` (shapes, range, bell shape, hand faces, STR 72 = 1.144); world self-test 3904/3904 (measured).
- World self-tests: `self_test_regen_share_model` (pinned numbers, Spirit blend, variety bounds, recovery multiplier, carry, the authored max-pool weights) and `self_test_regen_combat_pause` (freeze and resume, a fight after a long gap, repeated blows, a dead player, MP/SP unpaused, pause 0) replace the weight-map test.

### Client

**Added**
- Bindable `special_ability` key, default Page Up (Home stays safe mode), sending 0x0247; 0x0248 and notices 80-84 drive a cooldown indicator above the HUD bar built on the new UI-kit piece `draw_cooldown_slot` (`ui_cooldown_slot.*`, `ui-kit/cooldown-slot.md`).
- Worn weapon / armour glow on the world sprite (red / green / blue, a 0..25 triangle pulse, never in the inventory), from `items.glow` for own gear and `worn_glow` for others.
- Melee reach from effect kind 42 in `attack_in_reach`; a swing effect named by an items.json display's `effect` field (display 274 `storm_blade`).
- Tooltip lines for kinds 34-42, an "On activate" lead and the ability cooldown; 13 new lang keys.
- The worn-item feed line follows the state's phase (cooling / ready / active), since the stored timer can enter in any of them (HB-0868).
- HB-0869, the 1999 special-ability aura: attack (kinds 34/35) or protect (36/37) drawn on every wearer as every viewer sees it, own player included. It reuses the energy_ball_4 / energy_ball_5 sheets (1999 effect5 sprites 3/4, pivots now the 1999 values; they were all zero), steps every 100 ms and loops from frame 4 / 3. The light comes from `light` blocks on the effects.json records `special_ability_attack_aura` / `special_ability_protect_aura` through the effect light layer; an invisible or veiled wearer shows neither.
- Sounds as 1999: E35 on activate, E34 on a real equip only (cause `worn`, never `restored`), E30 on ready.
- Worn glows are authored in a new `data/item_glows.json` (items.hba), keyed by glow id: tint, pulse (peak 25, 40 ms step, full level 31) and a `light` block (tint, intensity, follows_pulse, optional `spill {spread 0..64 px, intensity 0..1}`; the shipped glows use spread 18, intensity 0.5). The code constants are gone; an unknown glow id draws nothing and warns once.
- HB-0870: the worn glow's light is the worn piece's own silhouette footprint in the light layer (tint x intensity x pulse fraction), plus the spill: the same footprint re-laid at 3 growing offsets in 8 directions (weights 3:2:1). It replaces the radial point light. `player_renderer` queues each lit piece during the world body pass only (not corpses, once per body on the ripple path, at the unoffset x). `worn_glow_layer` draws the queue through `draw_layer_lights` (spill tier, depth-tested at the foot row). `entity_renderer` gains no-op queue virtuals. `radius` and `height` are retired; they are still parsed, so old JSON loads. An optional `light.weapon_intensity` (1-4, default 1; shipped 1.3) brightens a weapon piece's core light only, so its halo never widens.
- HB-0861: `storm_blade` frame pivots re-authored from the 1999 `Effect11.pak` plus its `dX+70, dY+70` draw offset (they were all zero). The record now matches 1999 effect 81: additive blend, 40 ms frames.
- HB-0872: every tooltip follows the UI scale setting (user rule 2026-11-04). New kit piece `tooltip_style::scope` pushes the UI scale about the cursor; `bind_fonts`, `bind_item_fonts`, `cursor_anchor`, `draw_hint_tooltip` and `render_item_tooltip` take it, so no tooltip can use another factor. The dialog manager opens it for every `render_cursor_overlay(target, ctx, tip)` (9 dialogs); `in_game_screen` opens one around the HUD tooltips (status icons, ability slot, stamina/hunger hint, action-bar hint), which drew at 1:1 before and now use `dialog_font_regular`. The front-end settings screen keeps 1:1 through `scope::front_end_screen()`. The ability tooltip's fixed 0.75 shrink and the `layout_scale` parameter are removed. Measured: the ability and bag tooltips grow 1.5x at UI 150%; text stays sharp.
- HB-0861: new `effect_player::travel_to`. The weapon swing effect starts on the attacker and glides to the target's tile at `glide_pixels_per_second` (250, 1999's 10 px per 40 ms step), then holds there until its frames end. It plays only on combat-stance swings and starts at the swing's `impact_seconds` through `m_pending_swing_effects`, on a miss too, as in 1999.
- Ability indicator: 25% smaller (27 px), a countdown ("19m", then "45s" at 60 s and under), a hover tooltip (name, state, time left, effect line), and the pie veil reversed. `fill_pie_sweep` gains a `pie_direction`, and `draw_cooldown_slot` a countdown.

- Agent bridge `set_staff_tags` / MCP `hb_set_staff_tags {visible}` (HB-0871, `DEF_CLAUDE_TESTING` only): hides the GM / bot tag over characters (`draw_gm_tags`) and the chat-line tag for clean screenshots; default shown, client-local, no wire change. README, smoke test and playbook updated.

- HB-0873: the character sheet's damage range follows the new rules (weapon range x 1 + STR x ppm / 1e6; bare hands floor..max(floor, STR / per_side), no multiplier).

**Fixed**
- HB-0874: tooltips of items with an on-activate ability show "Unique - Equipped: Special Ability (1)" (`item_text::has_activated_ability`, any type effect with the `on_equipped_use` trigger; new lang key `item.tooltip.unique_equipped_ability`). Display only; the server's one-ability-item rule (HB-0857 E.2) is unchanged.
- The ability tooltip's effect line draws in the effect green and its name in the worn copy's colour, as the item tooltip does; `tooltip_style::sections` gains `name_ink` and `desc_ink`, defaulting to the old inks.
- Spamming a spell from a hotkey or the spell book sends one arm request until the first one is wound up: `arm_spell` returns early while `cast_request_in_flight()`, with a 1.5 s answer window (`cast_arm_answer_seconds`) (HB-0851). Measured in game: 15 presses in 0.5 s and 15 book clicks in 0.5 s each sent one `spell_arm_request`.

### Project

**Changed**
- Builds limit their workers to `/m:2 /p:CL_MPCount=6` (user rule 2026-11-04: under 50% of RAM; a bare `/m` lagged the machine). `environment/2.1-build.md`, `verify_servers.py` and `build_release.py` updated; a full Debug solution build peaked at 3.6 GB and 14 `cl.exe` (measured).

**Added**
- Forge "Affix Store" tab (`working/forge/affix_forge/`, `local_forge.py` `--seed-affix-stores`): seeds the affix stores read-only from hb_world, edits roll chances as proposals, shows each entry's exact effective chance under the rarest-first rule, solves roll chances from wanted effective chances, simulates rolls and builds hand-off text. A reseed keeps only user-edited chances.
- `dev_servers.py --reorder-columns` passes `--reorder-columns` to the first start only, like `--allow-destructive-schema`.
- `.claude/design/plans/special_items_contracts.md`: the agreed special-items contract with the PM rulings.
- `.claude/design/plans/special_items_1999.md`: what the 18 approved 1999 special items did, with source lines, and the user's decisions (HB-0856 to HB-0863).

Summary: Percent-of-max regen with an HP combat pause, the spell-arm spam gate on both sides, the items config block, two presets re-authored, the Forge Affix Store tab, and the 18 1999 special items with their abilities, glow and reach; HB-0846 / HB-0850 mana affixes are decided but not built yet. (2026-11-04)
