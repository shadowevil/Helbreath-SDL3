# Herbalism (HB-0815) - plan, no code written

Herbalism is the act of GETTING a plant: you click a wild plant, pick for 2 s, and either take the herb or ruin it.
What the herbs become (potions, medicine, dyes) is a later profession; the ranks below are provisional until those
recipes exist (user, 2026-10-31: "Herbalism is just the act of getting the plant").

Contents: 1 the herbs - 2 gathering - 3 placement - 4 data - 5 art - 6 work split - 7 settled points

## 1. The herbs

27 herbs, each one world object paired with one item (names user-approved 2026-10-31). The four herbal roots have
two art variants each (31 world frames). Art: `working/herbal/herbal_profession_gameobjects.png` (world) and
`herbal_profession_gathered_inventory.png` (bag), same order.

| # | World object | Item | Group | Rank (req. skill) |
|---|---|---|---|---|
| 1 | Monkshood | Monkshood Flower | flower | 5 (250) |
| 2 | Starwort | Starwort Blossom | flower | 1 (1) |
| 3 | Bloodpoppy | Bloodpoppy Petals | flower | 2 (50) |
| 4 | Cornflower | Cornflower Blossom | flower | 1 (1) |
| 5 | Lavender | Lavender Sprig | flower | 1 (1) |
| 6 | Tansy | Tansy Flowers | flower | 1 (1) |
| 7 | Nightshade | Nightshade Berries | flower | 4 (175) |
| 8 | Fiddlehead Fern | Fiddlehead | flower | 1 (1) |
| 9 | Bloodroot (2 variants) | Bloodroot | herbal root | 4 (175) |
| 10 | Mandrake (2 variants) | Mandrake Root | herbal root | 6 (325) |
| 11 | Ginseng (2 variants) | Ginseng Root | herbal root | 6 (325) |
| 12 | Goldenseal (2 variants) | Goldenseal Root | herbal root | 4 (175) |
| 13 | Wild Grapevine | Wild Grapes | berry bush | 3 (100) |
| 14 | Blueberry Bush | Blueberries | berry bush | 2 (50) |
| 15 | Redcurrant Bush | Redcurrants | berry bush | 2 (50) |
| 16 | Sloe Bush | Sloe Berries | berry bush | 4 (175) |
| 17 | Elder Bush | Elderberries | berry bush | 3 (100) |
| 18 | Sea Buckthorn | Buckthorn Berries | berry bush | 4 (175) |
| 19 | Snowberry Bush | Snowberries | berry bush | 3 (100) |
| 20 | Porcini | Porcini Cap | mushroom | 3 (100) |
| 21 | Fly Agaric | Fly Agaric Cap | mushroom | 5 (250) |
| 22 | Chanterelle | Chanterelle | mushroom | 3 (100) |
| 23 | Morel | Morel | mushroom | 4 (175) |
| 24 | Amethyst Deceiver | Deceiver Cap | mushroom | 6 (325) |
| 25 | Oyster Mushroom | Oyster Cap | mushroom | 2 (50) |
| 26 | Glowcap | Glowcap | mushroom, underground only | 6 (325) |
| 27 | Puffball | Puffball | mushroom | 2 (50) |

Ranks are PROVISIONAL data (user: "a ranking system based on recipe"): stored per herb, re-ranked when recipes land,
no code change. The herbs' colours also make them dye inputs later.

## 2. Gathering (user decisions, 2026-10-31)

- **Learned only.** Herbalism is a primary profession (`kind` 1, skill max 400, like mining and wood). A plant is
  actionable only with the profession learned; otherwise it is plain scenery (no hover, no cursor).
- **Taught by a shop NPC** (offering kind 9). If the NPC's dialog has too many buttons, the professions move to their
  own list view or dialog.
- **Click to gather**, like the other professions: the click walks you next to the plant, then the gather starts.
- **Bare hands, no weapon.** No tool; a gather is refused while a weapon is equipped (status-feed notice).
- **2 s, server timed.** Moving, attacking, casting, being hit, or another click cancels it. No progress bar for now.
- **Animation:** the pick-up-item motion plays to its second frame, holds there for the 2 s (or until cancelled /
  interrupted), then finishes.
