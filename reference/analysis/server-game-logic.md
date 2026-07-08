# server game logic â€” combat, stats, skills, magic, items, drops, PK

Analysis of the authoritative game rules in `reference/original/HGServer/` (the ~57.6k-line `Game.cpp` god class).
All line references are `reference/original/HGServer/Game.cpp:<line>` unless another file is named.

> **Provenance warning.** This source is **not** vanilla Helbreath 2.24b. It is a community-modified
> lineage (comments credit Hypnotoad, Snoopy, Centu, Dax, "HBest"; Spanish comments in the enchant
> system; references to "3.51" packet checks). Mod-era systems present: Gizon/majestic points
> (`bCheckLevelUp`, :23986), angel pendants (:32735), shard/fragment enchanting (:57162, Spanish
> comments), Heldenian war, ancient-tablet slates, repair-all, lottery. The remake's "1999 oracle"
> is therefore *this* binary's behavior, not retail HB â€” every mod feature is flagged below where
> identified. Treat the quirks ledger (end of doc) as the authority for preserve/fix decisions.

---

## 1. core primitives and the server tick

### 1.1 dice

All randomness goes through one helper (`iDice`, :17032):

```
DWORD iDice(throw, range):
    if range <= 0: return 0
    sum of `throw` independent (rand() % range) + 1     // i.e. XdY, uniform 1..range each
```

`rand()` is CRT `rand()`; the seed is re-randomized every 3 minutes with `srand(time(0))` (:47117â€“47123).
Notation below: `XdY` = `iDice(X, Y)`.

**Modern mapping:** one shared `shared/game/dice` utility over `std::mt19937_64` (seedable for the
agent harness determinism hooks); keep the `XdY` call signature so formulas port 1:1.

### 1.2 tick architecture

A multimedia timer fires every **300 ms** (`_StartTimer(300)`, `reference/original/HGServer/Wmain.cpp:554`,
`timeSetEvent` at `Wmain.cpp:679`) and posts to the window proc, which calls `CGame::OnTimer`
(:47040). `OnTimer` runs `GameProcess()` (socket/message pump) every tick and gates sub-systems by
elapsed-time checks:

| cadence | work | ref |
|---|---|---|
| every 300 ms tick | `GameProcess()` message pump | :47047 |
| > 1000 ms | `CheckClientResponseTime()` (per-player upkeep, below), day/night check | :47052 |
| > 1000 ms | `DelayEventProcessor()` (timed magic release, skill completion) | :47070 |
| > 1000 ms | dynamic-object expiry + `DynamicObjectEffectProcessor()` (field damage), notices, energy spheres | :47089 |
| > 600 ms | `MobGenerator()` (spawns) | :47099 |
| > 3 min | `srand(time(0))` re-seed | :47117 |
| > 5000 ms | fish processor/generator, collected mana, crusade starter, apocalypse ender | :47125 |
| > 20 s | `WhetherProcessor()` (weather) | :47135 |
| > 2 h | fight-zone reservation reset | :47144 |
| > 10 s | map sector activity stats, `MineralGenerator()` | :47169 |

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
| exp stock | `DEF_EXPSTOCKTIME` 10 s | `CalcExpStock` (apply banked exp, level-up check) | Game.h:76, :3894 |
| auto exp | `DEF_AUTOEXPTIME` 6 min | free `level/2` exp if player earned less than that since last tick | Game.h:78, :3903â€“3916 |
| shut-up / rating cooldown | âˆ’1 per pass | :3836â€“3840 |
| special-ability cooldown, locked-map, dead-penalty | âˆ’3 per pass | :3933, :3950, :3958 |

Hunger penalty on regen: if `m_iHungerStatus <= 30`, each regen interval is lengthened by
`(30 âˆ’ hunger) * 1000` ms (:3858â€“3862). At hunger â‰¤ 0 regen functions return without effect
(:17059, :17090, :52932).

**Modern mapping:** fixed-timestep scheduler in the new server core; encode each cadence as a named
constant; per-player upkeep becomes a component ticked at 1 s with the same period table. The âˆ’1 vs
âˆ’3 decrement mismatch (see quirks) must be reproduced or ledgered.

### 1.3 server-side rate limits (anti-speedhack)

All compare *client-supplied* timestamps (trailing DWORD on motion packets, :1113):

* attack: gap < 450 ms between attacks â†’ disconnect + hack log (`bCheckClientAttackFrequency`, :46914).
* magic: gap < 1500 ms between confirmed casts â†’ disconnect (`bCheckClientMagicFrequency`, :46948).
* move: gap < 200 ms â†’ disconnect (`bCheckClientMoveFrequency`, :46998); skipped once after a blocked
  move or combat-mode toggle.
* additionally, real server time between attack/cast actions < 1000 ms in `PlayerMagicHandler`
  (:17555) and 7-attacks-per-3500 ms burst check in the attack handler (:10002â€“10012) both disconnect.
* casting without a confirmed pre-cast (`m_iSpellCount > 1`, :17596) and consecutive casts without the
  pause flag clearing (:1200â€“1210) disconnect ("TSearch Spell Hack", "Cast Delay Hack").
* dashing (`OBJECTATTACKMOVE`) with weapon skill â‰  100 (except weapon types 25 pickaxe / 27 hoe)
  disconnects ("Fullswing Hack", :53427â€“53439).

**Modern mapping:** keep the thresholds (they are part of game feel â€” they imply minimum swing time
450 ms and cast time 1500 ms), but server-side clocks only; never trust client timestamps.

---

## 2. character stats, level, experience

### 2.1 experience curve

Recursive closed form (`iGetLevelExp`, :23889):

```
exp(0)   = 0
exp(L)   = exp(L-1) + L * ( 50 + L * (L/17) * (L/17) )      // integer division L/17
```

Cached at startup into `m_iLevelExpTable[1000]` (:786, Game.h:929). `iGetExpLevel(exp)` (:33542)
linear-scans levels 1..999 and returns 0 if no bracket matches. Max level
`DEF_PLAYERMAXLEVEL = 180` (Game.h:161), overridable by `Npc.cfg`/settings (`m_iPlayerMaxLevel`,
:5453; 0 â†’ 180).

### 2.2 derived pools

* `MaxHP = Vit*3 + Level*2 + (Str + AngelicStr)/2`, reduced by `iRet/m_iSideEffect_MaxHPdown` if a
  MaxHP-down weapon is equipped (`iGetMaxHP`, :39856).
* `MaxMP = (Mag + AngelicMag)*2 + Level*2 + (Int + AngelicInt)/2` (`iGetMaxMP`, :39870).
* `MaxSP = (Str + AngelicStr)*2 + Level*2` (`iGetMaxSP`, :39881).
* Max carry weight = `(Str + AngelicStr)*500 + Level*500` (`_iCalcMaxLoad`, :25489). Item weight =
  `m_wWeight * count`, gold's total weight divided by 20, floor 1 (`iGetItemWeight`, :42653).

"Angelic" stats are bonuses from equipped angel pendants (mod feature): bonus = high nibble of
`m_dwAttribute` + 1, applied per stat type in `CalcTotalItemEffect` (:32735â€“32758); AngelicDex also
adds `*2` to defense ratio (:32912).

### 2.3 regen formulas

* **HP** (`TimeHitPointsUp`, :52923): `gain = 1dVit`, floored at `Vit/2`; reduced by
  `gain/m_iSideEffect_MaxHPdown`; plus `m_iHPstock` (banked from HPSTOCK food items, cap 500,
  :27826â€“27833); the whole sum is then boosted by `+AddHP%` (rare-item HP-recovery bonus). Blocked
  while dead / hungry(â‰¤0) / pretending corpse (skill 19).
* **MP** (`TimeManaPointsUp`, :17051): `gain = 1d(Mag + AngelicMag)`, boosted `+AddMP%`.
* **SP** (`TimeStaminarPointsUp`, :17082): `gain = 1d(Vit/3)`, boosted `+AddSP%`, then flat bonus
  `+15` if level â‰¤ 20, `+10` if â‰¤ 40, `+5` if â‰¤ 60.

Chat costs SP: normal/party chat âˆ’3, guild chat âˆ’3 (level > 10, requires SP > 5), global shout `!`
âˆ’5 (level > 10, SP â‰¥ 5) â€” all skipped while a FirmStaminar potion timer is active
(:9163â€“9317).

### 2.4 leveling

`bCheckLevelUp` (:23931) loops while `exp â‰¥ nextLevelExp`:

* below max level: `level++`, `m_iLU_Pool += 3` (`DEF_TOTALLEVELUPPOINT` 3, Game.h:79), each stat
  clamped to `DEF_CHARPOINTLIMIT = 1000` (Game.h:92 â€” mod value; retail was far lower), HP/MP/SP
  refilled to max, level >100 forces civilians to combatant mode.
* at max level: `m_iGizonItemUpgradeLeft++` (majestic point), exp pinned to
  `m_iLevelExpTable[max]` (:23985â€“23992). **The function always returns `false`** (:23997).

Stat allocation (`LevelUpSettingsHandler`, :24261): client sends six shorts; rejected when the sum
exceeds the pool, any value < 0, any stat would pass 1000, or total stats would exceed
`(level-1)*3 + 70` (:24337, :24350) â€” i.e. **base stat total at creation is 70** and every level
gives exactly 3. A failed total triggers server-side pool repair
(`pool = 3 + (level-1)*3 + 70 âˆ’ totalStats`, floor 3, :24340).

Stat *redistribution* (majestic respec â€” `StateChangeHandler`, :24006): costs 1 Gizon point, only
valid when `Str+Vit+Dex+Int+Mag+Chr == 179*3 + 70` (= 607, i.e. only at max level 180, :24087);
moves exactly 3 points; per-stat floor 10; guild masters cannot drop Charisma below 20 (:24076).
It also reduces pools: `HP âˆ’= (dStr + 3*dVit)`, `MP âˆ’= (dInt + 2*dMag)`, `SP âˆ’= 2*dStr`
(:24152â€“24154) and wipes magic the Int no longer supports (`bCheckMagicInt`, :24200). The mapping
helper `bChangeState` (:24223) is buggy â€” see quirks.

### 2.5 exp award pipeline

Kills bank exp into `m_iExpStock`; `CalcExpStock` (:33479) applies it every 10 s, zeroes it on
no-penalty/no-reward maps, and re-checks level-up. `GetExp(h, exp, own)` (:45802):

