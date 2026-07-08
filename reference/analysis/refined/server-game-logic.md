# server game logic â€” combat, stats, skills, magic, items, drops, PK

Verified/refined analysis of the authoritative game rules in `reference/original/HGServer/` (the ~57.6k-line
`Game.cpp` god class â€” 57,646 lines confirmed). All line references are
`reference/original/HGServer/Game.cpp:<line>` unless another file is named. This is the refined pass over
`reference/analysis/server-game-logic.md`; see the **verification log** at the end for what was
re-checked, corrected, or still unverified.

> **Provenance warning.** This source is **not** vanilla Helbreath 2.24b. It is a community-modified
> lineage (comments credit Hypnotoad, Snoopy, Centu, Dax, "HBest"; Spanish comments in the enchant
> system; references to "3.51" packet checks). Mod-era systems present: Gizon/majestic points,
> angel pendants, shard/fragment enchanting (Spanish comments), Heldenian war, ancient-tablet
> slates, repair-all, lottery, server-wide kill broadcast. The remake's "1999 oracle" is therefore
> *this* binary's behavior, not retail HB.

> **Scope tagging (per `design/decisions.md`).** Every subsystem below carries one of:
> **`[core-logic]`** (1999-standard rules â€” bug-for-bug fidelity applies),
> **`[fork-addition (cut candidate)]`** (non-standard fork extra â€” tagged, not yet decided),
> **`[replace-with-modern]`** (rebuilt from scratch â€” preserve the *logic*, not byte formats).
> Core logic leads each section; fork and modernized systems are pulled out into
> **Â§11 (fork additions)** and **Â§12 (replace-with-modern)** so the port can lift the core cleanly.
> A consolidated cut-tag roster is in **Â§13**.

---

## 1. core primitives and the server tick `[core-logic]`

### 1.1 dice

All randomness goes through one helper (`iDice`, :17032):

```
DWORD iDice(throw, range):
    if range <= 0: return 0
    iRet = 0
    for i = 1 .. throw:  iRet += (rand() % range) + 1     // XdY, uniform 1..range each
    return iRet
```

`rand()` is CRT `rand()`; the seed is re-randomized every 3 minutes with `srand(time(0))`
(`OnTimer`, :47117â€“47123; also seeded at startup :826). Notation below: `XdY` = `iDice(X, Y)`.

**Modern mapping:** one shared `shared/game/dice` utility over `std::mt19937_64` (seedable for the
agent harness determinism hooks); keep the `XdY` call signature so formulas port 1:1.

### 1.2 tick architecture

A multimedia timer fires every **300 ms** (`_StartTimer(300)`, `reference/original/HGServer/Wmain.cpp:554`,
`timeSetEvent` at `Wmain.cpp:679`) and posts to the window proc, which calls `CGame::OnTimer`
(:47040). `OnTimer` runs `GameProcess()` (socket/message pump) every tick and gates sub-systems by
elapsed-time checks against per-subsystem timestamps:

| cadence | work | ref |
|---|---|---|
| every 300 ms tick | `GameProcess()` message pump | :47047 |
| > 1000 ms | `CheckClientResponseTime()` (per-player upkeep, below) + `CheckDayOrNightMode()` | :47052â€“47055 |
| > 1000 ms | `DelayEventProcessor()` (timed magic release, skill completion) | :47070 |
| > 1000 ms | `CheckDynamicObjectList` + `DynamicObjectEffectProcessor()` (field damage), notices, special events, energy spheres | :47089 |
| > 600 ms | `MobGenerator()` (spawns) | :47099 |
| > 3 min | `srand(time(0))` re-seed | :47117 |
| > 5000 ms | fish processor/generator, collected mana, crusade starter, apocalypse ender | :47125 |
| > 20 s | `WhetherProcessor()` (weather) | :47135 |
| > 2 h | `FightzoneReserveProcessor()` reset | :47144 |
| > 10 s | `UpdateMapSectorInfo()`, `MineralGenerator()` | :47169 |

`CheckClientResponseTime` (:3795) iterates every client each ~1 s and drives all per-player timers:

| timer | period | effect | ref |
|---|---|---|---|
| client timeout | `DEF_CLIENTTIMEOUT` 10000 ms | disconnect | Game.h:65, :3823 |
| hunger | `DEF_HUNGERTIME` 60000 ms | `m_iHungerStatus--` (floor 0), **only if level â‰¥ `DEF_LEVELLIMIT` 20** and not admin | Game.h:70/149, :3842â€“3851 |
| HP regen | `DEF_HPUPTIME` 15000 ms + hunger penalty | `TimeHitPointsUp` | Game.h:68, :3865 |
| MP regen | `DEF_MPUPTIME` 20000 ms + hunger penalty | `TimeManaPointsUp` | Game.h:69, :3871 |
| SP regen | `DEF_SPUPTIME` 10000 ms + hunger penalty | `TimeStaminarPointsUp` | Game.h:66, :3877 |
| poison tick | `DEF_POISONTIME` 12000 ms | `PoisonEffect` | Game.h:67, :3882 |
| autosave | `DEF_AUTOSAVETIME` 600000 ms | save player (not in fight zones) | Game.h:73, :3887 |
| exp stock | `DEF_EXPSTOCKTIME` 1000*10 ms | `CalcExpStock` (apply banked exp, level-up check) | Game.h:76, :3894 |
| auto exp | `DEF_AUTOEXPTIME` 1000*60*6 (6 min) | free `level/2` exp if player earned less than that since last tick | Game.h:78, :3903â€“3916 |
| shut-up / rating cooldown | **âˆ’1** per pass | :3836â€“3840 |
| special-ability cooldown, locked-map, dead-penalty | **âˆ’3** per pass | :3933, :3950, :3958 |

Hunger penalty on regen: if `m_iHungerStatus <= 30`, each regen interval is lengthened by
`(30 âˆ’ hunger) * 1000` ms (:3858â€“3862). At hunger â‰¤ 0 the regen functions return without effect
(`TimeManaPointsUp` :17059, `TimeHitPointsUp` :52932, `TimeStaminarPointsUp` :17090).

**Modern mapping:** fixed-timestep scheduler in the new server core; encode each cadence as a named
constant; per-player upkeep is a component ticked at 1 s with the same period table. The âˆ’1 vs âˆ’3
decrement mismatch (quirk Q11) must be reproduced or ledgered.

### 1.3 server-side rate limits (anti-speedhack) `[replace-with-modern]`

These are anti-cheat checks (rebuilt server-side per `decisions.md`), but the *thresholds they
encode are game feel* (`[core-logic]` to preserve): minimum swing 450 ms, minimum cast gap 1500 ms,
minimum move gap 200 ms. They compare *client-supplied* timestamps (trailing DWORD on motion
packets, :1113) â€” in the remake the same thresholds must be enforced against a trusted server clock.

* attack: gap < 450 ms â†’ disconnect + hack log (`bCheckClientAttackFrequency`, :46914).
* magic: gap < 1500 ms between confirmed casts â†’ disconnect (`bCheckClientMagicFrequency`, :46948).
* move: gap < 200 ms â†’ disconnect (`bCheckClientMoveFrequency`, :46998); skipped once after a blocked
  move or combat-mode toggle (:46983â€“46993).
* additionally, real server time between attack/cast actions < 1000 ms in `PlayerMagicHandler`
  (:17555) and a 7-attacks-per-3500 ms burst check in the attack handler both disconnect.
* casting without a confirmed pre-cast (`m_iSpellCount > 1`) and consecutive casts without the pause
  flag clearing disconnect ("TSearch Spell Hack", "Cast Delay Hack").
* dashing (`OBJECTATTACKMOVE`) with weapon skill â‰  100 (except weapon types 25 pickaxe / 27 hoe)
  disconnects ("Fullswing Hack", `iCalculateAttackEffect` :53427â€“53439).

---

## 2. character stats, level, experience `[core-logic]`

### 2.1 experience curve

Recursive closed form (`iGetLevelExp`, :23889):

```
exp(0)   = 0
exp(L)   = exp(L-1) + L * ( 50 + L * (L/17) * (L/17) )      // integer division L/17
```

Cached at startup into `m_iLevelExpTable[1000]` (loop :785â€“786, Game.h:929). `iGetExpLevel(exp)`
(:33542) linear-scans levels 1..999 and returns 0 if no bracket matches. Max level
`DEF_PLAYERMAXLEVEL = 180` (Game.h:161), overridable by `Npc.cfg`/settings (`m_iPlayerMaxLevel`,
:5453; 0 â†’ 180).

### 2.2 derived pools

* `MaxHP = Vit*3 + Level*2 + (Str + AngelicStr)/2`, reduced by `iRet/m_iSideEffect_MaxHPdown` if a
  MaxHP-down weapon is equipped (`iGetMaxHP`, :39856).
* `MaxMP = (Mag + AngelicMag)*2 + Level*2 + (Int + AngelicInt)/2` (`iGetMaxMP`, :39870).
* `MaxSP = (Str + AngelicStr)*2 + Level*2` (`iGetMaxSP`, :39881).
* Max carry weight = `(Str + AngelicStr)*500 + Level*500` (`_iCalcMaxLoad`, :25489). Item weight =
  `m_wWeight * count`; **gold (id 90)** total weight divided by 20; floor 1 (`iGetItemWeight`,
  :42653).

> "Angelic" stats are a fork system (angel pendants) â€” see Â§11.1. In the core formulas they are
> additive stat bonuses; if angels are cut, the `AngelicX` terms are simply 0.

### 2.3 regen formulas

* **HP** (`TimeHitPointsUp`, :52923): `gain = 1dVit`, floored at `Vit/2`; reduced by
  `gain/m_iSideEffect_MaxHPdown`; plus `m_iHPstock` (banked from HPSTOCK food, cap 500); the sum is
  boosted by `+AddHP%` (rare-item HP-recovery bonus). Blocked while dead / hungry(â‰¤0) /
  pretending-corpse (skill 19).
* **MP** (`TimeManaPointsUp`, :17051): `gain = 1d(Mag + AngelicMag)`, boosted `+AddMP%` (:17064).
* **SP** (`TimeStaminarPointsUp`, :17082): `gain = 1d(Vit/3)`, boosted `+AddSP%`, then flat bonus
  `+15` if level â‰¤ 20, `+10` if â‰¤ 40, `+5` if â‰¤ 60.

Chat costs SP: normal/party/guild chat âˆ’3 (guild requires level > 10 âˆ§ SP > 5), global shout `!`
âˆ’5 (level > 10, SP â‰¥ 5) â€” all skipped while a FirmStaminar potion timer is active (:9163â€“9317).

### 2.4 leveling

`bCheckLevelUp` (:23931) loops while `exp â‰¥ nextLevelExp`:

* below max level: `level++`, `m_iLU_Pool += 3` (`DEF_TOTALLEVELUPPOINT` 3, Game.h:79), each stat
  clamped to `DEF_CHARPOINTLIMIT = 1000` (Game.h:92 â€” *mod value, see Â§11.4*), HP/MP/SP refilled to
  max, level >100 forces civilians to combatant mode (:23960â€“23962).
* at max level: `m_iGizonItemUpgradeLeft++` (majestic point â€” *fork, Â§11.2*), exp pinned to
  `m_iLevelExpTable[max]` (:23986â€“23989). **The function always returns `false`** (:23997) â€” Q2.

Stat allocation (`LevelUpSettingsHandler`, :24261): client sends six shorts; rejected when the sum
exceeds the pool, any value < 0, any stat would pass 1000, or total stats would exceed
`(level-1)*3 + 70` (:24337, :24350) â€” i.e. **base stat total at creation is 70** and every level
gives exactly 3. A failed total triggers server-side pool repair
(`pool = 3 + (level-1)*3 + 70 âˆ’ totalStats`, floor 3, :24340).

