# Combat stats: hit ratio, dodge, defense, armor, critical damage

Status: BUILT 2026-10-28 (HB-0770, in review; `src/server/combat_resolve.h`, commits 901e0cf8, 64f966ec); designed with the user 2026-10-28. Physical (melee) only; magic is a later pass.
Supersedes the "future" line in `combat_design.md` sect. 5 (hit ratio, critical multiplier, hit location, absorption).
Aim: 1999-like, with new pieces added on purpose (user, 2026-10-28: "We are aiming for 1999 like-ness, but we are
also adding new things").

## Decisions (user, 2026-10-28)

| topic | ruling |
|---|---|
| hit model | 1999 opposed ratio: attacker hit ratio vs target dodge, clamped 15-99% ("1999 opposed ratio") |
| defense vs dodge | "Defense = damage cut, dodge = avoid": dodge is the only avoidance stat and takes the 1999 defense-ratio seat |
| armor | "1999 per-location %": a random hit location (body / head / legs / arms); that slot's armor absorbs its % |
| defense vs armor | "Defense flat, armor %": defense subtracts a flat amount from every hit |
| cut order | "Armor % then defense (as drawn)" |
| shields | "Shields get a flat cut, and an optional effect for absorb %": base = flat defense; an item effect may add an absorb % |
| criticals | "Keep charges, add crit dmg %": Alt-charged strikes stay; gear adds a % to the critical's damage; no random crits |
| magic | "Physical now, magic later" (magic hit / resistance / absorption are a later pass) |
| scope | shield absorption (as an optional effect), weapon skill -> hit ratio, creatures use the same stats, stats feed them (DEX -> hit and dodge, VIT -> defense) |
| item data | "Item columns for base. Item effects for bonus. Equippable armor gets armor, and shields gets defense." |

## Resolve order (per melee hit, server-authoritative)

1. Hit roll: attacker hit ratio (DEX + weapon skill mastery + effects) vs target dodge (DEX + effects); chance
   clamped 15-99%, the 1999 formula taken from `working/reference/original/` at implementation. Miss = no damage.
2. Damage roll: weapon (+ STR as today); a critical adds the flat critical bonus, then `crit damage %` from gear.
3. Hit location: roll body / head / legs / arms; the armor piece in that slot absorbs its armor %.
4. Defense: subtract the flat defense (VIT + shield base + bonus effects).
5. Floor at 1, apply. (Zone, permission and no-damage rules run before step 1 as today.)

Creatures run the same steps with their own hit ratio, dodge, defense and armor in their data.

## Data (to agree in the server <-> sql contract)

- items: base columns. Armor pieces carry `armor` (absorb %); shields carry `defense` (flat). The existing
  `items.defense` column (50 items set) is re-read against this split when the contract is written.
- item_effects: new bonus kinds (+hit ratio, +dodge, +defense, +armor %, +crit damage %, shield absorb %).
- creatures: hit ratio, dodge, defense, armor columns (grouped with the combat stats, never appended).
- worldserver.json: the stat formulas (DEX / VIT / mastery weights) as term maps, like the pool formulas.

## Rulings after the 1999 read (user, 2026-10-28)

- "1999: DEX -> dodge only": hit ratio = weapon skill mastery + 50 + gear (+ super attack / dash); dodge = DEX x 2 + gear.
  This replaces "DEX raises hit ratio and dodge" above.
- Hit from behind halves the target's dodge: "Keep".
- The optional shield absorb % is "Gate by shield skill (1999)": applies when d100 <= shield mastery, trains on proc.
- "VIT should only matter to life": no VIT damage cut. Defense = shield base + bonus effects only. This replaces
  "VIT -> defense" above. The per-slot 80% armor cap is kept as a worldserver.json value unless the user says otherwise.

## 1999 reference (read from `working/reference/original/HGServer/Game.cpp`, 2026-10-28)

- Hit: `chance = (HR / DR) * 50`, clamped 15..99 (`Game.h:153,157`), `iDice(1,100) <= chance` hits. Player HR =
  weapon skill mastery + item effect 12 + 50 (bare hands: mastery 5); super attack +100 (+20..+50 by skill), dash +20.
  Player DR = DEX * 2 + defense items' value1 (shields too) + statuses (protect +40 / +100). Attacked from behind
  (same facing) halves DR. NPCs use config HR / DR (Slime 30/10, Troll 200/85, Demon 500/450). Level never enters.
- Damage before the roll: dice + STR/5 % (weapons); a player target subtracts `iDice(1, VIT/10) - 1` (flat).
- Hit location, player targets only: body 50%, legs 25% (pants + leggings summed), arms 15%, head 10%; the slot's
  absorb % (item value2), capped at 80%, of the damage. NPC targets use one config absorb % (clamped +-90).
- Shield: absorb % = value1 - value1/3, applied only when `iDice(1,100) <= shield mastery` (skill 11, trains on
  proc), capped 80%; added to the armor absorb; floor at 1.
- Super attack: `damage += damage * level / 100`, weapon-skill extras (+10..+20 % damage).
- Ours today: no melee hit roll ("every other swing lands"), `mitigated_damage` = def/(def+60) capped 0.80 over
  summed `items.defense`; creatures roll a `defense` range; flat `critical_flat_bonus`. All of it is replaced.

## Open

- The 1999 hit-ratio formula, hit-location weights and armor % values: read from the original source and item
  config before seeding.
- Which slots count as head / body / legs / arms in our equip positions.
- UI: where the character window shows hit ratio, dodge, defense, armor and crit damage.