* level â‰¤ 80 multiplier: `exp *= ((80 âˆ’ level) * 0.025 + 1.025)` (:45812â€“45818).
* on `aresdend1`/`elvined1`: level â‰¥ 80 â†’ `exp/10`; (dead `else if` for `exp/4`, see quirks).
* party (confirmed): members on the same map split
  `unit = (exp + exp*(members/DEF_MAXPARTYMEMBERS)) / members` (`DEF_MAXPARTYMEMBERS` 100,
  Client.h:38) â€” the bonus term is integer-divided to 0 for any sane party size (quirk) â€” each living,
  non-pretending member gets `unit` (tripled by EXP slate flag 0x10000) (:45829â€“45876).
* solo: full exp (tripled by EXP slate) (:45877â€“45882).

Levels 1â€“5 and 6â€“20 are *supposed* to receive starter gold on level-up (comments: 100 / 300 gold)
â€” dead code, see quirks (:33510â€“33531).

**Modern mapping:** exp curve, pools and regen become pure functions in `shared/game` (unit-testable
against the table the original logs); pools/stat caps as named constants; the party-split bug gets a
quirks-ledger entry (preserve or fix).

---

## 3. melee/ranged combat â€” `iCalculateAttackEffect` (:53374â€“54709)

The single melee/arrow damage pipeline. Parameters: target/attacker handle+type, expected target
tile (`tdX,tdY` â€” attack whiffs if the target moved, :53694/:53737), `iAttackMode` (`wType`: 0 none,
1 melee, 2 arrow, 20+ super attacks), `bNearAttack` (attacked an adjacent tile), `bIsDash`,
`bArrowUse` (secondary call that must not re-consume an arrow).

### 3.1 attacker offense (player)

Weapon type is read from appearance bits `(m_sAppr2 & 0x0FF0) >> 4`:

* **Fist (type 0):** `AP_SM = AP_L = 1d((Str+AngelicStr)/12)`, min 1; `hitRatio = m_iHitRatio +
  skill[5]`; using-skill set to 5 (:53443â€“53450).
* **Melee (1..39):** `AP_SM = (DiceThrow_SM)d(DiceRange_SM) + Bonus_SM` (the equipped weapon's
  small/medium dice from Item.cfg, cached in `CalcTotalItemEffect`); same for `_L` (large targets);
  then **STR scaling**: `AP *= 1 + ((Str + AngelicStr)/5)/100` rounded `+0.5` (:53451â€“53473).
* **Bow (â‰¥ 40):** weapon (arrow) dice + bonus, then `+ 1d((Str+AngelicStr)/20)` each
  (:53474â€“53486). Rain/storm reduces archery hit ratio by 1/20, 1/10 or 1/4 by weather level
  (:53863â€“53870).

Then for all: `hitRatio += 50` (:53488), AP floor 1.

Modifiers, in order:

| modifier | effect | ref |
|---|---|---|
| custom (manufactured) weapon | clamp AP into `[m_iMinAP, m_iMaxAP]` (computed in Â§6.3) | :53492â€“53505 |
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
status 3 (Defense-Shield) `DR += 40`; 4 (Greater DS) `DR += 100`. Protection-from-Arrow (status 1)
nullifies arrow hits entirely (`return 0`, :53911); NPC type 54 with PFA only blocks non-adjacent
attackers (:53923â€“53929).

If attacker and target face the same direction (back attack), `DR /= 2` (:53936). Floor 1. Then:

```
finalHit% = (AR / DR) * 50        clamped to [DEF_MINIMUMHITRATIO 15, DEF_MAXIMUMHITRATIO 99]
hit if 1d100 <= finalHit%                                  (:53939â€“53976, Game.h:153/157)
```

Berserk attacker doubles AP **only for normal attacks** (`iAttackMode < 20`, :53947â€“53950).
`AP += m_iAddPhysicalDamage` (rare items, :53952). `bNearAttack` halves AP (:53957). Player targets
shave `1d(Vit/10) âˆ’ 1` off both APs (:53962); player attacker AP floor 1, NPC floor 0 (:53967â€“53974).

On hit, attacker-side extras (player): starving/zero-SP attackers whiff 10% of hits
(`1d10 == 5` â†’ return, :53981); combo counter increments and wraps 1..4 after 4 (:53982â€“53984);
combo bonus by weapon skill (`iGetComboAttackBonus`, :37269, tables `{0,0,0,1,2}` fist,
`{0,0,0,0,0}` archery/hammer, `{0,0,1,2,3}` short-sword/axe/staff, `{0,0,1,3,5}` long-sword,
`{0,0,2,4,8}` fencing â€” index = combo count) plus `m_iAddCD` once combo â‰¥ 2 (:53986â€“53992).
Special-weapon main effects: type 1 adds `m_iSpecialWeaponEffectValue` on super attacks; type 2 =
poison blade (SA 61, level = value*5); type 3 = "righteous" (SA 62 â†’ vs rating<0 targets
`+min(|rating|/10,10)`) (:53994â€“54011, :54045â€“54053). Fight-zone `AP += AP/3` (:54013);
Heldenian battlefield same (:54018); crusade duty 1 (soldier) vs players: level â‰¤ 80 `AP *= 2`,
â‰¤ 100 `+70%`, else `+1/3` (:54023â€“54035).

### 3.3 player-target damage application

Recently-active check: target must have acted within `DEF_RAGPROTECTIONTIME` 7000 ms or the hit is
discarded (log-out protection, :54041, Game.h:93).

**Hit location** `1d10000`: 1â€“4999 body, 5000â€“7499 legs (pants+leggings), 7500â€“8999 arms,
9000â€“10000 head (:54057â€“54061). The matching armor's absorption percent (capped 80) removes
`AP_SM * abs/100` (:54063â€“54111). **Shield block**: if shield absorption > 0 and
`1d100 â‰¤ skill[11]` â†’ shield SSN +1, absorb `min(shieldAbs,80)%` more, shield durability âˆ’1
(non-neutral only), break â†’ unequip (:54113â€“54136). `AP_SM âˆ’= (armorAbs + shieldAbs)`, floor 1
(:54138).

Attacker special abilities (activated hero-weapon effects): 1 = damage becomes
`max(AP, targetHP/2)`; 2 = freeze target 30 s; 3 = paralyze (hold 2) 10 s; 4 = damage equals target
HP (execution); 5 = lifesteal heals attacker by AP (:54141â€“54175). Defender special abilities:
50 = breaks attacker's weapon (`CurLifeSpan = 0`); 51 = immune on its own equip-pos hit location;
52 = immune to all melee (:54177â€“54193). Lucky-effect targets survive lethal hits with 1 HP 10% of
the time (`1d10 == 5`, :54195â€“54198).

Per-location armor durability loss via `bCalculateEnduranceDecrement` (:53274): base 1; vs other
side: hammer skill (14) = 20, or with two-hand hammers BattleHammer 761 = 30, GiantBattleHammer
762 = 35, BarbarianHammer 843 = 30, MasterBattleHammer 745 = 30; axe skill (10) = 3. Defender SA 52
sets 0. Durability 0 â†’ unequip + notify. **Hammer smash**: chance value =
`6d(maxâˆ’cur)` (max < 2000) else `4d(maxâˆ’cur)`; halved (761) or `*5/8 +7/8` rounding (762/843/745);
non-hammer-weapon `(x+3)/4`; ids 621/622 immune; if `cur < chance` the armor is force-unequipped
(:54200â€“54234 caller, :53333â€“53369).

SA 2 (ice attacker) strips target's Protect magic (:54236). SA 5/6/61 poison on failed poison
resist: levels 15 / 40 / weapon-value*5 (:54255â€“54267).

`HP âˆ’= AP_SM`; death â†’ `bAnalyzeCriminalAction` + `ClientKilledHandler`, killed-dice = target level
(:54269â€“54276). Survivor extras: `m_iAddTransMana` converts AP*x% into MP (:54279); `AddChargeCritical`
% chance to gain a super-attack charge (cap `level/10`) (:54287); **damage-move** (knockback) if
`AP â‰¥ 40` (60 in fight zones): direction away from attacker, client told via `DEF_NOTIFY_DAMAGEMOVE`
(:54301â€“54323); otherwise a visible damage motion unless suppressed by weapon-skill probability
table (skill 6: 35%, 8: 10%, 9: 29%, 10: 25%, 14/21: 20% suppress chance via `1d10000 < prob`,
:54326â€“54343). Being hit breaks Hold-Person (status 1 only, :54345). **Super-attack charging:**
every 15th hit *taken* grants the victim +1 charge up to `level/10` (:54351â€“54357).

### 3.4 NPC-target application

Crusade: same-side war structures (types 40,41,43â€“47,51) immune; attacking enemy GMG (41) drains
its mana stock 1 per 500 damage (:54366â€“54398). `cActionLimit` 1/2 = invulnerable. Damage = `AP_SM`
for small (`m_cSize == 0`) else `AP_L` (:54405). Negative `m_iAbsDamage` *reduces* damage by
`|abs|%` (floor 1) â€” and type 31 (Demon) vs SA-7 attackers takes `+3d2` (:54409â€“54417). SA 2 strips
NPC protect (:54421). Action limits 0/3/5 take HP damage (:54439). Death â†’ `NpcKilledHandler`,
killed-dice = NPC HitDice.

Survivors counterattack with `1d3 == 2` probability (retarget if attacker closer than current
target), are slowed (`m_dwTime` reset) with `1d3 == 2`, and energy-sphere targets get the
double-knockback minigame (:54453â€“54601). Hold on NPCs: status 1 clears on hit; status 2 (paralyze)
has a 10% (`1d10 == 5`) break chance per hit only for HitDice > 50 (:54607â€“54616). "NoDieRemainExp"
NPCs (exp-bearing structures) pay out exp equal to damage until exhausted, with `m_iAddExp%` item
bonus, crusade divides by 3, and rabbits/cats (55/56) give 0 to level > 100 (:54618â€“54647).

### 3.5 weapon SSN and durability on swing

After any attack vs NPC/player (`:54652â€“54699`): equipped weapon (except id 231) gains skill
experience: +1 per swing; on a kill `1d(killedDice)`, doubled if attacker HP â‰¤ 3 (clutch-kill
bonus). Weapon durability âˆ’1 per swing; melee in bad weather: light rain `+1` with 1d3==1, medium
`+1d2` with 1d2==1, storm `+1d3` with 1d2==1 (:54672â€“54679); neutral players don't lose durability
(:54681). 0 â†’ unequip. Fist attacks instead grant skill-5 SSN +1 (:54696). On a miss the combo
counter resets (:54702â€“54705). Returns banked exp for `GetExp`.