Stat *redistribution* (majestic respec â€” `StateChangeHandler`, :24006; *fork, Â§11.2*) costs 1 Gizon
point, only valid when `Str+Vit+Dex+Int+Mag+Chr == 179*3 + 70` (= 607, i.e. only at max level 180,
:24087); moves exactly 3 points (:24095); per-stat floor 10; guild masters cannot drop Charisma
below 20. It reduces pools (`HP âˆ’= dStr+3*dVit`, `MP âˆ’= dInt+2*dMag`, `SP âˆ’= 2*dStr`, :24152â€“24154)
and wipes magic the Int no longer supports (`bCheckMagicInt`, :24200). The mapping helper
`bChangeState` (:24223) is buggy â€” **Q1**.

### 2.5 exp award pipeline

Kills bank exp into `m_iExpStock`; `CalcExpStock` (:33479) applies it every 10 s, zeroes it on
no-penalty/no-reward maps, and re-checks level-up. `GetExp(h, exp, own)` (:45802):

* level â‰¤ 80 multiplier: `exp *= ((80 âˆ’ level) * 0.025 + 1.025)` (:45812â€“45818).
* on `aresdend1`/`elvined1`: level â‰¥ 80 â†’ `exp/10`; a second `exp/4` branch is dead (Q5, :45820â€“45825).
* party (confirmed, status `DEF_PARTYSTATUS_CONFIRM`): living, non-pretending members on the **same
  map** split `unit = (exp + exp*(members/DEF_MAXPARTYMEMBERS)) / members` (`DEF_MAXPARTYMEMBERS`
  100, Client.h:38) â€” the bonus term integer-divides to 0 for any sane party size (Q4) â€” each member
  gets `unit`, tripled by EXP slate flag `0x10000` (:45829â€“45876).
* solo: full exp, tripled by EXP slate (:45877â€“45882).

Levels 1â€“5 and 6â€“20 are *supposed* to receive starter gold on level-up (comments: 100 / 300 gold) â€”
dead code, Q2 (:33510â€“33531).

---

## 3. melee/ranged combat â€” `iCalculateAttackEffect` (:53374â€“54709) `[core-logic]`

The single melee/arrow damage pipeline. Parameters: target/attacker handle+type, expected target
tile (`tdX,tdY` â€” attack whiffs if the target moved), `iAttackMode` (`wType`: 0 none, 1 melee,
2 arrow, 20+ super attacks), `bNearAttack` (attacked an adjacent tile), `bIsDash`, `bArrowUse`
(secondary call that must not re-consume an arrow).

### 3.1 attacker offense (player)

Weapon type is read from appearance bits `(m_sAppr2 & 0x0FF0) >> 4` (:53424):

* **Fist (type 0):** `AP_SM = AP_L = 1d((Str+AngelicStr)/12)`, min 1; `hitRatio = m_iHitRatio +
  skill[5]`; using-skill set to 5 (:53443â€“53450).
* **Melee (1..39):** `AP_SM = (DiceThrow_SM)d(DiceRange_SM) + Bonus_SM` (the equipped weapon's
  small/medium dice from Item.cfg, cached in `CalcTotalItemEffect`); same for `_L` (large targets);
  then **STR scaling**: `AP = AP + AP*((Str+AngelicStr)/5)/100`, rounded `+0.5` (:53451â€“53473).
* **Bow (â‰¥ 40):** weapon (arrow) dice + bonus, then `+ 1d((Str+AngelicStr)/20)` each
  (:53474â€“53486). Rain/storm reduces archery hit ratio by 1/20, 1/10 or 1/4 by weather level
  (:53863â€“53870).

Then for all: `hitRatio += 50` (:53488), AP floor 1.

Modifiers, in order:

| modifier | effect | ref |
|---|---|---|
| custom (manufactured) weapon | clamp AP into `[m_iMinAP, m_iMaxAP]` (computed in Â§6.3) | :53492â€“53503 |
| full hero set bonus (warrior) | `hitRatio += 100; AP += 5` | :53507â€“53511 |
| KlonessEsterk/KlonessWand (id 851/863/864) in right hand | `+rep` damage: own rating > 0 â†’ `+clamp(rating/100, 5, 15)`; vs player with rating < 0 â†’ `+min(|rating|/10, 10)` | :53513â€“53534 |
| BerserkWand 732/738 | `AP += 1` | :53535â€“53539 |
| id 847 two-hand at night / id 848 by day | `AP += 4` | :53542â€“53553 |
| KlonessBlade/KlonessAxe 849/850 two-hand | same rep rules as 851 | :53554â€“53572 |
| NecklaceOfKloness 859 | vs player: `+min(|targetRating|/20, 5)` | :53575â€“53586 |
| **super attack** (`iAttackMode â‰¥ 20`, charges left, not arrow re-use) | `AP += AP * level/100` (rounded); per-skill extra: skill 6/8 `+AP/10, hit +30`; 10 `+AP/5`; 14 `+AP/5, hit +20`; 21 `+AP/5, hit +50`; then `hit += 100 + m_iCustomItemValue_Attack` | :53595â€“53624 |
| **dash attack** | `hit += 20`; skill 8 `+AP/10`; 10/14 `+AP/5` | :53626â€“53636 |
| AR bonus item | `hit += m_iAddAR` | :53639 |
| Dex > 50 | `hit += (Dex + AngelicDex) âˆ’ 50` | :53857â€“53861 |

NPC attacker: `AP = (AttackDiceThrow)d(AttackDiceRange)` from NPC config, `hit = m_iHitRatio`
(:53646â€“53678).

### 3.2 target defense and the to-hit roll

Player target hard-outs: dead, invincible slate (`status & 0x400000`), civil/neutral PK
protections, moved tile, admin, same party (:53681â€“53701). Safe-attack mode (the "v1.1 safe mode")
halves AP against enemies and forbids hitting same-side except in fight zones (different guilds,
half AP) (:53706â€“53722).

`DR = m_iDefenseRatio + m_iAddDR` (player) or NPC `m_iDefenseRatio`. Protect magic on target:
status 3 (Defense-Shield) `DR += 40`; 4 (Greater DS) `DR += 100` (:53915â€“53916). Protection-from-Arrow
(status 1) nullifies arrow hits entirely (`return 0`, :53911); NPC type 54 with PFA only blocks
non-adjacent attackers (:53927).

If attacker and target face the same direction (back attack), `DR /= 2` (:53936). Floor 1. Then:

```
finalHit% = (AR / DR) * 50        clamped to [DEF_MINIMUMHITRATIO 15, DEF_MAXIMUMHITRATIO 99]
hit if 1d100 <= finalHit%                                  (:53939â€“53978, Game.h:153/157)
```

Berserk attacker doubles AP **only for normal attacks** (`iAttackMode < 20`, :53947â€“53950).
`AP += m_iAddPhysicalDamage` (rare items, :53953). `bNearAttack` halves AP (:53957). Player targets
shave `1d(Vit/10) âˆ’ 1` off both APs (:53963). Player attacker AP floor 1, NPC floor 0 (:53967â€“53974).

On hit, attacker-side extras (player): starving (`hunger â‰¤ 10`) / zero-SP attackers whiff 10% of
hits (`1d10 == 5` â†’ return, :53981); combo counter increments and wraps 1..4 after 4 (:53982â€“53984);
combo bonus by weapon skill (`iGetComboAttackBonus`, :37269, tables `{0,0,0,1,2}` fist,
`{0,0,0,0,0}` archery/hammer, `{0,0,1,2,3}` short-sword/axe/staff, `{0,0,1,3,5}` long-sword,
`{0,0,2,4,8}` fencing â€” index = combo count) plus `m_iAddCD` once combo â‰¥ 2 (:53986â€“53992).
Special-weapon main effects: type 1 adds `m_iSpecialWeaponEffectValue` on super attacks; type 2 =
poison blade (SA 61, level = value*5); type 3 = "righteous" (SA 62 â†’ vs rating<0 targets
`+min(|rating|/10,10)`) (:53994â€“54011, :54045â€“54053). Fight-zone `AP += AP/3` (:54013);
Heldenian battlefield same; crusade duty 1 (soldier) vs players: level â‰¤ 80 `AP *= 2`,
â‰¤ 100 `+70%`, else `+1/3` (:54023â€“54035).

### 3.3 player-target damage application

Recently-active check: target must have acted within `DEF_RAGPROTECTIONTIME` 7000 ms or the hit is
discarded (log-out protection, :54041, Game.h:93).

**Hit location** `1d10000`: 1â€“4999 body, 5000â€“7499 legs (pants+leggings), 7500â€“8999 arms,
9000â€“10000 head (:54057â€“54061). The matching armor's absorption percent (capped 80) removes
`AP_SM * abs/100` (:54063â€“54111). **Shield block**: if shield absorption > 0 and
`1d100 â‰¤ skill[11]` â†’ shield SSN +1, absorb `min(shieldAbs,80)%` more, shield durability âˆ’1
(non-neutral, `m_cSide != 0` only), break â†’ unequip (:54113â€“54136). `AP_SM âˆ’= (armorAbs + shieldAbs)`,
floor 1 (:54138).

Attacker special abilities (activated hero-weapon effects): 1 = damage becomes `max(AP, targetHP/2)`;
2 = freeze target 30 s; 3 = paralyze (hold 2) 10 s; 4 = damage equals target HP (execution);
5 = lifesteal heals attacker by AP (:54141â€“54175). Defender special abilities: 50 = breaks
attacker's weapon (`CurLifeSpan = 0`); 51 = immune on its own equip-pos hit location; 52 = immune to
all melee (:54177â€“54193). Lucky-effect targets survive lethal hits with 1 HP 10% of the time
(`1d10 == 5`, :54195â€“54198).

Per-location armor durability loss via `bCalculateEnduranceDecrement` (:53274): base 1; vs other
side: hammer skill (14) = 20, or with two-hand hammers BattleHammer 761 = 30, GiantBattleHammer
762 = 35, BarbarianHammer 843 = 30, MasterBattleHammer 745 = 30; axe skill (10) = 3. Defender SA 52
sets 0. Durability 0 â†’ unequip + notify. **Hammer smash**: chance value = `6d(maxâˆ’cur)` (max < 2000)
else `4d(maxâˆ’cur)`; halved (761) or `*5/8 +7/8` rounding (762/843/745); non-hammer-weapon `(x+3)/4`;
ids 621/622 immune; if `cur < chance` the armor is force-unequipped (:54200â€“54234 caller,
:53333â€“53369).

SA 2 (ice attacker) strips target's Protect magic (:54236). SA 5/6/61 poison on failed poison
resist: levels 15 / 40 / weapon-value*5 (:54255â€“54267).

`HP âˆ’= AP_SM`; death (**`HP <= 0`** for players) â†’ `bAnalyzeCriminalAction` + `ClientKilledHandler`,
killed-dice = target level (:54269â€“54276). Survivor extras: `m_iAddTransMana` converts AP*x% into MP
(:54279); `AddChargeCritical` % chance to gain a super-attack charge (cap `level/10`) (:54287);
**damage-move** (knockback) if `AP â‰¥ 40` (60 in fight zones): direction away from attacker, client
told via `DEF_NOTIFY_DAMAGEMOVE` (:54301â€“54323); otherwise a visible damage motion unless suppressed
by a weapon-skill probability table (skill 6: 35%, 8: 10%, 9: 29%, 10: 25%, 14/21: 20% via
`1d10000 < prob`, :54326â€“54343). Being hit breaks Hold-Person (status 1 only, :54345).
**Super-attack charging:** every 15th hit *taken* grants the victim +1 charge up to `level/10`
(:54351â€“54357).

### 3.4 NPC-target application