- **Hover:** a gatherable plant brightens under the pointer (as teleports do, HB-0810).
- **Outcome:** success chance by the player's skill, linear from 20% at skill 1 to 80% at 400. Success = the herb.
  Failure = "ruined", nothing. EITHER WAY the plant is used up and skill can rise (ruin still teaches).
- **Too low:** a herb above your skill refuses with the existing `profession_skill_too_low` notice.
- **Respawn:** a used plant comes back somewhere in the same area within 30 minutes.
- **Yield** goes into the bag; with a full bag the pick is refused (7.4).
- **Glowcap** emits a subtle fluorescent light (a `light_emitters.json` entry).

## 3. Placement (to be drawn on a tile grid and confirmed BEFORE building)

Runtime spawner, like mine rocks (`rock_spawner.h`, migration 0125): plants appear while the server runs and
respawn at a NEW spot in the same area. Each group has a "where it grows" rule built from data we already have:

| Group | Grows on | Why |
|---|---|---|
| Flowers and fern | open grass (grass mask), away from paths and buildings | meadow plants need open sun |
| Herbal roots | grass within 1-2 tiles of a tree or rock edge | roots shelter at the foot of cover |
| Berry bushes | forest edges: near trees, in loose clusters of 2-4 | bushes thicken where wood meets meadow |
| Mushrooms | tree shade (the tiles behind and beside trees) | damp, shaded ground |
| Glowcap | dungeon and cave floors only, near walls | the only light underground |

Plants never block (no footprint rows, like the flower beds 0178), so the rock spawner's choke-point and walling
checks are not needed. They still avoid teleports, NPC spots and other objects' tiles. Per-map density and which
groups a map carries are data, like `maps.rock_density`.

## 4. Data (sql)

- Profession row: herbalism, kind 1, skill max 400; learn cost and trainer offering.
- 27 items: a new herb item type/sub-type (magic values go to the wiki), stackable, `profession_id` NULL (a yield,
  migration 0180's rule). Ground frame = half-size bake of the bag icon.
- 31 gameobjects (category 5 resource), with no footprints; rank, group and variant set as data.
- A gather rule per herb (required skill = rank). The success curve is a profession constant, not per-herb.
- Spawner data: per-map density and groups, and the 30 min respawn.

## 5. Art (client-assets)

- World: 31 frames from the gameobjects sheet into `tiles.hba` object sheets, with pivots so the plant sits on its
  tile; a ground draw layer like the beds.
- Items: 27 bag frames plus 27 half-size ground frames into `items.hba` (`make_item_art.py` convention:
  tight-trimmed, centred pivot, Bicubic Sharper then alpha threshold 128).
- Glowcap light emitter; hover brighten.

## 6. Work split (coordination pairs agreed before writing)

- **sql:** profession, items, gameobjects, rules, spawner tables, localization of names (server content -> cache).
- **server:** gather request / cancel / result messages (bundled), the 2 s timer and cancel triggers, weapon and
  learned checks, the success roll, skill gain, the herb spawner (areas, rules, 30 min respawn).
- **client:** click and walk-in, hover brighten, cursor, the held pick-up animation, cancel on input, status-feed
  results (lang keys), and the art above.
- **test:** gather, ruin, cancel paths, weapon refusal, too-low refusal, respawn, Glowcap light.

## 7. Settled points (user, 2026-10-31)

1. **Density** is configurable per map like rocks: a new `maps` column for herbalism density. Which groups a map
   carries follows from its terrain (grass, trees, rocks, dungeon floors) through the section 3 rules, so there is no
   per-map group list.
2. **Trainer:** the shopkeeper (the only shopkeeper NPC).
3. **Cursor:** the generic interact hand for now.
4. **Full bag:** the pick is refused and no attempt is made (checked before the 2 s start). If the bag fills during
   the 2 s, the completion is refused the same way and the plant is left untouched.
5. **The placement drawing** (section 3) matches the user's intent.