### 3.6 attack entry path

`ClientMotionHandler` `DEF_OBJECTATTACK` (:1165): `_CheckAttackType` (:35605) validates super
attacks â€” `wType` 20..27 map to fist/short/fencing/long/axe/bow/hammer/staff supers and demote to a
normal attack (or arrow) unless `m_iSuperAttackLeft > 0` **and** the matching skill is 100; bow
supers also require an arrow. On a confirmed super (`wType â‰¥ 20`) the charge is decremented
(:1169â€“1172). `iClientMotion_Attack_Handler` (:9983) snaps the attack onto the target object's
actual tile when adjacent (`bNearAttack`), enforces range (â‰¤1 tile except Stormbringer id 845 â‰¤4,
:10070â€“10082), consumes/poisons via rare "poison" weapon attr (type 2 in main slot â†’ poison on the
target *on swing*, level = value*5, :10115â€“10138), handles Firebow 873 (drops a 4â€“10 s FIRE3 object
on the tile) and the disabled DirectionalBow 874 loop, then calls `iCalculateAttackEffect`. If the
target tile is empty it tries mining instead (:10178). Arrows: the equipped bow requires
`m_cArrowIndex`; one arrow is decremented per swing *before* the hit roll (:53891â€“53909).

**Modern mapping:** this entire function ports to `shared/game/combat.cpp` as data-driven steps
(offense roll â†’ modifiers â†’ to-hit â†’ location/absorption â†’ on-hit effects), each step unit-tested
with fixed dice. The magic numbers above (50 base AR, Ã—50/clamp 15â€“99, knockback 40/60, 15-hit
charge, 80% absorb capâ€¦) all become named constants.

---

## 4. magic system

### 4.1 spell data (`Magic.cfg`, decoder :21127â€“21452)

Per spell: `number(0..99) name m_sType m_dwDelayTime m_dwLastTime ManaCost(sValue1)
range(sValue2,3) effect(sValue4,5,6) effect2(sValue7,8,9) effect3(sValue10,11,12) m_sIntLimit
m_iGoldCost m_cCategory m_iAttribute`. Negative gold cost = not purchasable (item/event only,
:21662). Category 1 = aggressive (cannot cast standing on safety-attribute tiles, :17744).
Attribute = element: 1 earth, 2 air(lightning), 3 fire, 4 water/ice (drives `m_iAddAbsXXX`
absorption, :28293â€“28334).

`reference/original/Files/GameConfigs/Magic.cfg` ships 70 spells; summarized (id, name, type, mana, Int, key values):

| circle | spells (id name / type / mana / Int) |
|---|---|
| 1 | 0 Magic-Missile T1 m8 i18 (1d8); 1 Heal T2 m15 i20 (2d6+10); 2 Create-Food T10 m18 i18 |
| 2 | 10 Energy-Bolt T3 m15 i24 (2d4+1); 11 Staminar-Drain T5 m14; 12 Recall T8 m15; 13 Defense-Shield T11 m19 60s; 14 Celebrating-Light T5 m20 |
| 3 | 20 Fire-Ball T3 m27 i26 (2d6+2); 21 Great-Heal T2 m28 (4d10+20); 23 Staminar-Recovery T7 m20; 24 Protection-From-Arrow T11 60s; 25 Hold-Person T12 30s; 26 Possession T15; 27 Poison T17 (level 15); 28 Great-Staminar-Recov. T7 |
| 4 | 30 Fire-Strike T3 m36 (2d8+3); 31 Summon-Creature T9 m35 i38; 32 Invisibility T13 60s; 33 Protection-From-Magic T11; 34 Detect-Invisibility T13; 35 Paralyze T12 50s; 36 Cure T17; 37 Lightning-Arrow T1 (4d5+10); 38 Tremor T22 |
| 5 | 40 Fire-Wall T14; 41 Fire-Field T14; 42 Confuse-Language T16 120s; 43 Lightning T1 (4d7+12); 44 Great-Defense-Shield T11 40s; 45 Chill-Wind T23 (freeze 5s); 46 Poison-Cloud T14 (lvl 15, 10=PCLOUD); 47 Triple-Energy-Bolt T3 |
| 6 | 50 Berserk T18 40s; 51 Lightning-Bolt T19 (4d5+18 / 4d2+6); 53 Mass-Poison T17 (lvl 40); 54 Spike-Field T14; 55 Ice-Storm T14 (not sold); 56 Mass-Lightning-Arrow T1 (5d6+20); 57 Ice-Strike T23 (5d6+12, freeze 4s) |
| 7 | 60 Energy-Strike T21 (7d6+17); 61 Mass-Fire-Strike T3 (5d6+12 / 7d10+18, not sold); 62 Confusion T16 20s; 63 Mass-Chill-Wind T23 (freeze 10s); 64 Earthworm-Strike T25 (7d6+17 Ã—2); 65 Absolute-Magic-Protect. T11 60s; 66 Armor-Break T28 (armor âˆ’15); 67 Scan T33 |
| 8 | 70 Bloody-Shock-Wave T19 (5d8+20 / 5d4+9, not sold); 71 Mass-Confusion T16 60s; 72 Mass-Ice-Strike T23 (7d8+25, freeze 7s); 73 Cloud-Kill T14 (lvl 40); 74 Lightning-Strike T21 (7d7+20); 76 Cancellation T29; 77 Illusion-Movement T21Â¹; 78 Haste T45 5s |
| 9 | 80 Illusion T16 20s; 81 Meteor-Strike T21 (6d8+12 / 7d12+18); 82 Mass-Magic-Missile T21 (7d7+30); 83 Inhibition-Casting T31 (Int 180, not sold) |
| 10 | 90 Mass-Illusion T16 60s; 91 Blizzard T26 (5d1+20 / 7d8+16, freeze 2s); 94 Resurrection T32 (delay 600); 95 Mass-Illusion-Movement T21Â¹; 96 Earth-Shock-Wave T30 (not sold) |

Â¹ data bug â€” see quirks.

### 4.2 cast pipeline (`PlayerMagicHandler`, :17531)

Pre-checks: init complete, in-bounds target, 1000 ms action gap (disconnect on violation), spell
known (`m_cMagicMastery[sType] == 1` unless cast by item), map attack-enabled, not status 0x100000
(silence â€” visible cast-fail motion, :17581), right hand empty or a staff (weapon types 34â€“39),
left/two-hand empty (:17586â€“17594), no pre-cast pending, not inhibited (:17609).

**Cast success chance** (:17632â€“17706):

```
circle      = sType/10 + 1
baseProb[]  = {â€“, 300, 250, 200, 150, 100, 80, 70, 60, 50, 40}    // _tmp_iMCProb, index = circle
prob        = baseProb[circle] * max(skill[4],1)/100              // 100% item casts use skill=100
if (Int + AngelicInt) > 50: prob += ((Int+AngelicInt) âˆ’ 50)/2
levelCircle = level/10
if circle > levelCircle:                                          // casting above your level band
    penalty  = |circleâˆ’levelCircle| * levelPenalty[circle]        // {â€“,5,5,8,8,10,14,28,32,36,40}
    progress = (level âˆ’ levelCircle*10) / (|circleâˆ’levelCircle|*10)
    prob    -= |penalty âˆ’ penalty*progress|                       // shrinks as you near the band
else if circle < levelCircle: prob += 5 * (levelCircle âˆ’ circle)
weather: âˆ’prob/24 (light), âˆ’prob/12 (med), âˆ’prob/5 (storm)
SpecialWeaponEffectType 10 (wizard wand): prob += value*3
floor 1; if prob < 100 â†’ fail when 1d100 > prob (visible fizzle)
starving/zero SP: 10% chance to fizzle (1d1000 <= 100)
```

**Mana cost** (:17678â€“17698): `cost = sValue1`; safe-attack mode outside fight zones
`+= cost/2 âˆ’ cost/10` (+40%); `m_iManaSaveRatio%` discount (cap 80, floor 1); staff weapon-type 34
adds +20. Insufficient MP aborts *before* deduction (:17713). Mana is deducted at the shared exit
label `MAGIC_NOEFFECT` (:20108â€“20124) â€” **even when the spell had no effect** â€” zeroed by the Mana
slate (status 0x800000); each cast adds magic-skill SSN +1 and broadcasts effect id `sType+100`.

**Spell hit ratio** for resist checks (:17717â€“17742): `HR = skill[4] + max(0,(Mag+AngelicMag)âˆ’50)
[+ level/circle adjustment as above] + m_iAddAR`, floor 1; `+10000` if `sType â‰¥ 80` (circle 9â€“10)
or type 28 (Armor-Break) â€” a pierce flag.

**Magic resistance** (`bCheckResistingMagicSuccess`, :29704): target
`MR = skill[3] + m_iAddMR + max(0,(Mag+AngelicMag)âˆ’50) + m_iAddResistMagic` (player) or NPC
`m_cResistMagic`. Protect status 5 (Absolute-Magic-Protection) always resists; status 2
(Protection-from-Magic) auto-resists any HR < 1000; HR â‰¥ 10000 â†’ âˆ’10000 then proceeds (pierces PFM
but not AMP). Mage hero set (`m_cHeroArmourBonus == 2`) gives attackers +50 HR (:29737).
`final = (HR/MR)*50`, clamp 15..99; `â‰¥ 100 â†’ no resist`; resist on `1d100 > final`; successful
resists train skill 3 (+1 SSN). Admin/invincible-slate targets always resist (:29714â€“29715).

**Ice resistance** (`bCheckResistingIceSuccess`, :29758): player `iceMR = m_iAddAbsWater*2`;
"warm" potion effect blocks freezing for 30 s (:29770â€“29772); NPC `iceMR = MR âˆ’ MR/3`; resist on
`1d100 â‰¤ iceMR`.

Civilian rules outside crusade (:17756â€“17775): combatants cannot target civilians at all;
civilians cannot cast types 1,4,8,10,11,12,16,17,32,45 on combatants.

### 4.3 spell effect semantics by `m_sType` (`Magic.h:14â€“48`)

Area spells iterate `x âˆˆ [dXâˆ’sV2, dX+sV2] Ã— y âˆˆ [dYâˆ’sV3, dY+sV3]`; "spot" damage uses
`sV4 d sV5 + sV6 (+weather)`, "area splash" uses `sV7 d sV8 + sV9 (+weather)`. Every damage line is
duplicated for the tile's dead-owner (corpse-pretending players keep taking hits). Weather bonus
(`iGetWhetherMagicBonusEffect`, :34879): while raining, spells 10/37/43/51 (lightning line) get +1
flat damage and 20/30 (fire) âˆ’1.

