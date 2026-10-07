## Bows and arrows: shoot the Long Bow at anything on screen, one stack per item, and safe mode with a Ctrl override

### SQL

**Added**
- `hb_world.items.ammo_type` (INTEGER NOT NULL DEFAULT 0, `game::ammo_type`): the ammunition a ranged weapon consumes, or the kind an ammunition item is; the schema pass adds it with 0 on every existing row (HB-0375).
- World data migration `0014_long_bow_and_arrow`: Long Bow (id 17, display 202) and Arrow (id 18, display 21, stacks to 1000, sell_price 0 so a stack cannot be sold for gold), with enUS localization (HB-0375).
- World data migration `0015_bow_and_arrow_in_the_blacksmith`: `shop_items` rows putting the Long Bow and Arrow on `tom_smithy` (HB-0375).
- Dev script `stage/server/db/dev/player_grant_bow_and_arrows.sql`: re-runnable grant of a bow and 1000 arrows, merging into a held stack (HB-0375).

**Changed**
- World data migration `0016_arrow_protection_text_with_bows`: the spell and status Arrow Protection descriptions drop "No bow exists in this world yet" and carry an `{arrow_protection_pct}` token the client does not bind yet (HB-0375).
- `stage/server/db/dev/player_test_kit_fixture.sql`: the test kit gains a Long Bow and 1000 arrows, keyed UNIQUE(item_id) for one stack per item (HB-0375).

### Server (login/world)

**Fixed**
- An arrow in flight is wasted when its shooter logs out, so disconnecting can no longer land an unbranded PvP kill.
- An arrow is wasted at impact when either party now stands in a no-damage zone; the click and the impact share one zone check (`damage_allowed_between`).
- An evaded arrow now wakes the creature it was aimed at.
- A self-grant spell is refused at release, before the cost, when its items do not fit whole beside their one stack (`self_grant_need_of` replaces `self_grant_slots_wanted`).
- A sale whose gold credit would pass the purse cap is refused with `inventory_full` before anything changes (`gold_fits`); a gold pickup near the cap takes what fits.

**Added**
- Bow shots: an equipped weapon with an `ammo_type` fires at a creature or player within `combat.ranged.max_range_tiles` (straight line) inside the fixed 12x9 view box, with no wall or line-of-sight check (HB-0375).
- At the click a shot spends one unit of the first matching bag stack, wears the bow, rolls round(bow x falloff) + arrow roll (+ `critical_flat_bonus` on a critical) with Berserk on `{arrow, physical}`, and schedules the impact.
- `m_pending_arrows` lands each shot on the 2 ms resolver poll after the release (`arrow_release_fraction` 0.5 of the swing) plus the flight (7 px/ms, 50 ms floor), applying the target's current armour and `{arrow, physical}` protection, and wastes the arrow if the target died, left the map or logged out.
- New `ranged_impact` message (0x00FD) carries the landed hit and is the death channel for an arrow kill.
- `attack_event` appends `delivery` (`attack_delivery` melee/arrow) and `no_ammo`; a shot without ammo still broadcasts the draw but spends, wears and deals nothing.
- `combat.ranged.min_damage_pct` (50), `max_range_tiles` (15) and `falloff_exponent` (1.5) live keys; `world_rules` appends `ranged_max_range_tiles`, and the item cache row appends `ammo_type`.
- Shared `shared/game/ranged_attack.h`: the ranged-weapon and ammo rules, the 12x9 box, reach, falloff, release and impact-delay functions both sides call.
- `game::may_strike(permission, safe_mode, force_held)` in `relationship.h`, plus `net::pack_attack_modes`, `attack_modes_safe` and `attack_modes_force` (HB-0378).
- `buyback_row_update` persistence op and the `bag_stack_of` helper (HB-0376).
- `DEF_CLAUDE_TESTING` map seams `map_service::self_test_set_damage_allowed` / `self_test_set_nodamage`.
- Self-tests: ranged falloff and reach, ranged shot (shooter gone, target off the map, zone at impact, Arrow Protection, a player target with wear and a PvP brand), the self-grant fit check, a sale near the gold cap, shop purchase quantity, one stack per id across buy, buy-back, pickup and non-stacking items, the Ctrl gate on bow shots, peace with a bow, the attack-mode bits, every `may_strike` cell for a swing and a shot, and safe mode sparing a caster from their own Blizzard.

**Changed**
- A critical with a bow is a critical shot at full bow range; a dash with a bow fires a basic shot.
- A peace-stance attack with a ranged weapon is a melee peace swing at melee reach (`delivery` 0, 0 damage), with no ammo check, arrow, wear or impact.
- Melee damage moved into `roll_swing_damage` and no longer treats a ranged weapon as a melee weapon; `broadcast_attack` and `broadcast_ranged_impact` share one audience rule.
- `attack_request` and `spell_release_request` carry `attack_modes` (bit 0 safe mode, bit 1 Ctrl held) in place of the combined `safe_attack` byte; swings and shots strike a non-hostile target only with safe mode off and Ctrl held, and hostile targets need neither (HB-0378).
- Stacking items keep one bag stack per item id: bag intake takes only the held stack's room and opens at most one stack, while gold stays unlimited (HB-0376).
- Shop purchases are capped at one stack for stacking items and one unit otherwise, then at the bag's room; a full stack is refused with `inventory_full` before any charge.
- Buy-back takes only the stack's room, charges the taken share of the sale, and leaves the remainder in the pool row; ground pickup takes the room and leaves the rest on the ground.

