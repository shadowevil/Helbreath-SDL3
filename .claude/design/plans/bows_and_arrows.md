# bows and arrows - the ranged weapon plan

**Status: built on `dev-10-bows-and-arrows` (HB-0375..0378), hand-tested by the user 2026-10-06.** Items, shooting,
delayed impact, peace-stance swings, one stack per item and the safe-mode / Ctrl gate all shipped. Rulings are quoted
with their dates.

## Contents

- [1. Built: the items](#1-built-the-items)
- [2. Ruled: range and damage falloff](#2-ruled-range-and-damage-falloff)
- [3. Ruled: how a shot works](#3-ruled-how-a-shot-works-user-2026-10-06)
- [4. What exists to build on](#4-what-exists-to-build-on)
- [5. What the 1999 original did](#5-what-the-1999-original-did)

## 1. Built: the items

User, 2026-10-06: create "Long Bow" (display_id 202) and "Arrow" (display_id 21); "we will need a new column in items
called ammo_type and the arrows will have a max stack of 1000".

- Enums in `src/shared/game/item.h`: `item_type::ammunition = 7`, `item_sub_type::bow = 10`, `arrow = 11`, and
  `ammo_type { none = 0, arrow = 1 }`.
- `items.ammo_type` has one meaning per kind of item. On a ranged weapon it is the ammunition the weapon consumes;
  on an ammunition item it is the kind it is (user confirmed, 2026-10-06). The server loads it
  (`item_definition::ammo_type`) and the item cache row carries it; `shared/game/ranged_attack.h` reads it.
- World data migration `0014_long_bow_and_arrow` adds the two items:
  - id 17 `long_bow`: two-handed wood weapon, 1-7 damage, durability 800, buys for 200 and sells for 100.
  - id 18 `arrow`: wood ammunition, 1-4 damage, stacks to 1000, buys for 1, sells for 0 (a full stack must not sell
    for 100,000 gold).
- The values come from the 1999 `Item.cfg` items 76 and 77.
- The client labels "Ammunition", "Bow" and "Arrow" in `lang.json`.
- Both are sold at the blacksmith (`tom_smithy`, world data migration 0015).

## 2. Ruled: range and damage falloff

User, 2026-10-06:

- "Whole screen range"
- "max distance is visible tile width based on 800x600 camera view"
- "Ideally at full draw the arrow would do more damage the moment it left the bow so a single tile theoretically
  gets the full impact with no depletion of the velocity. But further out the velocity slows down and we rely more
  on the sharpness of the arrow head to inflict piercing damage."
- "a single value which is a min damage % which is the farthest tile away from the shot-from-tile ... for each tile
  it traverses the damage gradually drops off in a curve downward to the min damage %"
- "15 tiles out would be 50% damage"
- "Lets do the stronger curve."
- "lets also make these values tunable via json config. The min damage, the max tile distance, the curve strength"

This replaces an earlier ruling from the same day, which had 100% damage to 3 tiles, 75% to 8 tiles and 50% beyond.

- The distance is straight-line tiles from the archer's tile to the target tile.
- An 800x600 view at 32 px per tile reaches 12 tiles across and 9 down, so the farthest tile is
  sqrt(12^2 + 9^2) = 15 tiles. That box is fixed on the server, whatever window size the player uses.
- Falloff: with `t = distance / max_range_tiles`, damage share = `1 - (1 - min_damage_pct / 100) * t ^ falloff_exponent`.

| distance (tiles) | 1 | 3 | 7.5 | 11 | 13.5 | 15 |
|---|---|---|---|---|---|---|
| damage at min 50%, exponent 1.5 | 99% | 96% | 82% | 69% | 57% | 50% |

- Three worldserver.json keys, live-reloadable like the other combat keys:
  - `combat.ranged.min_damage_pct = 50`
  - `combat.ranged.max_range_tiles = 15`
  - `combat.ranged.falloff_exponent = 1.5`
- No arrow travels past `max_range_tiles`.

## 3. Ruled: how a shot works (user, 2026-10-06)

1. **Targeting:** "Targetting MUST be a target cannot shoot empty tiles. Similar principle as melee". A shot needs
   a creature or player as its target, and is clicked like a melee attack. When the target is out of range, the
   archer walks closer, as melee does.
2. **Arrowhead:** "Yes the damage on the arrow item is a flat increase". Damage = bow roll x falloff + arrow roll.
   The arrow's roll is never reduced by distance.
3. **Stats:** "At this time stats will not effect the damage of the bow. Eventually Agility may along with some
   other combinations." STR does not scale a shot.
4. **Draw:** "It's like hitting with melee, one click = 1 shot, no mechanics at this time."
5. **Walls:** "No". Walls and buildings do not block a shot.
6. **Hit chance:** "right now 100% hit", until hit ratio, defense and dodge arrive in a later stat and performance
   pass.
7. **No ammo:** "Yes, animation still plays, but no damage or arrow takes flight. Message on screen stating no
   ammo." A shot uses one arrow whose `ammo_type` matches the bow's. With none, the shot animation plays, nothing
   flies, nothing is hit, and the shooter sees a no-ammo message.

PM defaults, which the user may change:

- A bow cannot dash. Criticals: user, 2026-10-06, "bow/arrows are allowed to use critical strike - at their full
  range", so a critical shot uses the ranged reach, not `crit_attack_range`.
- The critical bonus is `combat.critical_flat_bonus`, added flat after the falloff and never reduced by distance (user,
  2026-10-06: "Keep the crit bonus flat, not reduced by distance").
- A critical is the ammunition (HB-0461, user 2026-10-11: "With ammo weapons, a critical strike is the 'ammo' - it's a
  substitute"). With any weapon that has an `ammo_type`, a critical shot spends the held critical in place of an arrow, so
  it fires with an empty bag; its damage is the weapon's roll after falloff plus the critical bonus, with no arrowhead
  roll. A normal shot still needs and spends one arrow. In a no-damage zone a critical still spends its charge.
- A bow wears per shot, as a melee weapon wears per swing.
- The target's defense still mitigates the shot, as it does for melee.
- Damage lands with the arrow. User, 2026-10-06: "Delay the damage until the arrow lands which is a fake damage
  delay" and "It doesn't have to be 100% accurate, it just needs to look like the damage was applied at hit not on
  click". The server rolls the shot when it is fired, then applies it after the shot animation plus the estimated
  flight time, and announces it with `ranged_impact`.

Arrow visuals (user, 2026-10-06):

- One arrow sprite (`working/arrow/arrow.png`, 72x10, the head pointing east) replaces the 16-frame `arrow_flight`
  sheet. It is drawn rotated to its path: "Yes straight always. No arching."
- It is 26 px long at 1x world scale ("We can adjust as needed later"). It is a dense source, reduced with Lanczos
  and scaled with the world.
- The user picks the rotation filter, nearest or linear on the turn, in play ("We can try both and I can pick which I
  like best at all angles"), using a temporary setting that is removed after the pick.
- "the arrow should launch at the end of the bow/arrow attack animation not at the beginning", which overrides the
  1999 release on frame 2.
- Later the same day: "maybe the arrow should fire 50% of the way through the animation". The release is now
  `arrow_release_fraction = 0.5` (`shared/game/ranged_attack.h`), which both the drawn release and the server's impact
  delay read.
- Peace stance (user, 2026-10-06): "When attacking in peace mode, regardless of equipped weapon. We should use the bow
  down animation. If we are too far away, we walk up and do it. Friendlys require the ctrl override." The animation is
  "whatever the peace mode melee uses", which is `attack_peace`. So in peace, any weapon (bow included) swings
  `attack_peace` at melee reach: no arrow, no ammo, delivery 0. Non-hostile targets need Ctrl in both stances.
  Melee weapons keep their dash and critical inputs in peace (user, 2026-10-06: "No" to removing them).
- Safe mode and Ctrl (HB-0378, user 2026-10-06): hostile targets (enemy faction, criminal) in either mode; other
  non-hostiles only with safe mode OFF and Ctrl held; never with safe mode ON. Casts at friendlies need no Ctrl. Safe
  mode spares the caster from their own spells, but not from their own fields or damage over time. Detail:
  `decisions/creatures-and-npcs/combat-ui-and-controls.md`.
- Character sheet (user, 2026-10-06: "leave it original"): a two-hand weapon shows in the One-Handed (right-hand) slot,
  as 1999 drew `TWOHAND` at the `RHAND` spot (`Client/Game.cpp:28355-28366`). The Off-Hand slot stays empty. Why:
  "Bow is special because moving it would require re-authoring positions"; its equip art is pivoted for that spot.
- Shop purchases (user, 2026-10-06): "max stack should actually be the max purchase for sold items". One Buy takes up to
  the item's `max_stack` when it stacks, and exactly one otherwise. `shop.max_buy_quantity` is retired.
- One stack per item id (HB-0376, user 2026-10-06): "we can only have 1 stack of an item ... (by item ID not type)", for
  every stacking item. A buy, buy-back or pickup takes only the room left in the held stack ("At 500, allow 500") and is
  refused with `inventory_full` when that stack is full; buy-back charges only the share taken.

## 4. What was built on

- Art: bow sprites in `items.hba` `sprites/items/{shortbow,longbow,firebow,directionbow}`; the new single arrow
  `effects.hba` `sprites/effects/arrow_projectile` replaces the 16-frame `arrow_flight` sheet; sounds `attack_bow`,
  `arrow_flight` and `hit_arrow` in `sounds.hba`.
- `game::entity_action::bow_attack` (action 7) is the shot pose, locally and for remote players.
- A bow shot carries the aspects `{arrow, physical}` (`damage.h` `ranged_pass_aspects`), so Berserk doubles it and
  Arrow Protection reaches it.
- Wire: `attack_event` gained `delivery` (melee / arrow) and `no_ammo`; the new `ranged_impact` (0x00FD) lands the hit;
  `world_rules` carries `ranged_max_range_tiles`; the item cache row carries `ammo_type`.
- `world_runtime::handle_attack` (`src/server/world_runtime_combat.cpp`) routes a ranged weapon in combat stance to
  the shot path (`m_pending_arrows`), and everything else to melee reach (1 tile, dash 2, critical 3).

## 5. What the 1999 original did

The analysis is in `working/reference/analysis/server-game-logic.md` and `client-core.md`.

- **Range:** a bow could hit any target on screen; the server skipped the distance check (`Game.cpp:10068`).
- **Ammo:** one arrow was used before the hit roll, and you couldn't shoot with none.
- **Damage:** it came from the bow's dice plus 1d(STR/20); the arrow only had to exist. An adjacent shot did half
  damage. A critical shot at Archery 100 added +10% damage and +30 hit chance.
- **Hit chance:** +50, plus DEX over 50, minus 5%, 10% or 25% in bad weather.
- **Projectile:** effect type 2, spawned on frame 2 of the shot animation, flying 70 px per 10 ms. Its sprite was
  effect.pak entry 7, frame `(dir - 1) * 2`.