| type | name | behavior (server) | ref |
|---|---|---|---|
| 1 | DAMAGE_SPOT | resist-checked spot damage at target tile (+ dead owner) | :17805 |
| 2 | HPUP_SPOT | heal `sV4 d sV5 + sV6`, no resist | :17817, :29584 |
| 3 | DAMAGE_AREA | spot damage at center + area splash with knockback (`Effect_Damage_Spot_DamageMove`) | :17822 |
| 4/5 | SPDOWN_SPOT/AREA | drain target SP `XdY+Z` (FirmStaminar timer blocks), spot is a no-op for type 4 | :17847, :29623 |
| 6/7 | SPUP_SPOT/AREA | restore SP, no resist | :18739, :29662 |
| 8 | TELEPORT | sV4==1 self Recall (`RequestTeleportHandler "1   "`) | :19186 |
| 9 | SUMMON | fight zones banned; target player becomes master; max followers `skill[4]/20`; tier roll `1d(skill[4]/10)` floored at `skill[4]/20` â†’ Slimeâ€¦Cyclops; item casts (iV1>0) summon a fixed creature (Orcâ€¦Orge) | :19201â€“19279 |
| 10 | CREATE | creates Meat/Baguette (1d2) on a movable tile, tagged with random touch-ID | :19282 |
| 11 | PROTECT | sV4: 1=PFA, 2=PFM, 3=DS, 4=GDS, 5=AMP; refuses if any protect already on; neutral players can't buff others; static NPCs excluded; timed release `LastTime*1000` | :19319 |
| 12 | HOLDOBJECT | resist-checked; immune: AddPR â‰¥ 500, NPC magic level â‰¥ 6, safety tiles, same side (outside middleland/crusade); sets hold status sV4 (1 hold, 2 paralyze) | :19401 |
| 13 | INVISIBILITY | sV4==1: invis self/target (forbidden for neutrals & cross-zone in hunter maps); removes from NPC target lists. sV4==2 (Detect-Invis): clears invis in 17Ã—17 around target | :19447 |
| 14 | CREATE_DYNAMIC | field magic; banned in towns/farms outside crusade; sV10 = object type (PCLOUD/FIRE/SPIKE/ICESTORM), sV11: 1=wall perpendicular to caster (length 2*sV12+1), 2=square field radius sV12; every tile triggers criminal-action checks (field over town = one guard) | :19521â€“19604 |
| 15 | POSSESSION | telekinesis: picks up an item from an empty tile into inventory (full item-obtain packet) | :19620 |
| 16 | CONFUSE | sV4: 1 confuse-language, 2 confusion, 3 illusion (appearance swap flag), 4 illusion-movement; area loop, resist-checked, same-side immune, invisible casters can't cast 4 | :19747 |
| 17 | POISON | sV4==1 poison (resistâ†’poison-resistâ†’`PoisonLevel = sV5`); sV4==0 Cure | :19832 |
| 18 | BERSERK | sV4==1; refuses if already berserk; NPCs only same-side, non-static | :19901 |
| 19 | DAMAGE_LINEAR | walks the ray from caster (`GetPoint2` steps 2..9) hitting a plus-shaped cluster (tile, Â±x, Â±y) per step with splash dice + knockback; then area loop + center spot | :17990 |
| 20 | POLYMORPH | unconditional (resist commented out); saves `m_sOriginalType`, sets type 18 (slime); timed restore | :17862 |
| 21 | DAMAGE_AREA_NOSPOT | area-only splash with knockback (Meteor-Strike, Energy/Lightning-Strike, MMM) | :18719 |
| 22 | TREMOR | center spot + area splash, no knockback | :18688 |
| 23 | ICE | area damage+knockback, then ice-resist roll â†’ freeze for `sV10` s | :19997 |
| 25 | AREA_NOSPOT_SPDOWN | area splash + SP drain per tile | :17966 |
| 26 | ICE_LINEAR (Blizzard) | linear ray, plus-cluster per step, each hit re-rolls ice resist â†’ freeze `sV10` s; enormous copy-paste block | :18099â€“18668 |
| 28 | ARMOR_BREAK | area splash + `ArmorLifeDecrement(value sV10)` per hit (auto-pierce flag) | :19939 |
| 29 | CANCELLATION | strips invis/illusion/DS/PFM/PFA/illusion-move/berserk/ice from target and re-registers short release events; no resist roll vs admins only | :17901 |
| 30 | LINEAR_SPDOWN (Earth-Shock-Wave) | blizzard-pattern ray: splash+knockback, center dice, SP drain, armor decrement sV10 | :18755 |
| 31 | INHIBITION | sets `m_bInhibition` (cast-block) for LastTime s; same-side/neutral-immune | :18670 |
| 32 | RESURRECTION | with `m_dwDelayTime != 0` (the cfg has 600): wand flow â€” marks dead target `m_bIsBeingResurrected`, asks client, puts caster ability on cooldown; instant variant restores `MaxHP/2` | :19965, :20073â€“20105 |
| 33 | SCAN | shows target's name/HP/MP to caster | :19379 |
| 45 | HASTE | sV4==1 buff on *another* player (self-cast refused); timed | :17779 |

NPC casting (`NpcMagicHandler`, :20133) reuses the same effect functions with NPC hit ratios.

### 4.4 magic damage application (`Effect_Damage_Spot`, :28147)

```
dmg = sV1 d sV2 + sV3                      (weather bonus already folded into sV3)
mage hero set on attacker: +4
BerserkWand 732/738 in right hand: dmg *= (int)1.2   // == *1, dead code (quirk)
KlonessWand 863/864 / NecklaceOfKloness: same rep bonuses as melee
dmg *= 1 + ((Mag + AngelicMag)/3.3)/100, round +0.5  // caster MAG scaling
dmg += m_iAddMagicalDamage
fight zone / Heldenian battlefield: += dmg/3
crusade duty-1 vs players: lvlâ‰¤80 +70%, â‰¤100 +50%, else +1/3
```

Target side (player): rage-protection 7 s window; elemental absorb `m_iAddAbsEarth/Air/Fire/Water`
% by spell attribute; **magic-damage-save item** (`m_iMagicDamageSaveItemIndex`): EmeraldRing 335
âˆ’20%, id 337 âˆ’10%, then the item's `CurLifeSpan` *absorbs the remaining damage points* and the item
breaks when exhausted (:28337â€“28365); `m_iAddAbsMD` % (cap 80 from gear rules); `âˆ’(1d(Vit/10) âˆ’ 1)`;
lucky 10% survive-at-1-HP; **Protection-from-Magic halves** (:28384); defender SA 51/52 immune.
Survivors: trans-mana, charge-critical, hold-break, visible damage event (:28395â€“28433). NPC side:
positive `m_iAbsDamage` reduces by %; PFM halves; death at `HP < 0` (note: *strictly* negative â€”
quirk); counterattack/aggro 1/3; NoDieRemainExp payout, halved when `bExp == false` (splash)
(:28439â€“28631).

### 4.5 field objects & timed effects

`DynamicObjectEffectProcessor` (every ~1 s, :30420):

* **Poison cloud**: 3Ã—3, `1d6` (V1<20) else `1d8` damage, breaks hold, then MR-check â†’ poison-resist
  check â†’ poisoned at the cloud's `iV1` level. Can kill players (suicide attribution â€” attacker = victim).
* **Ice storm**: 5Ã—5, `3d3+5`, freeze 20 s on failed ice resist, corpses take `3d2`; shortens
  overlapping FIRE objects' remaining time by 10% per tick (and FIRE does the same to ICESTORM).
* **Fire / Fire3**: 3Ã—3, `1d6`, spreads once via `CheckFireBluring`, breaks hold, corpses `1d6`.
* War-structure NPCs 40/41 and quest NPCs 67/68/69 are immune to field damage.