**Removed**
- The `shop.max_buy_quantity` config key, `shop_rates::max_buy_quantity` and `world_rules.shop_max_buy_quantity` (`world_rules` is now 50 bytes).

### Client

**Fixed**
- The bow shot pose returns to idle and counts as a swing for the movement hold, locally and for remote players.
- A critical arrow's static starts at the release and runs along the arrow's path over its flight time; melee criticals are unchanged.
- A bow approach stops at the first tile its target is in reach from and shoots, instead of walking to melee range (HB-0377).
- With a two-handed weapon worn, the character sheet's One-Handed slot shows it, gives its tooltip and unequips it, as in the 1999 layout.
- A critical bow shot's riding static starts on the arrow's own clock (release overshoot carried into both), no longer a frame ahead.
- The local arrow's release pairs with its own predicted draw (`m_predicted_shots`, oldest per target, refused ones expire after 1 s), so a long round trip never times it off the next shot.
- The bridge reports a full-stack shop Buy button as disabled, matching its draw.

**Added**
- Bow shooting (HB-0375): with a ranged weapon in combat stance a click plays `bow_attack` (action 7) at the shared `in_ranged_reach`, locally and for remote players, walking closer when out of reach.
- Arrow in flight: `effects.hba` sprite `sprites/effects/arrow_projectile`, drawn 26 px long from the shooter's chest to the target's mid-body, released at `arrow_release_ms`, and depth-sorted by its ground tile.
- `sprite::draw_resized_rotated`: a sharp (Lanczos) resample to the drawn size, then a NEAREST rotation.
- `ranged_impact` handling: the hit number, flinch, `hit_arrow` sound, evade word and death show at the later of the packet and the drawn arrow landing.
- No-ammo shot plays the animation and shows `world.notice.no_arrows`; nothing flies.
- Bow criticals at full ranged reach, with the critical voice at release.
- `sound_bindings::character_misc`, reading `character_sounds.json` "misc" (the arrow flight sound).
- `lang.json` keys `item.type.ammunition`, `item.subtype.bow`, `item.subtype.arrow` and `world.notice.no_arrows`, with the matching `item_text` cases.
- Scrolling lists draw a gentle black edge scrim toward any edge with more content beyond it (shared `scroll_view`, 14 px, max alpha 96, `ui_colors::scroll_edge_scrim`).
- Journal rows `arrow_released`, `arrow_landed` and `ranged_impact`, plus `arrow` / `no_ammo` on `attack_event`.

**Changed**
- In peace stance a ranged weapon swings `attack_peace` at melee reach (no arrow, ranged reach or no-ammo notice); a melee blow from a bow wielder plays the hand impact sound.
- The attack gate is the shared `may_strike` table for creatures and players, and `attack_request` / `spell_release_request` carry the raw `attack_modes` bits (HB-0378); journal and probe keys become `safe_mode` / `force_held`.
- The shop buy cap is `shop_purchase_max(max_stack)`, limited to the room left in the one bag stack; wares that don't stack show no quantity control, Buy is disabled when the stack is full, and the lists refresh on every inventory update.
- `attack_event` handling split into `resolve_melee_event`, `begin_arrow_shot` and `apply_attack_kill`; reach checks unified in `attack_in_reach`; a bow never dashes.
- Arrow release timing reads only the shooter's own `bow_attack` animation; one `arrow_position` helper feeds the depth sort and the draw, and the drawn height is measured once at load.
- `attack_modes` is packed and decoded through the shared `pack_attack_modes` / `attack_modes_safe` / `attack_modes_force`.

**Removed**
- The client's use of `shop_rates::max_buy_quantity` and `world_rules.shop_max_buy_quantity`.
- The temporary arrow-turn sampler toggle; arrows rotate with nearest sampling.

### Project

**Added**
- Hook W2/W3 now read nested shell code (eval, `sh -c`, pwsh `-Command`/`-EncodedCommand`, iex, `cmd /c`, the wrappers, xargs, and code piped or heredoc'd into a shell). An unreadable eval with a delete on a variable target is denied, and a quote inside a comment no longer hides the next line's delete. New module `hooklib/nested.py`: 1,696 self-test cases, no false positives on a 30,192-call replay (HB-0371, HB-0372, HB-0373).
- `.claude/design/plans/bows_and_arrows.md`: the ranged-weapon plan with the user's 2026-10-06 rulings and the 1999 reference (HB-0375).
- CLAUDE.md rules: every database magic value goes to the wiki, and player-seen text describes features as implemented.
- Wiki batch: 36 developer reference entries (items, shops, spells, statuses, NPCs, combat, ranged, world, localization, progression, runtime) sent to hb-wiki-documentation; HB-0379 tracks the doc-vs-code disagreements it found.

**Changed**
- Combat docs (`combat_design.md`, `combat-ui-and-controls.md`, `combat-identity-and-zones.md`, `agent_bridge_playbook.md`) describe the HB-0378 safe mode and Ctrl table; `test_accounts.py` expects the 10-item kit.

Summary: Bows and arrows end to end (items, `ammo_type`, ranged shots with falloff and delayed impact, `ranged_impact`), one stack per item id across shop, buy-back and pickup, and the `attack_modes` safe-mode / Ctrl gate, across SQL, server, shared, client and docs. (2026-10-06)