Crusade: same-side war structures (types 40,41,43â€“47,51) immune; attacking enemy GMG (41) drains its
mana stock 1 per 500 damage (:54366â€“54398). `cActionLimit` 1/2 = invulnerable. Damage = `AP_SM` for
small (`m_cSize == 0`) else `AP_L` (:54405). Negative `m_iAbsDamage` *reduces* damage by `|abs|%`
(floor 1) â€” and type 31 (Demon) vs SA-7 attackers takes `+3d2` (:54409â€“54417). SA 2 strips NPC
protect. Action limits 0/3/5 take HP damage (:54439). Death (**`HP <= 0`** here, :54447) â†’
`NpcKilledHandler`, killed-dice = NPC HitDice.

Survivors counterattack with `1d3 == 2` probability (retarget if attacker closer than current
target), are slowed (`m_dwTime` reset) with `1d3 == 2`, and energy-sphere targets get the
double-knockback minigame (:54453â€“54601). Hold on NPCs: status 1 clears on hit; status 2 (paralyze)
has a 10% (`1d10 == 5`) break chance per hit only for HitDice > 50 (:54607â€“54616). "NoDieRemainExp"
NPCs (exp-bearing structures) pay out exp equal to damage until exhausted, with `m_iAddExp%` item
bonus, crusade divides by 3, and rabbits/cats (55/56) give 0 to level > 100 (:54618â€“54647).

### 3.5 weapon SSN and durability on swing

After any attack vs NPC/player (:54652â€“54699): equipped weapon (except id 231) gains skill
experience +1 per swing; on a kill `1d(killedDice)`, doubled if attacker HP â‰¤ 3 (clutch-kill bonus).
Weapon durability âˆ’1 per swing; melee in bad weather: light rain `+1` with 1d3==1, medium `+1d2`
with 1d2==1, storm `+1d3` with 1d2==1 (:54672â€“54679); neutral players don't lose durability
(:54681). 0 â†’ unequip. Fist attacks instead grant skill-5 SSN +1 (:54696). On a miss the combo
counter resets (:54702â€“54705). Returns banked exp for `GetExp`.

### 3.6 attack entry path

`ClientMotionHandler` `DEF_OBJECTATTACK` (:1165): `_CheckAttackType` (:35605) validates super
attacks â€” `wType` 20..27 map to fist/short/fencing/long/axe/bow/hammer/staff supers and demote to a
normal attack (or arrow) unless `m_iSuperAttackLeft > 0` **and** the matching skill is 100; bow
supers also require an arrow. On a confirmed super (`wType â‰¥ 20`) the charge is decremented
(:1169â€“1172). `iClientMotion_Attack_Handler` (:9983) snaps the attack onto the target object's
actual tile when adjacent (`bNearAttack`), enforces range (â‰¤1 tile except Stormbringer id 845 â‰¤4),
applies the rare "poison" weapon attr (type 2 in main slot â†’ poison on the target *on swing*, level
= value*5, :10115â€“10138 â€” Q12: procs before the hit roll), handles Firebow 873 (drops a 4â€“10 s FIRE3
object on the tile) and the disabled DirectionalBow 874 loop, then calls `iCalculateAttackEffect`.
If the target tile is empty it tries mining instead (:10178). Arrows: the equipped bow requires
`m_cArrowIndex`; one arrow is decremented per swing *before* the hit roll (:53891â€“53909).

---

## 4. magic system `[core-logic]`

> The spell *table* is data (Magic.cfg). The cast pipeline, resistance math, and effect handlers are
> core logic. Mod-flavored spell *contents* (e.g. the Resurrection-wand flow) are noted inline; the
> machinery is standard.

### 4.1 spell data (`Magic.cfg`, decoder :21127â€“21452)

Per spell: `number(0..99) name m_sType m_dwDelayTime m_dwLastTime ManaCost(sValue1)
range(sValue2,3) effect(sValue4,5,6) effect2(sValue7,8,9) effect3(sValue10,11,12) m_sIntLimit
m_iGoldCost m_cCategory m_iAttribute`. Negative gold cost = not purchasable (item/event only).
Category 1 = aggressive (cannot cast standing on safety-attribute tiles). Attribute = element:
1 earth, 2 air(lightning), 3 fire, 4 water/ice (drives `m_iAddAbsXXX` absorption).

`reference/original/Files/GameConfigs/Magic.cfg` ships **65 spells** (verified â€” *not 70; the original doc said
70*). The 65 ids by circle: C1 {0,1,2}; C2 {10,11,12,13,14}; C3 {20,21,23,24,25,26,27,28};
C4 {30,31,32,33,34,35,36,37,38}; C5 {40,41,42,43,44,45,46,47}; C6 {50,51,53,54,55,56,57};
C7 {60,61,62,63,64,65,66,67}; C8 {70,71,72,73,74,76,77,78}; C9 {80,81,82,83}; C10 {90,91,94,95,96}.

| circle | spells (id name / type / mana / Int) |
|---|---|
| 1 | 0 Magic-Missile T1 m8 i18 (1d8); 1 Heal T2 m15 i20 (2d6+10); 2 Create-Food T10 m18 i18 |
| 2 | 10 Energy-Bolt T3 m15 i24 (2d4+1); 11 Staminar-Drain T5 m14; 12 Recall T8 m15; 13 Defense-Shield T11 m19 60s; 14 Celebrating-Light T5 m20 |
| 3 | 20 Fire-Ball T3 m27 i26 (2d6+2); 21 Great-Heal T2 m28 (4d10+20); 23 Staminar-Recovery T7 m20; 24 Protection-From-Arrow T11 60s; 25 Hold-Person T12 30s; 26 Possession T15; 27 Poison T17 (level 15); 28 Great-Staminar-Recov. T7 |
| 4 | 30 Fire-Strike T3 m36 (2d8+3); 31 Summon-Creature T9 m35 i38; 32 Invisibility T13 60s; 33 Protection-From-Magic T11; 34 Detect-Invisibility T13; 35 Paralyze T12 50s; 36 Cure T17; 37 Lightning-Arrow T1 (4d5+10); 38 Tremor T22 |
| 5 | 40 Fire-Wall T14; 41 Fire-Field T14; 42 Confuse-Language T16 120s; 43 Lightning T1 (4d7+12); 44 Great-Defense-Shield T11 40s; 45 Chill-Wind T23 (freeze 5s); 46 Poison-Cloud T14 (lvl 15, 10=PCLOUD); 47 Triple-Energy-Bolt T3 |
| 6 | 50 Berserk T18 40s; 51 Lightning-Bolt T19 (4d5+18 / 4d2+6); 53 Mass-Poison T17 (lvl 40); 54 Spike-Field T14; 55 Ice-Storm T14 (not sold); 56 Mass-Lightning-Arrow T1 (5d6+20); 57 Ice-Strike T23 (5d6+12, freeze 4s) |
| 7 | 60 Energy-Strike T21 (7d6+17); 61 Mass-Fire-Strike T3 (5d6+12 / 7d10+18, not sold); 62 Confusion T16 20s; 63 Mass-Chill-Wind T23 (freeze 10s); 64 Earthworm-Strike T25 (7d6+17 Ã—2); 65 Absolute-Magic-Protect. T11 60s; 66 Armor-Break T28 (armor âˆ’15); 67 Scan T33 |
| 8 | 70 Bloody-Shock-Wave T19 (5d8+20 / 5d4+9, not sold); 71 Mass-Confusion T16 60s; 72 Mass-Ice-Strike T23 (7d8+25, freeze 7s); 73 Cloud-Kill T14 (lvl 40); 74 Lightning-Strike T21 (7d7+20); 76 Cancellation T29 (gold âˆ’200, Q25); 77 Illusion-Movement T21Â¹; 78 Haste T45 5s |
| 9 | 80 Illusion T16 20s; 81 Meteor-Strike T21 (6d8+12 / 7d12+18); 82 Mass-Magic-Missile T21 (7d7+30); 83 Inhibition-Casting T31 (Int 180, not sold) |
| 10 | 90 Mass-Illusion T16 60s; 91 Blizzard T26 (5d1+20 / 7d8+16, freeze 2s); 94 Resurrection T32 (delay 600); 95 Mass-Illusion-Movement T21Â¹; 96 Earth-Shock-Wave T30 (not sold) |

Â¹ data bug â€” Q24 (configured as DAMAGE_AREA_NOSPOT type 21, not confuse subtype 4).

### 4.2 cast pipeline (`PlayerMagicHandler`, :17531)

Pre-checks: init complete, in-bounds target, 1000 ms action gap (disconnect on violation), spell
known (`m_cMagicMastery[sType] == 1` unless cast by item), map attack-enabled, not status 0x100000
(silence â€” visible cast-fail motion), right hand empty or a staff (weapon types 34â€“39), left/two-hand
empty (:17586â€“17594), no pre-cast pending, not inhibited.

**Cast success chance** (:17632â€“17706, tables `_tmp_iMCProb`/`_tmp_iMLevelPenalty` at :17529â€“17530):

```
circle      = sType/10 + 1
baseProb[]  = {0, 300, 250, 200, 150, 100, 80, 70, 60, 50, 40}   // _tmp_iMCProb, index = circle
prob        = baseProb[circle] * max(skill[4],1)/100             // 100% item casts use skill=100
if (Int + AngelicInt) > 50: prob += ((Int+AngelicInt) âˆ’ 50)/2
levelCircle = level/10
if circle > levelCircle:                                         // casting above your level band
    penalty  = |circleâˆ’levelCircle| * levelPenalty[circle]       // {0,5,5,8,8,10,14,28,32,36,40}
    progress = (level âˆ’ levelCircle*10) / (|circleâˆ’levelCircle|*10)
    prob    -= |penalty âˆ’ penalty*progress|                      // shrinks as you near the band
else if circle < levelCircle: prob += 5 * (levelCircle âˆ’ circle)
weather: âˆ’prob/24 (light), âˆ’prob/12 (med), âˆ’prob/5 (storm)
SpecialWeaponEffectType 10 (wizard wand): prob += value*3
floor 1; if prob < 100 â†’ fail when 1d100 > prob (visible fizzle)
starving(hungerâ‰¤10)/zero SP: 10% chance to fizzle (1d1000 <= 100)
```

**Mana cost** (:17678â€“17698): `cost = sValue1`; safe-attack mode outside fight zones
`+= cost/2 âˆ’ cost/10` (+40%); `m_iManaSaveRatio%` discount (floor 1); staff weapon-type 34 adds +20.
Insufficient MP aborts *before* deduction (:17713). Mana is deducted at the shared exit label
`MAGIC_NOEFFECT` (:20108â€“20124) â€” **even when the spell had no effect** (Q18) â€” zeroed by the Mana
slate (status 0x800000); each cast adds magic-skill SSN +1 and broadcasts effect id `sType+100`.

**Spell hit ratio** for resist checks (:17717â€“17742): `HR = skill[4] + max(0,(Mag+AngelicMag)âˆ’50)
[+ level/circle adjustment as above] + m_iAddAR`, floor 1; `+10000` if `sType â‰¥ 80` (circle 9â€“10)
or type 28 (Armor-Break) â€” a pierce flag.

