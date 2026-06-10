# server-world — world simulation in the original HGServer

Scope: map loading and server-side tile/terrain attributes, NPC/mob templates and spawning,
mob AI state machine, NPC interaction (shops/banking/quest talk), world events (crusade,
apocalypse, heldenian, raid timers), guild system, day/night and weather, teleports/gates,
fish/crops/minerals/dynamic objects, and economy sinks/sources — all as implemented in
`original/HGServer/` (v2.24b community fork of the 1999 server). All line numbers refer to the
frozen tree under `original/`. Korean comments are translated where load-bearing (many are
mojibake in the files; translations are inferred from context plus readable fragments).

Companion docs: combat formulas / items / magic are in `server-game-logic`; packet shapes in
`networking-protocol`; account flow in `login-account`.

---

## 1. world data model and global limits

The whole world lives in fixed-size pointer arrays inside the `CGame` god object
(original/HGServer/Game.h:869–876):

| array | size | constant | meaning |
|---|---|---|---|
| `m_pClientList` | 2000 | `DEF_MAXCLIENTS` (Game.h:61) | players; index = client handle |
| `m_pNpcList` | 5000 | `DEF_MAXNPCS` (Game.h:63) | live NPC/mob instances; index = NPC handle |
| `m_pMapList` | 100 | `DEF_MAXMAPS` (Game.h:54) | loaded maps; index = map index (`char` everywhere!) |
| `m_pNpcConfigList` | 200 | `DEF_MAXNPCTYPES` (Game.h:56) | NPC templates from `NPC.cfg` |
| `m_pDynamicObjectList` | 60000 | `DEF_MAXDYNAMICOBJECTS` (Game.h:82) | fires, fish bobs, minerals, flags, clouds |
| `m_pDelayEventList` | 60000 | `DEF_MAXDELAYEVENTS` (Game.h:83) | timed events (magic release, meteor phases) |
| `m_pFish` | 200 | `DEF_MAXFISHS` (Game.h:100) | active fish |
| `m_pMineral` | 200 | `DEF_MAXMINERALS` (Game.h:101) | active mineral nodes |
| `m_pGuildTeleportLoc` | 1000 | `DEF_MAXGUILDS` (Game.h:135) | guild teleport/construct caches |

Owner handles on tiles are `short`; tile owner class is `DEF_OWNERTYPE_PLAYER`=1,
`DEF_OWNERTYPE_NPC`=2, `DEF_OWNERTYPE_PLAYER_INDIRECT`=3 (original/HGServer/Map.h:18–20).

**Modern mapping:** replace handle-index arrays with `std::vector` + generation-counted handles
(slot reuse with stale-handle detection) in a `world` module; map index should be a typed id, not
`char` (the original silently breaks past 127 maps — irrelevant at 100, but the `char` type is a
trap).

### 1.1 CTile — the server tile (original/HGServer/Tile.h:17–46)

Per tile: live owner (`m_sOwner`/`m_cOwnerClass`), dead body owner (`m_sDeadOwner`/
`m_cDeadOwnerClass`), an item stack of **12** (`DEF_TILE_PER_ITEMS`, Tile.h:15) plus count,
one dynamic-object binding (`m_wDynamicObjectID`, `m_sDynamicObjectType`,
`m_dwDynamicObjectRegisterTime`), the static attributes decoded from the `.amd`
(`m_bIsMoveAllowed`, `m_bIsTeleport`, `m_bIsWater`, `m_bIsFarm`), a runtime walkability override
`m_bIsTempMoveAllowed` (used by minerals/flags to block tiles), crusade occupation fields
(`m_iOccupyStatus` — *negative = Aresden, positive = Elvine*, magnitude = degree of control;
`m_iOccupyFlagIndex`), and the crusade attribute bitfield `m_iAttribute`.

`m_iAttribute` bits (Tile.h:43, translated comment: "first bit (safety), second bit (own-side
safety), third bit (no attack)"):
- `0x01` — intended "Heldenian winning zone" marker; the only writer is commented out
  (Game.cpp:23571), so never set.
- `0x02` — reserved "own-side safety"; no writer found.
- `0x04` — no-attack zone, set by `_SetupNoAttackArea` from the map's `no-attack-area` rects
  (Map.cpp:752–775). A rect with `top == -10` flags the **entire map**.
- PvP damage is rejected if either attacker's or target's tile has `iGetAttribute(x,y,0x06) != 0`
  (Game.cpp:53853–53854); `__bSetOccupyFlag` refuses to plant a flag on any tile with a nonzero
  attribute (Game.cpp:37441).

### 1.2 tile addressing — the sizeY quirk (critical)

Every tile access in the codebase computes
`pTile = m_pTile + sX + sY * m_sSizeY` — **using `m_sSizeY` as the row stride instead of
`m_sSizeX`** (e.g. Map.cpp:186, 237, 277, and dozens of inline copies in Game.cpp such as
53963, 39936, 55555). This is only correct because every shipped map is square. Non-square maps
would shear the entire world. The remake must use `x + y * sizeX` and ledger this as a
"fix" entry (behavior identical on square maps).

### 1.3 occupancy API (original/HGServer/Map.cpp)

- `SetOwner` / `GetOwner` / `ClearOwner(debugCode, owner, type, x, y)` — `ClearOwner` only clears
  if owner+type match (Map.cpp:328–347); `GetOwner` sanitizes player handles > `DEF_MAXCLIENTS`
  (Map.cpp:241).
- `SetDeadOwner`/`GetDeadOwner`/`ClearDeadOwner` — corpse layer, one per tile.
- `bGetMoveable(x,y)` (Map.cpp:272): false within a **20-tile border** of the map edge, if owned,
  not move-allowed, or temp-blocked. Optionally returns dynamic-object type and item count.
- `bGetIsTeleport` / `bGetIsWater` / `bGetIsFarm` use the asymmetric margins
  `x∈[14, sizeX-16)`, `y∈[12, sizeY-14)` (Map.cpp:319, 630, 669) — quirky but consistent with the
  client's view rectangle.
- `bCheckFlySpaceAvailable(short sX, char sY, ...)` (Map.cpp:193) — **Y parameter is `char`**;
  any arrow/fly check beyond y=127 truncates. Used for projectile pass-through checks.
- Item stack: `bSetItem` pushes to slot 0, shifting; if slot 11 is occupied that oldest item is
  `delete`d (lost forever) (Map.cpp:360–380). `pGetItem` pops slot 0 and reports the new top
  (id/color/attr) for client updates (Map.cpp:383–413).
- naming values: 1000 per-map name slots (`m_bNamingValueUsingStatus[1000]`,
  `iGetEmptyNamingValue` Map.cpp:607) used to mint unique internal NPC names.

**Modern mapping:** keep a single `Tile` struct-of-arrays in `server/world`; the 20-tile movement
border and the 14/16/12/14 query margins are gameplay-visible (mobs never reach the rim) and must
be preserved as named constants (`kMapEdgeMoveMargin = 20`, etc.).

---

## 2. map loading

### 2.1 registration

`bReadProgramConfigFile` (Game.cpp:4973) parses `GServer.cfg`-style files (token separators
`"= \t\n"` via `CStrTok`, like every config parser in this codebase); each
`game-server-map = <name>` line registers a map. `_bRegisterMap` (Game.cpp:50209) rejects
duplicates, allocates `CMap`, calls `CMap::bInit(name)`, and caches special indices:
`middleland`, `aresden`, `elvine`, `BtField`, `GodH` (Game.cpp:50235–50248). Maps hosted by this
HG instance are listed in `original/Files/GMaps.cfg`.

