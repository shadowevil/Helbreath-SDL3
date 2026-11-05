# 1999 special items - research (2026-11-04)

Scope approved by the user 2026-11-04: Xelima Blade / Axe / Rapier, Sword of Medusa, Sword of Ice Elemental, Blood Sword /
Axe / Rapier, Kloness Blade / Axe / Esterk, Storm Bringer, Dark Executor, Lighting Blade, Demon Slayer, Excaliber,
Merien Shield, Merien Plate Mail (one item for the 1999 M/W pair). Nothing else from the 1999 special list.

Source: `working/reference/original/` (S = `HGServer/Game.cpp`, C = `Client/Game.cpp`). Caveat: that source is a later
build than 1999 (it carries Heldenian, Kloness and StormBlade patches); "1999" below means "the frozen source".
Read by an Explore agent on 2026-11-04; each line says verified (read in source) or inferred.

## Shared mechanics

- **Special ability (SA)**, verified: activated by Page Up (C:25405 VK 33) -> `ActivateSpecialAbilityHandler`
  (S:42604). Lasts the item's special value 1 in seconds (60 for Xelima, Medusa, Ice, Merien); cooldown 1200 s
  (`DEF_SPECABLTYTIMESEC`, Client.h:40); equipping starts with the full cooldown (Client.cpp:262). SA types
  (LAN_ENG.H:227-243): 1 enemy HP -50%, 2 freeze, 3 paralyze, 4 one-hit kill, 5 lifesteal, 50 exhaust the attacker's
  weapon, 51 physical protect, 52 untouchable.
- **Glow**, verified: weapon glare from the item's special effect (S:12949-12964): 1 red, 2 blue, 3 green; armour
  glare green for 50-52. A 0..25 triangle-wave pulse (C:30931-30942). World sprite only: the inventory never pulses.
- **Name colour**, verified: these names draw green in the tooltip (C:30152-30180, C:30767).
- Attack dice for effType 19 and 24: v1 d v2 + v3 small, v4 d v5 + v6 large (S:32456-32470).

## Per item

| Item | Dice (small / large) | What it does | Glow | Source |
|---|---|---|---|---|
| Xelima Blade / Axe / Rapier | 2d11+2 / 2d12+2, 3d8+1 / 3d9+1, 2d6+1 | SA 1: hits deal at least half the target's current HP, players only, 60 s | red | S:54144 |
| Sword of Medusa | 2d11+2 / 2d12+2 | SA 3: paralyze 10 s | green | S:54163 |
| Sword of Ice Elemental | 2d11+2 / 2d12+2 | SA 2: freeze 30 s | blue | S:54149 |
| Blood Sword / Axe / Rapier | 4d7+1, 3d6+2, 2d5+2 | NO ability: the wearer's max HP and HP regen drop by 1/5 | none (inferred) | S:32613, 39864, 52946 |
| Kloness Blade / Axe / Esterk | 2d12+2, 3d9+1, 2d6+2 | + reputation/100 damage (5-15) when the wielder's rating > 0; + abs(rating)/10 (max 10) vs a negative-rated player | none | S:53515-53575 |
| Storm Bringer | 3d10 / 3d11 | melee reach 4 tiles; needs INT 65; tornado effect (effect 81) on the swing | none | S:10073, 12707; MapData.cpp:2363 |
| Dark Executor | 2d12+3 / 2d13+3 | +4 damage at "night" (real-time half hour) | none | S:53544 |
| Lighting Blade | 2d12+3 / 2d13+3 | +4 damage by "day" | none | S:53549 |
| Demon Slayer | 4d7+2 / 4d8+2 | no demon bonus reachable (the +3d2 vs demons needs SA type 7, which it never sets) | none | S:54416 |
| Excaliber | 2d10+4 / 2d12+4 | no special code | none | - |
| Merien Shield | defence 50 | absorbs 33; SA 52 untouchable 60 s | green | S:32884, 28387 |
| Merien Plate Mail | defence 60, absorb 45% | SA 50: a player hitting the wearer has his weapon durability set to 0, 60 s; immune to armour-break | green | S:32888, 54178 |

Drops found: Xelima (Tigerworm, Gargoyle), Medusa (Zombie, Amphis), Ice Elemental (Hellclaw, Tigerworm, Wyvern), Blood
(Demon, Tigerworm), Demon Slayer (Demon), Excaliber (Fire-Wyvern, Abaddon), Merien (Unicorn, WereWolf, Stalker,
Hellclaw, Clay-Golem, Stone-Golem). None found for Storm Bringer, Dark Executor, Kloness Blade / Esterk.

## User decisions (2026-11-04)

- Blood weapons: match 1999 (the max HP and regen penalty, no ability). HB-0863.
- Demon Slayer: +20% damage against demons (a reauthoring; 1999 never reached its bonus). HB-0862.
- Dark Executor / Lighting Blade: follow the in-game day and night clock, not 1999's half hour. HB-0860.
- Authoring: the Forge rows first (HB-0856), each missing system its own ticket: special ability HB-0857, glow
  HB-0858, Kloness reputation HB-0859, Storm Bringer HB-0861.

## Gaps against our game (as of 2026-11-04)

- No special-ability system (key, duration, cooldown, active flag) - HB-0846-adjacent; the "On Activate" ticket covers
  the hotkey idea.
- No weapon / armour glow pulse in the world.
- No reputation (Kloness).
- No day/night damage hook (Dark Executor, Lighting Blade) - our sky has an in-game clock instead of 1999's half hour.
- Storm Bringer reach and the tornado swing effect.