**Magic resistance** (`bCheckResistingMagicSuccess`, :29704): target
`MR = skill[3] + m_iAddMR + max(0,(Mag+AngelicMag)âˆ’50) + m_iAddResistMagic` (player) or NPC
`m_cResistMagic`. Protect status 5 (Absolute-Magic-Protection) always resists (:29732); status 2
(Protection-from-Magic) auto-resists any HR < 1000 (:29734); HR â‰¥ 10000 â†’ âˆ’10000 then proceeds
(pierces PFM but not AMP). **Note**: when the *target* wears the mage hero set
(`sTargetH`'s `m_cHeroArmourBonus == 2`, :29737) the *attacker's* HR gets +50 â€” i.e. the mage hero
set makes the wearer **easier**, not harder, to hit with magic (likely an original bug â€” flagged as
new quirk Q31). `final = (HR/MR)*50`, clamp 15..99; `â‰¥ 100 â†’ no resist`; resist on `1d100 > final`;
successful resists train skill 3 (+1 SSN). Admin/invincible-slate targets always resist.

**Ice resistance** (`bCheckResistingIceSuccess`, :29758): player `iceMR = m_iAddAbsWater*2`; "warm"
potion effect blocks freezing for 30 s; NPC `iceMR = MR âˆ’ MR/3`; resist on `1d100 â‰¤ iceMR`.

Civilian rules outside crusade (:17756â€“17775): combatants cannot target civilians at all; civilians
cannot cast types 1,4,8,10,11,12,16,17,32,45 on combatants.

### 4.3 spell effect semantics by `m_sType` (`Magic.h:14â€“48`)

Area spells iterate `x âˆˆ [dXâˆ’sV2, dX+sV2] Ã— y âˆˆ [dYâˆ’sV3, dY+sV3]`; "spot" damage uses
`sV4 d sV5 + sV6 (+weather)`, "area splash" uses `sV7 d sV8 + sV9 (+weather)`. Every damage line is
duplicated for the tile's dead-owner (corpse-pretending players keep taking hits). Weather bonus
(`iGetWhetherMagicBonusEffect`, :34879): while raining, lightning-line spells (10/37/43/51) get +1
flat damage and fire (20/30) âˆ’1.

| type | name | behavior (server) | ref |
|---|---|---|---|
| 1 | DAMAGE_SPOT | resist-checked spot damage at target tile (+ dead owner) | :17805 |
| 2 | HPUP_SPOT | heal `sV4 d sV5 + sV6`, no resist | :17817, :29584 |
| 3 | DAMAGE_AREA | spot at center + area splash with knockback (`Effect_Damage_Spot_DamageMove`) | :17822 |
| 4/5 | SPDOWN_SPOT/AREA | drain target SP `XdY+Z` (FirmStaminar timer blocks); spot is a no-op for type 4 | :17847, :29623 |
| 6/7 | SPUP_SPOT/AREA | restore SP, no resist | :18739, :29662 |
| 8 | TELEPORT | sV4==1 self Recall | :19186 |
| 9 | SUMMON | fight zones banned; target becomes master; max followers `skill[4]/20`; tier roll `1d(skill[4]/10)` floored at `skill[4]/20` â†’ Slimeâ€¦Cyclops; item casts summon a fixed creature | :19201â€“19279 |
| 10 | CREATE | creates Meat/Baguette (1d2) on a movable tile, random touch-ID | :19282 |
| 11 | PROTECT | sV4: 1=PFA, 2=PFM, 3=DS, 4=GDS, 5=AMP; refuses if any protect already on; neutrals can't buff others; static NPCs excluded; timed release `LastTime*1000` | :19319 |
| 12 | HOLDOBJECT | resist-checked; immune: AddPR â‰¥ 500, NPC magic level â‰¥ 6, safety tiles, same side; sets hold status sV4 (1 hold, 2 paralyze) | :19401 |
| 13 | INVISIBILITY | sV4==1 invis self/target; sV4==2 (Detect) clears invis in 17Ã—17 | :19447 |
| 14 | CREATE_DYNAMIC | field magic; banned in towns/farms outside crusade; sV10 = object type, sV11 1=wall len 2*sV12+1 / 2=square radius sV12; every tile triggers criminal-action checks | :19521â€“19604 |
| 15 | POSSESSION | telekinesis: picks an item off an empty tile into inventory | :19620 |
| 16 | CONFUSE | sV4 1 confuse-language / 2 confusion / 3 illusion / 4 illusion-movement; area, resist-checked | :19747 |
| 17 | POISON | sV4==1 poison (resistâ†’poison-resistâ†’`PoisonLevel = sV5`); sV4==0 Cure | :19832 |
| 18 | BERSERK | sV4==1; refuses if already berserk; NPCs same-side, non-static | :19901 |
| 19 | DAMAGE_LINEAR | walks ray from caster (`GetPoint2` steps 2..9), plus-cluster per step + splash + knockback; then area loop + center spot | :17990 |
| 20 | POLYMORPH | unconditional (resist commented out); saves `m_sOriginalType`, sets type 18 (slime); timed restore | :17862 |
| 21 | DAMAGE_AREA_NOSPOT | area-only splash + knockback (Meteor-Strike, Energy/Lightning-Strike, MMM) | :18719 |
| 22 | TREMOR | center spot + area splash, no knockback | :18688 |
| 23 | ICE | area damage + knockback, then ice-resist â†’ freeze `sV10` s | :19997 |
| 25 | AREA_NOSPOT_SPDOWN | area splash + SP drain per tile | :17966 |
| 26 | ICE_LINEAR (Blizzard) | linear ray, plus-cluster per step, each hit re-rolls ice resist â†’ freeze `sV10` s | :18099â€“18668 |
| 28 | ARMOR_BREAK | area splash + `ArmorLifeDecrement(sV10)` per hit (auto-pierce flag) | :19939 |
| 29 | CANCELLATION | strips invis/illusion/DS/PFM/PFA/illusion-move/berserk/ice; re-registers short release events | :17901 |
| 30 | LINEAR_SPDOWN (Earth-Shock-Wave) | blizzard-pattern ray: splash+knockback, center dice, SP drain, armor decrement sV10 | :18755 |
| 31 | INHIBITION | sets `m_bInhibition` (cast-block) for LastTime s; same-side/neutral-immune | :18670 |
| 32 | RESURRECTION | `m_dwDelayTime != 0` (cfg=600): wand flow â€” marks dead target, asks client, cooldown; instant variant restores `MaxHP/2` | :19965, :20073 |
| 33 | SCAN | shows target's name/HP/MP to caster | :19379 |
| 45 | HASTE | sV4==1 buff on *another* player (self-cast refused); timed | :17779 |

NPC casting (`NpcMagicHandler`, :20133) reuses the same effect functions with NPC hit ratios.

### 4.4 magic damage application (`Effect_Damage_Spot`, :28147)

```
dmg = sV1 d sV2 + sV3                      (weather bonus already folded into sV3)
mage hero set on attacker: +4
BerserkWand 732/738 in right hand: dmg *= (int)1.2   // == *1, dead code (Q6)
KlonessWand 863/864 / NecklaceOfKloness: same rep bonuses as melee
dmg *= 1 + ((Mag + AngelicMag)/3.3)/100, round +0.5  // caster MAG scaling
dmg += m_iAddMagicalDamage
fight zone / Heldenian battlefield: += dmg/3
crusade duty-1 vs players: lvlâ‰¤80 +70%, â‰¤100 +50%, else +1/3
```

Target side (player): rage-protection 7 s window; elemental absorb `m_iAddAbsEarth/Air/Fire/Water`
% by spell attribute; **magic-damage-save item** (`m_iMagicDamageSaveItemIndex`): EmeraldRing 335
âˆ’20%, id 337 âˆ’10%, then the item's `CurLifeSpan` *absorbs the remaining damage points* and breaks
when exhausted (:28337â€“28365); `m_iAddAbsMD` % (cap 80); `âˆ’(1d(Vit/10) âˆ’ 1)`; lucky 10% survive-at-1;
**Protection-from-Magic halves** (:28384); defender SA 51/52 immune. Survivors: trans-mana,
charge-critical, hold-break, visible damage event. NPC side: positive `m_iAbsDamage` reduces by %;
PFM halves; **death at `HP < 0` strictly** (Q7 â€” note: melee uses `<= 0`); counterattack/aggro 1/3;
NoDieRemainExp payout, halved when `bExp == false` (splash) (:28439â€“28631).

### 4.5 field objects & timed effects

`DynamicObjectEffectProcessor` (every ~1 s, :30420):

* **Poison cloud**: 3Ã—3, `1d6` (V1<20) else `1d8`, breaks hold, then MRâ†’poison-resist â†’ poisoned at
  the cloud's `iV1` level. Can kill players (self-attribution).
* **Ice storm**: 5Ã—5, `3d3+5`, freeze 20 s on failed ice resist, corpses take `3d2`; shortens
  overlapping FIRE objects' remaining time 10%/tick (and FIRE does the same to ICESTORM).
* **Fire / Fire3**: 3Ã—3, `1d6`, spreads once via `CheckFireBluring`, breaks hold, corpses `1d6`.
* War-structure NPCs 40/41 and quest NPCs 67/68/69 are immune to field damage.

`DelayEventProcessor` (:30160) fires MAGICRELEASE events (clears the status slot + matching client
flag), ancient-tablet expiry, meteor strike phases, and `USEITEM_SKILL` completion (validated
against `m_iSkillUsingTimeID` so re-casts don't double-fire).

`PoisonEffect` (:33106): every 12 s, `HP âˆ’= 1d(poisonLevel)` but **cannot kill** (floor 1); cure
chance per tick `clamp(skill[23] âˆ’ 10 + m_iAddPR, 10, â€¦)%`.

---

## 5. skills and training `[core-logic]`

### 5.1 skill table

24 live skills (`Skill.cfg`, verified): 0 Mining, 1 Fishing, 2 Farming, 3 Magic-Resistance, 4 Magic,
5 Hand-Attack, 6 Archery, 7 Short-Sword, 8 Long-Sword, 9 Fencing, 10 Axe-Attack, 11 Shield,
12 Alchemy, 13 Manufacturing, 14 Hammer, 18 Crafting, 19 Pretend-Corpse, 20 Enchanting (*fork â€”
Â§11.3*), 21 Staff-Attack, 23 Poison-Resistance (15/16/17/22 are unused "????"). Skill cfg fields:
type (0 passive, 1 item/use skill, 2 pretend), sValue1..6 (decoder :21456; sValue2 = use-duration
seconds for rod-type items).

### 5.2 SSN advancement

Skill experience counters `m_iSkillSSN[]` rise on use: weapons via `CalculateSSN_ItemIndex`
(weapon's `m_sRelatedSkill`, :25613), everything else via `CalculateSSN_SkillIndex` (:25737).
Threshold to advance from level L to L+1 = `m_iSkillSSNpoint[L+1]` where (`_iCalcSkillSSNpoint`,
:23900, table built :851â€“852):

```
ssnPoint(L) = L          (L â‰¤ 50)
ssnPoint(L) = L * 2      (L > 50)        // skill can't rise past 100
```

A skill at 0 never advances (must be trained/learned first, :25625/:25747). On advance, per-skill
**stat caps** revert the gain if exceeded: skills 0/5/13 capped at `(Str+AngelicStr)*2`; 3 at
`level*2`; 4/18/21 at `(Mag+AngelicMag)*2`; 1/6/7/8/9/10/11/14 at `(Dex+AngelicDex)*2`
(item-path caps 14 by Dex :25674; **skill-path caps 14 by Int** :25686-group â€” inconsistency Q20);
2/12/15/19/20 at `(Int+AngelicInt)*2`; 23 at `Vit*2` (:25656â€“25704 item-path, :25765â€“25839
skill-path). A successful advance of the currently-wielded weapon's skill also gives `m_iHitRatio++`
(:25707â€“25714).

**700-point global cap** (`DEF_MAXSKILLPOINTS`, Game.h:89): after any advance,
`bCheckTotalSkillMasteryPoints` (:29893) drains overflow from the player-designated down-skill
(`SetDownSkillIndexHandler`, :37303) or, if empty, the skill â‰¥ 21 with the lowest SSN; skills â‰¤ 20
are dumped to 0 in one step; drained weapon skills also subtract from `m_iHitRatio`; the drained
skill's SSN is left 1 point below its next threshold. (`case 3` MR falls through to `default`, Q21.)

Training: NPC trainers / skill books via `TrainSkillResponse` (sets mastery directly, :21774); magic
via `RequestStudyMagicHandler` â€” requires `Int + AngelicInt â‰¥ m_sIntLimit` and gold (:21638â€“21708).
`SkillCheck` (:56386) re-clamps every skill to its stat cap after a respec. DEF_TESTSERVER builds
multiply skill-path SSN gain Ã—100 (:25749).

### 5.3 use-skills

* **Fishing** (skill 1): rod = `USE_SKILL` item; use costs 1 durability and registers a delayed
  event of `Skill.cfg sValue2` seconds. Completion rolls `1d105 â‰¤ skill` (so even 100 skill fails
  ~4.8%, :30873), requires a water tile; engaged catch: `1d100 â‰¤ m_iFishChance` â†’ item +
  `difficulty d5` exp + SSN `+difficulty` (`ReqGetFishThisTimeHandler`, :34644).
* **Pretend-Corpse** (skill 19): success `1d100 â‰¤ skill`; refused in fight zones, on occupied corpse
  tiles, or with any adjacent object; registers as dead-owner on the map â€” blocks regen and exp.
* **Mining** (skill 0): attack an empty tile holding a pickaxe (weapon type 25) over a
  MINERAL1/MINERAL2 dynamic object; success `1d100 â‰¤ (skill âˆ’ mineralDifficulty)` (floor 1) â†’ ore by
  mineral grade tables, exp dice per ore, `m_iRemain--` until depleted (:36797â€“37072).
* **Farming** (skill 2): seed bags plant crop NPCs (`bPlantSeedBag`, :53030); harvest by *attacking*
  the grown crop with weapon type 27 while `farmSkill â‰¥ 20` and level â‰¥ 20; SSN +1 only while
  `skill â‰¤ cropSkill + 10`; harvest items/exp per crop type (`_CheckFarmingAction`, :53109).
* **Taming** (via skill items, `_TamingHandler`, :41581).

---

## 6. items `[core-logic]`

### 6.1 static data (`Item.cfg`/`Item2`/`Item3`, decoder :8140â€“8519)

Fields per item: `IDnum Name ItemType EquipPos ItemEffectType EffectValue1..6 MaxLifeSpan
SpecialEffect Sprite SpriteFrame Price Weight ApprValue Speed LevelLimit GenderLimit
SpecialEffectValue1 SpecialEffectValue2 RelatedSkill Category ItemColor`. Negative price â‡’
`m_bIsForSale = false`, price stored as `abs`. Item types (`Item.h:31â€“43`): 1 equip, 2 apply,
3 use-deplete, 4 install, 5 consume (stackable), 6 arrow, 7 eat, 8 use-skill, 9 use-perm,
10 use-skill-dialog, 11 use-deplete-dest, 12 material. Effect types (`Item.h:46â€“79`): 1 attack,
2 defense, 3 bow, 4 HP, 5 MP, 6 SP, 7 HP-stock, 8 get, 9 study-skill, 10 map, 11 magic-on-use,
12 change-attr, 13 attack+manasave, 14 add-effect, 15 magic-damage-save, 16 occupy flag, 17 dye,
18 study-magic, 19 attack+maxHP-down, 20 attack+defense, 21 material-attr, 22 firm-staminar,
23 lottery, 24 attack special-ability, 25 defense special-ability, 26 alter-item-drop,
27 construction kit, 28 warm (unfreeze), 30 farming, 31 slates, 32/34 armor/weapon dye, 33 crit candy.

### 6.2 `m_dwAttribute` bit layout (the "rare/upgrade" word) â€” verified field-exact

```
bit 0          : custom/manufactured item flag (skips level-limit check on equip, :12634)
bits 8..11     : SUB rare-effect value   (>> 8,  mask 0x00000F00)   :32582
bits 12..15    : SUB rare-effect type    (>> 12, mask 0x0000F000)   :32581
bits 16..19    : MAIN rare-effect value  (>> 16, mask 0x000F0000)   :32558
bits 20..23    : MAIN rare-effect type   (>> 20, mask 0x00F00000)   :32557
bits 28..31    : upgrade level (>> 28, mask 0x0F0000000)            :50333
```

MAIN types on **weapons** (roll :48720, applied :32556â€“32576, names :31293):
1 Critical, 2 Poisoning, 3 Righteous, 5 Agile (âˆ’1 speed), 6 Light (âˆ’value*4 % weight),
7 Sharp (+1 dice range), 8 Strong (+value*7 % lifespan), 9 Ancient (+2 dice range, +value*7 %
lifespan, *not upgradeable*). MAIN on **armor**: 6 = +absorption, 8 Strong(+life), 11 (DR +value*7),
12 (PR). SUB types (both, table verified :32589â€“32603): 1 PR +v*7, 2 AR/HitRatio +v*7, 3 DR +v*7,
4 HP-regen +v*7%, 5 SP-regen +v*7%, 6 MP-regen +v*7%, 7 MR +v*7, 8 physical absorb +v*3 (own
equip-pos), 9 magic absorb +v*3 (cap 80), 10 combo-damage +v, 11 exp +v*10 %, 12 gold +v*10 %.
Defense items also map main types 11 â†’ `m_iAddTransMana` (cap 13) and 12 â†’ `m_iAddChargeCritical`
(cap 20). `_AdjustRareItemValue` (:41410) physicalizes speed/weight/lifespan at drop time.

`m_sTouchEffect*` fields: type 1 = personal-owner binding (charIDnum triple â€” bound items don't drop
on death :25329, can't be disenchanted :57367), type 2 = unique item ID stamp (random 1d100000 Ã—2 +
date), type 3 = date-limited (fight-zone tickets, :27928).

### 6.3 equip rules (`bEquipItemHandler`, :12620)

Reject when: not EQUIP type, `CurLifeSpan == 0`, `LevelLimit > level` (skipped for custom flag),
gender mismatch (types 1â€“3 male, 4â€“6 female), single-item weight > `(Str+AngelicStr)*100` (:12653).
Armor pieces can carry a stat requirement in `EffectValue4` (10=Strâ€¦15=Chr) with minimum
`EffectValue5` (:12657â€“12703). Stormbringer (845) needs Int â‰¥ 65; Resurrection wands 865/866 grant
spell 94 while Int>99 âˆ§ Mag>99. Two-hand equips clear both hands; hands clear two-hand; the
RELEASEALL slot (capes/robes) clears all armor slots and vice versa (:12740â€“12793). Equipping a
weapon writes appearance nibbles and attack speed `max(0, itemSpeed âˆ’ (Str+AngelicStr)/13)` into
status bits (:12894â€“12922). Hero-set detection sets `m_cHeroArmourBonus` 1 (warrior) / 2 (mage) from
exact 4-piece ID combos 403â€“426 (`_cCheckHeroItemEquipped`, :52969).

**Q16:** on failing an armor stat requirement the server sends `ITEMRELEASED` for the *new* item
index but calls `ReleaseItemHandler` on the *currently equipped* item (:12662â€“12664) â€” desyncs equip
state.

### 6.4 stat aggregation (`CalcTotalItemEffect`, :32349)

Recomputed on every (un)equip/level-up. Zeroes everything, then: base `DefenseRatio = Dex*2`
(:32386); equipped attack item loads dice + adds the related skill's mastery to `m_iHitRatio`
(:32485) and sets `m_sUsingWeaponSkill`; **custom weapons**: completion %
(`m_sItemSpecEffectValue2`) â†’ `m_iCustomItemValue_Attack` (clamp Â±100); positive: min AP =
`throw + bonus + (val/100)*5`; negative: max AP = `throw*range + bonus + (val/100)*5`
(:32494â€“32553). Bows pull dice from the bow but consume arrows. Defense items: `DR += EffectValue1`;
custom defense adds `(completion% Ã— EV1)/2 /100` more DR; shields store `absorb = EV1 âˆ’ EV1/3` (67%
of listed), other armor `absorb[pos] += EV2`. Effect-type 14 ("add effect") sub-table by EV1
(:32645â€“32758): 1 +MR, 2 +ManaSave(cap 80), 3 +physical dmg, 4 +DR, 5 lucky flag, 6 +magic dmg,
7..10 +AbsAir/Earth/Fire/Water, 11 +PR, 12 +HitRatio, 13 Magin Ruby +HP-regen, 14 Magin Diamond +AR,
15 Magin Emerald +AbsMD (cap 80), 30 Magin Sapphire +absorb to 4 armor slots, 16..19 angel pendants
(*fork, Â§11.1*). Special-ability gear records type/duration/equip-pos
(`DEF_SPECABLTYTIMESEC` 1200 s cooldown, Client.h:40).

### 6.5 durability, repair, sell

**Sell price** (`ReqSellItemConfirmHandler`, :31230): weapons (category 1â€“10)
`price = (cur/max) * 0.5 * basePrice * count`, broken items unsellable; rare effects multiply:
MAIN type â†’ multiplier {6:2, 8:2, 5:3, 1:4, 7:5, 2:6, 3:15, 9:20}, value â†’ %
{10,20,30,35,40,50,100,200,300,400,500,700,900}, sub effect similarly ({1,12}:2, {2..7}:4,
{8..11}:6); final `price += (add1 âˆ’ add1/3) + (add2 âˆ’ add2/3)`; neutrals get half; cap 1,000,000.
Non-weapons (cat 11â€“50): flat `basePrice/2 * count`. **Repair** (cat 1â€“10 blacksmith id 24, cat
11â€“12/43â€“50 shop id 15): `cost = basePrice/2 âˆ’ (cur/max)*0.5*basePrice` (broken = basePrice/2);
restores to full MaxLifeSpan; money goes to city funds (:31552â€“31717). Repair short-cast hazard Q19.

### 6.6 consumables (`UseItemHandler`, :27630)

HP/MP/SP potions: `gain = XdY+Z` from EffectValue1..3 (or SpecEffectValue1..3 override when SEV1 â‰  0)
clamped to max; SP potions also cure poison. Food (HPSTOCK): banks `XdY+Z` into `m_iHPstock` (cap
500) and feeds hunger by the same roll (cap 100). WARM unfreezes + 30 s freeze immunity. Magic-on-use
items: 1 recall, 2 invisibility (spell 32), 3 detect invis (34), 4 fixed teleports, 5 summon.
Firm-staminar: adds EffectValue1 ticks, cap 600. Change-attr: hair/skin/sex (sex fails if any armor
visible bits set). Item used is depleted via `ItemDepleteHandler` after effect.
(Slates id 867 and ancient-tablet combination are *fork, Â§11.5*.)

---

## 7. drop / loot generation (`NpcDeadItemGenerator`, :48238) `[core-logic]`

Runs only for player kills of non-summoned NPCs; Guard/Dummy/Crop (types 21/34/64) never drop.

1. **Primary gate:** `1d10000 â‰¥ m_iPrimaryDropRate` â†’ proceed (shipped `Settings.cfg
   primary-drop-rate = 1`, i.e. 99.99% proceed; comments describe retail intent of 6500 â‰ˆ 35%).
2. **Gold (60%):** `1d10000 â‰¤ 6000` (:48266) â†’ gold `1d(GoldDiceMax âˆ’ GoldDiceMin) + GoldDiceMin`,
   boosted by killer's `m_iAddGold%` (:48275â€“48283).
3. Else **standard vs valuable:** threshold `T = m_iSecondaryDropRate âˆ’ clamp(rating *
   rep-drop-modifier, âˆ’1000, 1000)` (shipped secondary = 1, modifier = 5 â€” positive reputation
   *lowers* T, increasing valuable drops); `1d10000 â‰¤ T` â†’ **standard** table, else **valuable**
   (:48288â€“48292).
4. **Standard:** `1d12000` buckets (:48295â€“48352): â‰¤3000 GreenPotion, â‰¤4000 RedPotion, â‰¤5500
   BluePotion, â‰¤7000 BigGreen, â‰¤8500 BigRed, â‰¤9200 BigBlue, â‰¤9800 sub-roll 1d6 {PowerGreen, Green,
   Red/Blue/Green Candy, CritCandy}, â‰¤10000 sub-roll 1d10 {SuperPowerGreen, Zemstone, XelimaStone,
   MerienStone, Green, 4Ã— AncientTablet pieces, 1d5 colored balls}, â‰¤12000 December-only candy for
   types 61/55 (`||55` constant-true bug, Q13).
5. **Valuable:** NPC type â†’ `iGenLevel` 1..10 (:48364â€“48436). 60%: weapon â€” 80% melee from
   per-genLevel ID tables (:48445â€“48552), 20% wand (:48554â€“48572); 40%: armor/shield per-genLevel
   tables (:48576â€“48712).
6. **Rare attribute rolls** on the generated item:
   * weapons (effect ATTACK): MAIN type by `1d10000` {â‰¤299: 6 Light(color 2), â‰¤999: 8 Strong(3),
     â‰¤2499: 1 Critical(5), â‰¤4499: 5 Agile(1), â‰¤6499: 3 Righteous(7), â‰¤8099: 2 Poisoning(4),
     â‰¤9699: 7 Sharp(6), â‰¤10000: 9 Ancient(8)} (verified :48722â€“48753); value by `1d30000` buckets
     {<10000:1, <17400:2, <22400:3, <25400:4, <27400:5, <28400:6, <28900:7, <29300:8, <29600:9,
     <29800:10, <29900:11, <29970:12, â‰¤30000:13} (verified :48758â€“48769); per-type value floors
     (1â†’â‰¥5, 2â†’â‰¥4, 6â†’â‰¥4, 8â†’â‰¥2); genLevel â‰¤ 2 caps value at 7. 40% chance (`1d10000 â‰¥ 6000`) of a SUB
     effect: type {â‰¤4999: 2 hit, â‰¤8499: 10 combo, â‰¤9499: 12 gold, â‰¤10000: 11 exp}, value re-rolled
     with floors (:48720â€“48838).
   * attack+manasave wands: MAIN forced to type 10, color 5; same optional SUB (:48841â€“48914).
   * defense items: MAIN {â‰¤5999: 8, â‰¤8999: 6, â‰¤9554: 11, â‰¤10000: 12}; 11/12 halve `(v+1)/2` with
     genLevel â‰¤ 3 cap 2; optional SUB {3,1,5,4,6,7,8,9} with floors (:48916â€“49005).
7. Every drop gets a unique touch-ID stamp (`1d100000 Ã—2` + `month*100+day`, :49012) and is placed on
   the corpse tile + broadcast.

**Fixed/boss single-drop path** â€” `bGetItemNameWhenDeleteNpc` (:54949), called from
`NpcKilledHandler` (~17 call sites :27063â€“27236) â€” **now mapped** (was an open gap):

* The NpcKilledHandler crafting dispatcher (:27050â€“27240) is a per-NPC `switch(iDice(1,N))` that
  mostly drops body-part craft materials (each gated by its own dice), with one branch calling
  `bGetItemNameWhenDeleteNpc` for the rare item.
* Inside `bGetItemNameWhenDeleteNpc`: **Hellclaw (49)** and **Tigerworm (50)** have dedicated large
  weighted tables (`1d20000` / `1d10000`) and always set an item. **All other listed NPC types** are
  gated by a global `iDice(1,45) == 13` (â‰ˆ2.2%) **and** a per-type rarity dice
  (e.g. Skeleton `1d465 != 11` â†’ no drop, Stone-Golem `1d340`, Cyclops `1d85`, â€¦, :55001â€“55031), then
  a per-NPC-group `switch(iDice(1,k))` selecting a ring/necklace/manual/blood-weapon with further
  nested dice gates (:55037â€“55208). Beholder (53) is an outlier (single `1d10==11` â†’ IceStormManual).
  Returns false if `iItemID == 0`. This path can stack on top of the body-part material drop only
  through the single shared `iItemID` slot â€” i.e. **one item** results.

**Boss multi-drops** (`bGetMultipleItemNamesWhenDeleteNpc`, :48060) â€” *Â§11.6 (fork bosses)*: Wyvern
(69), Fire-Wyvern (73), Abaddon (81) iterate `iMax` slots; the tier `switch(iDice(1,n))` cases
**fall through** (no breaks), so a roll re-tests lower cases â€” actual per-item probabilities differ
from the apparent table (Q14).

---

## 8. alchemy / crafting / manufacturing `[core-logic]` (crafting skill 18 is a fork add, Â§11.3)

* **Potions (Alchemy, skill 12)** â€” `ReqCreatePortionHandler` (:35673): client sends 6 inventory
  slots; server tallies (id,count) pairs, bubble-sorts by descending item ID, and matches the
  12-short signature against `potion.cfg` recipes. Requires `skill â‰¥ SkillLimit`; success
  `1d100 â‰¤ max(1, skill âˆ’ Difficulty)`; success: SSN +1, exp `+1d(Difficulty/3)`, consume CONSUME
  mats by count / deplete others, grant potion. Failure consumes nothing.
* **Crafting (skill 18, fork)** â€” `ReqCreateCraftingHandler` (:36275): same recipe matching against
  `crafting =` lines (`SkillLimit` re-used as *loss risk %*, `Difficulty` as *success %* â€” inverted
  naming vs alchemy, Q28); jewel "purity" â€” average of material `SpecEffectValue2` (Merien stones
  counted 100), `purity = 0.8*avg + 1d(0.2*avg)`; necklaces force purity 0; failure
  (`1d100 > Difficulty`): Merien stones always consumed, parts consumed with `1d100 < risk`.
* **Manufacturing (skill 13)** â€” `BuildItemHandler` (:40492), recipes in `builditem.cfg` (decoder
  :40107): gate `1d100 â‰¤ skill`; 6 material matches (id+min count); each material contributes
  `purity Ã— weight` (purity above the player's skill counts half the excess);
  `completion% = totalValue / m_iMaxValue * 100`. Output gets the custom bit (bit 0), color 2,
  recipe's `m_wAttribute` in the upper attribute word; `SpecEffectValue2 = Â±deviation%`; MaxLifeSpan
  scaled by that % (clamp â‰¤ 2Ã— base). Material outputs (ingots) get purity
  `skill/2 + (1d(skill/2+1) âˆ’ 1)`. SSN +1 only if `m_iMaxSkill > skill`; exp `+1d(SkillLimit/4)`.
* **Lottery** (`LoteryHandler`, :56471, *fork Â§11.5*): `1d22` prize table, override `1d120 â‰¤ 3` â†’
  Zemstone.

---

## 9. PK / criminal / reputation `[core-logic]`

> The classification tree, penalties, and reputation math are core HB logic. The **server-wide kill
> broadcast** (:16191) is a fork add (Â§11.7). Jail/teleport uses the locked-map timer that ticks 3Ã—
> too fast (Q11) â€” preserve or fix per ledger.

### 9.1 kill classification (`ClientKilledHandler`, :15966)

On player death all magic statuses/flags are stripped, exchanges cancelled, NPC targets cleared.
Killer-vs-victim decision tree (player attacker only):

* victim is a **traveler** (`m_cLocation == "NONE"`): PK count 0 â†’ `ApplyPKpenalty`; PK count > 0 â†’
  `PK_KillRewardHandler` (bounty).
* victim is a **citizen/guild member**: attacker traveler â†’ penalty only when victim innocent; same
  town â†’ innocent â‡’ `ApplyPKpenalty`, criminal â‡’ bounty; **different town â‡’ `EnemyKillRewardHandler`
  (EK)** (:16085â€“16153).
* Victim-side penalty by their own PK grade: innocent killed by enemy â‡’ `ApplyCombatKilledPenalty
  (level 2)`; Criminal (1â€“3 PKs) â‡’ 3; Murderer (4â€“11) â‡’ 6; Slaughterer (â‰¥12) â‡’ 12. NPC-kill deaths:
  innocent 1 / 3 / 6 / 12. Indirect deaths (fields, own poison) carry no penalty (:16269).

### 9.2 PK penalty (`ApplyPKpenalty`, :24877)

Skipped for safe-mode innocents (:24885) and victims from locations other than
aresden/elvine/elvhunter/arehunter (:24886). Effects: `m_iPKCount++`; PK log; **exp loss
`(victimLevel/2+1)d50 + (attackerLevel/2+1)d50`** (:24896â€“24900 â€” `iV1/iV2` are `DWORD`, `m_iExp` is
`DWORD` per Client.h:106, so the `< 0` test at :24901 can never fire â†’ underflow exploit Q3); city
crime counter++; **rating âˆ’10** (clamp Â±10000, :24917â€“24919); if the killer stands in their own town
area (town, brk maps, huntzone, uni, farm) they are jailed: locked to `arejail`/`elvjail` for
`m_iLockedMapTime = 60*3` (:24936/:24955, ~1 min via the âˆ’3 upkeep) and teleported.

### 9.3 rewards

* **Bounty** (`PK_KillRewardHandler`, :24964): non-PK killers bank `iGetExpLevel(victimExp) * 3`
  reward gold (`DEF_MAXREWARDGOLD` 99,999,999); PK killers get nothing.
* **Enemy kill** (`EnemyKillRewardHandler`, :24989): base `iRewardExp = (3d(3*victimLevel) +
  victimLevel)/3`. Normal: exp += that; EK count `+m_iEnemyKillAdjust` only when victim level â‰¥
  `iEK_Level` (30, or 80 if attacker â‰¥ 80) **and** victim died outside their hometown â€” or
  unconditionally in deathmatch `enemy-kill-mode`. Crusade: exp `(iRewardExp/3)*4`, war contribution
  `(iRewardExp âˆ’ iRewardExp/3)*12` (cap 200,000), construction points `victimLevel/2` (cap 30,000).
  Reward gold `+1d(victimLevel)`. Max-level attackers skip exp and only collect EK+gold. City win
  counter++ (:25207).

### 9.4 death penalty (`ApplyCombatKilledPenalty`, :25212)

Crusade: only `PKCount--`. Otherwise: `PKCount--` (toward redemption), exp loss
`1d(5 * penaltyLevel * level)` (neutral /3) â€” same unsigned hazard (Q3) â€” and **item drop** unless
neutral: penaltyLevelâˆ’1 drops below level 80, else penaltyLevel (`_PenaltyItemDrop`, :25270): each
iteration picks a uniformly random inventory slot; protected: owner-bound items, hero items (400â€“428
except Cape 402), special-ability gear unless the killing blow used an active special ability,
lucky-effect 10%. An equipped **Zemstone of Sacrifice** (ALTERITEMDROP) replaces all drops: it loses
1 lifespan and is dropped instead (:25278â€“25311; double-drop edge case Q27).

### 9.5 reputation (rating)

`m_iRating`: âˆ’10 per murder; Â±1 by player commendation (`SetPlayerReputation`, :33299 â€” level â‰¥ 40,
no PK count, 20-minute cooldown `m_iTimeLeft_Rating = 20*60`, clamp Â±500); values outside Â±10000
reset to 0 on load (`___RestorePlayerRating`, :33534). Consumed by: Kloness weapon damage (Â§3.1),
drop quality (Â§7 step 3), civil displays. Civil rights (`RequestCivilRightHandler`, :24499): traveler
in their current town with level â‰¥ 5 becomes a citizen (side 1 = aresden / 2 = elvine by prefix).

Criminal-action guard (`bAnalyzeCriminalAction`, :32978): attacking a non-hostile player outside
crusade spawns one permanent-aggro `Guard-Aresden/Elvine/Neutral` on the attacker (also per-tile by
field magic). Hostility (`_bGetIsPlayerHostile`, :33029): self = hostile (no guard); travelers
hostile only to criminals; citizens hostile to other-side citizens and any criminal.

---

## 10. misc rules-glue `[core-logic]`

* **Combat-mode appearance** gates everything: `m_sAppr2 & 0xF000` must be non-zero to attack
  (:53419) or mine (:36829); weapon type lives in `m_sAppr2` bits 4â€“11.
* **Weapon-skill â†” appearance map** (`_iGetWeaponSkillType`, :37227): 0 fistâ†’5; 1â€“2 short-swordâ†’7;
  3â€“19 long-swordâ†’8 (7 = fencingâ†’9); 20â€“29 axeâ†’10; 30â€“34 hammerâ†’14; 35â€“39 staffâ†’21; â‰¥40 bowâ†’6.

---

## 11. fork additions (cut candidates) â€” non-standard, decide later `[fork-addition (cut candidate)]`

These are mod-era systems woven into the code above. They are **tagged, not decided**. The core
formulas in Â§1â€“Â§10 fall back cleanly if these are cut (Angelic terms â†’ 0, Gizon/majestic counters â†’
unused, enchant/slate handlers â†’ removed).

1. **Angel pendants / "Angelic" stats** (`CalcTotalItemEffect` add-effect EV1 16..19, :32735â€“32758;
   AngelicDex also `*2` to defense ratio :32912). Bonus = high nibble of `m_dwAttribute` + 1. Every
   `+AngelicX` term in HP/MP/SP/AP/hit/resist formulas comes from here.
2. **Gizon / majestic points** (`m_iGizonItemUpgradeLeft`): earned per level-up at max level
   (:23986); spent on stat respec (`StateChangeHandler`/`bChangeState`, Â§2.4) and DarkKnight weapon
   upgrades (`RequestItemUpgradeHandler` Gizon path :52147â€“52370; cost `x(x+6)/8 + 2` points,
   owner-bound, +1 always succeeds, id 703â†’709 transmute). Angel-pendant upgrades (cat 46, cost table
   {10,11,13,16,20,25,31,38,46,55} for +0â†’+9, 70% success, failure âˆ’1) :52076â€“52143.
3. **Enchant system + skills 18/20** (Enchanting.cpp; handler region :57162â€“57546). Shard/fragment
   currency per (type 1..12, level 1..16): combining `GetRequiredLevelForUpgrade` (4 below lvl 6, 3
   to lvl 10, else 2) shards of level N makes one of N+1 (:57275). Enchanting consumes a shard
   matching the item's MAIN type+value and bumps the MAIN nibble by 1 (fragments do SUB); trains
   skill 20. Disenchanting a non-bound rare converts effects back into shards/fragments (:57359).
   **Already on the decided-cut list** (decisions.md). Crafting skill 18 is the same Snoopy-mod tier.
4. **`DEF_CHARPOINTLIMIT = 1000`** (Game.h:92): retail HB capped stats far lower (~200). This single
   mod value is baked into every stat clamp in Â§2 (Q30). Decide the remake's stat cap deliberately.
5. **Ancient-tablet slates + lottery** (`ReqCreateSlateHandler` :46407 combines tablet pieces 868â€“871
   into slate 867; slates set status flags `0x10000`/`0x400000`/`0x800000` etc. for 600 s; lottery
   `LoteryHandler` :56471). The EXP/Invincible/Mana slate flags feed Â§2.5 / Â§3 / Â§4.
6. **Boss multi-drop bosses** (`bGetMultipleItemNamesWhenDeleteNpc`, :48060): Wyvern/Fire-Wyvern/
   Abaddon tiered tables with the fall-through bug (Q14). Likely a fork content tier.
7. **Server-wide kill broadcast** (:16191): every PK/EK is announced to the whole server. Non-standard
   spectacle; cut candidate.
8. **Repair-all batch** (:57547â€“57646), **angel/Gizon notify channels**, **Heldenian/crusade combat
   bonuses** (Â§3.2/Â§3.4/Â§4.4 duty-1 multipliers) are mod-era war content; tagged for the
   server-world doc's war analysis.

---

## 12. replace-with-modern systems â€” preserve logic, not byte format `[replace-with-modern]`

* **Anti-speedhack / frequency checks** (Â§1.3): rebuild server-side against a trusted clock. Preserve
  the *thresholds* (450/1500/200 ms â€” game feel) and the burst rules; drop the client-timestamp
  trust and the disconnect-on-violation severity is a policy choice.
* **`m_iSpellCount` / `m_bMagicConfirm` pre-cast handshake** (:1197, :17596, :46961): the desync-prone
  "Spell Hack" accounting is anti-cheat scaffolding. Rebuild as a clean server-authoritative cast
  state machine; the *logic to keep* is: one confirmed pre-cast per cast, minimum 1500 ms cadence.
* **Save/persistence touch-points** referenced here (`m_iHitRatio` saved incrementally not recomputed
  :25714/:29955; exp/skill/attribute serialization) belong to a persistence-system rebuild. Logic to
  survive: stats are derived, `m_iHitRatio` should be recomputed from skills on load (kills the drift
  hazard in open-question 2).
* **Item-log / hack-log side effects** (`_bItemLog`, `PutHackLogFileList`) are infrastructure; keep
  the events, not the file formats.

---

## 13. cut-tag roster (summary)

| feature | classification |
|---|---|
| Core tick/upkeep scheduler, dice, regen, hunger | core-logic |
| Exp curve, pools, leveling, stat allocation | core-logic |
| Melee/ranged pipeline `iCalculateAttackEffect` | core-logic |
| Magic cast/resist/effect machinery + spell table | core-logic |
| Skills + SSN + 700-cap drain + use-skills | core-logic |
| Item static data, attribute bits, equip, durability, sell/repair, consumables | core-logic |
| Loot generator + fixed/boss single-drop tables | core-logic |
| Alchemy/manufacturing recipes | core-logic |
| PK classification, penalties, reputation, criminal guards | core-logic |
| Angelic stats / angel pendants | fork-addition (cut candidate) |
| Gizon / majestic points + respec + DK Gizon upgrades | fork-addition (cut candidate) |
| Enchant system + skills 18 (crafting) / 20 (enchanting) | fork-addition (cut candidate) â€” enchant already decided cut |
| `DEF_CHARPOINTLIMIT = 1000` mod stat cap | fork-addition (cut candidate) |
| Ancient-tablet slates + lottery | fork-addition (cut candidate) |
| Boss multi-drop tier (Wyvern/Abaddon) | fork-addition (cut candidate) |
| Server-wide kill broadcast | fork-addition (cut candidate) |
| Repair-all batch | fork-addition (cut candidate) |
| Heldenian/crusade combat multipliers | fork-addition (cut candidate) â€” defer to server-world war analysis |
| Anti-speedhack frequency checks (thresholds = core feel) | replace-with-modern |
| `m_iSpellCount` pre-cast anti-cheat handshake | replace-with-modern |
| Save/persistence touch-points (incl. `m_iHitRatio` drift) | replace-with-modern |
| Item-log / hack-log sinks | replace-with-modern |

---

## quirks and bugs

Preserved as the bug-for-bug ledger input. Q1â€“Q30 are carried from the original analysis (all
re-verified against source this pass); Q31 is new.

1. **Stat-respec mapping bug** â€” `bChangeState` (:24223, verified): `DEF_VIT` increments the *Int*
   counter (:24231), `DEF_DEX` increments *Vit* (:24237), `DEF_INT` increments *Dex* (:24241);
   Str/Mag/Chr correct. Pools then operate on the misassigned counters. (Fork system Â§11.2.)
2. **`bCheckLevelUp` always returns `false`** (:23997, verified), so the "starter gold at level â‰¤ 5 /
   â‰¤ 20" blocks in `CalcExpStock` (:33510â€“33531) are dead code â€” and had they run they grant 100000
   gold despite comments saying 100/300.
3. **PK exp-loss unsigned underflow** â€” `m_iExp` is `DWORD` (Client.h:106, verified); `iV1/iV2` are
   `DWORD` (:24879); `ApplyPKpenalty` (:24899â€“24901) and `ApplyCombatKilledPenalty` (:25250â€“25251)
   subtract then test `< 0`, which can never be true. Low-exp player wraps to ~4 billion exp â†’ next
   `bCheckLevelUp` levels them to max. Classic exploited HB bug.
4. **Party exp bonus is integer-divided to zero** â€” `GetExp` :45860:
   `dV1 * (double)(iTotalPartyMembers / DEF_MAXPARTYMEMBERS)` divides ints (members/100) before the
   float cast; the intended +N% party bonus never applies for parties < 100 members.
5. **Dead `else if` in GetExp** (:45820â€“45825, verified): the `exp/4` branch is unreachable (outer
   `else` only runs for level > 80; the second branch re-tests the same maps). Only `/10` exists.
6. **BerserkWand magic bonus is dead** â€” `iDamage *= (int)1.2` (:28176) casts to `1`; the +20% magic
   damage never happens.
7. **`Effect_Damage_Spot` kills NPCs only at `HP < 0`** (:28541, verified) while melee kills at
   `<= 0` (:54447, verified): a spell leaving an NPC at exactly 0 HP leaves a "zombie" mob.
8. **Null-deref-guard inversion** (:53410, verified):
   `if ((m_pMapList[x] == 0) && (m_pMapList[x]->m_bIsHeldenianMap) && â€¦) return 0;` â€” dereferences a
   pointer it just confirmed null; the condition can only crash, never trigger.
9. **`m_pClientList[iClientH]` used before its null check** in `PlayerMagicHandler` (write of
   `m_bMagicConfirm = true` before validating the handle).
10. **Wrong notify index in `CalcTotalItemEffect`** (:32941): `SendNotifyMsg(0, i, â€¦)` uses the loop
    variable `i` instead of `iClientH` when a special ability is swapped.
11. **Special-ability/locked-map/dead-penalty timers tick 3Ã— too fast** â€” `CheckClientResponseTime`
    decrements them by 3 per pass (:3933, :3950, :3958, verified) but is gated at > 1000 ms (:47052).
    The 1200 s hero cooldown really lasts ~400 s; the "3-minute" jail (60*3) lasts ~1 min. Shut-up /
    rating decrement by 1 in the same pass (full-length).
12. **Poison-blade procs on swing, not on hit** â€” applied in `iClientMotion_Attack_Handler`
    (:10115â€“10138) before any hit roll: whiffed attacks still poison.
13. **December candy condition is always true** â€” `(m_sType == 61 || 55)` (:48345, verified): `|| 55`
    is constant-true; every mob qualifies in December. If the month test fails, `iItemID` stays 0 â†’
    silent no-drop for bucket 9.
14. **Boss drop switch fall-through** (`bGetMultipleItemNamesWhenDeleteNpc`, :48088â€“48168): tier
    `switch(iDice(1,n))` cases have no `break`, so a roll of 1 also evaluates 2..n â€” real per-item
    probabilities differ from the apparent table.
15. **Duplicate condition in DK upgrade** (:52228): `(m_sIDnum == 709) || (m_sIDnum == 709)` â€” the
    second comparison was presumably meant for 718/727. (Fork system Â§11.2.)
16. **Equip stat-check failure releases the wrong item** (:12662â€“12664, verified): sends
    `ITEMRELEASED` for the new index but calls `ReleaseItemHandler` on the currently-equipped item.
17. **`iGetComboAttackBonus` guard allows out-of-bounds reads** (:37269): combo counts 5â€“6 pass the
    `> 6` guard but the tables only have indices 0â€“4. Latent â€” the counter wraps to 1 after 4
    (:53984, verified).
18. **Mana is always consumed at `MAGIC_NOEFFECT`** (:20108â€“20124, verified): spells that abort with
    "no effect" still charge full mana and train magic SSN â€” used for AFK magic training.
19. **Repair handler trusts the earlier price quote** â€” `ReqRepairItemCofirmHandler` (:31631)
    recomputes price but never re-validates `cRepairWhom`; the short cast (:31675) can go negative for
    over-max `cur` values (then gold *adds*).
20. **Hammer SSN cap inconsistent** â€” item-path caps skill 14 by DexÃ—2 (:25674, verified) but
    skill-path caps it by IntÃ—2 (:25686-group, verified), so hammer training caps differ by code path.
21. **`bCheckTotalSkillMasteryPoints` down-skill case 3 falls through** (:29914â€“29935): `case 3:`
    (magic resistance) has no body and falls into `default`, so MR is drained like any other skill.
22. **`_CheckAttackType` archery demotion order** (:35650â€“35656): a non-bow wielder's bow-super
    request is turned into a *melee* attack instead of being rejected.
23. **`bCheckClientMoveFrequency` `dwTimeGap >= 0`** (:46998, verified) is always true for DWORD math;
    large negative (wrapped) gaps pass.
24. **`Illusion-Movement`/`Mass-Illusion-Movement` configured as type 21** (Magic.cfg ids 77/95,
    verified â€” DAMAGE_AREA_NOSPOT with dice 7d7+20), not confuse subtype 4: as shipped these "buffs"
    are area damage spells.
25. **Magic.cfg `Cancellation` gold cost âˆ’200** (Magic.cfg id 76, verified) â€” negative = not for sale,
    so the magic-shop path can never grant it; only item/GM routes.
26. **`iGetLevelExp` is recursive with no memo** (:23889, verified) â€” O(LÂ²) at startup only (cached);
    ad-hoc calls would be quadratic.
27. **`_PenaltyItemDrop` "re-search" path** (:25295â€“25308) can drop the Zemstone *and* `goto PID_DROP`
    if no replacement is found â€” double-penalizing.
28. **`ReqCreateCraftingHandler` semantics of `SkillLimit`** (:36423): "required skill" for potions is
    reused as *loss-risk percent* for crafting; `Difficulty` is the *success* percent
    (`1d100 > difficulty` fails) â€” inverted naming vs alchemy.
29. **Drop config shipped "always drop"** â€” `Settings.cfg primary/secondary-drop-rate = 1` (verified:
    primary=1, secondary=1, rare-drop-rate=45, rep-drop-modifier=5) turns the documented 35%/"standard
    vs valuable" economy into ~100% drop, ~always-valuable. Decide whether the oracle is the code
    defaults or this cfg.
30. **`DEF_CHARPOINTLIMIT = 1000`** (Game.h:92, verified) â€” a mod balance value baked into every stat
    check. (Fork system Â§11.4.)
31. **(NEW) Mage hero set makes the wearer easier to hit with magic** â€” `bCheckResistingMagicSuccess`
    (:29737): when the *target* (`sTargetH`) has `m_cHeroArmourBonus == 2` (mage hero set), the
    *attacker's* hit ratio gets `+50`, lowering the target's effective resistance. The bonus is keyed
    on the wrong side; a mage-hero wearer is statistically *less* magic-resistant, not more. Almost
    certainly an inverted condition (should likely add MR to the target, or check the attacker).
    Preserve-or-fix candidate.

## verification log

**Method.** Re-checked every structural/byte-layout claim field-by-field and spot-checked >25 other
factual claims (formulas, constants, control flow, file:line). All citations below were opened and
confirmed in `reference/original/HGServer/Game.cpp` (or the named file) at the stated lines unless noted.

**Structural / layout tables â€” all verified exact:**
- `m_dwAttribute` bit layout (Â§6.2): MAIN type bits 20â€“23 (:32557), MAIN value 16â€“19 (:32558), SUB
  type 12â€“15 (:32581), SUB value 8â€“11 (:32582), upgrade level 28â€“31 (:50333), custom flag bit 0. SUB
  effect table 1..12 (:32589â€“32603) matches.
- Magic.cfg field order and spell table (Â§4.1): decoder fields confirmed; the 65 shipped spell ids
  and their type/mana/Int/dice cross-checked against the cfg (Magic-Missile, Heal, Energy-Bolt,
  Great-Heal, Lightning, Triple-Energy-Bolt, Cancellation, Illusion-Movement, Resurrection,
  Mass-Magic-Missile sampled and correct).
- Item.cfg field list and type/effect enums (Â§6.1) â€” consistent with decoder and Item.h ranges.
- Loot generator buckets (Â§7): standard `1d12000` table (:48295â€“48352), gold 60% (:48266), threshold
  `T` (:48288â€“48292), rare weapon MAIN `1d10000` table (:48722â€“48753) and value `1d30000` table
  (:48758â€“48769) â€” all byte-exact.
- Upgrade success table (:50335â€“50362), cast-prob/penalty tables `_tmp_iMCProb`/`_tmp_iMLevelPenalty`
  (:17529â€“17530) â€” exact.

**Formulas/constants verified:** iDice loop (:17039), exp curve (:23895), SSN threshold
(:23906â€“23910), MaxHP/MP/SP (:39862/39876/39887), carry weight (:25493), item weight incl. gold/20
(:42661), weapon-type read (:53424), fist/melee/bow offense (:53443â€“53486), `+50` hit (:53488),
STR scaling round +0.5 (:53465), to-hit `(AR/DR)*50` clamp 15â€“99 (:53939â€“53945), back-attack DR/2
(:53936), hit-location 1d10000 (:54057â€“54061), absorption cap 80 (:54066), shield block skill[11]
(:54114), magic MAG scaling /3.3 (:28214), magic resistance `(HR/MR)*50` (:29743), ice resist
(:29768/:29777), MP regen 1d(Mag+AngelicMag) (:17064), party split (:45860), GetExp level mult
(:45812â€“45818), PK exp loss XdY (:24896â€“24900), rating Â±10000 clamp (:24917â€“24919), base stat 70
(:24337/24350), respec sum 607 (:24087). Constants in Game.h:65â€“161 (timeouts, MAXSKILLPOINTS 700,
CHARPOINTLIMIT 1000, MIN/MAX HITRATIO 15/99, PLAYERMAXLEVEL 180, LEVELLIMIT 20) and Client.h:38/40/106
(MAXPARTYMEMBERS 100, SPECABLTYTIMESEC 1200, m_iExp DWORD) â€” all confirmed.

**Rate limits / quirks verified:** attack<450 (:46914), magic<1500 (:46948), move<200 +`>=0`
(:46998), bChangeState mapping (:24231â€“24241, Q1), bCheckLevelUp returns false (:23997, Q2), m_iExp
DWORD underflow (Q3), GetExp party int-div (Q4) and dead else-if (Q5), BerserkWand dead 1.2 (:28176,
Q6), NPC `HP<0` vs melee `<=0` (Q7), null-deref guard (:53410, Q8), MAGIC_NOEFFECT mana charge
(:20108, Q18), December `||55` (:48345, Q13), hammer SSN cap split (:25674/:25686, Q20), Settings.cfg
drop rates 1/1/45/5 (Q29).

**Corrections made this pass:**
1. **Spell count 70 â†’ 65.** Original doc Â§4.1 said "ships 70 spells"; `Magic.cfg` actually has 65
   entries (verified by id enumeration). The per-circle table itself was already correct; only the
   total was wrong. Fixed in Â§4.1.
2. **Mage-hero magic-resist condition clarified + new quirk Q31.** Original Â§4.2 said "Mage hero set
   gives attackers +50 HR" without noting the `+50` is keyed on the *target's* `m_cHeroArmourBonus`
   (:29737), which makes the wearer *easier* to hit with magic â€” an apparent inverted-condition bug.
   Added Q31 and an inline note.
3. **Gap closed: `bGetItemNameWhenDeleteNpc` (:54949)** fully mapped (Â§7): Hellclaw/Tigerworm
   dedicated tables; all other types gated by `1d45==13` + per-type rarity dice + per-group ring/
   necklace/manual sub-tables; called from ~17 `NpcKilledHandler` sites (:27063â€“27236) as the
   single-rare-item path. Previously listed as "not fully extracted".
4. **Restructured** to lead with core logic (Â§1â€“Â§10), with fork additions (Â§11), replace-with-modern
   (Â§12), and a cut-tag roster (Â§13) pulled into clearly-marked later sections per the scope directive.
   Every subsystem now carries a scope tag.
5. Minor citation tightenings (e.g. Gizon increment :23986 not :23985; DR-status applied :53915â€“53916;
   NPC death :54447; starving threshold is `hunger â‰¤ 10`, made explicit in Â§3.2/Â§4.2).

**Not re-verified this pass (carried forward, lower-confidence):**
- The full per-genLevel weapon/armor ID tables (Â§7 step 5, :48445â€“48712) â€” spot-checked structure,
  not every ID.
- `Effect_Damage_Spot_Type2` / `_DamageMove` line-level differences (:28636, :29081).
- Sell-price rare multiplier tables (Â§6.5) â€” read once, not re-diffed this pass.
- `bCalculateEnduranceDecrement` hammer-smash dice rounding for ids 762/843/745 (Â§3.3) â€” formula
  shape confirmed, exact rounding not re-derived.
- Crusade/Heldenian duty multipliers beyond duty-1 (deferred to server-world war analysis).

## open questions

* **Which exact lineage is this server?** Still needs a diff against a known vanilla 2.24b drop to
  split retail rules from mod rules (char-point limit, drop rates, enchant, kill broadcast, Gizon,
  hunger level-20 floor). This gates finalizing Â§11's cut/keep decisions.
* **`m_iHitRatio` persistence/drift** â€” mutated incrementally on skill up/down (:25714, :29955) and
  saved rather than recomputed; whether it drifts from `Î£ skill-derived bonuses` after
  respec/SetSkillAll needs a save-file audit. The Â§12 recommendation (recompute on load) would erase
  the hazard but is a behavior change â€” ledger it.
* **`Effect_Damage_Spot_Type2` and `_DamageMove` variants** (:28636, :29081): assumed
  `Effect_Damage_Spot` plus knockback; Type2 takes an attack-origin tile â€” exact differences not
  line-audited.
* **Slate combination result distribution** (`ReqCreateSlateHandler`, :46407) not traced (fork Â§11.5).
* **`m_iSpellCount` lifecycle** vs client pre-cast protocol â€” possible false "Spell Hack" disconnects;
  needs cross-trace with the networking-protocol doc before the Â§12 rebuild.
* **`m_cRepDropModifier` sign behavior**: settings clamp it â‰¥ 0 (:5438) but rating may be negative,
  making `T` larger (worse drops for criminals) â€” confirm intended direction.
* **Exact jail timing**: `m_iLockedMapTime = 60*3` with the âˆ’3/sec decrement (Q11) gives ~60 s; the
  comment says 5 minutes â€” which was live behavior depends on the deployment-era tick rate.
* **`DEF_TESTSERVER` / `DEF_TAIWANLOG` build flags** in shipped `Files/HGserver.exe` (Ã—100 SSN, log
  paths) â€” needs binary inspection (out of scope here).
* **Q31 intent** â€” was the mage-hero `+50` meant to add MR to the target (a buff) and got attached to
  the attacker's HR by mistake? Confirm against a cleaner 3.51 source if one surfaces.
* **NPC offensive stats** (`Npc.cfg` decode :16444, `_bInitNpcAttr` :16855): hit/attack/exp dice per
  NPC â€” owned by the server-world agent; combat formulas here reference the fields only.