After the window-level "start game" signal, `OnStartGameSignal` (Game.cpp:47406) runs
`_bReadMapInfoFiles(i)` for every registered map, then reads `GameConfigs\Crusade.cfg`,
links strike points (`_LinkStrikePointMapIndex`), reads `GameConfigs\Schedule.cfg`, and the three
event GUID files in `GameData\` (`CrusadeGUID.txt`, `ApocalypseGUID.txt`, `HeldenianGUID.txt`).

### 2.2 server `.amd` binary (CMap::_bDecodeMapDataFileContents, Map.cpp:455–557)

File `mapdata\<name>.amd`:

1. **256-byte text header** — NULs are replaced with spaces, then tokenized; recognized keys:
   `MAPSIZEX`, `MAPSIZEY`, `TILESIZE` (= per-tile record size in bytes, `m_sTileDataSize`).
2. **Tile records**, row-major with `y` outer / `x` inner, each `m_sTileDataSize` bytes. The
   server decodes only:
   - byte at offset **8**: `0x80` set → blocked (`m_bIsMoveAllowed=false`); `0x40` → teleport
     tile; `0x20` → farm tile (Map.cpp:526–541).
   - `short` at offset **0** (the ground sprite id): value **19** → water tile (Map.cpp:543–548).
   Everything else (object sprites, etc.) is client-only data.

Note the tiles are *stored* into the array with the same transposed `ix + iy*m_sSizeY`
addressing (Map.cpp:525), so reads and writes agree — the transposition cancels on square maps.

**Modern mapping:** the asset compiler should convert `.amd` into a compact server terrain blob
(bitfields: blocked/teleport/farm/water) keyed by the documented offsets; keep ground-id 19 ⇒
water as data-driven (list of water tile ids), not hardcoded.

### 2.3 per-map `.txt` config (`__bReadMapInfo`, Game.cpp:21925–23813)

File `mapdata\<name>.txt`, free-form tokens, `[END-MAP-INFO]` terminates parsing. Two hardcoded
name prefixes are applied before parsing: name starts with `"fightzone"` → `m_bIsFightZone`;
`"icebound"` → `m_bIsSnowEnabled` (Game.cpp:21952–21956). Full directive set (keyword →
arguments in order):

| directive | arguments | target / notes |
|---|---|---|
| `teleport-loc` | srcX srcY destMapName destX destY dir | up to `DEF_MAXTELEPORTLOC`=200 (Map.h:25); allocated on keyword (Game.cpp:23621) |
| `waypoint` | index x y | shared waypoint pool, 200 slots; duplicate index = fatal parse error (Game.cpp:22083) |
| `npc` | npcName moveType wp0…wp9 namePrefix | spawns a fixed NPC at load: internal name = `<prefix><'A'+mapIndex><namingValue>` (Game.cpp:22156–2171) |
| `random-mob-generator` | enabled(0/1) level | level selects the hardcoded spawn table (see §4.2) |
| `maximum-object` | N | generator population cap; random gen targets `N-30` alive (Game.cpp:25893) |
| `npc-avoidrect` | index left top right bottom | 50 rects random spawns must avoid |
| `spot-mob-generator` | index type … | type 1: `l t r b mobType maxMobs`; type 2: `wp0…wp9 mobType maxMobs` (Game.cpp:22297–22446) |
| `map-location` | locationName | 10-char "nation" tag (aresden/elvine/…) — drives citizenship, shops, recall |
| `initial-point` | index x y | up to 20 spawn-in points |
| `no-attack-area` | index l t r b | `top == -10` ⇒ whole map; baked into tile attr `0x04` |
| `fixed-dayornight-mode` | 0/1 | always-day map; also forces snow off (Game.cpp:22574–22577) |
| `fish-point` / `max-fish` | index x y / N | fishing spawn points and cap |
| `type` | 0/1 | `DEF_MAPTYPE_NORMAL` / `DEF_MAPTYPE_NOPENALTY_NOREWARD` (Map.h:46–47): type 1 maps grant no exp/loot on NPC death (Game.cpp:11046) |
| `level-limit` / `upper-level-limit` | N | level gates for entering |
| `mineral-generator` | enabled level / `mineral-point` index x y / `max-mineral` N | mining |
| `strategic-point` | index side value x y | crusade scoring points (§7.2) |
| `energy-sphere-creation-point` | index type x y | §7.5 |
| `energy-sphere-goal-point` | index result aresdenX aresdenY elvineX elvineY | §7.5 |
| `strike-point` | index dX dY HP effX0 effY0 … effX4 effY4 relatedMapName | meteor targets; **1-based indices in shipped data** (elvine.txt uses 1–4) matching the 1-based scan in `MeteorStrikeHandler` (Game.cpp:47737) |
| `item-event` | index itemName amount totalNum month day | date-gated bonus drops |
| `energy-sphere-auto-creation` | *(flag)* | sets `m_bIsEnergySphereAutoCreation` |
| `mobevent-amount` | N | **broken** — see quirks §Q5 |
| `ApocalypseMobGenType` | N | apocalypse wave type |
| `ApocalypseBossMob` | npcID x1 y1 x2 y2 | boss spawn rect |
| `DynamicGateType` | N | apocalypse gate kind |
| `DynamicGateCoord` | x1 y1 x2 y2 destMap tgtX tgtY | gate source rect → destination |
| `RecallImpossible` / `ApocalypseMap` / `CitizenLimit` / `HeldenianMap` | 0/1 | boolean map flags |
| `HeldenianTower` | typeID side x y | **Y never stored** — see quirks §Q7 |
| `HeldenianModeMap` | N | heldenian mode this map belongs to |
| `HeldenianWinningZone` | x y | dead config: tile attribute write commented out (Game.cpp:23571) |
| `HeldenianGateDoor` | dir x y | castle door spawn list |

Every numeric token is validated with `_bGetIsStringIsNumber`; any failure aborts the whole map
load with a "CRITICAL ERROR" log line. On success it logs counts and calls
`_SetupNoAttackArea()` (Game.cpp:23805–23809).

**Modern mapping:** convert these to JSON via the asset compiler (one schema; keep keyword names
as snake-case keys), with the compiler enforcing the duplicate-index and range rules the original
treats as fatal.

---

## 3. NPC templates (`NPC.cfg`)

`_bDecodeNpcConfigFileContents` (Game.cpp:16444–16853) reads `GameConfigs\NPC.cfg`. Each `Npc =`
record is **27 ordered values** (parser states 1–27):

```
name type hitDice defenseRatio hitRatio minBravery
expDiceMin expDiceMax goldDiceMin goldDiceMax
attackDiceThrow attackDiceRange size side actionLimit actionTime(ms)
resistMagic magicLevel dayOfWeekLimit chatMsgPresence targetSearchRange
regenTime(ms) attribute absorbDamage maxMana magicHitRatio attackRange
```

The shipped `original/Files/GameConfigs/NPC.cfg` header advertises a 28th column `AreaSize`;
the parser stops at `attackRange`, and the extra numeric token is silently ignored by the
keyword scanner (it matches nothing). Field semantics (from usage):

- `type` — the wire-visible monster class (Slime=10 … Abaddon=81, gate=91); also keys all the
  hardcoded per-type logic.
- `actionLimit` (Npc.h:79, behavior-derived): 0 = normal mob; 1 = moves, never attacks;
  2 = stands, never attacks (shopkeepers); 3 = Dummy (punching bag); 4 = "moving dummy"
  (Energy-Sphere); 5 = structure/building (stationary, attacks only when fully built:
  guard towers, crops, manastone). Crops have `side=10, actionLimit=5, actionTime=60000`.
- `side` — 0 neutral NPC, 1 Aresden, 2 Elvine, 10 monster.
- `dayOfWeekLimit` — if `< 10`, the NPC only spawns when `wDayOfWeek` equals it
  (Game.cpp:8684–8690); 10 = always.
- `attribute` — elemental attribute 1 earth / 2 air(sky) / 3 fire / 4 water (Npc.h:131).
- `absorbDamage` — positive = absorbs magic damage %, negative = absorbs physical damage %.

`_bInitNpcAttr` (Game.cpp:16855–17023) instantiates a template:

- **HP**: `hitDice <= 5` → `iDice(hitDice,4) + hitDice`; else `hitDice*4 + hitDice +
  iDice(1,hitDice)` (i.e. 5×HD … 6×HD) (16875–16877); min 1.
- **Exp**: `iDice(1, expDiceMax - expDiceMin) + expDiceMin` (16888) — note this yields
  (min+1 … max), and a *reversed* min/max pair in data underflows the DWORD range (see quirks
  §Q15; shipped `Demon` and `Claw-Turtle` rows have max < min).
- **Attack strategy**: war units (class 43–47) always `DEF_ATTACKAI_NORMAL`; everything else
  `iDice(1,10)` where only 2 (`EXCHANGEATTACK` hit-and-run) and 3 (`TWOBYONEATTACK`) change
  behavior (16909–16921; constants Game.h:96–98).
- **AI level** `iDice(1,3)` (16923) — level ≥2 mobs avoid casting into Greater Protect.
- `m_iBuildCount = minBravery` (16928) — construction kits & crop growth stage counter.
- Special ability (SA) exp bonuses: SA1 +25%, SA2 +30%, SA3/4 ±absorb% (absorb roll
  `20 + iDice(1,60)`, clamped ±90; conflicting absorb direction cancels the SA), SA5 +15%,
  SA6/7 +20%, SA8 +25% (16931–17002). SA ids: 1 sees invisible, 2 breaks magic protection,
  3 absorbs physical, 4 absorbs magical, 5 poisonous, 6 extremely poisonous, 7 explosive,
  8 hi-explosive (Npc.h:139–151).
- `m_iNoDieRemainExp = exp - exp/3` (17006) — exp banked for the "didn't die" case.
- `m_iStatus` packing: SA in bits 8–11, class in bits 0–3 (17009–17016).

`iDice(throw, range)` (Game.cpp:17032–17043) = Σ<sub>throw</sub>(`rand()%range + 1`); returns 0
when `range <= 0` (as a DWORD compare, so *negative* ranges are treated as huge, not zero — see
quirks).

**Modern mapping:** templates become `assets/npcs.json` compiled from `NPC.cfg`; preserve the
exact dice formulas in `shared/game` (they are wire-visible through HP/exp behavior).

---

## 4. spawning

### 4.1 `bCreateNewNpc` (Game.cpp:8649–8958)

Single entry point for all NPC creation (map load, generators, summons, crusade kits, crops,
energy spheres, heldenian towers). Signature carries: template name, internal 5-char name, map
name, `sClass` (war-unit class / appearance variant), SA, move type, in/out coords, waypoint
list, area rect, spot-generator index, side override, hide-gen flag, summoned/berserk/master
flags, guild GUID. Flow:

1. Resolve map; find a free NPC slot (linear from 1); `_bInitNpcAttr`; enforce
   `dayOfWeekLimit`.
2. Placement by move type:
   - `GUARD`(6)/`RANDOM`(5): given coords, else up to 30 tries of
     `x = rand()%(sizeX-50)+15, y = rand()%(sizeY-50)+15` rejecting `npc-avoidrect`s
     (8700–8724);
   - `RANDOMAREA`(4): uniform in rect; `RANDOMWAYPOINT`(2): a random one of the 10 listed
     waypoints (8735–8739, note it rolls **two different dice** for x and y — x of one waypoint,
     y of another! see quirks §Q9);
   - default (`STOP`/`SEQWAYPOINT`/`FOLLOW`): given coords or waypoint[0].
3. `bGetEmptyPosition` (10248): spiral search of 25 offsets (table `_tmp_cEmptyPosX/Y`,
   10245–10246) for a moveable, non-teleport tile; on failure falls back to the map initial
   point *and returns false* (creation aborted).
4. `bHideGenMode`: abort if any player within Chebyshev radius 7 (`_iGetPlayerNumberOnSpot`).
5. Initial behavior: actionLimit 2/3/5 → `STOP` with random facing (shopkeeper types
   15/19/20/24/25/26 face only 4–6 i.e. south-ish, 8838–8850); else `MOVE`, facing 5 (south).
6. Appearance `m_sAppr2`: humanoid guard types 1–6 get `0xF000 | (rand()%13)<<4 | rand()%9`
   (random weapon/shield); crusade kit types 36–39 get 3 (build stage); crop type 64 gets 1
   ("bud"; 2 = grown, 3 = large) (8863–8903).
7. Timers: `m_dwTime = now + rand()%10000` (desyncs mob ticks), `m_dwActionTime += rand()%300`.
8. `m_cBravery = minBravery + rand()%3` (8926); summons stamp `m_dwSummonedTime`;
   `bFirmBerserk` pre-lights the berserk magic effect and status bit `0x20` (8916–8921).
9. `SetOwner`, `m_iTotalActiveObject++`, `m_iTotalAliveObject++`; crusade structures
   (types 36/37/38/39/42) registered in the map's structure list; crop adds to
   `m_iTotalAgriculture` (8939–8951); broadcast `MSGID_EVENT_LOG/CONFIRM`.

Internal names: generators use `'_' + char('A'+mapIndex) + <namingValue>`; map-file NPCs use the
configured prefix character instead of `'_'` (Game.cpp:22162–22165, 25902–25905).

### 4.2 random mob generator (`MobGenerator`, Game.cpp:25873–26916, every 600 ms)

Per map with `random-mob-generator = 1` and `aliveCount < maximumObject - 30`:

- During crusade, middleland generation is skipped — via `break`, which **also stops generation
  for every map after middleland in the array** (25897; quirks §Q10).
- Rolls `iDice(1,100)` against the per-`m_cRandomMobGeneratorLevel` table (levels 1–21,
  25911–26485). Example level 1 (town fields): 1–19 Slime, 20–39 Giant-Ant, 40–84 Rabbit,
  85–94 Cat, 95–100 Orc. Level 14 (icebound): 1–29 Dark-Elf, 30–49 Ice-Golem, 50–69 Beholder
  (berserked pack of 3–4), 70–89 DireBoar, 90–100 Frost. Level 21 (bisle-style): 1–93 berserk
  Unicorn, then 1% each Wyvern / Fire-Wyvern / MasterMage-Orc / Hellclaw / Tigerworm, 99–100
  Abaddon. Each table sets `iMapLevel` (feeds berserk chance: levels 9/10/13-…, 1/3 berserk).
- The result index maps to a name + special-ability profile (`iProbSA`% chance of
  `_cGetSpecialAbility(iKindSA)`) at 26549–26612 (61 entries incl. crusade "YB-/YW-/YY-/XB-/XW-/
  XY-" event mobs and an `iNpcID` used only for client spawn-event banners).
- A **master** mob is spawned (`bIsMaster=true`), then `iTotalMob` slaves
  (per-type dice at 26627–26681, e.g. Slime `iDice(1,5)-1`, boss types 1) that
  `bSetNpcFollowMode` onto the master (26766–26787). If >2 slaves: common types have a 1/5
  chance to spawn **none** instead; rare types (33+) spawn the pack only 1/5 of the time
  (26685–26741).
- **Special events** (`m_bIsSpecialEventTime`, §7.1): type 1 redirects the spawn to the
  map's busiest player sector (`m_iMaxPx*20+10`) and during crusade replaces the mob with the
  crusade raider sets (Aresden map gets `YB/YW/YY/XB/XW/XY-Elvine` raiders and vice versa,
  26494–26524); forces `iTotalMob = 12` for non-boss types and broadcasts
  `DEF_NOTIFY_SPAWNEVENT` to everyone (26743–26752). Type 2 spawns Demon (1/30 Skeleton-area
  rule) or Unicorn near towns (26527–26543).
- **Spot generators** (per map, indices 1–99): each pass, each defined spot has a 1/3 chance to
  spawn one mob if `iCurMobs < iMaxMobs` (26790–26913). Mob type ids map to template names at
  26798–26858 (ids are NPC *types*, e.g. 10=Slime, 53=Beholder, 81=Abaddon …). Type-1 spots use
  `RANDOMAREA` in the rect, type-2 use `RANDOMWAYPOINT`. `iCurMobs` decremented in `DeleteNpc`
  (27022–27023).

### 4.3 death, corpse, regen, delete

- `NpcKilledHandler` (Game.cpp:11009–11268): marks killed, clears as target
  (`RemoveFromTarget`), releases followers, broadcasts `DEF_OBJECTDYING` with the killing
  weapon (extracted from attacker `m_sAppr2 & 0x0FF0 >> 4`), swaps tile owner → dead owner,
  behavior=DEAD. On reward maps: loot (`NpcDeadItemGenerator`), exp = `m_iExp/3` (+ banked
  `m_iNoDieRemainExp`), +`m_iAddExp`% item bonus, **exp/3 again during crusade if >10**
  (11071–11073); Abaddon (type 81) death is broadcast server-wide (11063–11069); quest
  monster-hunt counters; per-type kill counters that level (threshold doubles each level,
  11097–11108); crusade construction/war-contribution awards by structure type (50/100 for war
  units 1–6, 700/4000 for towers 36–37, 500/2000 for 38/39, 1500/5000 ESG 40, 5000/10000 GMG 41,
  …, 11129–11149); friendly-fire kills cost `2×` contribution (11171–11181). Explosive SA 7/8
  cast magic 30 / 61 centered on the corpse (11222–11231). Heldenian tower bookkeeping is here
  and badly bugged (§Q6).
- `NpcBehavior_Dead` (54933): corpse persists `m_dwRegenTime` ms (from NPC.cfg, e.g. 5000 for
  small mobs, 60000 for bosses) then `DeleteNpc`.
- `DeleteNpc` (26991–27360): broadcasts despawn, frees naming value, `m_iTotalActiveObject--`,
  decrements spot counter, removes crusade structure / crop tallies, cancels delay events; for
  natural (non-summon) corpses rolls **alchemy ingredient drops** per type (e.g. Slime 1/25
  SlimeJelly id 220; Cyclops d6 over five parts with 1/22–1/40 sub-rolls, 27054–27110) or
  defers to `bGetItemNameWhenDeleteNpc`.
- `bGetItemNameWhenDeleteNpc` (54949–55305): Hellclaw and Tigerworm have bespoke 20000/10000
  point loot ladders (e.g. Hellclaw: 25% MagicNecklace(MS10) … 1/20000 RingofGrandMage);
  everything else: gate `iDice(1,45)==13`, then a per-type `iDice(1,N)!=11` rejection
  (Skeleton N=465 … Stalker N=80), then ring/necklace tables per tier.

### 4.4 monster loot & gold (`NpcDeadItemGenerator`, Game.cpp:48238–49033)

Skips: killer not a player, summoned/unsummoned NPC, and types 21 Guard / 34 Dummy / 64 Crop.
Then:

1. Gate A: `iDice(1,10000) >= m_iPrimaryDropRate` (config `primary-drop-rate`, shipped value 1 →
   ~always; code comment says stock value was 6500 → 35% drop chance).
2. 60%: **gold** (item 90), `count = iDice(1, goldMax-goldMin) + goldMin`, plus the killer's
   `m_iAddGold`% item bonus (48266–48283).
3. else: reputation-weighted item gate: `threshold = m_iSecondaryDropRate -
   clamp(rating × rep-drop-modifier, ±1000)`; `iDice(1,10000) <= threshold` → **standard
   consumable table** over `iDice(1,12000)`: 1–3000 GreenPotion, –4000 RedPotion, –5500
   BluePotion, –7000 BigGreen, –8500 BigRed, –9200 BigBlue, –9800 candy/PGP sub-table, –10000
   rare sub-table (1/10 each: SuperPowerGreenPotion, ZemstoneOfSacrifice, XelimaStone,
   MerienStone, GreenPotion, 4 AncientTablets, 1/5-each magic balls), 10001–12000 December-only
   candy (48295–48353).
4. otherwise **valuable drop**: map type → `iGenLevel` 1–10 (48364–48436; returns silently if
   the type has no tier), then 60% weapon (80% melee table per tier, 20% wand
   MagicWand ids 258/257/256 by tier, nothing for tiers 9–10), 40% armor/shield/helm tables per
   tier (48442–48700+). Drop position/color/rare-attribute handling continues to the end of the
   function (not fully transcribed here; the tables above are the world-relevant part).

**Modern mapping:** all spawn/loot tables → data files; the *structure* (gate A/B, rep
weighting, tier tables) goes in `server/world/loot` with the exact dice.

---

## 5. mob AI state machine

Behaviors (Npc.h:26–30): `STOP`=0, `MOVE`=1, `ATTACK`=2, `FLEE`=3, `DEAD`=4.
Move types (Npc.h:18–24): `STOP`=0, `SEQWAYPOINT`=1, `RANDOMWAYPOINT`=2, `FOLLOW`=3,
`RANDOMAREA`=4, `RANDOM`=5, `GUARD`=6.

Direction codes 1–8 = N, NE, E, SE, S, SW, W, NW with vectors
`_tmp_cMoveDirX[9] = {0,0,1,1,1,0,-1,-1,-1}`, `_tmp_cMoveDirY[9] = {0,-1,-1,0,1,1,1,0,-1}`
(Map.cpp:191–192; Game.cpp uses identical `_tmp_cTmpDirX/Y`).

### 5.1 the tick (`NpcProcess`, Game.cpp:8960–9053, every ~OnTimer pass)

For each NPC, the effective action interval is `m_dwActionTime` (NPC.cfg, ms) — but while in
`ATTACK`, a 1d7 roll subtracts {0,100,200,300,400,600,700} ms, floored at 600 (8971–8980;
underflow quirk §Q11). Ice status multiplies the interval ×1.5 (8985–8986). When due:

- **MP regen** (casters, every `DEF_MPUPTIME` 20 s): `+iDice(1, maxMana/5)` (8992–9001).
- **HP regen** (every `DEF_HPUPTIME` 15 s, not while killed, not summoned): toward a rolled cap
  `iDice(hitDice,8) + hitDice`, step `+iDice(1,hitDice)` (9005–9016).
- Behavior dispatch; afterwards summoned NPCs expire: type 29 after 90 s, all others after
  `DEF_SUMMONTIME` 300 s → `NpcKilledHandler(0,0,i,0)` (9038–9050).

### 5.2 MOVE (Game.cpp:10271–10404)

Blocked by Hold-Object magic, summon "Hold" control mode, kill flag. ActionLimit 2/3/5 →
demote to STOP. Increments the map sector monster-activity tally (`x/20`,`y/20` sectors).
Every 6th turn it checks progress: if it moved ≤2 tiles since the last checkpoint, pick a new
waypoint destination (`CalcNextWayPointDestination`) — the anti-stuck rule (10301–10314).

`TargetSearch` every turn; on hit: if `actionTime < 1000` (fast mobs) only a 1/3 roll engages,
else always → `ATTACK` (10316–10334). Master mobs idle 1/3 of turns (10336). `FOLLOW` movement
only steps when Chebyshev distance to owner ≥ 3 (10364–10382); owner despawn demotes to
`RANDOM`. Otherwise step one tile toward `(m_dX,m_dY)` via `cGetNextMoveDir`; if boxed in
(dir 0), 1/10 chance to re-roll the destination (10390–10391).

`CalcNextWayPointDestination` (26918–26989): SEQWAYPOINT cycles 1..total-1 (waypoint 0 is never
revisited); RANDOMWAYPOINT picks `rand()%(total-1)+1` (**div-by-zero if only one waypoint**,
§Q12); RANDOMAREA re-rolls in rect; RANDOM re-rolls map-wide with avoid-rects (30 tries);
GUARD never changes its post.

### 5.3 target acquisition (`TargetSearch`, Game.cpp:10406–10502)

Scans the `(2r+1)²` square (`r = m_cTargetSearchRange`), keeping the **nearest** (Chebyshev)
valid target, initial best distance 100. Rules:

- Cleans stale tile owners; **skips admin players** (10438).
- Self-match executes `break` — aborting the inner column instead of `continue` (§Q13).
- Guard type 21 ignores NPC targets that have a player within radius 2 (lets players tag mobs
  near guards, 10459–10464).
- Side logic (10469–10482): "civil" NPCs (`side < 10`): neutral players (side 0) only targeted
  if `PKCount > 0` (criminals); same-side non-criminals skipped; a side-0 NPC never targets
  sided characters. Monsters (`side >= 10`): never target side-0 *NPCs* (other monsters'
  pets/neutrals), never target same side.
- Invisible targets skipped unless NPC SA = 1 (10484).

### 5.4 ATTACK (Game.cpp:10504–10967)

ActionLimit 1–4 → no attacking; 5 attacks only when `m_iBuildCount == 0` (built structures).
After 20 attack turns → back to MOVE unless `m_bIsPermAttackMode` (10537–10545). Flees when
`iGetDangerValue > m_cBravery`, or when `HP ≤ 2` and `iDice(1,bravery) ≤ 3` (10572–10588).

- **Adjacent (Chebyshev ≤1)**: face target; structures: type 89 & 37 (cannon tower) cast magic
  61 with `m_iMagicHitRatio = 1000`; 87 & 36 (arrow tower) ranged attack type 2; everything else
  melee `iCalculateAttackEffect(..., attackMode 1)` (10590–10624). Attack strategies:
  `EXCHANGEATTACK` → FLEE after every swing, `TWOBYONEATTACK` → FLEE after 2 (10627–10641).
- **Caster branch** (not adjacent, `magicLevel > 0`, 1/2 chance, target within 9×7): picks the
  best affordable spell per magic level from `m_pMagicConfigList` indexes — L1:0; L2:10→0;
  L3:20→10; L4:30→37→20→10; L5:43→…; L6:51→…; L7 (Barlog/Fire-Wyvern/GHK/…):
  1/5-gated 70 → 61 → 60 → 51 → 43; L8 (Unicorn/Centaurus): 1/3-gated 35(hold) → 60 → 51 → 43;
  L9 Tigerworm: 1/3-gated 74 Lightning-Strike; L10/11 (Frost/Nizie/Ice-Golem) none; L12 Wyvern:
  1/3 91 Blizzard else 63 Mass-Chill-Wind; L13 Abaddon: 1/3 96 Earth-Shock-Wave else 81 Meteor
  Strike (10648–10760). AI level ≥2: if the target has Greater Protect
  (`PROTECT == 2`), chase instead of casting (or drop target if out of `m_iAttackRange`); never
  re-hold a held target with 35 (10764–10790). Casting sets `m_dwTime = now + 2000` (cast
  recovery, 10794). Negative `magicLevel` = healer: casts 43/37/0 **on its target's tile**
  (10799–10815).
- **Ranged branch** (`attackRange > 1`, in range): Catapult 51 / towers cast 61; Dark-Elf 54
  shoots (type 2); Frost 63 / Nizie 79 roll an ice proc (magic 57 1/3 + 5-second freeze on
  failed ice resist) **and fall through into** Beholder 53's identical ice proc, then both do
  attack type 20 ("critical") like the default (10852–10924; fall-through bug §Q14).
- **Chase** (10946–10965): only `actionLimit == 0` NPCs chase; one step via `cGetNextMoveDir`.

### 5.5 FLEE (Game.cpp:11309–11382)

Exchange-strategy mobs return to ATTACK after 2 turns. Others call `NpcRequestAssistance` with
1/2 chance per turn (17×17 scan for an idle same-side NPC to adopt the attacker as target,
35168–35196). After 10 turns: back to MOVE and emergency self-heal if `HP ≤ 3`
(`+iDice(1,hitDice)`). Flee vector = mirror of the target through self
(`dX = sX - (tX - sX)`), pathed with the same `cGetNextMoveDir`.

### 5.6 STOP (Game.cpp:27559–27627)

For structures (actionLimit 5): Mana Collector 38 and Detector 39 act every 3rd turn
(`_bNpcBehavior_ManaCollector` / `_bNpcBehavior_Detector` with an attack-motion broadcast as
the visual); Grand Magic Generator 41 every 3rd turn; ManaStone 42 sets `m_iV1 = 5`
(regenerating 5 mana stock, clamped at 5, 27604–27608); other actionLimit-5 types target-search
and ATTACK when something is in range. Non-structure STOP NPCs never leave STOP by themselves
(`sTarget` initialized 0 and only the actionLimit-5 default case searches).

### 5.7 pathing (`cGetNextMoveDir`, Game.cpp:10204–10242)

One-step greedy: `m_Misc.GetPoint` advances along the straight line to the destination (the
shared line-walk in Misc.cpp), `m_Misc.cGetNextMoveDir` converts to a direction code, then up to
8 rotations clockwise (`m_cTurn == 0`) or counter-clockwise (`m_cTurn == 1`) find the first
moveable tile. `m_cTurn` is rolled at spawn (`rand()%2`, 8861) — half the mobs slide left, half
right around obstacles. No A*; mobs cannot solve concave pockets (mitigated by the
2-tiles-in-6-turns destination re-roll).

`iGetDangerValue` (11270–11307): 5×5 around the *target* position; +1 per enemy-side owner,
−1 per friendly, +1 per fire dynamic object (`sDOType == 1`).

**Modern mapping:** port behavior-for-behavior into a `server/world/npc_ai` module (enum state
machine). Every probability above is gameplay-visible; keep the dice identical. Document the
fall-through and break bugs in the quirks ledger; fixing them changes Frost/Nizie DPS and
TargetSearch fairness.

---

## 6. NPC interaction

### 6.1 talk/quests (`NpcTalkHandler`, Game.cpp:37103–37155)

Only `iWho == 4` (Cityhall) and `iWho == 21` (Guard) produce quests
(`_iTalkToNpcResult_Cityhall` 38924, `_iTalkToNpcResult_Guard` 39017); the GuildHall/GShop/
BSmith/WHouse/WTower variants exist but are stubs returning fixed talk pages (39670–39694).
Cityhall flow: if a quest is active and completed, grant reward — item (`rewardType > 0`,
checked against inventory space), `-1` flat exp, `-2` exp = `iDice(1,10*level) × amount` —
plus `m_iContribution` from the quest config; PK characters are refused (`-3`), non-citizens
`-2`-coded refusal; otherwise `__iSearchForQuest` picks a new quest from `Quest.cfg`
(38930–39013). Negative return codes map to canned talk pages (`abs(code)+100`, 37146–37153).

### 6.2 shops (buy) — `RequestPurchaseItemHandler` (Game.cpp:13467–13700)

- Citizens may only buy inside their own nation's shops: location prefix `are`/`elv` must match
  the current map's `m_cLocationName` (aresden/arefarm, elvine/elvfarm) (13484–13500); neutrals
  buy anywhere.
- `"10Arrows"`/`"100Arrows"` map to Arrow ×10/×100 (13511–13518).
- `cost = wPrice × count`; **charisma discount** `= (CHR − 10) / 4` percent, capped at
  `cost/2 − 1` (13544–13557).
- On success the price is added to the buyer's nation treasury:
  `m_stCityStatus[side].iFunds += price` (13656) — the economy *sink* is also the war chest.
- The deducted price passes through a **WORD** (`wTempPrice`, 13642–13651), truncating any
  price > 65535 (§Q16).

### 6.3 sell — `ReqSellItemHandler` / `ReqSellItemConfirmHandler` (Game.cpp:31045–31550)

Two-step (quote then confirm), both recompute the price:

- Categories 11–50 ("shop goods"): `price = wPrice/2 × count`.
- Categories 1–10 (weapons): `price = (curLife/maxLife) × 0.5 × wPrice` per item — i.e. a
  full-endurance weapon sells for half price, decaying linearly; items at 0 endurance can't be
  sold (31104, 31269).
- **Rare-attribute premiums**: main attribute (attr bits 20–23, value bits 16–19) multiplier
  table `{light=2, strong=2, agile=3, critical=4, sharp=5, poisoning=6, righteous=15,
  ancient=20}` and percent table `{10,20,30,35,40,50,100,200,300,400,500,700,900}` by value
  1–13; sub attribute (bits 12–15 / 8–11) multipliers `{1,12→2; 2..7→4; 8..11→6}` with the same
  percent table. Final: `price += (add1 − add1/3) + (add2 − add2/3)` — i.e. premiums weighted
  to 2/3 ("77% level" per the comment) (31123–31206, duplicated 31288–31375).
- Neutral characters get **half** the computed price (31089, 31209); clamp to `[1, 1,000,000]`.
- Selling requires carrying capacity for the gold (gold weighs `weight/20` per
  `iGetItemWeight`, item id 90, Game.cpp:42653–42665).
- The confirm path truncates the base depreciation through a `(short)` cast (31282) — §Q17.

### 6.4 repair — `ReqRepairItemHandler` / `ReqRepairItemCofirmHandler` (Game.cpp:31552–31723)

Weapons (cat 1–10) only at the blacksmith (`cRepairWhom == 24`); clothes/boots/tools
(cat 11–12, 43–50) only at the shop (`15`). Price:
`wPrice/2 − (curLife/maxLife) × 0.5 × wPrice` — a fully broken item costs half its price, a
nearly-new one almost nothing (31576–31594). Confirm restores `curLifeSpan = maxLifeSpan`,
deducts gold, and adds the fee to the nation treasury (31707–31716). The gold check casts the
(possibly negative) `short sPrice` to DWORD (31681) — §Q18.

### 6.5 banking

- Deposit: `bSetItemToBankItem(iClientH, sItemIndex)` (24763) moves the item pointer into
  `m_pItemInBankList` (200 slots, `DEF_MAXBANKITEMS`, Client.h:32) and notifies with the full
  item record. **The warehouse-presence check is commented out** ("wh remove", 24569–24570,
  24777–24778) — the server accepts banking packets from anywhere (client-side restriction
  only; §Q19).
- Withdraw: `RequestRetrieveItemHandler` (24557): weight-checked
  (`iGetItemWeight × count`), merges stackables (consume/arrow) into existing inventory stacks,
  compacts the bank list after every removal (single-pass bubble, 24638–24644 — leaves gaps if
  more than one hole; §Q20), re-resolves the arrow quiver index.
- `bPlayerItemToBank`/`bBankItemToPlayer` (21855/21895) are the raw move helpers (login-time
  and admin paths); deposit auto-unequips first.
- Banking is free; gold can be banked as an item stack. No interest, no fees.

### 6.6 citizenship (`RequestCivilRightHandler`, Game.cpp:24499–24553)

Granted if current `m_cLocation == "NONE"` and level ≥ 5; sets `m_cLocation` to the map's
location name and `m_cSide` 1/2 by `are`/`elv` prefix. This is the gate for shops, recall
destination, guild creation and crusade participation.

---

## 7. world events

### 7.1 scheduler & special events

`OnTimer` cadence (Game.cpp:47040–47183):

| period | work |
|---|---|
| every pass | `GameProcess()` = `NpcProcess` + `MsgProcess` + `ForceRecallProcess` + `DelayEventProcess`(empty stub, 17121) |
| 1000 ms | client timeouts, `CheckDayOrNightMode`, window repaint; `DelayEventProcessor`; `SyncMiddlelandMapInfo`, `CheckDynamicObjectList`, `DynamicObjectEffectProcessor`, `NoticeHandler`, `SpecialEventHandler`, `EnergySphereProcessor` |
| 600 ms | `MobGenerator` |
| 5000 ms | `FishProcessor`, `FishGenerator`, `SendCollectedMana`, `CrusadeWarStarter`, `ApocalypseEnder` |
| 20 s | `WhetherProcessor` (weather) |
| 10 s | `UpdateMapSectorInfo` + `MineralGenerator`; every 5th → `AgingMapSectorInfo` |
| 3 min | `srand(time(0))` re-seed (47117–47123) |
| 2 h | `FightzoneReserveProcessor` (empty body, 34869) |

`SpecialEventHandler` (35091–35106): every `DEF_SPECIALEVENTTIME` = 300000 ms sets
`m_bIsSpecialEventTime` and rolls type: `iDice(1,180) == 98` → type 2 (Demon/Unicorn invasion),
else type 1 (mass spawn at the busiest player sector). Consumed by `MobGenerator` (§4.2).

Sector activity: every chat/move/attack increments `m_stTempSectorInfo[x/20][y/20]` per
faction; every 10 s the per-map maxima are promoted into `m_stSectorInfo` and decayed every
50 s (`AgingMapSectorInfo`, 42727–42748). `DEF_MAXSECTORS` = 60 (Map.h:51) — **maps wider than
1200 tiles would overflow the sector array** (none ship).

### 7.2 crusade (total war)

- **Scheduling**: `Schedule.cfg` (`bReadScheduleConfigFile`, 47185–47375) — keywords
  `crusade-server-name` (only the named server schedules), `crusade-schedule = day hour minute`
  (max 10), apocalypse start/end triples, `Heldenian-schedule = day startH startM endH endM`.
  All schedule types share the **same `iIndex` counter** (§Q21). Shipped file:
  crusade Monday 01:01; apocalypse Saturday 01:01–23:01 (original/Files/GameConfigs/
  Schedule.cfg).
- `CrusadeWarStarter` (47019, every 5 s): exact day+hour+minute match starts it;
  `GlobalStartCrusadeMode` (47378) latches `m_iLatestCrusadeDayOfWeek` so it can only fire once
  per weekday (47384–47389), GUID = `timeGetTime()`.
- `LocalStartCrusadeMode` (42824): clears every player's duty/construction points, broadcasts
  `DEF_NOTIFY_CRUSADE`, restores strike-point HP on all maps, `CreateCrusadeStructures()`
  (initial ManaStones/ESG/GMG/towers from `Crusade.cfg` records, 42932+).
- **Duties** (`m_iCrusadeDuty`): 1 fighter, 2 constructor, 3 commander (guild master). Players
  pick via `SelectCrusadeDutyHandler`. Constructors plant kits (`__bSetConstructionKit`,
  42751–42822: constructor-only, per-map structure cap `DEF_MAXCRUSADESTRUCTURES` = 300
  (GlobalDef.h:37), 9×~9 clearance check — with an `iy <= dX+5` typo, §Q22) and *build* them by
  hitting with a pickaxe (weapon type 25): each hit decrements `m_iBuildCount`; appearance
  stages at counts 10/5/1; completion pays 700/700 (towers) or 500/500 (MS/DT) war contribution
  (53750–53798).
- **Mana economy**: Mana Collectors harvest map mana to `m_iCollectedMana[side]`, summed and
  broadcast every 5 s (`SendCollectedMana`); ManaStones store 5/turn; the Grand Magic Generator
  consumes `DEF_GMGMANACONSUMEUNIT` = 15 mana units (Game.h:166) to charge the meteor strike.
- **Meteor strike** (`MeteorStrikeHandler`, 47709–47823): on launch against a map, every strike
  point with HP > 0 is hit unless ≥2 Energy Shield Generators (type 40) stand within 10 tiles;
  damage = `2 − iTotalESG` HP; destroyed points disable their related interior map
  (`m_bIsDisabled = true`, e.g. elvine.txt links cityhall_2/gshop_2/bsmith_2/wrhus_2); burning
  FIRE2 dynamic objects (50-minute lifetime) are placed at the configured effect offsets;
  AoE damage waves at +1 s and +4 s, result tally at +6 s via delay events. Strike points are
  defined only in `elvine.txt` and (per `_LinkStrikePointMapIndex`) reference interior maps.
- **Occupation**: `__bSetOccupyFlag` (37425–37517) plants a flag dynamic object
  (ARESDENFLAG1/ELVINEFLAG1), registers it (`iRegisterOccupyFlag`, Map.cpp:705 — note the
  useless `m_pOccupyFlag == 0` array-pointer check), stamps ±EKNum over a 7×7 area into
  `m_iOccupyStatus` (negative=Aresden, positive=Elvine). `_CheckStrategicPointOccupyStatus`
  (39921–39941) computes `m_iStrategicStatus = Σ occupyStatus(point) × value`. Flag data is
  persisted to `GameData\OccupyFlag.txt` (`SaveOccupyFlagData`, 42906).
- **End & rewards**: `LocalEndCrusadeMode(winner)` (42858) removes structures/NPCs, writes the
  GUID file with the winner, notifies. Per-player settlement on next contact
  (`CheckCrusadeResultCalculation`, 56186–56235): draw → exp += contribution/6; winner →
  contribution += level×100 (≤80) / ×40 (81–100) / ×1 (>100), exp += contribution; loser →
  same bonus but exp += contribution/10. `DEF_MAXWARCONTRIBUTION` = 200000,
  `DEF_MAXCONSTRUCTIONPOINT` = 30000 (Game.h:169–171).
- During crusade: guild create/disband disabled (13278, 13362); mob exp ÷3; middleland random
  spawns off (with the `break` bug §Q10).

### 7.3 apocalypse

Start scheduling is **dead code** — `ApocalypseStarter` is commented out (51164–51182) and the
`OnTimer` call site is commented (47130); only GM manual start exists. `ApocalypseEnder`
(51184–51202) does fire on the end schedule. `LocalStartApocalypse` (50985) sets the mode flag,
writes `GameData\ApocalypseGUID.Txt` (note the double backslash path quirk, 51137–51140), and
broadcasts gate-open; `LocalEndApocalypse` (50970) broadcasts gate-close. Map integration: maps
flag `ApocalypseMap`, `RecallImpossible` (no recall while apocalypse mode is on and HP > 0 —
RequestTeleportHandler 20507–20511), `ApocalypseMobGenType`, `ApocalypseBossMob` rect and
`DynamicGateType`/`DynamicGateCoord` (e.g. a gate rect leading to `abaddon`). The actual gate
spawn/boss-wave driver was not located in this fork (see open questions).

### 7.4 heldenian (and "raid of heldenian")

Two modes: type 1 = **BtField** tower battle, type 2 = **HRampart** castle siege ("raid").
This subsystem is the most decompiler-damaged code in the server (functions annotated
"translated … using IDA Pro"); it is full of inverted conditions and `break`-instead-of-
`continue` loops:

- `HeldenianWarStarter`/`HeldenianWarEnder` (55769–55811): the schedule comparison is
  `(day != today) && (hour != now) && (minute != now)` — **inverted**; the `for` loop lacks
  braces so only the first statement loops, and after the loop the schedule array is read at
  index `DEF_MAXSCHEDULE` (out of bounds). Effectively automated heldenian never worked in this
  build; GM `ManualStartHeldenianMode` (55989) is the real entry.
- `LocalStartHeldenianMode` (55850–55987): broadcasts teleport prompts; seeds each player's
  `m_iConstructionPoint = charisma × 300` capped 12000; on heldenian maps kills all NPCs and,
  for type 1, spawns the configured `HeldenianTower` NPCs (counting per side into
  `m_iHeldenianAresdenLeftTower` / `ElvineLeftTower`); for type 2 spawns gate-door NPCs
  (template type 91, e.g. `gate-a`/`gate-e` in NPC.cfg) at `HeldenianGateDoor` positions with
  the configured facing. Loops over clients/NPCs use `break` on empty slots, so processing
  stops at the first hole (§Q8).
- Tower deaths are tallied in `NpcKilledHandler` (11249–11267) but index
  `m_pNpcList[m_pNpcList[iNpcH]->m_cMapIndex]` — the **NPC list indexed by map index** instead
  of the dead NPC (§Q6); a side reaching 0 towers triggers `GlobalEndHeldenianMode`.
- `LocalEndHeldenianMode` (55446–55501): winner = more towers left, tie-break fewer deaths;
  writes `HeldenianGUID.Txt`. The map/client cleanup loop is a mangled `for` that ends up
  reading `m_pMapList[100]` (§Q8). Settlement (`CheckHeldenianResultCalculation`, 56237–56268):
  winner side gets contribution += level×200 (≤80) / ×100 (81–100) / ×30 (>100) and
  `exp += playerExp + 1.2×contribution` (yes, it re-adds the player's whole current exp —
  decompile artifact, §Q23); losers get contribution/5.
- `RequestHeldenianTeleport` ("Gail" NPC, 55681–55767): computes BtField (68,225 / 202,70) or
  HRampart (81,42 winner / 156,153 attacker) destinations, then **unconditionally overwrites
  the result with REJECT and sends a zeroed buffer** (§Q24).
- `bCheckHeldenianMap` (55626–55679): a player/NPC standing on occupied ground
  (`m_iOccupyStatus` sign matching their side) counts as "in heldenian zone" for combat rules.

**Raid timers** (the war-period mechanic, Settings.cfg `monday-raid-time` … `sunday-raid-time`,
parsed at Game.cpp:5324–5374 with defaults 3/3/3/3/10/45/60 minutes): when an enemy enters
hostile territory, `SetForceRecallTime` (47920–47969) sets
`m_iTimeLeft_ForceRecall = 20 × minutes` ticks (the ForceRecall tick is ~3 s, so 20/min);
`m_sForceRecallTime` (`/setrecalltime`) overrides. When it expires (or via the alternate
HBest `CheckTimeOut` path, 47886–47917) the player is teleported home and cannot re-cross while
the timer holds (RequestTeleportHandler guards at 20513–20526).

### 7.5 energy spheres (server-wide soccer)

`EnergySphereProcessor` (42491–42601, every 1 s): natural spawn only on middleland with
`iDice(1,2000) == 123` *and* ≥500 players online (42501–42503); picks a creation point and a
goal pair from the map config, spawns NPC "Energy-Sphere" (type 35, actionLimit 4 — moves, never
attacks), notifies everyone. `bCheckEnergySphereDestination` (42344–42489): when the sphere
(pushed by hits) comes within ±4 (middleland) or ±2 (fightzone maps) of a goal, the scoring
side's *attacker* gains +5 contribution (own goal −10), everyone is notified, goal index resets.
Admins can force-create via `/energysphere` on any map with creation points.

---

## 8. guilds

- **Create** (`RequestCreateNewGuildHandler`, 13268–13355): requires not in a guild, level ≥ 20,
  charisma ≥ 20, citizenship, and standing in your own nation's map; **no gold cost** in this
  fork. Guild GUID = `wYear + wMonth + wDay + wHour + wMinute + timeGetTime()` (13328) —
  collision-prone by construction (§Q25). The actual persistence runs through the integrated
  login server (`RequestCreateNewGuild`).
- **Disband** (`RequestDisbandGuildHandler`, 13358): guild master only (`m_iGuildRank == 0`)
  with matching name; response handler broadcasts `DEF_NOTIFY_GUILDDISBANDED` via
  `SendGuildMsg`, which also **clears each member's guild fields server-side** as it iterates
  (17126–17200; matching is by 20-byte guild *name*, not GUID).
- Join/leave: `JoinGuildApproveHandler` (15776) / `DismissGuildApproveHandler` (15843) flow
  master-approval messages through the login server; `UserCommand_BanGuildsman` (34016) and
  `UserCommand_DissmissGuild` (34080) are the chat commands. (Member-list persistence is
  login-server side; see login-account doc.)
- Both create and disband are disabled during crusade (13278, 13362).
- **Guild teleport / construct caches** (`GSM_SetGuildTeleportLoc` 47497,
  `GSM_SetGuildConstructLoc` 44351): per-guild teleport destinations cached in
  `m_pGuildTeleportLoc[1000]` with LRU eviction — whose final write uses the wrong index
  variable and writes out of bounds (§Q26). `RequestGuildTeleportHandler` (47427) is
  crusade-only (logs "hacker" otherwise) and respects locked-map state. Guild-summoned war
  NPCs carry `m_iGuildGUID`; when their guild's last member leaves combat they become timed
  summons (`RemoveFromTarget`, 10976–10983).

---

## 9. day/night and weather

- **Day/night** (`CheckDayOrNightMode`, 33179–33206): `m_cDayOrNight = 2` (night) when
  `wMinute >= DEF_NIGHTTIME` (= 30, Game.h:90) else 1 — i.e. a full cycle every real hour:
  minutes 00–29 day, 30–59 night. On flip, clients on maps without `m_bIsFixedDayMode` get
  `DEF_NOTIFY_TIMECHANGE`. There is *no* server-side gameplay consumer in this scope beyond the
  notification (night vision effects are client + magic).
- **Weather** (`WhetherProcessor` [sic], 34829–34866, every 20 s, per non-fixed-day map):
  - active weather ends after its duration; otherwise `iDice(1,300) == 13` starts weather of
    type `iDice(1,3)` lasting `3 min + iDice(1,7) min`. The fork's comment notes the original
    rolled `iDice(1,3)+3` here ("This original code looks fucked") — i.e. this build deliberately
    changed snow→rain on normal maps (§Q27).
  - `m_bIsSnowEnabled` maps (icebound) overwrite status to `iDice(1,3)+3` **every pass** —
    permanent snow with the timer perpetually refreshed.
  - status semantics (Map.h:158, translated): 0 none, 1–3 rain, 4–6 snow, 7–9 typhoon (7–9
    unused by this generator).
  - on change, clients on the map get `DEF_NOTIFY_WHETHERCHANGE`.
- **Weather effects**:
  - bows (weapon appearance ≥ 40) lose hit ratio in rain: −1/20, −1/10, −1/4 of attacker hit
    ratio for status 1/2/3 (Game.cpp:53863–53869);
  - magic: `iGetWhetherMagicBonusEffect` (34879–34905) gives +1 circle-equivalent to spell types
    10/37/43/51 and −1 to 20/30 in any weather 1–3 (lightning up, fire down);
  - fire dynamic objects: creation lifetime cut to 1/2, ~1/6, ~1/12 by rain status (25510–25517,
    odd math §Q28) and decay `lastTime −= (lastTime/10) × status` every second while raining
    (25564–25577).

---

## 10. dynamic objects

Types (original/HGServer/DynamicObjectID.h): 1 FIRE, 2 FISH, 3 FISHOBJECT, 4 MINERAL1,
5 MINERAL2, 6 ARESDENFLAG1, 7 ELVINEFLAG1, 8 ICESTORM, 9 SPIKE, 10–12 poison cloud
begin/loop/end, 13 FIRE2 (meteor fires), 14 FIRE3.

`iAddDynamicObjectList` (25496–25552): one dynamic object per tile (pre-check via
`bGetDynamicObject`); FIRE/FIRE3 require a move-allowed tile and get the rain lifetime cut;
FISH/FISHOBJECT require water; MINERAL1/2 and the two flags require a moveable tile and then
**block it** (`SetTempMoveAllowedFlag(false)`). Lifetime gets `+iDice(1,4)` seconds of jitter.
Registration broadcasts `MSGID_DYNAMICOBJECT/CONFIRM`.

`CheckDynamicObjectList` (25554–25610, every 1 s): applies rain decay to fires, then expires
objects whose `now − registerTime >= lastTime` (`lastTime == 0` = permanent), broadcasting
REJECT, clearing the tile binding (only if the tile's registerTime still matches — guards
against reuse), and running type cleanup (expired FISH → `bDeleteFish(owner, 2)`).
`DynamicObjectEffectProcessor` (30420) applies periodic damage/effects for
fire/icestorm/spike/clouds (combat-side, see server-game-logic).

`CheckFireBluring` (37157–37183): fire magic near ground items: any Coal (item 355) within
3×3 is consumed and replaced by a 6-second FIRE object.

---

## 11. fishing, mining, farming

### 11.1 fish

- `FishGenerator` (34698–34799, every 5 s): per map, 1/10 chance if `curFish < maxFish`; picks
  `iDice(1, totalFishPoint) − 1` (an *unconfigured* point aborts the whole map loop via `break`,
  §Q29); position jitter ±1; rolls 1d9 species: RedCarp diff `1d10+20`, GreenCarp `1d5+10`,
  GoldCarp `1d10+1`, CrucianCarp 1, BlueSeaBream `1d15+1`, RedSeaBream `1d18+1`, Salmon
  `1d12+1`, GrayMullet `1d10+1`, case 9 = special item sub-table on 1d150 (PowerGreenPotion 3/150
  diff `5d4+30`, SuperPowerGreenPotion 2/150, Dagger+2 / LongSword+2 / Scimitar+2 / Rapier+2 /
  Flameberge+2 / WarAxe+2 / Ruby / Diamond at 1/150 each, diff `5d4+{30..60}`; **other rolls
  leave the item name empty → no spawn**). Lifetime `10 min × (1 + 1d3−1)`.
- `iCreateFish` (34267–34315): requires water tile; spawns DYNAMICOBJECT_FISH for real fish ids
  (101–103, 570–577) or FISHOBJECT for anything else; `m_iCurFish++`.
- Engagement: `iCheckFish` (34358–34402) finds a fish dynamic object within ±2 of the cast
  point, max `DEF_MAXENGAGINGFISH` = 30 anglers per fish; assigns `m_iAllocatedFish`, initial
  `m_iFishChance = 1`, flags fishing skill in use; client is told the *value* (`wPrice/2`) and
  sprite of the catch.
- `FishProcessor` (34404–34443, every 5 s): per engaged player,
  `effSkill = skill[1] − difficulty` (min 1); `delta = iDice(1, max(1, effSkill/10))`;
  roll 1d100: `< effSkill` → chance += delta, `> effSkill` → chance −= delta, clamped [1,99],
  notifying each change.
- `ReqGetFishThisTimeHandler` (34644–34695): "pull" — roll 1d100 ≤ chance → success: exp
  `iDice(difficulty, 5)`, fishing SSN +difficulty, item dropped **on the angler's tile**, fish
  deleted (cancels everyone else's session, delMode 1); failure → engaging count −1, chance
  resets next time.

### 11.2 minerals

- `MineralGenerator` (36714–36732, every 10 s): per generator map, 1/4 chance if
  `curMineral < maxMineral`; same unconfigured-point `break` quirk; spawns at the exact point.
- `iCreateMineral` (36734–36794): type = `iDice(1, generatorLevel)`; types 1–4 = ore rock
  (MINERAL1), 5–6 = gem rock (MINERAL2); difficulty/charges: type 1 d10/20, 2 d15/15, 3 d20/10,
  4 d50/8, 5 d70/6, 6 d90/4.
- `_CheckMiningAction` (36797–37072): requires equipped **pickaxe** (weapon appearance 25) and
  combat stance (`m_sAppr2 & 0xF000`); `effSkill = mining skill − difficulty` (min 1); roll
  1d100 ≤ effSkill → mining SSN +1 and an ore by rock type: t1: 3/5 Coal(355), 1/5 IronOre(357),
  1/5 BlondeStone(507); t2 adds 1/15 SilverNugget(356); t3 mostly iron w/ 1/16 silver branch;
  t4 adds GoldNugget(354) and 1/192 Mithral(508); t5: 1/19 Sapphire(352) else Crystal(358);
  t6: gem table w/ 1/30 Emerald(353)/Sapphire/Ruby(351), 1/60 Diamond(350), else Crystal — each
  with `m_iExpStock` micro-exp (`1d3`…`2d5`). Ore drops at the miner's feet. Charges decrement;
  at 0 the rock and its dynamic object are deleted (tile unblocked) (37056–37065).

### 11.3 farming (crops)

- Planting: `bPlantSeedBag` (53030–53107) — UseItem path; requires a **farm tile**
  (`bGetIsFarm`), per-map cap `m_iTotalAgriculture < 200`, farming skill ≥ seed's
  `ItemEffectValue2`; spawns NPC "Crops" (type 64, side 10, actionLimit 5,
  `m_iBuildCount = 30` from minBravery) with `m_cCropType = ItemEffectValue1` (1–13) and
  `m_cCropSkill`; appearance 1 = bud. Contains the `sOwnerH == DEF_OWNERTYPE_NPC` comparison
  bug (§Q30).
- Growth/harvest: crops are *worked* by hitting them with weapon appearance **27** (sickle):
  each hit decrements `m_iBuildCount`; at count 18 → appearance 2 + one produce, at 8 →
  appearance 3 + one produce, at 1 → final produce and the crop is deleted (53800–53836).
  Worker needs farming skill ≥ 20 and level ≥ 20; SSN awarded when
  `farmingSkill <= cropSkill + 10`.
- Produce (`_CheckFarmingAction`, 53109–53154): crop types 1–13 → items 820–832 (WaterMelon,
  Pumpkin, Garlic, Barley, Carrot, Radish, Corn, ChineseBellflower, Melone, Tommato, Grapes,
  BlueGrapes, Mushroom), default → Ginseng (721); exp `iDice(3..10, 10)` scaling with type.
  Produce drops at the farmer's (mode 0) or crop's (mode 1) tile.
- Crop death/removal decrements the agriculture counter (`bRemoveCropsTotalSum`,
  Map.cpp:640–652 — note both add and remove are gated by `< DEF_MAXAGRICULTURE`, §Q31).

---

## 12. teleports and gates

- **Teleport tiles**: `.amd` flag 0x40 marks them; the per-map `teleport-loc` list maps a
  source tile to (destMap, destX, destY, dir) via `bSearchTeleportDest` (Map.cpp:560–575).
  destX/destY of −1 mean "use the destination map's initial point".
- `RequestTeleportHandler` (Game.cpp:20492+) — also the recall/exit workhorse. Guards: dead,
  waiting, exchange-cancel, `RecallImpossible` maps during apocalypse, raid-timer re-entry
  blocks (20507–20526), neutral characters can't Recall (`pData[0] == '1'`, 20539). Modes
  (first byte of payload):
  - `'0'` forced recall (level-limit violation etc.): home map = `default` for neutrals,
    `arefarm`/`elvfarm` for hunter locations, else the location name; crusade locked-map
    overrides; spawn at map initial point.
  - `'1'` Recall spell: level > 80 → own city (`aresden`/`elvine`), else own farm
    (`arefarm`/`elvfarm`) (20687–20696); neutral → refused earlier.
  - `'2'` targeted teleport (map name + coords; admin `/goto`, doors, raid expulsion).
  - If the destination map isn't hosted by this HG instance the player is flagged
    `m_bIsOnServerChange` and told to reconnect (multi-HG world support, 20599–20616).
  - Crusade "locked map" (`m_cLockedMapName` + `m_iLockedMapTime`) reroutes any teleport into
    same-side interior maps only (`iGetMapLocationSide`, 44680–44710: aresden=3, elvine=4,
    interiors 1/2; `iMapSide > 3 → −2` normalization at 20570).
- `GetMapInitialPoint` (39892–39917): collects configured initial points; neutral players
  always get point 0, others a random one.
- **Heldenian/apocalypse gates**: gate NPCs (type 91) and `DynamicGateCoord` rects define
  event-time portals; the Gail teleporter handler is broken (§Q24).
- Admin `/teleport` validates the destination against a hardcoded list of ~80 map names
  (34504–34637).

---

## 13. economy sinks and sources (summary)

| flow | direction | mechanism |
|---|---|---|
| monster gold | source | 60% of item-drop rolls; `iDice(1, goldMax−goldMin)+goldMin` per kill (48266–48283) |
| monster items / alchemy parts / rare drops | source | §4.3–4.4 tables |
| fishing / mining / farming | source | item creation from skill play (§11) |
| quest rewards | source | items / flat exp / `1d(10×level)×amount` exp + contribution (38936–38995) |
| shop purchase | sink | full price − CHR discount; **price credited to nation treasury** `m_stCityStatus[side].iFunds` (13656) |
| item repair | sink | `wPrice/2 − depreciation`; credited to treasury (31716) |
| selling to NPC | source | half price × endurance ratio × rare premiums, cap 1,000,000; neutrals half again (§6.3) |
| guild chat / shout | sink (SP) | `@`/`^`/`$` chat costs 3 SP (9163–9196) — stamina, not gold |
| death penalties / PK | sink | exp/item loss (server-game-logic doc) |
| item events | source | per-map `item-event` date-gated bonus drops |
| banking | neutral | free storage, no interest |

The nation treasury (`m_stCityStatus[3]` with `iFunds/iCrimes/iWins`, Game.h:953–958) is the
only macro sink; nothing in this fork spends it (reward-money handler reads it — see
server-game-logic).

---

## quirks and bugs

Each entry: location — what — why it matters. Per the project's bug-for-bug policy, all of
these need a preserve/fix decision in the quirks ledger.

- **Q1. Transposed tile stride** — original/HGServer/Map.cpp:186 (and all tile math):
  `m_pTile + x + y*m_sSizeY` uses height as row stride. Correct only for square maps. Remake
  should fix (no behavioral change on shipped data) and assert squareness when loading legacy
  maps.
- **Q2. `bCheckFlySpaceAvailable(short sX, char sY, …)`** — Map.cpp:193: Y coordinate truncated
  to `char`; wrong beyond y=127. Affects projectile fly-path checks on large maps.
- **Q3. `iRegisterOccupyFlag` null-checks the array, not the element** — Map.cpp:715:
  `if (m_pOccupyFlag == 0)` after `new` — dead check, leaks intent.
- **Q4. 12-deep tile item stack destroys overflow** — Map.cpp:370–372: the oldest item is
  `delete`d silently. Players can grief-destroy drops by stacking 12 items.
- **Q5. `mobevent-amount` poisons the map parser** — Game.cpp:23264–23277: inner switch sets
  `cReadModeB = 0` but never resets `cReadModeA`; every later token (including
  `[END-MAP-INFO]`) is swallowed and the final state check fails → entire map `.txt` rejected.
  No shipped map uses the keyword (verified by grep over `original/Files/MAPDATA/`).
- **Q6. Heldenian tower kill counting indexes the NPC list with a map index** —
  Game.cpp:11251–11259: `m_pNpcList[m_pNpcList[iNpcH]->m_cMapIndex]->m_cSide` — reads an
  unrelated (or null) NPC; tower counters can go wrong or crash.
- **Q7. `HeldenianTower` Y coordinate never stored** — Game.cpp:23516–23526: case 4 validates
  the token then just `iIndex++` — `m_stHeldenianTower[i].dY` stays 0. Also `iIndex` is shared
  with strike-point/item-event/door parsing, so tower records land at arbitrary offsets.
- **Q8. Heldenian loops use `break`/`return` on empty slots and run off array ends** —
  `HeldenianWarStarter`/`Ender` (Game.cpp:55778–55811): brace-less `for`, inverted
  `!= && != && !=` schedule match, reads `m_stHeldenianSchedule[10]` (size 10);
  `LocalEndHeldenianMode` (55485–55499) ends with `i == 100` then dereferences
  `m_pMapList[100]`; `LocalStartHeldenianMode` (55875–55904) `break`s on the first empty
  client/NPC slot. Automated heldenian is effectively non-functional in this fork.
- **Q9. RANDOMWAYPOINT spawn rolls two different waypoints for X and Y** — Game.cpp:8737–8738:
  `x = wp[dice1].x; y = wp[dice2].y` — spawns can land at coordinate combinations belonging to
  no waypoint.
- **Q10. Crusade middleland skip `break`s the whole generator loop** — Game.cpp:25897: maps with
  index > middleland get no random spawns during crusade.
- **Q11. Attack-speed jitter DWORD underflow** — Game.cpp:8973–8980: `m_dwActionTime − 700`
  underflows for actionTime < 700 ms; the `< 600` clamp can't catch the wrap, so the NPC skips
  that action window (self-heals next tick because the dice re-roll).
- **Q12. `CalcNextWayPointDestination` divide-by-zero** — Game.cpp:26940:
  `rand() % (m_cTotalWaypoint − 1)` crashes for a RANDOMWAYPOINT NPC configured with exactly one
  waypoint (data-dependent).
- **Q13. `TargetSearch` self-check `break`s the scan column** — Game.cpp:10429: on finding
  itself, the inner Y loop aborts; tiles below the NPC in that column are never scanned —
  a subtle aggro blind spot.
- **Q14. Frost/Nizie fall through into Beholder's case** — Game.cpp:10885–10886: missing
  `break` between `case 63/79` and `case 53`; Frost and Nizie execute the ice-proc twice per
  ranged attack.
- **Q15. Reversed exp dice in NPC.cfg ride a DWORD `iDice`** — Game.cpp:16888 + 17037: `Demon`
  (10500→1200) and `Claw-Turtle` (1600→1200) have max < min; `iDice` receives a huge unsigned
  range and returns `rand()%huge + 1` ≈ `rand()` — exp far below intent. Also `Fire-Wyvern`'s
  row in original/Files/GameConfigs/NPC.cfg has a column shift (ADT = 159990).
- **Q16. Shop purchase price truncated to WORD** — Game.cpp:13641–13651: deduction and treasury
  credit use 16-bit `wTempPrice`; any post-discount price > 65535 undercharges (needs an
  expensive `bIsForSale` item to exploit).
- **Q17. Sell-confirm casts depreciated price to `short`** — Game.cpp:31282
  (`iPrice = (short)d3`) vs the quote path's `(int)` (31117): weapons whose computed base
  exceeds 32767 sell for garbage/negative (clamped to 1) — quote and confirm can disagree.
- **Q18. Repair of a high-endurance item computes negative price** — Game.cpp:31675–31681:
  `sPrice` can be negative if `curLife > maxLife` (possible via lifespan-extending mods);
  `(DWORD)sPrice` then fails the gold check with "not enough gold".
- **Q19. Warehouse location checks disabled** — Game.cpp:24569–24570, 24777–24778 ("wh
  remove"): the server honors bank deposit/retrieve packets anywhere on the map. Exploitable
  with a modified client (mid-fight item stashing).
- **Q20. Bank compaction is a single pass** — Game.cpp:24638–24644: one bubble pass only closes
  one gap; multiple holes persist (harmless but explains "scattered" bank lists).
- **Q21. Schedule.cfg shares one index across all event types** — Game.cpp:47193–47331:
  `iIndex` is not reset between crusade/apocalypse/heldenian sections; later sections start at
  the running offset, leaving leading slots zeroed `{0,0,0}` — which *match Sunday 00:00* for
  crusade if `crusade-server-name` matched (shipped config avoids it by ordering).
- **Q22. Construction-kit clearance loop bound typo** — Game.cpp:42773–42774:
  `for (iy = dY−3; iy <= dX+5; iy++)` — Y loop bounded by **dX**; clearance area is wrong
  whenever dX ≉ dY.
- **Q23. Heldenian winner reward re-adds total exp** — Game.cpp:56255–56258:
  `GetExp(client, exp + 1.2×contribution)` where `exp` is the player's whole accumulated exp —
  doubles a winner's lifetime exp. Almost certainly a decompile artifact of
  `exp += contribution*1.2`.
- **Q24. `RequestHeldenianTeleport` always rejects and sends garbage** — Game.cpp:55731–55758:
  result overwritten with REJECT, payload written through `cp` (pointing into the *received*
  packet) while the zeroed `cTxt` is what gets sent (36 bytes of zeros).
- **Q25. Guild GUID is a sum of date fields + tick count** — Game.cpp:13328: two guilds created
  in the same millisecond-ish window (or across servers) can collide; GUID drives crusade
  contribution routing and war-unit ownership.
- **Q26. Guild teleport/construct LRU eviction writes out of bounds** — Game.cpp:47559 and
  44413: after the search loop, code writes `m_pGuildTeleportLoc[i]` with
  `i == DEF_MAXGUILDS` instead of `iIndex` — heap corruption once the 1000-entry cache fills.
- **Q27. Weather table deliberately diverged** — Game.cpp:34845–34847: this fork rolls
  `iDice(1,3)` where stock code rolled `iDice(1,3)+3` (snow); commented "or else we only get
  snow". Decide which behavior is canon for the remake.
- **Q28. Rain fire-lifetime math is inconsistent** — Game.cpp:25512–25514: status 1 → ½, status
  2 → `1/2−1/3 = 1/6`, status 3 → `1/3−1/4 = 1/12` of the lifetime; almost certainly intended
  to be `t − t/2`, `t/2`, `t/3`-style steps.
- **Q29. Fish/mineral generators abort all maps on an unconfigured point** —
  Game.cpp:34711, 36724: `break` (not `continue`) when the rolled spawn point is `-1`; maps
  later in the array silently get fewer fish/minerals.
- **Q30. `bPlantSeedBag` compares the owner *handle* to an owner *type*** — Game.cpp:53053:
  `sOwnerH == DEF_OWNERTYPE_NPC` (i.e. handle == 2) instead of `cOwnerType == …`; the
  "can't plant on a structure" check only fires for NPC handle 2.
- **Q31. Crop counter add/remove both gated by `< DEF_MAXAGRICULTURE`** — Map.cpp:640–663:
  once the counter reaches 200, `bRemoveCropsTotalSum` refuses to decrement — a map that ever
  hits the cap can never plant again until restart.
- **Q32. `MobGenerator` uses uninitialized locals** — Game.cpp:25879/26491 (`bIsSpecialEvent`
  never initialized false; first map's check reads stack garbage), 26619/26683 (`bMaster`
  read when naming fails), `cWaypoint[11]` passed uninitialized for RANDOM movetype
  (copied into the NPC's waypoint list).
- **Q33. December candy drop condition is always-true OR** — Game.cpp:48345:
  `(m_sType == 61 || 55)` — `55` is truthy, so *every* mob drops candy on the 10001–12000 roll
  in December, not just Rudolph/Rabbit.
- **Q34. `NpcBehavior_Flee` with no target dereferences index 0 / uses uninit dX,dY** —
  Game.cpp:11354–11367: if `TargetSearch` found nothing and `m_cTargetType` is 0, the switch
  falls through leaving `dX/dY` uninitialized for the mirror calculation.
- **Q35. `UpdateHeldenianStatus` reads uninitialized `bFlag`/`iShortCutIndex`** —
  Game.cpp:56293–56318: `bFlag` only set when a heldenian map is found, but tested for every
  map iteration.
- **Q36. `OnTimer` does not fire `HeldenianWarStarter`** — Game.cpp:47125–47133 calls
  `CrusadeWarStarter`/`ApocalypseEnder` but never the heldenian starter (it is reachable only
  via `AutomatedHeldenianTimer`, itself driven by `SetHeldenianMode` state and GM commands) —
  consistent with Q8: scheduled heldenian was abandoned in this fork.

---

## open questions

- **Apocalypse gate driver**: `DynamicGateType`/`DynamicGateCoord`/`ApocalypseMobGenType`/
  `ApocalypseBossMob` are parsed and stored, but I could not locate the live code that spawns
  the gate object, opens the rect teleport, or drives boss waves in this fork (the candidate
  code at Game.cpp:11233–11247 is commented out and references `sub_428CD0`). Needs a pass over
  `UseItemHandler`/`ClientMotionHandler` teleport-on-step paths and the 50917–51205 region's
  callers, or comparison with a cleaner 3.51 source.
- **`m_stDynamicGateCoords[10]`** (Map.h:190–195) appears write-only in the code I covered —
  is multi-gate support dead data?
- **Energy-sphere movement**: the sphere is an actionLimit-4 NPC pushed by attacks; the exact
  knockback step (which attack handler moves it and by how much) lives in
  `iCalculateAttackEffect`/`Effect_Damage_Spot` (server-game-logic scope) and was not traced
  here.
- **`SendCollectedMana` / `_bNpcBehavior_ManaCollector` internals**: invoked every 5 s /
  3 turns; mana amounts per collection tick not extracted (region ~44472+ / 41510+ not read).
- **Crusade `Crusade.cfg` record format** (`bReadCrusadeStructureConfigFile`) and
  `CreateCrusadeStructures` placement details beyond the structure list — partially read
  (42932–43000); initial structure coordinates come from `m_stCrusadeStructures` parsed from
  the cfg, format not documented here.
- **Quest config format** (`_bDecodeQuestConfigFileContents`, ~39698+) and
  `__iSearchForQuest` selection weights — quest *flow* documented, table format not.
- **`m_cVar` semantics** on CClient (1 = crusade settled, 2 = heldenian pending?) — inferred
  from `CheckCrusadeResultCalculation`/`CheckHeldenianResultCalculation` guards only.
- **Day/night gameplay effects server-side**: only the notification was found; whether the
  server alters anything by `m_cDayOrNight` (e.g. drop rates, NPC vision) elsewhere in the 58k
  lines was not exhaustively verified.
- **`var_88C`, `var_89C`, `var_8A0`, `var_A38`** (Game.h:1160–1162): IDA-named heldenian state
  flags; their initialization sites were not all traced — exact meaning of each is uncertain
  (`var_88C` ≈ "local result authority", `var_8A0` ≈ "schedule armed").
- **Whether `m_pNpcConfigList` order matters for type lookup collisions**: `_bInitNpcAttr`
  matches by *name*; multiple templates sharing a type (Orc/Orc-Mage both type 14) are
  intentional, but client appearance is type-keyed — confirm the client renders Orc-Mage as an
  Orc variant via appr fields.
- **Fightzone reservation flow**: `FightzoneReserveProcessor` is an empty stub (34869) but
  `FightzoneReserveHandler`/tickets exist; the actual reservation lifecycle (2-hour window
  reset) appears vestigial — confirm before porting.
- **`sMobEventAmount`** (Map.h:206, default 15) is only settable via the broken
  `mobevent-amount` keyword (Q5) and I found no reader in the regions covered — likely dead.
