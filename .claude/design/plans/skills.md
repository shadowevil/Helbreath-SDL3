# the skill system - review and plan

**Status: reviewed, not started.** Opened 2026-09-04 by the `server` agent. No production code, no
schema, no migration was written for this document. Everything below is either a VERIFIED reading of
`working/reference/original/` (cited `File.cpp:line`) or a PROPOSAL, and the two are never mixed silently.

**We have no skill system at all.** Given, not re-derived: the only matches for "skill" in
`src/server/` and `src/shared/` are three comments admitting the gap
(`src/server/combat_config.h:63-64`, `src/server/world_runtime.cpp:2567-2568`, `:2648-2649`), the only
matches in `stage/server/db/` are two comments anticipating it
(`stage/server/db/player/0002_characters.sql:4`, `stage/server/db/world/0032_item_damage.sql:4`), and
there are zero matches anywhere in `src/client/`. No table, no column, no wire message, no code.

## Contents

- [1. Intent](#1-intent)
- [2. The principle that decides every question here](#2-the-principle-that-decides-every-question-here)
- [3. What the 1999 skill system actually was](#3-what-the-1999-skill-system-actually-was)
- [4. How skills fed the rest of the game](#4-how-skills-fed-the-rest-of-the-game)
- [5. Traps found in the original - do not port these as features](#5-traps-found-in-the-original---do-not-port-these-as-features)
- [6. Keep, fix, drop](#6-keep-fix-drop)
- [7. The design](#7-the-design)
- [8. Phases](#8-phases)
- [9. Blockers to clear BEFORE starting](#9-blockers-to-clear-before-starting)
- [10. Sequencing against spells and PvP](#10-sequencing-against-spells-and-pvp)
- [11. Open questions](#11-open-questions)
- [12. Release proposal, and findings reported in passing](#12-release-proposal-and-findings-reported-in-passing)

---

## 1. Intent

Build the **mechanical half of skills, server-side**, so that a character's practised competence is
held, judged, raised and applied by the world server, and the client only displays what it is told.

The user's framing, which has governed every design decision this cycle: **1999 behaviour is the
SEED, not the ceiling.** "Look into the skills of legacy, and how we can improve and build off of
them" - so this document extracts the original verbatim, then says where the original was limited by
1999 constraints rather than by design intent, and where its simplicity was right.

Two places in our tree already nullify legacy behaviour *because* skills are missing, and both are
closed by this plan:

- `src/server/world_runtime.cpp:2567-2568` - the dash/critical skill-mastery gate is nullified.
- `src/server/combat_config.h:62-66` - dash/critical damage is a flat bonus, "revisit when items +
  skills land". (Items have since landed: `stage/server/db/world/0032_item_damage.sql`.)

A third, not previously flagged: `src/server/world_runtime.cpp:2671` - "Hit-ratio miss chance is a
later refinement." **Every swing in our game currently lands.** That is the single largest thing
skills unlock, and section 4.1 shows it costs no packet change.

## 2. The principle that decides every question here

**"The client is the renderer, the server is the composer."** Skills are pure mechanics, so the
server is the sole author: it holds mastery, judges the gain, applies the effect, and tells the client
only what to display.

Its corollary, learned on the chat channel table and restated in `.claude/design/plans/spells.md` section 2:
**the seed writes the defaults, the renderer does not hold them.** No skill number may live in a
client constant or a client JSON - not the roster, not the caps, not the curve, not the thresholds.
Section 7.5 says where each number lives instead.

The 1999 build violated this and paid for it: the skill roster existed in TWO files, one per side
(`Files/GameConfigs/Skill.cfg` and `Helbreath/CONTENTS/SKILLCFG.TXT`), and they had **already drifted**
- id 18 is `Crafting` server-side and `????` client-side, id 20 is `Enchanting` server-side and
`????` client-side. That drift is the argument for a single server-authored roster delivered through
the content cache, and it is the same argument `spells.md` section 7 makes about the two magic config
files.

---

## 3. What the 1999 skill system actually was

### 3.1 The roster

24 skills, ids 0-23, in a fixed array sized `DEF_MAXSKILLTYPE 60` (`HGServer/Client.h:36`) - so 36 of
the 60 slots were never defined. The definition file is `Files/GameConfigs/Skill.cfg`, parsed by
`_bDecodeSkillConfigFileContents` (`HGServer/Game.cpp:21456`, loaded at `:917`) in the column order
`skill = <id> <name> <type> <value1> <value2> <value3> ...` (`Game.cpp:21521-21558`).

The server-side `CSkill` carries only `m_cName[21]`, `m_sType` and six `m_sValueN`
(`HGServer/Skill.h:27-30`). `HGServer/Skill.cpp` is a constructor and an empty destructor - **all skill
behaviour is hard-coded in `Game.cpp`, none of it is data-driven.**

`m_sType` has three values (`HGServer/Skill.h:16-18`): `DEF_SKILLEFFECTTYPE_GET 1`,
`DEF_SKILLEFFECTTYPE_PRETEND 2`, `DEF_SKILLEFFECTTYPE_TAMING 3`.

| id | name | type | v1 | v2 | governing stat cap | what it actually does |
|---|---|---|---|---|---|---|
| 0 | Mining | 1 | 1 | 6 | STR * 2 | ore-extraction roll |
| 1 | Fishing | 1 | 2 | 6 | DEX * 2 | catch-chance accrual |
| 2 | Farming | 1 | 3 | 6 | INT * 2 | seed-plant gate + harvest gate |
| 3 | Magic-Resistance | 0 | 0 | 0 | **Level * 2** | the target half of the magic resist roll |
| 4 | Magic | 0 | 0 | 0 | MAG * 2 | cast-success roll AND magic hit ratio |
| 5 | Hand-Attack | 0 | 0 | 0 | STR * 2 | bare-hand hit ratio; critical mode 20 |
| 6 | Archery | 0 | 0 | 0 | DEX * 2 | weapon hit ratio; critical mode 25 |
| 7 | Short-Sword | 0 | 0 | 0 | DEX * 2 | weapon hit ratio; critical mode 21 |
| 8 | Long-Sword | 0 | 0 | 0 | DEX * 2 | weapon hit ratio; critical mode 23; dash bonus |
| 9 | Fencing | 0 | 0 | 0 | DEX * 2 | weapon hit ratio; critical mode 22 |
| 10 | Axe-Attack | 0 | 0 | 0 | DEX * 2 | weapon hit ratio; critical mode 24; dash bonus |
| 11 | Shield | 0 | 0 | 0 | DEX * 2 | gates whether the shield absorbs at all |
| 12 | Alchemy | 1 | 0 | 0 | INT * 2 | potion recipe gate + success roll |
| 13 | Manufacturing | 1 | 2 | 0 | STR * 2 | item-build gate, success roll, material quality |
| 14 | Hammer | 0 | 0 | 0 | DEX * 2 (see 3.3) | weapon hit ratio; critical mode 26; dash bonus |
| 15 | ???? | 1 | 1 | 0 | INT * 2 | **nothing - dead id** |
| 16 | ???? | 1 | 1 | 0 | - | **nothing - dead id** |
| 17 | ???? | 1 | 0 | 0 | - | **nothing - dead id** |
| 18 | Crafting | 1 | 1 | 0 | MAG * 2 | **gains only - nothing reads it** |
| 19 | Pretend-Corpse | 2 | 1 | 0 | INT * 2 | play-dead success roll |
| 20 | Enchanting | 1 | 1 | 0 | MAG * 2 | **gains only - nothing reads it** |
| 21 | Staff-Attack | 0 | 0 | 0 | MAG * 2 | weapon hit ratio; critical mode 27 |
| 22 | ???? | 1 | 2 | 0 | - | **nothing - dead id** |
| 23 | Poison-Resistance | 1 | 0 | 0 | VIT * 2 | poison resist roll + per-tick cure roll |

Sources: the table's ids/names/type/v1/v2 are `Files/GameConfigs/Skill.cfg:2-24` verbatim; the
governing-stat caps are `Game.cpp:25765-25839`; the "what it does" column is section 3.4.

**v2 is a delay in seconds** for an item-driven skill use: it is added as
`m_sValue2 * 1000` to the delay-event timestamp at `Game.cpp:28134`. So Mining, Fishing and Farming
each take 6 seconds; everything else is 0.

**No Skill.cfg row has `type == 3`**, so `DEF_SKILLEFFECTTYPE_TAMING` is unreachable from data as well
as being an empty handler (section 5).

### 3.2 How mastery was gained - the SSN system

Two parallel arrays per character (`HGServer/Client.h:179-181`):

    unsigned char m_cSkillMastery[60];   // 0..100, the visible percentage
    int           m_iSkillSSN[60];       // hidden progress toward the next point

A boot-time threshold table, `m_iSkillSSNpoint[102]`, filled from `_iCalcSkillSSNpoint`
(`Game.cpp:852`, function at `:23900-23913`) - quoted verbatim:

    if (iLevel < 1)   return 1;
    if (iLevel <= 50) iRet = iLevel;
    else              iRet = (iLevel * 2);

So reaching mastery N costs N successful uses up to 50, and 2N above it. **The full 0 to 100 climb is
`sum(1..50) + sum(2*51..2*100) = 1275 + 7550 = 8825` successful uses** - and only successful ones; a
failed roll costs nothing and gains nothing.

The gain function, `CalculateSSN_SkillIndex(client, skillIndex, value)` (`Game.cpp:25737-25871`):

1. Refuses if `m_cSkillMastery[skillIndex] == 0` (`:25747`). **An unlearned skill never rises by
   use** - use-based progression only applies AFTER acquisition. This is the single most important
   structural fact about the system.
2. `#ifdef DEF_TESTSERVER iValue = iValue * 100;` (`:25749-25751`) - a 100x test-server multiplier.
3. `m_iSkillSSN[i] += value`; threshold `= m_iSkillSSNpoint[mastery + 1]` (`:25754-25756`).
4. Raise when `mastery < 100 && SSN > threshold` (`:25759`).
5. The governing-stat cap switch (`:25765-25839`): if the raise would exceed the cap, **both the
   mastery increment and the SSN gain are reverted** (`:25771-25772`) - so a capped skill stops
   accumulating entirely rather than banking progress. Otherwise `SSN = 0`.
6. On a real raise, if the currently equipped weapon's `m_sRelatedSkill` is this skill,
   `m_iHitRatio++` (`:25842-25861`).
7. Then `bCheckTotalSkillMasteryPoints` and `DEF_NOTIFY_SKILL(index, value)` to the owner only
   (`:25865-25868`).

A near-duplicate, `CalculateSSN_ItemIndex(client, weaponSlot, value)` (`Game.cpp:25613-25735`),
resolves the skill from `pItem->m_sRelatedSkill` (`:25623`) and is otherwise identical. It is the path
every weapon skill actually uses.

**The total ceiling.** `DEF_MAXSKILLPOINTS 700` (`Game.h:89`), enforced by
`bCheckTotalSkillMasteryPoints` (`Game.cpp:29893-29977`): sum all 60 masteries, and while the sum
exceeds 700, drain one point from another skill. Details that matter:

- the drained skill is the player's chosen **down skill**, set by `SetDownSkillIndexHandler`
  (`Game.cpp:37303-37313`, requires mastery > 0, answered by `DEF_NOTIFY_DOWNSKILLINDEXSET`);
- if that skill is already 0, it falls back to the skill with the LOWEST SSN among those at mastery
  >= 21 (`:29925-29932`);
- a skill at <= 20 is drained to 0 in a single step; above 20, one point at a time (`:29941-29947`);
- the drained skill's SSN is reset to `threshold - 1` (`:29946`), so it re-earns that point on the
  very next success.

**And the whole loop is inside `if (m_iDownSkillIndex != -1)` (`:29912`).** The default is `-1`
(`HGServer/Client.cpp:189`), so **for any player who never designated a down skill, the 700-point cap
silently does nothing.** A separate anti-cheat at world-enter disconnects a character whose total
exceeds `m_sCharSkillLimit` by more than 21 (`Game.cpp:4867-4881`; the limit is a config token
defaulting to 700, `:5429-5430`) - so the cap was enforced by kicking the player rather than by the
mechanic that was meant to enforce it.

**Acquisition.** Mastery only becomes non-zero through:

- `TrainSkillResponse(true, client, skillNum, skillLevel)` (`Game.cpp:21774-21810`), which **refuses
  if mastery != 0** (`:21788`) - a skill is learned exactly once, at a fixed starting level;
- whose only callers are `DEF_ITEMEFFECTTYPE_STUDYSKILL` items (`HGServer/Item.h:55`,
  `Game.cpp:27841-27853`): `value1` = skill number, `value2` = the standard grant level,
  `itemSpecEffectValue1` = a per-item override;
- plus `GetMagicAbilityHandler` (`Game.cpp:41640-41650`), which sets skill 4 (Magic) to exactly 20,
  once;
- plus the admin `SetSkillAll` (`Game.cpp:56525-56772`) and the character-file load
  (`Game.cpp:6260-6276`).

**There is no NPC skill trainer.** Skills are bought as consumable books. That is the whole
acquisition surface.

**Downward reconcile.** `SkillCheck(target)` (`Game.cpp:56386-56455`) runs on a stat change and
`while`-loops each skill down until it satisfies `stat * 2`. It covers 17 of the 24 skills; **3
(Magic-Resistance) and 18 (Crafting) are absent**, so lowering MAG never claws Crafting back.

**Persistence.** Both arrays are saved as 60 space-separated decimals in the character text file,
under `skill-mastery` (write `Game.cpp:8079-8088`, read `:6260-6276`) and `skill-SSN` (write
`:8090-8093`, read `:6688`). Partial progress survives a logout.

**The wire.** The whole 60-byte mastery array rides in the init payload (`Game.cpp:1930-1933`) and in
the stat-change-success payload (`:15650-15653`); single changes ride as
`DEF_NOTIFY_SKILL(index, value)` (`:25868`, `:29967`). **Mastery is never sent to any client but the
owner's** - there is no broadcast, no observer copy, nothing on the appearance blob.

### 3.3 Three functions disagree about the governing stat

The cap table is written out three times and the three copies do not match:

| skill | `CalculateSSN_SkillIndex` | `CalculateSSN_ItemIndex` | `SkillCheck` |
|---|---|---|---|
| 14 Hammer | **INT** (`:25815`) | **DEX** (`:25673`) | **DEX** (`:56396`) |
| 3 Magic-Resistance | Level (`:25777`) | Level (`:25648`) | **absent** |
| 18 Crafting | MAG (`:25788`) | MAG (`:25657`) | **absent** |

Hammer only ever rises through the item path, so the INT case at `:25815` is unreachable in
practice - but it is still a data bug sitting in the middle of the canonical function, and it is
exactly the kind of thing a port silently canonises.

### 3.4 What each skill actually DID - and be ruthless

**Real mechanics (13 skills):**

- **0 Mining.** Requires the pickaxe appearance (`wWeaponType == 25`, `Game.cpp:36823`).
  `skill = mastery[0] - mineral.m_iDifficulty`, floored at 1 (`:36831-36837`); `iDice(1,100) <= skill`
  succeeds, gains 1, drops ore (`:36839-36842`).
- **1 Fishing.** `FishProcessor` (`Game.cpp:34404`) each tick:
  `skill = mastery[1] - fish.m_iDifficulty` floored at 1 (`:34417-34420`);
  `change = iDice(1, max(1, skill/10))`; if `skill > iDice(1,100)` then `m_iFishChance += change`,
  capped at 99 (`:34422-34430`). The catch itself rolls `iDice(1,100) <= m_iFishChance` and gains
  `fish.m_iDifficulty` SSN (`:34657-34664`).
- **2 Farming.** Planting refuses when `seed.value2 > mastery[2]` (`:53042-53045`). Harvesting requires
  `mastery[2] >= 20` and character level >= 20 (`:53803-53804`).
- **3 Magic-Resistance.** `bCheckResistingMagicSuccess` (`Game.cpp:29704-29756`):
  `resist = mastery[3] + AddMR + max(0, MAG-50) + AddResistMagic` (`:29717-29720`);
  `destRatio = clamp(hitRatio / resist * 50, 15, 99)` (`:29741-29747`, bounds `DEF_MINIMUMHITRATIO 15`
  / `DEF_MAXIMUMHITRATIO 99` at `Game.h:153,157`); resisted when `iDice(1,100) > destRatio`; a
  successful resist gains 1 (`:29753-29754`). **Binary: a resisted target takes zero, not less.**
- **4 Magic.** Two distinct uses in `PlayerMagicHandler`, both verbatim below in section 4.2.
- **5 Hand-Attack.** `iAttackerHitRatio = m_iHitRatio + mastery[5]` (`:53447`). Gains 1 per landed
  bare-hand hit (`:54696-54697`).
- **6/7/8/9/10/14/21 weapon skills.** On EQUIP, `m_iHitRatio += mastery[item->m_sRelatedSkill]`
  (`:32485` right hand, `:32793` two-hand) and `m_sUsingWeaponSkill = item->m_sRelatedSkill`
  (`:32491`). `m_iHitRatio` is zeroed and rebuilt by `CalcTotalItemEffect` (`:32385`). Gains per landed
  hit via `CalculateSSN_ItemIndex(attacker, weaponSlot, 1)` (`:54661`); on a KILL the gain is
  `iDice(1, iKilledDice)`, **doubled if the attacker is at <= 3 HP** (`:54663-54665`), where
  `iKilledDice` is the victim's level for a player (`:54275`) or the creature's hit dice (`:54450`).
- **11 Shield.** `if (iDice(1,100) <= mastery[11])` decides whether the shield's damage absorption
  applies **at all** (`:54114`); a successful block gains 1 (`:54115`) and costs one point of shield
  durability (`:54127`).
- **12 Alchemy.** Recipe gate `iSkillLimit > mastery[12]` refuses (`:35797`); then
  `skill = mastery[12] - difficulty` floored at 1, and `iDice(1,100) > skill` fails (`:35802-35808`);
  success gains 1 (`:35811`).
- **13 Manufacturing.** A blanket `iDice(1,100) > mastery[13]` fails the whole attempt (`:40548-40554`);
  the recipe's own `m_iSkillLimit > mastery[13]` returns silently (`:40572`); material quality is
  damped when the material outclasses you: `iTemp = iTemp - (iTemp - mastery[13]) / 2` (`:40595-40599`);
  gains 1 only while `recipe.m_iMaxSkill > mastery[13]` (`:40744-40745`).
- **19 Pretend-Corpse.** `UseSkillHandler` (`Game.cpp:30940-31043`) rolls `iDice(1,100) > mastery[19]`
  -> fail (`:30967-30975`); refuses inside a fight zone, on a tile that already holds a corpse, or with
  ANY owner on the eight neighbours (`:30985-31024`); success gains 1, broadcasts `DEF_OBJECTDYING`,
  and moves the player from the live owner grid to the dead owner grid (`:31027-31035`).
- **23 Poison-Resistance.** On being poisoned, `resist = mastery[23] + AddPR`, resisted when
  `iDice(1,100) < resist` (`Game.cpp:33145-33156`), gaining 1 on success (`:33160`). Per poison tick,
  `prob = max(10, mastery[23] - 10 + AddPR)` and `iDice(1,100) <= prob` cures it (`:33128-33135`).

**Dead weight (7 of 24):**

- **15, 16, 17, 22** are named `????` in BOTH config files. No code reads them by index anywhere,
  except `case 15:` sitting in the mastery-cap switch (`:25816`). They are reserved ids that were
  never filled.
- **18 Crafting** gains 1 at the end of a craft (`Game.cpp:36503`) and **nothing anywhere reads
  `mastery[18]`.** It is a number that goes up and does nothing - the skill equivalent of Berserk
  (`spells.md` section 7).
- **20 Enchanting** gains 1 per shard/fragment applied (`Game.cpp:57350`) and **nothing anywhere reads
  `mastery[20]`.** Same shape.
- **Taming** is a whole skill TYPE (`DEF_SKILLEFFECTTYPE_TAMING 3`) with a handler,
  `_TamingHandler` (`Game.cpp:41581-41638`), that computes a search radius `mastery/12`, walks the
  tiles, classifies each monster with an `iTamingLevel` 1-10, tests `mastery/10 < iTamingLevel` - and
  then **`break;` with no effect whatsoever.** Nothing is ever tamed. It is also unreachable, because
  no Skill.cfg row carries type 3.

**And the client's "use a skill" panel dispatches exactly one working action.** The client's own
roster (`Helbreath/CONTENTS/SKILLCFG.TXT`) carries two extra columns, `m_bIsUseable` and
`m_cUseMethod` (`Client/Game.cpp:8287`, `:8297`). A Use button appears only for `m_bIsUseable == 1`
AND `m_iLevel != 0` (`Client/Game.cpp:35992-36002`), and clicking it only sends `REQ_USESKILL` for
`m_cUseMethod` 0 or 2 (`Client/Game.cpp:37690-37698`). From `SKILLCFG.TXT:16-24` that intersection is
ids 17 (method 0), 19 (method 0) and 22 (method 2) - and of those, only 19 (Pretend-Corpse) has a
server implementation. Mining, Fishing and Farming are `m_bIsUseable == 0`: they are driven by
clicking the world with the right tool, not from the panel.

---

## 4. How skills fed the rest of the game

### 4.1 Combat

**The hit roll is where weapon skill lives, and it is NOT a damage percentage.** This corrects the
comment currently sitting in our own `src/server/combat_config.h:62-64`, which reads as though the
original scaled base damage by weapon skill. It did not. Verbatim, `iCalculateAttackEffect`
(`Game.cpp:53374`):

    iAttackerHitRatio  = m_iHitRatio                        // sum of equipped-weapon masteries (:32485, :32793)
                       + mastery[5]                          // bare hand only (:53447)
    iAttackerHitRatio += 50;                                 // flat (:53488)
    if (DEX > 50) iAttackerHitRatio += (DEX - 50);            // (:53857-53860)
    ...
    if (attackerDir == targetDir) targetDefenseRatio /= 2;    // backstab (:53936)
    iDestHitRatio = clamp((attackerHitRatio / targetDefenseRatio) * 50, 15, 99);   // (:53939-53945)
    landed = (iDice(1,100) <= iDestHitRatio);                 // (:53976-53978)

So **one skill point is worth exactly one point of attacker hit ratio**, i.e. `50 / defenseRatio`
percentage points of hit chance. Damage is untouched by mastery.

Damage in the original comes from the weapon dice plus `+ (STR/5)%` (`:53460-53472`), or, bare-handed,
from `iDice(1, (STR + AngelicStr) / 12)` with no skill term at all (`:53444`).

**The critical ("super attack") gate.** `_CheckAttackType` (`Game.cpp:35605-35671`) silently downgrades
attack types 20-27 to a plain swing unless BOTH `m_iSuperAttackLeft > 0` AND the matching weapon skill
is **exactly 100**:

| attack type | required skill at 100 | line |
|---|---|---|
| 20 | 5 Hand-Attack | `:35623` |
| 21 | 7 Short-Sword | `:35629` |
| 22 | 9 Fencing | `:35635` |
| 23 | 8 Long-Sword | `:35641` |
| 24 | 10 Axe-Attack | `:35647` |
| 25 | 6 Archery | `:35653` |
| 26 | 14 Hammer | `:35662` |
| 27 | 21 Staff-Attack | `:35668` |

`m_iSuperAttackLeft` is a separate CHARGE resource: max `level / 10`, granted on an idle timer every
12 ticks (`Game.cpp:4117-4122`), on every 14th hit taken (`:54351-54356`), and by an item affix
(`:54287-54292`); spent one per critical (`:1170-1171`).

The critical's damage bonus is `+ level%` first (`:53597-53609`), then a per-weapon-skill percentage
(`:53611-53621`):

| skill | damage | hit ratio |
|---|---|---|
| 6 Archery | +10% | +30 |
| 7 Short-Sword | **`iAP *= 1` - nothing** | - |
| 8 Long-Sword | +10% | +30 |
| 10 Axe-Attack | +20% | - |
| 14 Hammer | +20% | +20 |
| 21 Staff-Attack | +20% | +50 |
| 5, 9 (default) | **nothing** | - |

then a flat `+100` hit ratio (`:53622`). Note that **skills 5 (Hand-Attack), 7 (Short-Sword) and 9
(Fencing) get no damage bonus from their own critical** even though all three have a dedicated
critical attack type.

**The dash gate is not a gate - it is a disconnect.** There is no check on the request path; instead
`iCalculateAttackEffect` kicks the client (`Game.cpp:53427-53439`):

    if (bIsDash && m_cSkillMastery[sSkillUsed] != 100 && wWeaponType != 25 && wWeaponType != 27) {
        PutHackLogFileList("TSearch Fullswing Hack: ... dashing with only (%d) weapon skill.");
        DeleteClient(sAttackerH, true, true);
        return 0;
    }

The dash's own bonus is `+20` hit ratio (`:53628`) plus a per-skill damage percentage: 8 Long-Sword
+10%, 10 Axe +20%, 14 Hammer +20% (`:53630-53635`). Skills 5, 6, 7, 9 and 21 get nothing from a dash.

**The combo bonus is NOT a skill mechanic** and is easy to mistake for one. `iGetComboAttackBonus`
(`Game.cpp:37269-37301`) is keyed on `_iGetWeaponSkillType` (`:37227-37260`), which derives a skill id
from the equipped weapon's **appearance code**, not from mastery. The tables are at `:37262-37267`.
Combo depends on your weapon class and your consecutive-hit count, and is entirely independent of how
good you are with it.

**Shield** is the one purely defensive interlock:
`if (iDice(1,100) <= mastery[11])` gates the entire shield absorption (`:54114`).

### 4.2 Magic

`.claude/design/plans/spells.md` section 8 records the open question, and `spell_system.md:870-875` recommends
"implement the roll with a `worldserver.json` `magic_mastery_default` that seeds to 100 (never fizzle)".
**That stand-in is confirmed as correct for the spell slice, and this plan replaces its SOURCE rather
than its shape.** (2026-10-06: the stand-in shipped as `spell_success_chance`, 100 at every INT, rolled at the
release - see spell_system.md open question 3, HB-0261.) Verbatim, from `PlayerMagicHandler`:

Cast success (`Game.cpp:17632-17705`):

    sMagicCircle = (sType / 10) + 1;
    dV1 = (mastery[4] == 0) ? 1.0 : mastery[4];
    iResult = (int)((dV1 / 100.0) * _tmp_iMCProb[sMagicCircle]);
    if (INT > 50) iResult += (INT - 50) / 2;
    // circle-vs-(level/10) penalty using _tmp_iMLevelPenalty[]
    // weather: -1/24, -1/12 or -1/5 of iResult
    if (iResult < 100) { if (iResult < iDice(1,100)) { flinch; return; } }   // and NO mana is spent

with the two tables at `Game.cpp:17529-17530`:

    _tmp_iMCProb[]        = {0, 300, 250, 200, 150, 100, 80, 70, 60, 50, 40};
    _tmp_iMLevelPenalty[] = {0,   5,   5,   8,   8,  10, 14, 28, 32, 36, 40};

Magic hit ratio, against the target's Magic-Resistance (`Game.cpp:17717-17738`):

    iResult = mastery[4];
    if (MAG > 50) iResult += (MAG - 50);
    // same circle/level term, + AddAR
    if (sType >= 80) iResult += 10000;   // the "unresistable" band

A successful cast gains 1 SSN on skill 4 (`Game.cpp:20122`). Summoning scales off it too: the follower
cap is `mastery[4] / 20` (`:19214`) and the summon quality roll is `iDice(1, mastery[4] / 10)` with a
floor of `mastery[4] / 20` (`:19232-19236`).

This confirms `spells.md` decision 4.6 exactly: **INT gates learning, MAG is the damage/resist stat,
and magic MASTERY is what the cast roll is actually made of.** At mastery 0 the formula substitutes
1.0 and a first-circle spell lands at 3% - which is why `magic_mastery_default = 100` is the right
stand-in and why the roll must not be deleted.

**Recommendation.** Keep the config key, rename it, narrow its meaning: `magic_mastery_fallback`,
used when the caster has no skill row (an NPC caster, or a player mid-migration). A player with a row
reads their real `magic` mastery. That is a one-line change at the call site and it lets the spell
slice ship before the skill slice without writing the roll twice.

### 4.3 Crafting and item building

`BuildItem.cpp` exists in both halves; the skill is **13 Manufacturing**, not a separate crafting
skill. `CBuildItem` (`HGServer/BuildItem.h`) carries `m_iSkillLimit` (`:23`) - the mastery required to
attempt the recipe - and `m_iMaxSkill` (`:32`) - the mastery ceiling above which the recipe no longer
teaches you anything. `Files/GameConfigs/builditem.cfg` supplies both per row (e.g.
`BuildItem = Dagger 30 ... 40 0`: skill limit 30, max skill 40).

The three gates are quoted in section 3.4. Two are worth calling out as good design:

- **The material-quality damper** (`Game.cpp:40595-40599`) means a low-skill smith handed exotic
  materials produces a mediocre item rather than being blocked - the skill degrades the OUTPUT rather
  than refusing the input.
- **`m_iMaxSkill`** means grinding the same trivial recipe stops teaching. The 1999 design already had
  a diminishing-returns answer, and it was per-recipe rather than global.

Skill 18 (Crafting, the jewel/necklace path at `Game.cpp:36503`) and skill 20 (Enchanting, at `:57350`)
are the two that gain but are never read. **We have no crafting system** - `item_type::resource = 6`
exists (`src/shared/game/item.h:57`, seeded in `stage/server/db/world/0034_clothing_and_resources.sql:25`)
but nothing consumes it. So crafting is a shape to record, not an interlock to honour yet.

### 4.4 Gathering, stealth, resists

- **Gathering** (Mining, Fishing, Farming) all share the same shape: `mastery - difficulty` floored at
  1, then a `d100`. It is a clean, uniform mechanic and the one part of the original that generalises
  without changes.
- **Stealth / hiding.** There is no stealth skill. Pretend-Corpse (19) is the nearest thing and it is
  a positional trick, not a detection contest: it moves the player from the live owner grid to the
  dead owner grid (`Game.cpp:31033-31035`). We have no owner grid at all -
  `.claude/design/plans/completed/player_interaction.md` section D1 records that `tile_occupied` is an O(N) scan and
  that the original's `m_sOwner` / `m_sDeadOwner` split was never built. **Pretend-Corpse therefore
  has a hard prerequisite we do not have**, and it is the right skill to defer.
- **Resists.** Magic-Resistance (3) and Poison-Resistance (23) are the only two, and both are
  target-side rolls. Both are already specified on the spell side:
  `spell_system.md:227` and `spell_effects.md:239`, `:777`.
- **Note the odd one out**: Magic-Resistance is capped by **Level * 2**, not by a stat
  (`Game.cpp:25779`). It is the only skill in the game whose ceiling is level-gated, which makes it
  the only skill nobody can specialise into early.

---

## 5. Traps found in the original - do not port these as features

1. **Taming is an empty handler.** `_TamingHandler` (`Game.cpp:41581-41638`) computes a radius, a
   taming level and a comparison, then breaks. Nothing is tamed. Its skill TYPE is also unreachable
   because no config row uses it. Do not port `DEF_SKILLEFFECTTYPE_TAMING` for symmetry - that is
   `DEF_MAGICTYPE_SPDOWN_SPOT` again (`spells.md` section 7).
2. **Crafting (18) and Enchanting (20) go up and do nothing.** Neither mastery is read anywhere. The
   near-miss makes it worse: the crafting config DOES parse an `m_iSkillLimit` per recipe
   (`Game.cpp:36223`), but it is then used as `iRiskLevel`, "% to loose item if crafting fails"
   (`:36423`) - a field named for a skill gate, repurposed as a risk percentage, never compared to
   `mastery[18]`. If we ship a skill, something must read it, or it does not ship.
3. **Skills 15, 16, 17, 22 are unnamed reserved ids.** Do not carry them forward "for fidelity" -
   carry the gap in the id space if we want id stability, not four `????` rows.
4. **The 700-point cap does not enforce itself.** It only runs when the player has voluntarily
   nominated a skill to sacrifice (`Game.cpp:29912`, default `-1` at `Client.cpp:189`). The actual
   enforcement was a disconnect at login (`:4867-4881`). Porting the cap requires deciding what it
   does when nobody nominated - see open question 3.
5. **The dash gate is a disconnect, not a refusal** (`Game.cpp:53427-53439`). Porting that ports an
   anti-cheat for a client whose source we own, and it punishes a desync as if it were a hack. A
   refusal plus a notice is correct and testable.
6. **Three functions disagree on Hammer's governing stat** (section 3.3). Pick one, write it once.
7. **`iCalculateUseSkillItemEffect` requires water for every skill.** `if (!bGetIsWater(dX,dY)) return 0;`
   sits ABOVE the type switch (`Game.cpp:30877`), so the only branch that can ever execute is fishing.
   Mining's own config row claims `DEF_SKILLEFFECTTYPE_GET value1 == 1`, which that function maps to
   spawning **"Meat"** (`:30893-30896`) - the real mining path is a completely different function
   (`:36818+`). **The `type`/`value1` columns in `Skill.cfg` are largely dead data describing a
   dispatch that does not run.**
8. **Farming passes a boolean as an SSN amount.** `CalculateSSN_SkillIndex(attacker, 2, cFarmingSkill <= cCropSkill + 10)`
   (`Game.cpp:53812`, `:53819`, `:53825`) - harvesting a crop far below your skill gains literally
   zero. It happens to be a sensible diminishing rule, but it is written as an accident and reads as
   one.
9. **A capped skill discards progress rather than banking it** (`Game.cpp:25771-25772`): the SSN gain
   is reverted along with the mastery, so every use at the cap is wasted. Raise the stat later and you
   start that point from scratch.
10. **The 100x test-server multiplier is a compile-time `#ifdef`** (`Game.cpp:25749-25751`). Ours must
    be a config value under `DEF_CLAUDE_TESTING`, not a build flavour.
11. **Critical bonuses are missing for three skills that have critical modes** (5, 7, 9 - section 4.1).
    `case 7: iAP_SM *= 1;` is an explicit no-op someone wrote on purpose and never filled in.
12. **`SkillCheck` omits two skills** (3 and 18, section 3.2), so the downward reconcile is incomplete.

---

## 6. Keep, fix, drop

### Keep - the original was right and a modern elaboration would be worse

- **Use-based progression, no skill points to spend.** You get better at what you do. It needs no UI,
  no respec, no build guide, and it is the mechanic the game is remembered for.
- **A single 0-100 percentage per skill.** Readable at a glance, directly usable as a `d100` gate, and
  it makes every mechanic in section 3.4 a one-line roll. Resist the urge to add ranks, tiers or XP
  bars.
- **The hidden SSN counter.** Progress within a point is invisible, which is what makes the number
  feel earned rather than farmed. Keep it hidden on the wire too - see open question 4.
- **A governing-stat ceiling.** `stat * 2` couples the skill tree to the stat tree without a second
  currency, and it means a stat allocation has a consequence beyond its own line.
- **`mastery - difficulty` then `d100`.** One formula covers mining, fishing, alchemy and crafting.
- **Failure costs nothing.** No penalty, no durability loss on a failed gather, no lost material on a
  failed roll (materials are consumed on the ATTEMPT in manufacturing, but the roll itself is free).
  This is why grinding a skill is relaxing rather than punishing.
- **Per-recipe `m_iMaxSkill`.** Diminishing returns expressed as content, not as a global curve.

### Fix - limited by 1999, not by intent

- **Weapon skill should touch more than hit chance.** One point = one point of hit ratio is a fine
  seed, but it makes mastery 100 feel like an accuracy stat and nothing else. **Proposal:** keep hit
  ratio as the primary, and add a small, configurable damage term - a `weapon_skill_damage_bonus_max`
  ramp mirroring `str_damage_bonus_max` (`src/server/combat_config.h:77`) - seeded to **0.0**, so the
  shipped behaviour is bit-faithful to 1999 and the knob exists for the balance pass. This is exactly
  the pattern `spells.md` decision 4.3 uses for `tick_count`.
- **The all-or-nothing 100 gate on dash and critical.** A binary cliff at exactly 100 means a skill
  is worthless for its special move at 99 and transformative at 100. **Proposal:** make it a
  configurable threshold (`critical_requires_mastery`, `dash_requires_mastery`), seeded to 100 so the
  seed is faithful, and let the balance pass lower it or replace it with a scaled chance.
- **The 700-point cap and the down-skill.** A player-nominated sacrifice skill is a UI for a rule the
  server should own, and it does not work by default. **Proposal:** enforce the total server-side and
  REFUSE the raise instead of draining another skill. "You cannot get better at this until you get
  worse at something else" is a legible rule; silently losing a point in a skill you were not using is
  not. Open question 3.
- **A skill you cannot learn is invisible.** Because mastery 0 blocks all gain (`Game.cpp:25747`) and
  acquisition is a consumable book, a new player has no way to discover what skills exist. **Proposal:**
  deliver the full roster through the content cache regardless of what the character has learned, and
  let the client show unlearned skills greyed - the same argument `spells.md` decision 4.4 makes for
  the `unimplemented` column ("it lets the seed carry all 66 rows on day one ... rather than the table
  quietly pretending they do not exist").
- **Progress discarded at the cap** (trap 9). **Proposal:** bank the SSN, refuse only the mastery
  increment. One line, and it removes a silently wasted grind.
- **Magic-Resistance capped by Level rather than a stat** is an outlier with no stated reason.
  **Proposal:** keep the level cap as the seed (it is what the original did and it is defensible - a
  resist that scales with level rather than build), but make the governing stat a COLUMN so it is a
  data decision rather than a `case` in a switch.

### Drop

- **Taming** (trap 1) - there is nothing to port.
- **Skills 15, 16, 17, 22** (trap 3).
- **Crafting (18) and Enchanting (20) as skills**, until there is a crafting system that reads them.
  Record them in the roster as unimplemented; do not wire gains.
- **Pretend-Corpse (19)** - defer, not drop. It needs the occupancy grid
  (`player_interaction.md` D-5) that does not exist.
- **The `type` / `value1` / `value2` config columns** (trap 7). They describe a dispatch that does not
  run. Our roster carries a `category` for display grouping instead.
- **The `#ifdef DEF_TESTSERVER` 100x multiplier** as a build flavour (trap 10).
- **The dash disconnect** (trap 5).
- **The critical CHARGE (`m_iSuperAttackLeft`)** - out of scope for this slice. It is a resource meter
  with its own accrual clock, its own cap (`level / 10`), and its own HUD element. Coupling it to the
  skill slice would make the skill slice untestable. Section 8 keeps them separate deliberately.

---

## 7. The design

### 7.1 Which database, and why

**Two tables, in two databases**, following the split that `.claude/design/decisions/server-data.md:12` already
draws and that `stage/server/db/player/0002_characters.sql:4-8` states as a rule:

| what | where | why |
|---|---|---|
| the skill ROSTER + per-skill static facts | `world.db.skills` | server-authored CONTENT, edited by a designer, identical for every character - exactly what `world.db` holds (items, creatures, shops, dialogue). Rebuilt from migrations. |
| per-character mastery + progress | `player.db.character_skills` | per-character durable state. `0002_characters.sql:4-8` requires such data to hang off `characters` in a sub-table with `character_id ... ON DELETE CASCADE`, and names "future items/skills" as the case. |

Nothing goes in `gamedata.db` - there is no live world instance state here. Mastery does not need a
session table because a skill has no runtime instance; the value in `player.db` is the value.

**Tall, not wide.** `character_skills` is one row per (character, skill) rather than 24 columns on
`characters`, because the roster grows and a migration per new skill on a wide table is exactly the
append-only pain the versioning rules warn about. Only skills the character has actually learned get a
row; an absent row IS mastery 0, which also makes "has this character learned X" a single lookup.

### 7.2 Proposed schema

Expressible as two new migrations, each with a `-- release:` header. **Nothing here is written yet -
the `sql` agent owns both files and the column names must be agreed with it before either side is
built.**

    -- world.db, next unused number (0055 at time of writing)
    CREATE TABLE skills (
        id              INTEGER PRIMARY KEY,       -- stable; matches the 1999 id where one exists
        internal_name   TEXT NOT NULL,             -- canonical, snake_case: 'long_sword', 'magic_resistance'
        category        INTEGER NOT NULL DEFAULT 0,-- skill_category enum: combat / magic / gathering / crafting / resistance
        governing_stat  INTEGER NOT NULL DEFAULT 0,-- stat_id enum, or a sentinel meaning "level"
        stat_cap_factor INTEGER NOT NULL DEFAULT 2,-- ceiling = governing_stat * this   (1999: always 2)
        max_mastery     INTEGER NOT NULL DEFAULT 100,
        grant_mastery   INTEGER NOT NULL DEFAULT 0,-- what a learn grant sets it to (1999 magic: 20)
        is_implemented  INTEGER NOT NULL DEFAULT 0 -- 0 = in the roster, refused by the server, greyed by the client
    );

    -- player.db, next unused number (0012 at time of writing)
    CREATE TABLE character_skills (
        character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
        skill_id     INTEGER NOT NULL,
        mastery      INTEGER NOT NULL DEFAULT 0,
        progress     INTEGER NOT NULL DEFAULT 0,   -- the hidden SSN counter
        PRIMARY KEY (character_id, skill_id)
    );

Notes on the shape:

- `is_implemented` is lifted directly from `spells.md` decision 4.4 and earns its place for the same
  reason: it lets the seed carry the whole roster (including the deferred Pretend-Corpse and the
  crafting pair) with the server refusing them, rather than the table pretending they do not exist.
- `stat_cap_factor` exists so trap 6 (three functions disagreeing) becomes impossible: the ceiling is
  one row, read once.
- `grant_mastery` captures `GetMagicAbilityHandler`'s hardcoded 20 (`Game.cpp:41646`) as data.
- `COLLATE NOCASE` on `internal_name`: decide deliberately, per `spells.md` decision 4.2 and bug 0008.
  My recommendation is **no** `COLLATE NOCASE` - the roster is authored, never user-entered, and the
  items table does not use it (`0023_items.sql:11`).
- No `date_updated` on `skills`: the cache hashes the whole blob, as `items` does.

### 7.3 Does a skill need a `display_id`? No. Does it need `loc_skill`? Yes.

The brief asks for this argued rather than assumed, so:

**`display_id` - recommend NOT adding one.** The three existing instances of the pattern
(`items.display_id` at `0023_items.sql:12`, creature templates, and `spells.display_id` proposed in
`spells.md` decision 4.1) all point into a **client display catalog** that carries geometry: sprite
sheets, frames, pivots, projectile paths. A skill has no world art at all. What a skill panel
eventually needs is an ICON, and an icon reference is `icon_name TEXT` on the definition - a different
shape from a display catalog, and one nothing in the client can consume today because no skill panel
exists. Adding a nullable `display_id` "for symmetry with items and spells" would create precisely the
empty case that section 5 warns against. **Add `icon_name` as an additive migration when the panel is
designed.**

**`loc_skill` - recommend YES, and a `skills` structure resource alongside it.** Skill names are
server-authored content names, which CLAUDE.md places squarely in the cache and out of `lang.json`
("Server-authored content (item / map / NPC names and descriptions) is a client-cache deliverable -
never in lang.json and never pre-resolved on the wire"). The 1999 build proved the alternative fails:
two rosters, one per side, already drifted on two of 24 rows (section 2). So:

    cache_resource::skills    = 5    // structure: id, internal_name, category, governing_stat, max_mastery
    cache_resource::loc_skill = 16   // strings:   'skill.<internal_name>.name' + '.description'

The ids follow the stated numbering rule at `src/shared/net/protocol.h:1112` ("structure resources in
1..9, localization slices in 10..19") - 5 is the next free structure id, 16 the next free loc id. Raw
`internal_name` is the fallback until the loc slice is delivered, exactly as items and creatures do,
which keeps un-localized content **visibly raw on purpose** (the user's standing preference).

The structure resource is what lets the client draw a complete skill panel - including skills this
character has never learned - without a per-login payload beyond the mastery numbers themselves.

### 7.4 Wire messages

**One new server -> client message. No new client -> server message.**

    skills_updated = 0x00B6   // server: the character's skill mastery
        u8 count
        repeated { u16 skill_id; u8 mastery; u16 progress; }

Sent COMPLETE at world-enter, and with a single entry on a raise. That mirrors `inventory_update`
(`protocol.h:69`, "the character's full owned-item snapshot (at entry + on any change)"), which is the
established pattern for owner-private character state, and it reproduces the 1999 shape (full array at
init `Game.cpp:1930-1933`, singles as `DEF_NOTIFY_SKILL` `:25868`) in a typed, sparse form.

**Why not put it on `world_enter_response`?** That struct is already 60+ fields
(`protocol.h:519-600`) and a variable-length repeated block would make it the only message whose size
depends on character content. A separate message also means a raise and the initial snapshot share one
code path on both sides.

**Why no client -> server message?** Every skill in the v1 scope is PASSIVE - it is consulted by a
mechanic the player already triggers (a swing, a cast, a mining click). The only ACTIVE skill in the
whole 1999 set is Pretend-Corpse, which is deferred (section 6). Adding a `use_skill_request` now would
be a message with no sender. When an active skill lands, it gets one.

**Broadcast: no.** Mastery is owner-private, matching 1999 (`Game.cpp:1930`, `:15650` - the owner's
connection only), matching the composer principle (an observer's client has no use for a number it
cannot act on), and avoiding the per-observer volume that `player_interaction.md` section E2 measured.
What observers already receive is the CONSEQUENCE: `attack_event.hit` and `.damage`
(`protocol.h`, `world_runtime.cpp:2719`).

**The miss path costs no packet change.** `attack_event` already carries a `hit` flag, and it is
already set to 0 for a peace/no-damage swing (`src/server/world_runtime.cpp:2719`, `:2785`, `:3109`).
A skill-driven miss sets the same flag. **The hit roll is a server-only change** - which makes it the
cheapest and most valuable phase in this plan.

**One thing to agree with the `client` agent:** the dash/critical refusal uses the existing
`action_notice` (0x00A9, `protocol.h:75`) with a NEW `notice_code` value. That is a value addition
inside an existing enum, not a layout change - but it is still a shared vocabulary and must be agreed
before either side is written.

### 7.5 Where the numbers live

| number | home | why |
|---|---|---|
| the roster: ids, names, categories, governing stats, ceilings, grant levels | `world.db.skills` | content a designer edits; rebuilt from a migration |
| per-character mastery + progress | `player.db.character_skills` | durable per-character state |
| the SSN threshold curve, the total-point ceiling, the hit-ratio weights, the dash/critical thresholds and percentages, the testing multiplier | `worldserver.json` -> a new `skills` block next to `combat` | the reasoning `combat_config.h:52-53` already states: "loaded from the worldserver.json ... block (so non-technical edits need no DB tool)" |
| the LOCALIZED name and description | `world.db` skill localization rows -> `cache_resource::loc_skill` | server-authored content strings, never `lang.json` |
| **anything at all** | **the client** | **nothing.** No roster, no cap, no curve, no threshold. The client receives the structure cache, the loc cache and `skills_updated`, and draws only numbers the server sent. |

Proposed `worldserver.json` `skills` block, every value a named key rather than a literal, all seeded
to the verified 1999 figures:

    "skills": {
      "ssn": { "linear_below": 50, "multiplier_above": 2 },   // Game.cpp:23904-23910
      "total_mastery_cap": 700,                               // Game.h:89
      "accuracy": {
        "base": 50,                 // Game.cpp:53488
        "dex_threshold": 50,        // Game.cpp:53858
        "scale": 50,                // Game.cpp:53941
        "chance_min": 15,           // Game.h:153
        "chance_max": 99,           // Game.h:157
        "same_facing_evasion_multiplier": 0.5   // Game.cpp:53936 - the backstab rule
      },
      "dash_requires_mastery": 100,       // Game.cpp:53427
      "critical_requires_mastery": 100,   // Game.cpp:35623-35668
      "weapon_skill_damage_bonus_max": 0.0,   // OURS, seeded off (section 6)
      "testing_gain_multiplier": 1        // DEF_CLAUDE_TESTING only
    }

### 7.6 The gain path, server-side

One function, `raise_skill(session, skill_id, amount)`, and every mechanic calls it - the 1999 design
had two near-identical copies (`CalculateSSN_SkillIndex` and `CalculateSSN_ItemIndex`) that drifted
(section 3.3). This is the same argument `spells.md` phase 1 makes about extracting
`apply_health_delta` before poison becomes a fourth inline damage site: **write the one function
first, then hang the mechanics off it.**

Order of operations, all server-side:

1. no row -> return (mastery 0 blocks all gain - `Game.cpp:25747`);
2. `progress += amount * testing_gain_multiplier`;
3. threshold from the SSN curve at `mastery + 1`;
4. if `mastery < max_mastery && progress > threshold`:
   - ceiling check against `governing_stat * stat_cap_factor` -> if it would exceed, **bank the
     progress and skip the increment** (our fix to trap 9);
   - total-cap check against `total_mastery_cap` -> refuse the increment (our fix to trap 4);
   - else `mastery++`, `progress = 0`, persist, and queue one `skills_updated` entry.

Persistence through `hb::shared::db::database` field maps only - no raw SQL. If the shape needs
anything the layer cannot express, that is a request to the `sql` agent, not a workaround.

---

### 7.7 The dialog (user decisions, 2026-10-11 and 2026-10-12)

- **One dialog, two tabs:** Mastery (arts such as short sword, long sword - the combat skills of section 3.1) and
  Skills.
- **Skills are ACTIONABLE physical abilities, like spells but physical** (user, 2026-10-12): a dash for warriors
  and archers, fire arrow and poison arrow for archers, cleave for warriors, and so on. They are used, not
  levelled by use - a new system beside spells, not the 1999 gathering/crafting skills. This supersedes the
  passive-only scope of section 7.4 ("no client -> server message"): skills will need a use request.
- **Professions** (the 1999 gathering and crafting skills: mining, fishing, farming, alchemy, manufacturing,
  crafting, enchanting) are NOT in this dialog: they get their own new tab in the character dialog (user,
  2026-10-12).
- **Rank bonuses are data** (user, 2026-10-12): each mastery carries a list of {rank, bonus} entries so more
  tiers can be added later as rows. For now the only bonus is at 100%: critical strikes, and only for the eight
  physical attack masteries (Hand to hand, Short sword, Long sword, Fencing, Axe, Hammer, Staff, Archery) - the
  arts that carried a critical attack type in 1999 (section 4.1). Magic, Magic resistance, Shield and Poison
  resistance have no bonus, and the dialog hides the section for them.
- **Items name their mastery** (user, 2026-10-12): each item carries a `mastery_id` (world `items`, placed in its
  combat column group) naming the mastery earned when it is used - the designer ties any item to any mastery, as
  1999's per-item `m_sRelatedSkill` did. Not derived from the sub-type: a one- and a two-handed axe share Axe, and
  long swords and the coming great swords share Long sword (so 100% Long sword enables criticals with both).
  Mastery **id 0 is Hand to hand** and is the default: an attack with no weapon trains mastery 0. It references a
  `masteries` roster table (ids, internal name, group, `gain_type`, localization through the content cache),
  which replaces the placeholder table in the client. "Staff" is labelled **Staff and Wand** (the wand is our staff).
- **`masteries.gain_type`** (user, 2026-10-12) - how a mastery is trained: **0 = attack, 1 = successful block,
  2 = magic cast, 3 = successful resist of the mastery's element, 4 = successful poison-tick resist** (a tick that
  deals no damage).
  Only attack (0) and block (1) come through an item: an attack trains the equipped weapon's mastery (a bow, not
  its arrows), a block trains the shield's. Cast and resist masteries (Magic, Magic resistance, Poison resistance)
  are trained by the event itself, with no item. These values go to the wiki when the table lands.
- **Resistance masteries** (user, 2026-10-12), Defense group: Fire, Earth, Ice, Lightning, Magic (catch-all for
  spells with no element) and Poison resistance. Every character starts each at **5%** (a `start_mastery`
  column; 0 for the rest - which also lets them train, since mastery 0 never rises). The four element ones and
  Magic carry an `element` column (the spell system's `damage_element` codes) and train on gain type 3, a
  successful resist of THAT element; Poison trains on gain type 4. **A resist is all or nothing**: the hit deals
  full damage or none (as 1999).
- **Absorb is separate and is not a mastery**: percentage damage reduction per type (Physical, Magic, Fire,
  Earth, Lightning, Ice, ...) comes from ITEM MODIFIERS, never from the mastery list.
- **Attack gains wait on the hit roll**: every swing lands today (section 4.1). The plan is a hit ratio set
  against the target's dodge, from the attacker's and target's stats; until then an attack gain is per swing.
- **Pretend Corpse is deferred**: undecided whether it is a skill or a mastery, since it is a bit of both
  (user, 2026-10-12).
- **Tabs at the bottom left** (the dialog base default; moved from bottom right by the user 2026-10-12), in the UI kit's tab style. Following the UI kit is required; any NEW kit piece
  is thought through before it is authored.
- **List and detail:** a grouped list (Melee, Ranged, Magic, Defense) of rows with icon, name, bar and percent
  on the left; the selected art's detail (large icon, rank, next-point progress, rank bonuses, how it is
  raised) on the right. Built on the HB-0459 kit pieces: section header, shared selectable row, two-pane layout,
  lock glyph.
- **Bar:** the kit's mastery bar (`draw_progress_bar` + `mastery_bar_palette`, `src/client/ui_colors.h`):
  rounded, Forest jade fill, pale next-point line on the thick size.
- **Icons:** one per skill AND one per category. The user authors the art; the earlier item-derived
  candidates were rejected. Slots: 32x32 in a row, 64x64 in the detail, 16x16 beside a category header.
- Mockup: `working/.claude-working/pm/skill_mastery_dialog_layout.html` (scratch, not tracked).
- Still open: rank-bonus tiers vs per-point bonus, the shared total cap and header counter, the final art list,
  and whether masteries are raised only by use (section 11 recommends use only).

### 7.8 The gain curve (user decisions, 2026-10-13)

Supersedes the SSN curve and the caps in 7.6 for masteries; the one-function rule in 7.6 stands.

- **Units.** Progress is a counter. A success adds 2, an attempt that fails adds 1, and no real target adds 0.

  | Gain type | +2 | +1 | 0 |
  |---|---|---|---|
  | 0 attack | hit lands | miss on a real target | swing at empty air |
  | 1 block | blow blocked | hit through the shield | no shield equipped |
  | 2 magic cast | spell affects a target | cast at an empty tile in range | fizzle, no mana, out of range |
  | 3 element resist | spell resisted | spell taken | - |
  | 4 poison | tick resisted | tick took damage | - |

- **Curve.** Steep (cubed). The cost of the step from mastery `n` to `n+1` is
  `max(5, ceil(top_step_cost * ((n + 1) / 100)^3))` units. All masteries share it.
- **Top step per mastery.** `masteries.top_step_cost` is a data column, seeded from the gain type:

  | Gain type | Top step (units) |
  |---|---|
  | attack | 10000 |
  | block | 5000 |
  | cast | 5000 |
  | element resist | 3000 |
  | poison | 3000 |

  The attack cost of 10000 means 5000 hits or 10000 misses for 99 to 100. One mastery is tuned by editing its row, never by code.
- **Leftovers.** On a step, the leftover progress carries over. At 100, progress stops.
- **Deferred.** The total mastery cap, the stat ceilings and any anti-farm rule. Hits on weak targets count for now.

---

## 8. Phases

**(P)** = coordinated pair, both sides land in one change set.

| phase | who | what | depends on |
|---|---|---|---|
| **0. Contracts** | PM | Agree the two table shapes with `sql`; agree `skills_updated` (0x00B6), the two cache resource ids, and the new `action_notice` code with `client`. Nothing is written until both are frozen. | - |
| **1. Schema + seed** | sql | `world.db.skills` + its localization rows + the seeded roster (the 24 ids of section 3.1, minus the four `????`, with 18/19/20 seeded `is_implemented = 0`); `player.db.character_skills`. Server states the migration numbers its code requires. | 0 |
| **2. The gain path** | server | Load/persist mastery at world-enter and save; the single `raise_skill` (7.6); the `skills` config block; `skills_updated` sent complete at entry. **No mechanic reads mastery yet.** Verifiable on its own: a debug grant raises a number and the client receives it. | 1 |
| **3. Cache delivery** **(P)** | server + client | `cache_resource::skills` + `loc_skill` producers and consumers; the client's skill list renders the roster with masteries, greyed where unlearned. First thing a human can look at. | 2 |
| **4. The hit roll** | server | The accuracy formula (7.5) applied to melee: weapon mastery drives `accuracy`, a miss sets the existing `attack_event.hit = 0`. **No packet change.** Weapon skill gains on a landed hit; bare hand gains on skill `hand_attack`. Closes `world_runtime.cpp:2671`. | 2 |
| **5. Dash + critical gates** **(P)** | server + client | Restore the mastery threshold as config (not a disconnect); refuse with `action_notice`; the client shows the reason. Closes `world_runtime.cpp:2567-2568`. Optionally wire `weapon_skill_damage_bonus_max`, seeded 0. | 4 |
| **6. Shield** | server | `d100 <= shield mastery` gates shield defense contribution; gains on a successful block. Needs shields to exist as an equippable defense source (`item_sub_type::shield` exists at `item.h:66`). | 4 |
| **7. Resistances** | server | `magic_resistance` and `poison_resistance` read by the spell slice's resist rolls. **Lands with or after spells, never before.** | 2 + the spell slice |
| **8. Magic mastery** | server | The cast-success roll reads the caster's `magic` mastery; `magic_mastery_fallback` covers NPC casters. A successful cast gains 1. | 2 + the spell slice |
| **9. Gathering** | server + sql | Mining / Fishing / Farming, once there is anything to gather. Deferred - no resource nodes exist. | 2 |
| **10. Verify** | test | A character learns a skill, misses a swing, watches mastery climb, hits the governing-stat ceiling and stops, and is refused a critical below threshold. | 3, 4, 5 |

Phases 2, 4 and 6 are **server-only** - no packet, no client work, no schema beyond phase 1. That is
deliberate: it means the mechanically valuable half of this plan can land without a coordinated change
set.

## 9. Blockers to clear BEFORE starting

The spell plan found that nobody in dev can acquire a spell, which would have made the whole effort
untestable. The same question, asked of skills:

**Can a character in dev acquire or raise a skill? No, and there are three reasons, not one.**

1. **Nothing can grant a skill.** In 1999, acquisition is a consumable book
   (`DEF_ITEMEFFECTTYPE_STUDYSKILL`, `Game.cpp:27841-27853`) - there is no trainer NPC. We have
   consumables (`item_type::consumable = 3`) and a `use_item_request` (0x00AA), so the shape exists,
   but no such item and no such effect. **And because mastery 0 blocks ALL gain
   (`Game.cpp:25747`), a character with no grant can never raise anything** - the system is
   completely inert until acquisition works.
   *Fix, in order of preference:* (a) seed new characters with a small starting set at the grant level
   - `hand_attack`, plus the weapon skill of whatever they start holding - which makes the very first
   swing exercise the system; (b) a `DEF_CLAUDE_TESTING`-wrapped debug grant for everything else. Both
   are cheap. Option (a) alone unblocks phases 2, 4 and 5 end to end.
2. **There is nothing to gather, craft or enchant.** No ore nodes, no fishing spots, no recipes, no
   crafting UI. Six of the 24 skills have no world to act on. This is why phase 9 is last and why
   phases 4-6 (combat) are the real v1.
3. **Pretend-Corpse has a hard prerequisite that does not exist.** It moves the player between a live
   and a dead owner grid (`Game.cpp:31033-31035`). We have no owner grid -
   `player_interaction.md` D-5 records that the original's `m_sOwner` was committed to and never built,
   and D-a records that our corpses currently block tiles because of it.

**One more, softer blocker.** The 1999 game had no skill panel worth speaking of and we have none at
all. Phase 3 exists so that phases 4-6 are observable; without it a tester can only infer mastery from
behaviour. It should not be skipped to "get to the mechanics faster".

## 10. Sequencing against spells and PvP

Three efforts interlock. Read plainly, and this is the whole of it:

    skills phase 2  ->  skills phase 4 (hit roll)  ->  skills phase 5 (dash/crit)
          |                     |
          |                     +--------------------> PvP phase 9 inherits the roll for free
          |
          +--> skills phases 7+8 land INSIDE the spell slice, not before it

- **Skills do not block spells, and spells do not block skills.** `spells.md` phase 2-5 can be built
  today against `magic_mastery_fallback`. What matters is that the fallback is written as a LOOKUP
  with a default, not as a constant - one line at the call site. If it is written as a constant, the
  cast roll gets written twice. **This is the only ordering constraint between the two efforts, and it
  is a code-shape constraint, not a scheduling one.**
- **Skills phases 7 and 8 are part of the spell slice, not of this one.** Magic-Resistance and
  Poison-Resistance have nothing to resist until spells exist; magic mastery has nothing to roll for.
  Building them first would produce three numbers nobody reads - the exact failure mode of Crafting
  and Enchanting in 1999 (trap 2).
- **Skills and PvP are independent, and skills should go FIRST if either is a choice.** PvP
  (`player_interaction.md` phase 9) makes `handle_attack` resolve a player target through the same
  damage path a creature takes. If the hit roll (skills phase 4) already exists, PvP inherits it
  automatically. If PvP lands first, the hit roll has to be threaded through two resolved-target paths
  instead of one. Neither is expensive, but the cheap order is skills-then-PvP.
- **The one real conflict: both plans touch `handle_attack`.** Skills phase 4 inserts a roll before
  damage; PvP phase 9 inserts a second target resolution before both. They should not be in flight at
  the same time in the same function. **Recommend: skills phases 2 + 4 first (server-only, no
  coordination), then PvP phases 1-9, then skills phase 5.**

**What would be wasted work if done in the wrong order:**

- Building the magic-resistance or poison-resistance skill before the spell slice: three tables of
  nothing.
- Building the critical CHARGE meter as part of skills: it is a combat resource, it needs HUD, and it
  would drag a client pair into an otherwise server-only slice.
- Building a `use_skill_request` message before an active skill exists (section 7.4).
- Building the skill panel before phase 2 persists anything: it would render a constant.

## 11. Open questions

Each with a recommendation, so none blocks by merely existing.

1. **Should the roster keep the 1999 ids?** Keeping them makes every citation in this document
   directly checkable and costs nothing; dropping the four `????` leaves gaps at 15, 16, 17, 22.
   *Recommend: keep the ids, accept the gaps*, and say in the migration comment why they are missing.
2. **What is the governing stat now that there are seven?** The 1999 six became seven
   (`.claude/design/decisions/progression-and-stats.md`): Charisma out, Spirit and Agility in. Nothing in the
   1999 table used Charisma, so the mapping is lossless - but Agility has an obvious claim on the
   DEX-capped weapon skills, and Spirit on the magic ones.
   *Recommend: seed the 1999 mapping verbatim (section 3.1), because it is the oracle, and note that
   `governing_stat` is a column precisely so a balance pass can move Archery to Agility with an UPDATE.*
   Also note the arithmetic: with `stat_cap_factor = 2`, mastery 100 requires the governing stat at 50,
   against a base of 10 and a cap of 200 - comfortably reachable, so the seed does not need retuning.
3. **What does the total-mastery cap do when it bites?** 1999 drained a player-nominated skill and did
   nothing at all if none was nominated (trap 4).
   *Recommend: refuse the increment, and tell the player once.* No silent loss, no down-skill UI, no
   sacrifice mechanic. Revisit only if the cap turns out to matter - with 24 skills and a 700 cap it
   almost never will.
4. **Should `progress` be on the wire at all?** 1999 never sent it. Sending it lets the client draw a
   fill bar under each skill; not sending it keeps the number feeling earned.
   *Recommend: send it (the field is in the proposed message), and let the CLIENT decide whether to
   draw it.* That is presentation, which is the client's call, and withholding data the server already
   has to make a UI decision for the client is the wrong side of the principle.
5. **Does a skill gain announce itself?** 1999 sent `DEF_NOTIFY_SKILL` and the client printed
   "<skill> +N%" (`Client/Game.cpp:39734-39757`).
   *Recommend: yes, and no new message.* `skills_updated` carrying one entry IS the announcement; the
   client decides whether that becomes a chat line, a toast, or nothing.
6. **Should mastery persist through a stat reduction?** 1999 clawed it back
   (`SkillCheck`, `Game.cpp:56386`), incompletely (trap 12). We have no respec yet
   (`progression-and-stats.md:38`: "OUT OF SCOPE ... respec of committed points").
   *Recommend: implement the reconcile now, completely, from the `governing_stat` column - so that
   when respec arrives it is already correct, and it costs one loop over the character's rows at
   world-enter.*
7. **`weapon_skill_damage_bonus_max` seeded 0 - is shipping a dead knob right?**
   *Recommend: yes.* It is the same call `spells.md` decision 4.3 makes for `tick_count = 1`: the seed
   describes what the oracle did, and turning it on later is one config edit rather than a code change.

## 12. Release proposal, and findings reported in passing

**Release.** `server_release` is `0.0.3-alpha` (`src/shared/util/version.h:53`). I propose it moves
**Minor** once phases 2-5 land - a skill system plus a hit roll is a meaningful addition, not a fix -
and **nothing** for this document, which is a plan. **This is a proposal for the user, not a decision,
and not authorization.** Phase 1 also implies an `sql_release` proposal, which is the `sql` agent's to
make.

**Findings spotted while reading, reported because they should not be lost:**

1. **`src/server/combat_config.h:62-64` describes the original inaccurately.** It says "The original
   scaled dash/crit by weapon-skill / level percentages". The critical scaled by **level percent**
   (`Game.cpp:53597-53609`) and then by a fixed per-weapon-SKILL-ID percentage
   (`:53611-53621`) - the percentage is a property of WHICH skill, not of how high it is. Mastery
   itself never scaled damage anywhere in the original. The same wording is repeated in
   `.claude/design/decisions/creatures-and-npcs/melee-combat-timing.md:72`. Not fixed here (the brief says no
   production code); it is a one-line comment correction that should ride with phase 5.
2. **`src/server/combat_config.h:14` cites `.claude/design/plans/progression-and-stats.md`, which does not
   exist.** The document lives at `.claude/design/decisions/progression-and-stats.md`; the historical copy is
   at `working/reference/historical/docs/plans/progression-and-stats.md`. The same stale path appears in
   `stage/server/db/player/0010_stat_rework.sql:4` and
   `stage/server/db/world/0028_archetype_presets.sql:6` (as `docs/plans/...`, an even older root).
   Migrations are append-only so those two cannot be corrected in place - a comment in the next
   migration that touches those tables is the honest fix.
3. **`world_runtime.cpp:2671` - "Hit-ratio miss chance is a later refinement" - means every swing in
   our game currently lands.** Worth stating to the user in those words, because it is the most
   player-visible consequence of not having skills and it is not obvious from the comment.