`DelayEventProcessor` (:30160) fires MAGICRELEASE events (clears the status slot + matching client
flag: invis, berserk, haste, confuse subtype, protect subtype, polymorph restore, ice), ancient
tablet expiry, meteor strike phases, and `USEITEM_SKILL` completion (fishing rods etc. â€” validated
against `m_iSkillUsingTimeID` so re-casts don't double-fire).

`PoisonEffect` (:33106): every 12 s, `HP âˆ’= 1d(poisonLevel)` but **cannot kill** (floor 1); cure
chance per tick `clamp(skill[23] âˆ’ 10 + m_iAddPR, 10, â€¦)%`.

**Modern mapping:** spell table to `assets` JSON compiled from Magic.cfg; effect types become a
tagged enum with one handler each; the linear-ray plus-cluster pattern is a single function (the
original's 500-line copy-paste collapses to a loop); status effects become a uniform
`(type, value, expiry)` component with the release rules from `DelayEventProcessor`.

---

## 5. skills and training

### 5.1 skill table

24 live skills (`Skill.cfg`): 0 Mining, 1 Fishing, 2 Farming, 3 Magic-Resistance, 4 Magic,
5 Hand-Attack, 6 Archery, 7 Short-Sword, 8 Long-Sword, 9 Fencing, 10 Axe-Attack, 11 Shield,
12 Alchemy, 13 Manufacturing, 14 Hammer, 18 Crafting, 19 Pretend-Corpse, 20 Enchanting,
21 Staff-Attack, 23 Poison-Resistance (15/16/17/22 unused "????"). Skill cfg fields: type
(0 passive, 1 item/use skill, 2 pretend), sValue1..6 (decoder :21456; sValue2 = use-duration seconds
for rod-type items, :28133).

### 5.2 SSN advancement

Skill experience counters `m_iSkillSSN[]` rise on use: weapons via `CalculateSSN_ItemIndex`
(weapon's `m_sRelatedSkill`, :25613), everything else via `CalculateSSN_SkillIndex` (:25737).
Threshold to advance from level L to L+1 = `m_iSkillSSNpoint[L+1]` where (:23900, table built :852)

```
ssnPoint(L) = L          (L â‰¤ 50)
ssnPoint(L) = L * 2      (L > 50)        // skill can't rise past 100
```

A skill at 0 never advances (must be trained/learned first, :25625/:25747). On advance, per-skill
**stat caps** revert the gain if exceeded: skills 0/5/13 capped at `(Str+AngelicStr)*2`; 3 at
`level*2`; 4/18/21 at `(Mag+AngelicMag)*2`; 1/6/7/8/9/10/11/14 at `(Dex+AngelicDex)*2`
(item-path also caps 14 by Dex; skill-path caps 14 by Int â€” inconsistency, see quirks);
2/12/15/19/20 at `(Int+AngelicInt)*2`; 23 at `Vit*2` (:25637â€“25704, :25765â€“25839). A successful
advance of the currently-wielded weapon's skill also gives `m_iHitRatio++` (:25707â€“25726).

**700-point global cap** (`DEF_MAXSKILLPOINTS`, Game.h:89): after any advance,
`bCheckTotalSkillMasteryPoints` (:29893) drains overflow from the player-designated down-skill
(`SetDownSkillIndexHandler`, :37303) or, if it's empty, the skill â‰¥ 21 with the lowest SSN; skills
â‰¤ 20 are dumped to 0 in one step; drained weapon skills also subtract from `m_iHitRatio`; the
drained skill's SSN is left 1 point below its next threshold (:29946).

Training: NPC trainers / skill books arrive via `TrainSkillResponse` (sets mastery directly,
:21774); magic via `RequestStudyMagicHandler` â€” requires `Int + AngelicInt â‰¥ m_sIntLimit` and gold
(:21638â€“21708). `SkillCheck` (:56386) re-clamps every skill to its stat cap after a respec.
DEF_TESTSERVER builds multiply skill-path SSN gain Ã—100 (:25749).

### 5.3 use-skills

* **Fishing** (skill 1): rod = `USE_SKILL` item; use costs 1 durability and registers a delayed
  event of `Skill.cfg sValue2` seconds (:28110â€“28143). Completion rolls `1d105 â‰¤ skill` (so even
  100 skill fails ~4.8%, :30873), requires a water tile; if a generated fish object is nearby the
  player enters engage mode (`iCheckFish`), else gets a generic "Fish" item dropped at their feet
  +`1d2` exp (:30889â€“30931). Engaged catch: `1d100 â‰¤ m_iFishChance` â†’ item + `difficulty d5` exp
  + SSN `+difficulty` (`ReqGetFishThisTimeHandler`, :34644).
* **Pretend-Corpse** (skill 19): success `1d100 â‰¤ skill`; refused in fight zones, on occupied
  corpse tiles, or with any adjacent object (:30979â€“31024); registers as dead-owner on the map â€”
  blocks regen and exp gain while active.
* **Mining** (skill 0): attack an empty tile holding a pickaxe (weapon type 25) over a
  MINERAL1/MINERAL2 dynamic object; success `1d100 â‰¤ (skill âˆ’ mineralDifficulty)` (floor 1) â†’ ore
  by mineral grade tables (Coal/IronOre/BlondeStone/SilverNugget/GoldNugget/Mithral 1d4<3 of 1d4==3
  of 1d8==3 nest, gems for grades 5â€“6 incl. Diamond at `1d5==5 && 1d12==3`), exp dice per ore,
  mineral `m_iRemain--` until depleted (:36797â€“37072).
* **Farming** (skill 2): seed bags plant crop NPCs (`bPlantSeedBag`, :53030); harvesting is done by
  *attacking* the grown crop with weapon type 27 while `farmSkill â‰¥ 20` and level â‰¥ 20; SSN +1 only
  while `skill â‰¤ cropSkill + 10` (:53800â€“53835); harvest items/exp per crop type, e.g. WaterMelon
  `3d10` exp â€¦ Mushroom `9d10`, Ginseng default `10d10` (`_CheckFarmingAction`, :53109).
* **Taming** (via skill items, `_TamingHandler`, :41581).

**Modern mapping:** SSN thresholds/caps as one data table; the 700-cap drain becomes an explicit
rule object; use-skills become coroutine-style timed actions in the new scheduler.

---

## 6. items

### 6.1 static data (`Item.cfg`/`Item2`/`Item3`, decoder :8140â€“8519)

Fields per item: `IDnum Name ItemType EquipPos ItemEffectType EffectValue1..6 MaxLifeSpan
SpecialEffect Sprite SpriteFrame Price Weight ApprValue Speed LevelLimit GenderLimit
SpecialEffectValue1 SpecialEffectValue2 RelatedSkill Category ItemColor`. Negative price â‡’
`m_bIsForSale = false`, price stored as `abs` (:8357â€“8362). Item types (`Item.h:31â€“43`): 1 equip,
2 apply, 3 use-deplete, 4 install, 5 consume (stackable), 6 arrow, 7 eat, 8 use-skill, 9 use-perm,
10 use-skill-dialog, 11 use-deplete-dest, 12 material. Effect types (`Item.h:46â€“79`): 1 attack,
2 defense, 3 bow, 4 HP, 5 MP, 6 SP, 7 HP-stock, 8 get, 9 study-skill, 10 map, 11 magic-on-use,
12 change-attr, 13 attack+manasave, 14 add-effect, 15 magic-damage-save, 16 occupy flag, 17 dye,
18 study-magic, 19 attack+maxHP-down, 20 attack+defense, 21 material-attr, 22 firm-staminar,
23 lottery, 24 attack special-ability, 25 defense special-ability, 26 alter-item-drop,
27 construction kit, 28 warm (unfreeze), 30 farming, 31 slates, 32/34 armor/weapon dye,
33 crit candy.

### 6.2 `m_dwAttribute` bit layout (the "rare/upgrade" word)

```
bit 0          : custom/manufactured item flag (skips level-limit check on equip, :12634)
bits 8..11     : SUB rare-effect value   (1..13)
bits 12..15    : SUB rare-effect type
bits 16..19    : MAIN rare-effect value  (1..13)
bits 20..23    : MAIN rare-effect type
bits 28..31    : upgrade level (+0..+15)
```

MAIN types on **weapons** (:48773 roll, applied :32556â€“32576, names :31293):
1 Critical(super-damage), 2 Poisoning, 3 Righteous, 5 Agile (âˆ’1 speed), 6 Light (âˆ’value*4 % weight),
7 Sharp (+1 dice range), 8 Strong (+value*7 % lifespan), 9 Ancient (+2 dice range, +value*7 %
lifespan, *not upgradeable*). MAIN on **armor** (:48919): 6 = +absorption(value*3 stacking via SUB
slot 8 semantics), 8 Strong(+life), 11 (DR +value*7 via SUB table), 12 (PR). SUB types (both, table
:32589â€“32603): 1 PR +v*7, 2 HitRatio +v*7, 3 DR +v*7, 4 HP-regen +v*7%, 5 SP-regen +v*7%, 6
MP-regen +v*7%, 7 MR +v*7, 8 physical absorb +v*3 (on item's own equip-pos), 9 magic absorb +v*3
(cap 80), 10 combo-damage +v, 11 exp +v*10 %, 12 gold +v*10 %. Defense items also map main types
11 â†’ `m_iAddTransMana` (cap 13) and 12 â†’ `m_iAddChargeCritical` (cap 20) (:32836â€“32844).
`_AdjustRareItemValue` (:41410) applies the speed/weight/lifespan physicalizations at drop time.

`m_sTouchEffect*` fields: type 1 = personal-owner binding (charIDnum triple â€” bound items don't
drop on death :25329, can't be disenchanted :57367), type 2 = unique item ID stamp (random
1d100000 Ã—2 + date), type 3 = date-limited (fight-zone tickets, :27928).

### 6.3 equip rules (`bEquipItemHandler`, :12620)

Reject when: not EQUIP type, `CurLifeSpan == 0`, `LevelLimit > level` (skipped for custom flag),
gender mismatch (types 1â€“3 male, 4â€“6 female), single-item weight > `(Str+AngelicStr)*100`
(:12653). Armor pieces (body/legs/arms/head) can carry a stat requirement in
`EffectValue4` (10=Str, 11=Dex, 12=Vit, 13=Int, 14=Mag, 15=Chr) with minimum `EffectValue5`
(:12657â€“12703). Stormbringer (845) needs Int â‰¥ 65; Resurrection wands 865/866 grant spell 94 while
Int>99 âˆ§ Mag>99 (:12705â€“12724). Two-hand equips clear both hands; hands clear two-hand; the
RELEASEALL slot (capes/robes) clears all armor slots and vice versa (:12740â€“12793). Equipping a
weapon writes appearance nibbles and attack speed `max(0, itemSpeed âˆ’ (Str+AngelicStr)/13)` into
status bits (:12894â€“12922). Hero-set detection sets `m_cHeroArmourBonus` 1 (warrior) / 2 (mage)
from exact 4-piece ID combos 403â€“426 (`_cCheckHeroItemEquipped`, :52969).

### 6.4 stat aggregation (`CalcTotalItemEffect`, :32349)

Recomputed on every (un)equip/level-up. Zeroes everything, then:
base `DefenseRatio = Dex*2` (:32386); equipped attack item loads dice + adds the related skill's
mastery to `m_iHitRatio` (:32485) and sets `m_sUsingWeaponSkill`; **custom weapons**: completion %
(`m_sItemSpecEffectValue2`) â†’ `m_iCustomItemValue_Attack` (clamp Â±100); positive: min AP =
`throw + bonus + (val/100)*5` (clamped to max possible); negative: max AP =
`throw*range + bonus + (val/100)*5` (:32494â€“32553). Bows pull dice from the bow but consume arrows
(arrow auto-reindex, :32763â€“32793). Defense items: `DR += EffectValue1`; custom defense adds
`(completion% Ã— EV1)/2 /100` more DR (:32800â€“32814); shields store
`absorb = EV1 âˆ’ EV1/3` (i.e. 67% of listed, :32884), all other armor `absorb[pos] += EV2`
(:32888). Effect-type 14 ("add effect") sub-table by EV1 (:32645â€“32758): 1 +MR, 2 +ManaSave(cap 80),
3 +physical dmg, 4 +DR, 5 lucky flag, 6 +magic dmg, 7..10 +AbsAir/Earth/Fire/Water, 11 +PR,
12 +HitRatio, 13 Magin Ruby +HP-regen (purity/5), 14 Magin Diamond +AR (purity/5), 15 Magin
Emerald +AbsMD (purity/10, cap 80), 30 Magin Sapphire +absorb to 4 armor slots (purity/10),
16..19 angel pendants. Special-ability gear records type/duration/equip-pos
(`DEF_SPECABLTYTIMESEC` 1200 s cooldown, Client.h:40).

### 6.5 durability, repair, sell

Durability sinks: weapon swings (Â§3.5), shield blocks, hit-location armor, ArmorLifeDecrement from
spells (:45937), alter-item-drop tick on death. **Sell price** (`ReqSellItemConfirmHandler`,
:31230): weapons (category 1â€“10) `price = (cur/max) * 0.5 * basePrice * count`, broken items
unsellable; rare effects multiply: MAIN type â†’ multiplier {6:2, 8:2, 5:3, 1:4, 7:5, 2:6, 3:15,
9:20}, value â†’ % {10,20,30,35,40,50,100,200,300,400,500,700,900}, sub effect similarly
({1,12}:2, {2..7}:4, {8..11}:6); final
`price += (add1 âˆ’ add1/3) + (add2 âˆ’ add2/3)`; neutrals get half; cap 1,000,000 (:31264â€“31406).
Non-weapons (cat 11â€“50): flat `basePrice/2 * count`. **Repair** (cat 1â€“10 blacksmith id 24, cat
11â€“12/43â€“50 shop id 15): `cost = basePrice/2 âˆ’ (cur/max)*0.5*basePrice` (broken = basePrice/2);
restores to full MaxLifeSpan; money goes to city funds (:31552â€“31717).

### 6.6 consumables (`UseItemHandler`, :27630)

HP/MP/SP potions: `gain = XdY+Z` from EffectValue1..3 (or SpecEffectValue1..3 override when SEV1 â‰  0)
clamped to max; SP potions also cure poison (:27744â€“27824). Food (HPSTOCK): banks `XdY+Z` into
`m_iHPstock` (cap 500) and feeds hunger by the same roll (cap 100). WARM unfreezes + 30 s freeze
immunity. Slates (id 867): Berserk slate = 600 s berserk; Invincible(1)/Mana(3)/Exp(4) set status
flags for 600 s (:27697â€“27742). Magic-on-use items: 1 recall, 2 invisibility (spell 32), 3 detect
invis (34), 4 fixed teleports incl. date-checked fight-zone tickets, 5 summon (spell 31 with fixed
creature). Firm-staminar: adds EffectValue1 ticks, cap 600 (= 30 min comment, :27955). Change-attr:
hair color/style, skin, sex-change (fails if any armor visible bits set) (:27960â€“28034). Maps
(USE_PERM) report location ids. Item used is depleted via `ItemDepleteHandler` after effect.

### 6.7 upgrades (Xelima / Merien stones, `RequestItemUpgradeHandler`, :52039)

Current plus = attribute bits 28â€“31; â‰¥ 15 rejected. Success roll (`bCheckIsItemUpgradeSuccess`,
:50327): base % by current plus `{+0:30, +1:25, +2:20, +3:15, +4:10, +5:10, +6:8, +7:8, +8:5,
+9:3, else 1}`; custom items with completion > 100 add `completion/10` (base>20), `/20` (base>7)
or `/40`; Merien path doubles (`bBonus`); compare `prob*100 â‰¥ 1d10000`.

* **Weapons (category 1)** consume a Stone of Xelima (id 656): cap **+7** normal, **+10** custom;
  failure destroys the stone *and the weapon if it was â‰¥ +1* (v2.172 rule, :52400). "Ancient" (main
  rare type 9) weapons not upgradeable (:52376â€“82).
* **Shields (cat 5) / armor (cat 6)** consume a Stone of Merien (id 657) with the Ã—2 bonus: cap
  +10; each success multiplies MaxLifeSpan Ã—1.15 (normal) or Ã—1.20 (custom) (:52496â€“52513);
  "Strong" (type 8) armor and ids 620/623, 621/622, 700â€“731 (hero/DK pieces) not upgradeable.
* **Bows (cat 3)**: no-op, echoes attributes (:52441).
* **Gizon (majestic) upgrades** for DarkKnight weapons (703/709/718/727/736/737/745): cost
  `x(x+6)/8 + 2` majestic points at plus `x`, owner-bound enforcement, +1 always succeeds; id 703
  at +0 transmutes into 709 etc. (:52147â€“52370). **Angel pendants** (cat 46, effect 14/16â€“19):
  cost table {10,11,13,16,20,25,31,38,46,55} points for +0â†’+9, 70% success, failure âˆ’1 point
  (:52076â€“52143).

### 6.8 enchant (mod system, :57162â€“57546)

Shard/fragment currency per (type 1..12, level 1..16): combining `GetRequiredLevelForUpgrade`
(4 below lvl 6, 3 to lvl 10, else 2) shards of level N makes one of N+1 (:57275). Enchanting an
item consumes a shard matching the item's MAIN type+value and bumps the MAIN value nibble by 1
(fragments do the same for the SUB nibble); each enchant trains skill 20 (:57289â€“57356).
Disenchanting a (non-bound) rare item converts its MAIN/SUB effects back into shards/fragments
(:57359). Repair-all batch handlers at :57547â€“57646.

**Modern mapping:** `dwAttribute` becomes an explicit struct (`upgrade, mainEffect{type,val},
subEffect{type,val}, customFlag`) serialized to the legacy bit layout only at the wire/save
boundary; effect tables become data; sell/repair price functions ported verbatim with the quirks
ledgered.

---

## 7. drop / loot generation (`NpcDeadItemGenerator`, :48238)

Runs only for player kills of non-summoned NPCs; Guard/Dummy/Crop (types 21/34/64) never drop.

1. **Primary gate:** `1d10000 â‰¥ m_iPrimaryDropRate` â†’ proceed (shipped `Settings.cfg
   primary-drop-rate = 1`, i.e. 99.99% proceed; comments describe the retail intent of 6500 â‰ˆ 35%).
2. **Gold (60%):** `1d10000 â‰¤ 6000` â†’ gold `1d(GoldDiceMax âˆ’ GoldDiceMin) + GoldDiceMin`, boosted
   by killer's `m_iAddGold%` (:48266â€“48283).
3. Else **standard vs valuable:** threshold `T = m_iSecondaryDropRate âˆ’ clamp(rating *
   rep-drop-modifier, âˆ’1000, 1000)` (shipped secondary = 1, modifier = 5 â€” positive reputation
   *lowers* T, increasing valuable drops); `1d10000 â‰¤ T` â†’ **standard** table, else **valuable**.
4. **Standard:** `1d12000` buckets: â‰¤3000 GreenPotion, â‰¤4000 RedPotion, â‰¤5500 BluePotion, â‰¤7000
   BigGreen, â‰¤8500 BigRed, â‰¤9200 BigBlue, â‰¤9800 sub-roll 1d6 {PowerGreenPotion, GreenPotion,
   Red/Blue/Green Candy, CritCandy}, â‰¤10000 sub-roll 1d10 {SuperPowerGreenPotion, Zemstone,
   XelimaStone, MerienStone, GreenPotion, 4Ã— AncientTablet pieces, 1d5 colored balls}, â‰¤12000
   December-only candy for types 61/55 (`||55` bug â€” always true) (:48295â€“48353).
5. **Valuable:** NPC type â†’ `iGenLevel` 1..10 (:48364â€“48436: Slime/Ant/Amphis/Rabbit/Cat=1 â€¦
   Demon/Unicorn/Hellclaw/Tigerworm/Gagoyle=8, MountainGiant=9, Ettin/MasterMageOrc/Lizard=10).
   60%: weapon â€” 80% melee from per-genLevel ID tables (:48445â€“48552), 20% wand (MagicWand id
   258/257/256 by level, none for 9â€“10, :48554â€“48572); 40%: armor/shield per-genLevel tables
   (:48576â€“48712).
6. **Rare attribute rolls** on the generated item:
   * weapons (effect ATTACK): MAIN type by `1d10000` {â‰¤299: 6 Light(color 2), â‰¤999: 8 Strong(3),
     â‰¤2499: 1 Critical(5), â‰¤4499: 5 Agile(1), â‰¤6499: 3 Righteous(7), â‰¤8099: 2 Poisoning(4),
     â‰¤9699: 7 Sharp(6), â‰¤10000: 9 Ancient(8)} â€” the number also sets `m_cItemColor`; value by
     `1d30000` buckets {<10000:1, <17400:2, <22400:3, <25400:4, <27400:5, <28400:6, <28900:7,
     <29300:8, <29600:9, <29800:10, <29900:11, <29970:12, â‰¤30000:13}; per-type value floors
     (type 1 â†’ â‰¥5, 2 â†’ â‰¥4, 6 â†’ â‰¥4, 8 â†’ â‰¥2); genLevel â‰¤ 2 caps value at 7. 40% chance
     (`1d10000 â‰¥ 6000`) of a SUB effect: type {â‰¤4999: 2 hit, â‰¤8499: 10 combo, â‰¤9499: 12 gold,
     â‰¤10000: 11 exp}, value re-rolled on the same 1d30000 table with floors (2â†’â‰¥3, 10â†’â‰¤7, 11â†’=2,
     12â†’=5) (:48720â€“48838).
   * attack+manasave wands: MAIN forced to type 10 value-rolled, color 5; same optional SUB
     (:48841â€“48914).
   * defense items: MAIN {â‰¤5999: 8, â‰¤8999: 6, â‰¤9554: 11, â‰¤10000: 12}; types 11/12 halve the value
     `(v+1)/2` with genLevel â‰¤ 3 cap 2; optional SUB {3,1,5,4,6,7,8,9} with floors (:48916â€“49005).
   * `_AdjustRareItemValue` then physicalizes Agile/Light/Strong/Ancient (Â§6.2).
7. Every drop gets a unique touch-ID stamp (`1d100000 Ã—2` + `month*100+day`, :49012â€“49020) and is
   placed on the corpse tile + broadcast.

**Boss multi-drops** (`bGetMultipleItemNamesWhenDeleteNpc`, :48060): Wyvern (69), Fire-Wyvern (73),
Abaddon (81) iterate `iMax` slots; per slot probability scaling
`fProb = max(1, (100 âˆ’ prob)/10)`, tier dice e.g. Abaddon top: `1d6` pick from {Excaliber,
NecklaceOfStoneGol, NecklaceOfXelima, MerienHat, RingoftheAbaddon, MerienHelm} each gated by
`1d(100*fProbA) == 2/3`; mid `1d15` table (Zemstone, Blood weapons, Xelima weapons, manuals,
DragonStaff); generic fallback `1d24` table (gold bags, stones, EmeraldRing, MagicNecklacesâ€¦);
guaranteed Gold when the slot's probability was 100. The `switch` tiers **fall through** (no
breaks between case labels before the gated assignment) â€” every roll re-tests lower cases, an
original oddity preserved in drop statistics.

There is also a single-item legacy path `bGetItemNameWhenDeleteNpc` (:54949) used by
`NpcKilledHandler` for fixed boss drops (not fully traced here).

**Modern mapping:** entire generator becomes data: weighted tables keyed by genLevel and NPC type,
rare-roll distributions as explicit CDF tables. Byte-fidelity requires reproducing the fall-through
and floor/cap order.

---

## 8. alchemy / crafting / manufacturing

* **Potions (Alchemy, skill 12)** â€” `ReqCreatePortionHandler` (:35673): client sends 6 inventory
  slots; server tallies (id,count) pairs, bubble-sorts by descending item ID, and matches the
  12-short signature against `potion.cfg` recipes (`m_sArray`, decoder commented at :35942 â€”
  fields: ids+counts Ã—6, `SkillLimit`, `Difficulty`). Requires `skill â‰¥ SkillLimit`; success
  `1d100 â‰¤ max(1, skill âˆ’ Difficulty)`; success: SSN +1, exp `+1d(Difficulty/3)`, consume
  CONSUME-type mats by count / deplete others, grant the potion (full obtain packet or floor-drop
  when overweight). Failure consumes nothing.
* **Crafting (skill 18, Snoopy mod)** â€” `ReqCreateCraftingHandler` (:36275): same recipe matching
  against `crafting =` lines (`SkillLimit` field re-used as *loss risk %*, `Difficulty` as
  *success %*); jewel "purity" â€” average of material `SpecEffectValue2` (Merien stones counted 100,
  stacked/consumable mats excluded), final `purity = 0.8*avg + 1d(0.2*avg)`; necklaces cost 10
  contribution and force purity 0; failure (`1d100 > Difficulty`): Merien stones always consumed,
  equip/material parts consumed with `1d100 < risk` (:36442â€“36470). Success trains SSN +1.
* **Manufacturing (skill 13)** â€” `BuildItemHandler` (:40492), recipes in `builditem.cfg` (decoder
  :40107): gate roll `1d100 â‰¤ skill`; recipe needs 6 material matches (id+min count); each
  material contributes `purity Ã— weight` where material purity above the player's skill counts
  only half the excess (:40596â€“40599); `completion% = totalValue / m_iMaxValue * 100`. Output gets
  the custom bit (bit 0), color 2, recipe's `m_wAttribute` in the upper attribute word;
  `SpecEffectValue2 = Â±deviation%` from the recipe's `m_iAverageValue`; MaxLifeSpan scaled by that
  % (clamped to â‰¤ 2Ã— base) (:40666â€“40708). Material-type outputs (ingots) get purity
  `skill/2 + (1d(skill/2+1) âˆ’ 1)` (:40643â€“40652). SSN +1 only if the recipe's `m_iMaxSkill`
  exceeds current skill; exp `+1d(SkillLimit/4)`.
* **Slate combination** â€” `ReqCreateSlateHandler` (:46407): combines the four AncientTablet pieces
  (868â€“871) into a usable slate (867) with random type (not fully traced).
* **Lottery** (`LoteryHandler`, :56471): `1d22` prize table (stones, balls, 13 armor dyes,
  CritCandy), with an override `1d120 â‰¤ 3` â†’ Zemstone.

**Modern mapping:** all three systems are one "recipe" abstraction (signature match â†’ gate roll â†’
consume policy â†’ output post-processing). Keep the bubble-sorted 12-short signature as the
canonical recipe key so original cfg files convert mechanically.

---

## 9. PK / criminal / reputation

### 9.1 kill classification (`ClientKilledHandler`, :15966)

On player death all magic statuses/flags are stripped, exchanges cancelled, NPC targets cleared.
The killer-vs-victim decision tree (player attacker only):

* victim is a **traveler** (`m_cLocation == "NONE"`): PK count 0 â†’ attacker gets `ApplyPKpenalty`;
  PK count > 0 â†’ `PK_KillRewardHandler` (bounty).
* victim is a **citizen/guild member**: attacker traveler â†’ penalty only when victim was innocent;
  same town â†’ innocent victim â‡’ `ApplyPKpenalty`, criminal victim â‡’ bounty; **different town â‡’
  `EnemyKillRewardHandler` (EK)** (:16085â€“16153).
* Victim-side penalty by their own PK grade: innocent killed by enemy â‡’ `ApplyCombatKilledPenalty
  (level 2)`; Criminal (1â€“3 PKs) â‡’ 3; Murderer (4â€“11) â‡’ 6; Slaughterer (â‰¥12) â‡’ 12. NPC-kill deaths:
  innocent 1 / 3 / 6 / 12 (:16156â€“16223). Kills are broadcast to the entire server (mod, :16191).
  Indirect deaths (fields, own poison) carry no penalty (:16269).

### 9.2 PK penalty (`ApplyPKpenalty`, :24877)

Skipped for safe-mode innocents and victims from locations other than
aresden/elvine/elvhunter/arehunter. Effects: `m_iPKCount++`; PK log; **exp loss
`(victimLevel/2+1)d50 + (attackerLevel/2+1)d50`** (unsigned underflow hazard â€” see quirks); city
crime counter++; **rating âˆ’10** (clamped Â±10000); if the killer stands in their own town area
(town, brk maps, huntzone, uni, farm) they are jailed: locked to `arejail`/`elvjail` for
`60*3` ticks (~3 min via the âˆ’3 upkeep) and teleported (:24922â€“24959).

### 9.3 rewards

* **Bounty** (`PK_KillRewardHandler`, :24964): non-PK killers bank
  `iGetExpLevel(victimExp) * 3` reward gold (`DEF_MAXREWARDGOLD` 99,999,999); PK killers get nothing.
* **Enemy kill** (`EnemyKillRewardHandler`, :24989): base
  `iRewardExp = (3d(3*victimLevel) + victimLevel)/3`. Normal mode: exp += that; EK count
  `+m_iEnemyKillAdjust` only when victim level â‰¥ `iEK_Level` (30, or 80 if attacker â‰¥ 80) **and**
  victim died outside their hometown â€” or unconditionally in deathmatch `enemy-kill-mode`
  (:25018â€“25034). Crusade: exp `(iRewardExp/3)*4`, war contribution `(iRewardExp âˆ’
  iRewardExp/3)*12` (cap 200,000), construction points `victimLevel/2` (cap 30,000). Reward gold
  `+1d(victimLevel)`. Max-level attackers skip exp and only collect EK+gold (:25022â€“25047). City
  win counter++ (:25207).

### 9.4 death penalty (`ApplyCombatKilledPenalty`, :25212)

Crusade: only `PKCount--`. Otherwise: `PKCount--` (toward redemption), exp loss
`1d(5 * penaltyLevel * level)` (neutral /3) â€” same unsigned hazard â€” and **item drop** unless
neutral: penaltyLevelâˆ’1 drops below level 80, else penaltyLevel (`_PenaltyItemDrop`, :25270):
each iteration picks a uniformly random inventory slot; protected: owner-bound items, hero items
(400â€“428 except Cape 402), special-ability gear unless the killing blow used an active special
ability, lucky-effect 10%. An equipped **Zemstone of Sacrifice** (ALTERITEMDROP) replaces all drops:
it loses 1 lifespan and is dropped itself instead (:25278â€“25311).

### 9.5 reputation (rating)

`m_iRating`: âˆ’10 per murder; Â±1 by player commendation (`SetPlayerReputation`, :33299 â€” level â‰¥ 40,
no PK count, 20-minute cooldown `m_iTimeLeft_Rating = 20*60` ticks, clamp **Â±500**); values outside
Â±10000 reset to 0 on load (`___RestorePlayerRating`, :33534). Consumed by: Kloness weapon damage
(Â§3.1), drop quality (Â§7 step 3), civil status displays. Civil rights (`RequestCivilRightHandler`,
:24499): traveler in their current town with level â‰¥ 5 becomes a citizen (`m_cLocation` set, side
1 = aresden / 2 = elvine by prefix).

Criminal-action guard (`bAnalyzeCriminalAction`, :32978): attacking a non-hostile player outside
crusade spawns one permanent-aggro `Guard-Aresden/Elvine/Neutral` on the attacker (also triggered
per-tile by field magic). Hostility (`_bGetIsPlayerHostile`, :33029): self = hostile (no guard);
travelers are hostile only to criminals; citizens are hostile to other-side citizens and to any
criminal.

**Modern mapping:** the classification tree becomes an explicit decision table (attacker-location Ã—
victim-location Ã— victim-PK), unit-tested; rating/penalty constants named; the exp-underflow bug is
a mandatory ledger entry (fix recommended: signed/clamped exp).

---

## 10. misc systems touched by the rules above

* **Combat-mode appearance** gates everything: `m_sAppr2 & 0xF000` must be non-zero to attack
  (:53419) or mine (:36829); weapon type lives in `m_sAppr2` bits 4â€“11.
* **Weapon-skill â†” appearance map** (`_iGetWeaponSkillType`, :37227): 0 fistâ†’5; 1â€“2 short-swordâ†’7;
  3â€“19 long-swordâ†’8 (7 = fencingâ†’9); 20â€“29 axeâ†’10; 30â€“34 hammerâ†’14; 35â€“39 staffâ†’21; â‰¥40 bowâ†’6.
* **Teleport/recall, fight zones, crusade/Heldenian wars, parties, guilds, exchanges, banks,
  quests** are documented by the server-world / networking agents; their combat hooks (war
  contribution, fight-zone damage bonus, locked maps) are described where they intersect above.

---

## quirks and bugs

1. **Stat-respec mapping bug** â€” `bChangeState` (reference/original/HGServer/Game.cpp:24223): `DEF_VIT`
   increments the *Int* counter, `DEF_DEX` increments *Vit*, `DEF_INT` increments *Dex* (Str, Mag,
   Chr are correct). The pools (`HP âˆ’= cStr+3*cVit` etc., :24152) then operate on the misassigned
   counters. Any respec moves the wrong stats.
2. **`bCheckLevelUp` always returns `false`** (:23997), so the "starter gold at level â‰¤ 5 / â‰¤ 20"
   blocks in `CalcExpStock` (:33510â€“33531) are dead code â€” and had they run, they grant
   `100000` gold against comments saying 100/300 (:33517, :33529).
3. **PK exp-loss unsigned underflow** â€” `m_iExp` is `DWORD` (reference/original/HGServer/Client.h:106) but
   `ApplyPKpenalty` (:24899â€“24901) and `ApplyCombatKilledPenalty` (:25250â€“25251) subtract and then
   test `< 0`, which can never be true. A low-exp player who PKs (or dies) can wrap to ~4 billion
   exp; the next `bCheckLevelUp` while-loop then levels them to max. Classic exploited HB bug.
4. **Party exp bonus is integer-divided to zero** â€” `GetExp` :45860:
   `dV1 * (double)(iTotalPartyMembers / DEF_MAXPARTYMEMBERS)` divides ints (members/100) before the
   float cast; the intended +N% party bonus never applies for parties < 100 members.
5. **Dead `else if` in GetExp** (:45820â€“45825): the level â‰¥ 80 branch tests
   `m_iLevel >= 80 && map==aresdend1|elvined1`, and the second branch (exp/4) re-tests the same
   maps â€” unreachable for level < 80 players because the outer `else` only runs when level > 80.
   Effectively only the /10 rule exists.
6. **BerserkWand magic bonus is dead** â€” `iDamage *= (int)1.2` (:28176) casts the constant to `1`
   before multiplying; the advertised +20% magic damage never happens.
7. **`Effect_Damage_Spot` kills NPCs only at `HP < 0`** (:28541) while melee kills at `<= 0`
   (:54447): a spell that leaves an NPC at exactly 0 HP leaves it alive ("zombie" mob) until the
   next hit.
8. **Null-deref-guard inversion** (:53410):
   `if ((m_pMapList[x] == 0) && (m_pMapList[x]->m_bIsHeldenianMap) && â€¦) return 0;` â€” dereferences
   the pointer it just confirmed is null; condition can only crash, never trigger.
9. **`m_pClientList[iClientH]` used before its null check** in `PlayerMagicHandler`
   (:17547 vs :17549) â€” `m_bMagicConfirm = true` is written before validating the handle.
10. **Wrong notify index in `CalcTotalItemEffect`** (:32941): `SendNotifyMsg(0, i, â€¦)` uses loop
    variable `i` (left at `DEF_MAXITEMEQUIPPOS` or stale) instead of `iClientH` when a special
    ability is swapped â€” the wrong client (or none) gets the cooldown notice.
11. **Special-ability/locked-map timers tick 3Ã— too fast** â€” `CheckClientResponseTime` decrements
    `m_iSpecialAbilityTime`, `m_iLockedMapTime`, `m_iDeadPenaltyTime` by 3 per pass (:3933, :3950,
    :3958) but is gated at > 1000 ms (:47052), evidently a leftover from a 3-second cadence. The
    1200 s hero-ability cooldown really lasts ~400 s; the "3 minute" jail (60*3) lasts ~1 minute.
    Meanwhile shut-up/rating decrement by 1 in the same pass (so *those* are full-length).
12. **Poison-blade procs on swing, not on hit** â€” the rare poison attribute is applied in
    `iClientMotion_Attack_Handler` (:10115â€“10138) before any hit roll: whiffed attacks still poison.
13. **December candy condition is always true** â€” `(m_pNpcList[iNpcH]->m_sType == 61 || 55)`
    (:48345): `|| 55` is a constant-true; every mob type qualifies in December. Also, if the month
    test fails, `iItemID` stays 0 and `_bInitItemAttr` fails â†’ silent no-drop for bucket 9.
14. **Boss drop switch fall-through** (`bGetMultipleItemNamesWhenDeleteNpc`, :48088â€“48168): the
    tier `switch (iDice(1,n))` cases have no `break` between the gated assignments, so a roll of 1
    also evaluates cases 2..n â€” actual per-item probabilities differ substantially from the
    apparent table.
15. **Duplicate condition in DK upgrade** (:52228): `(m_sIDnum == 709) || (m_sIDnum == 709)` â€” the
    second comparison was presumably meant for 718/727.
16. **Equip stat-check failure releases the wrong item** (:12662â€“12664): on failing an armor stat
    requirement the server sends `ITEMRELEASED` for the *new* item index but calls
    `ReleaseItemHandler` on `m_sItemEquipmentStatus[cEquipPos]` â€” the *currently equipped* item â€”
    desyncing client and server equip state.
17. **`iGetComboAttackBonus` guard allows out-of-bounds reads** (:37269): combo counts 5â€“6 pass the
    `> 6` guard but the static tables only have indices 0â€“4. In practice the combo counter wraps
    to 1 after 4 (:53984), so it's latent.
18. **Mana is always consumed at `MAGIC_NOEFFECT`** (:20108â€“20124): spells that abort with "no
    effect" (already-buffed target, invalid target, etc.) still charge full mana and train magic
    SSN â€” original behavior players relied on for AFK magic training.
19. **Repair handler trusts the earlier price quote** â€” `ReqRepairItemCofirmHandler` (:31631)
    recomputes the price but never re-validates `cRepairWhom`; categories outside the repairable
    set silently no-op (:31719), and `sPrice` for an *almost-new* item computes
    `price/2 âˆ’ (cur/max)*price/2 â‰ˆ 0` â†’ free repairs at high durability are by-design-ish but the
    short cast (:31675) can go negative for over-max `cur` values (then gold `dwGoldCount âˆ’ sPrice`
    *adds* gold).
20. **Hammer SSN cap inconsistent** â€” item-path caps skill 14 by DexÃ—2 (:25674) but skill-path caps
    it by IntÃ—2 (:25815/:25819 group), so hammer training caps differ by code path.
21. **`bCheckTotalSkillMasteryPoints` down-skill case 3 falls through** (:29914â€“29935): the
    `case 3:` (magic resistance) label has no body and falls into `default`, so MR is drained like
    any other skill despite the comment implying special handling.
22. **`_CheckAttackType` archery demotion order** (:35650â€“35656): for bow super (25) failing
    checks demotes to `*spType = 2` then the arrowless check can set 0, but the final
    `if (wType < 40) *spType = 1` turns a non-bow wielder's bow-super request into a *melee* attack
    instead of rejecting it.
23. **`bCheckClientMoveFrequency` `dwTimeGap >= 0`** (:46998) is always true for DWORD math â€”
    harmless but shows the intended signed comparison was lost; large negative (wrapped) gaps pass.
24. **`Illusion-Movement`/`Mass-Illusion-Movement` configured as type 21** (Magic.cfg:68/:79 â€”
    DAMAGE_AREA_NOSPOT) with damage dice 7d7+20, not as confuse subtype 4: as shipped these "buffs"
    are area damage spells (the confuse subtype-4 code at :19805 is reached only via type-16
    spells). Data/code mismatch in the shipped cfg.
25. **Magic.cfg `Cancellation` gold cost âˆ’200** (Magic.cfg:67) â€” negative costs mean "not for
    sale", so the magic-shop purchase path can never grant it; only item/GM routes.
26. **`iGetLevelExp` is recursive with no memo** (:23889) â€” O(LÂ²) at startup only (table cached),
    fine, but calling it ad hoc (as `bCheckLevelUp` comments show it once did) would be quadratic.
27. **`_PenaltyItemDrop` "re-search" path** (:25295â€“25308) can drop the Zemstone *and* then `goto
    PID_DROP` if no replacement is found â€” double-penalizing relative to the normal path.
28. **`ReqCreateCraftingHandler` semantics of `SkillLimit`** (:36423): the field that means
    "required skill" for potions is reused as *loss-risk percent* for crafting, and `Difficulty`
    is the *success* percent (`1d100 > difficulty` fails) â€” inverted naming vs alchemy. Easy to
    port wrong.
29. **Drop config shipped "always drop"** â€” `Settings.cfg` primary/secondary-drop-rate = 1 turns
    the documented 35%/"standard vs valuable" economy into ~100% drop, ~always-valuable. Decide
    whether the remake oracle is the code defaults or this cfg.
30. **`DEF_CHARPOINTLIMIT = 1000`** (Game.h:92) â€” retail HB capped stats far lower (~200); this is
    a mod balance value baked into every stat check above.

## open questions

* **Which exact lineage is this server?** Version strings/comments mix v1.4â€“v2.24 and "3.51"
  references with private-server mods. Before locking the quirks ledger, diff against a known
  vanilla 2.24b source drop to separate retail rules from mod rules (especially: char-point limit,
  drop rates, enchant system, kill broadcast, Gizon upgrades, hunger level-20 floor).
* **`m_iHitRatio` persistence**: hit ratio is mutated incrementally on skill up/down
  (:25714, :29955) and saved with the character, rather than recomputed; whether it can drift from
  `Î£ skill-derived bonuses` (e.g. after `SetSkillAll` or respec paths that skip the adjustment)
  needs a save-file audit â€” drift would be a hidden stat.
* **`Effect_Damage_Spot_Type2` and `_DamageMove` variants** (:28636, :29081): assumed identical to
  `Effect_Damage_Spot` plus knockback; the Type2 variant's exact differences (it takes an
  attack-origin tile) were not line-audited.
* **`bGetItemNameWhenDeleteNpc`** (:54949): the fixed/boss single-drop table that complements
  `NpcDeadItemGenerator` was not fully extracted (â‰ˆ270 lines of per-NPC item IDs).
* **Slate combination** (`ReqCreateSlateHandler`, :46407) result distribution not traced.
* **NPC offensive stats** (`Npc.cfg` decode at :16444, `_bInitNpcAttr` :16855): hit dice, attack
  dice, exp values per NPC â€” left to the server-world agent; combat formulas above reference the
  fields only.
* **`m_iSpellCount` lifecycle**: incremented per cast (:1197), decremented in the magic-frequency
  check (:46961); whether a legitimate fast-recast sequence can desync it (false "Spell Hack"
  disconnects) needs protocol-level tracing with the client's pre-cast message.
* **`m_cRepDropModifier` sign behavior**: settings clamp it â‰¥ 0 (:5438) but rating may be negative,
  making `T` larger (worse drops for criminals) â€” confirm intended direction against client docs.
* **Exact jail timing**: `m_iLockedMapTime = 60*3` with the âˆ’3/sec decrement (quirk 11) gives ~60 s;
  the comment says 5 minutes; which was live behavior depends on the deployment-era tick rate.
* **`DEF_TESTSERVER` and `DEF_TAIWANLOG` build flags**: which were active in the shipped
  `Files/HGserver.exe` affects SSN rates (Ã—100) and several log paths; binary inspection needed.
* Whether arrows decrementing *before* the hit roll (and on the `bArrowUse == false` primary call
  only) matches the client's local ammo accounting â€” cross-check with the client-core analysis.
