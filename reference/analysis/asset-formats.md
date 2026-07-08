# asset & data file formats â€” original helbreath (client 3.51-era + HGServer 2.24b)

System: **asset-formats**. Every file format the original game reads (and the few it writes),
with byte/field layouts, parser locations, and how the remake's asset compiler should ingest
each one. Terminology follows `design/decisions.md`. All paths relative to repo root; line
numbers refer to the byte-frozen source under `reference/original/`.

Format-defining facts in this doc were read directly out of the parsers, not inferred from
the data files. Where the data files and the parser disagree, the parser is documented as
authoritative and the disagreement is listed under *quirks and bugs*.

---

## 0. shared parsing machinery (read this first)

Nearly every text format below is parsed by the same pattern:

1. The whole file is read into memory (`CreateFile`+`GetFileSize` for the size, then
   `fopen(..., "rt")` + one `fread`).
2. A custom tokenizer `CStrTok` splits it (reference/original/Client/StrTok.cpp:11-79, byte-identical
   class on the server). Separators are per-call-site; `0x0D` followed by `0x0A` is always a
   separator (StrTok.cpp:72), and NUL terminates. Tokens are capped at 256 bytes
   (`m_cToken[256]`, StrTok.h:22) â€” no overflow check on token length (StrTok.cpp:57).
3. A `cReadModeA`/`cReadModeB` state machine: when idle, each token is tested with `memcmp`
   against keyword strings; on match, the next N tokens are consumed as that record's fields.

Consequences that the remake's compiler must reproduce or deliberately reject:

- **There is no comment syntax.** `//`-style comments survive only because their tokens fail
  every keyword `memcmp`. Original data authors knew this: comment headers use underscores
  (`//item-event_=_index____item_name...`, reference/original/Files/MAPDATA/middleland.txt) to prevent
  a comment word from being tokenized into a live keyword.
- **Keyword matching is prefix matching.** `memcmp(token, "Item", 4)` fires on *any* token
  starting with `Item`; `memcmp(token, "npc", 3)` fires on `npc-avoidrect` too â€” the parser
  only works because the longer keyword's `if` comes later in the same pass and overwrites the
  mode (reference/original/HGServer/Game.cpp:23631 vs 23644). Order of `if`s is load-bearing.
- `=` is just another separator; `key = value`, `key value`, and `key=value` are identical.
- Numeric fields are validated by `_bGetIsStringIsNumber` (reference/original/Client/Game.cpp:8334;
  same helper server-side) which accepts digits and `-` only; failure usually hard-aborts the
  whole file load.
- Record indices read from the file (`atoi(token)`) are used as raw array subscripts with
  **no upper-bound check** in most decoders (items, magic, skills, potions, map points) â€”
  hostile or typo'd config files can write out of bounds. See quirks.

**Modern mapping:** the asset compiler (`tools/`) should parse these legacy formats once,
with a strict tokenizer that reproduces the semantics above (including prefix-match keyword
resolution where data depends on it), then emit versioned JSON (`nlohmann/json` per
decisions.md) into `stage/`. The game itself never parses legacy text at runtime. Every
compiler diagnostic that the original silently ignored (unknown key, out-of-range index,
trailing unparsed tokens) becomes at least a warning.

---

## 1. sprite archives â€” `.pak` (summary; canonical doc is decisions.md)

The `.pak` format, pixel processing classes, colorkey rule and blend semantics are already
decided and documented in `design/decisions.md` (Â§ *asset pipeline*, Â§ *engine
transparency/blend semantics*) and implemented in `tools/paktool`. Summary with engine-side
citations only â€” **do not re-derive from here**:

- 319 paks in `reference/original/Helbreath/SPRITES/` (+ `GameDialog2.pak`, `PartySprite.pak` in
  `reference/original/SPRITES/`). All payloads are 8bpp BMPs (paktool sweep, decisions.md
  *verification state*).
- Loader: `CSprite::CSprite` (reference/original/Client/Sprite.cpp:22-47):
  - file offset 20: `int` total sprite count (read by the three `Make*Spr` helpers,
    reference/original/Client/Game.cpp:3352-3353);
  - offset `24 + N*8`: 8-byte per-sprite directory entry, first 4 bytes = `int` start offset
    of sprite N (Sprite.cpp:36-37);
  - at `start+100`: `int m_iTotalFrame`, then `12*frames` bytes of frame records
    (`stBrush` = 6 shorts: `sx, sy, szx, szy, pvx, pvy` â€” source rect + pivot)
    (Sprite.cpp:39-43);
  - bitmap payload begins at `start + 108 + 12*frames` (Sprite.cpp:41).
- Colorkey = first pixel of the decoded sheet (`m_wColorKey = *wp`, Sprite.cpp:80).
- Empty sprites (frameCount=0) are legitimate; loaders must tolerate them (decisions.md).
- Client opens paks by hard-coded name at fixed registry slots: `MakeSprite` â†’
  `m_pSprite[]`, `MakeTileSpr` â†’ `m_pTileSpr[]`, `MakeEffectSpr` â†’ `m_pEffectSpr[]`
  (reference/original/Client/Game.cpp:3345-3392). The tile registry table matters for maps â€” see Â§2.3.
- Anti-tamper: startup requires `SPRITES\TREES1.PAK` to exist (size check disabled),
  reference/original/Client/Game.cpp:8201-8221.

**Modern mapping:** PNG runtime format + JSON manifest per decisions.md; pak ingestion is
paktool + the asset compiler. Nothing further here.

---

## 2. maps

Two consumers read the same binary `.amd` map files: the client (render/movement prediction)
and the server (authoritative collision/teleport/farm/water). The server additionally reads a
per-map `.txt` spawn/config file. The client never reads the `.txt`.

File inventory:

| dir | contents |
|---|---|
| `reference/original/Helbreath/MAPDATA/` | 79 client `.amd` (`ARESDEN.AMD` â€¦ `middleland.amd`) |
| `reference/original/Files/MAPDATA/` | 158 files = 79 server `.amd` (incl. `maze.AMD`) + 79 `.txt` (incl. 8 uppercase `.TXT`) |

Map name â†’ file: the server iterates `GMaps.cfg` entries and opens `mapdata\<name>.amd` /
`mapdata\<name>.txt` (reference/original/HGServer/Map.cpp:467-470, Game.cpp:21958-21961). The client
receives the map name in `MSGID_RESPONSE_INITDATA` and opens `mapdata\<name>.amd`
(reference/original/Client/Game.cpp:40231-40241); special case: a map name starting `defaultmw` loads
`mapdata\mw\defaultmw.amd` (Game.cpp:40234-40235) â€” that subdirectory does not exist in this
data set. Windows' case-insensitive FS papers over the mixed-case file names.

### 2.1 `.amd` container (both sides)

```
offset 0:    256-byte ASCII header, NUL-padded. Parsed by replacing NULs with spaces and
             tokenizing with seps "= ,\t\n" (client) / "= \t\n" (server). Recognized keys:
               MAPSIZEX = <int>     map width in tiles
               MAPSIZEY = <int>     map height in tiles
               TILESIZE = <int>     bytes per tile record (10 in every shipped file)
offset 256:  MAPSIZEX * MAPSIZEY tile records, row-major, X fastest (for y: for x:),
             TILESIZE bytes each.
```

Per-tile record (TILESIZE = 10), little-endian:

| bytes | type | meaning (client reader, reference/original/Client/MapData.cpp:832-850) |
|---|---|---|
| 0-1 | `short` | tile (floor) sprite id â†’ `m_pTileSpr[]` index (Â§2.3) |
| 2-3 | `short` | tile sprite frame |
| 4-5 | `short` | object (overlay) sprite id, 0 = none |
| 6-7 | `short` | object sprite frame |
| 8-9 | attribute bits, only byte 8 is used | `0x80` = movement blocked, `0x40` = teleport tile, `0x20` = farm tile (server only, Map.cpp:538-541); byte 9 unused |

Both sides read the same bits from byte 8 (`cTemp[8] & 0x80 / 0x40`,
reference/original/HGServer/Map.cpp:526-536; `(*cp) & 0x80 / 0x40`, reference/original/Client/MapData.cpp:844-849;
the client ignores `0x20`). The server additionally derives **water**: a tile is water iff its
floor sprite id (bytes 0-1) equals **19** (`if (*sp == 19) pTile->m_bIsWater = true`,
Map.cpp:543-548) â€” used by fishing and Ice-Strike logic.

Parser asymmetries:

- The **client ignores `TILESIZE`** and bulk-reads `MAPSIZEX*MAPSIZEY*10` bytes
  (MapData.cpp:823-824); the **server honors it** per record (Map.cpp:503, 524). Any
  non-10 TILESIZE file would desync the two readers (none shipped).
- The client keeps the full static map in `CTileSpr m_tile[752][752]` (MapData.h:65) â€”
  hard cap 752Ã—752; plus a 60Ã—55 sliding window of dynamic state `m_pData` (MapData.h:26-27,
  63) scrolled by `ShiftMapData` (MapData.cpp:892-954).
- The server allocates `new CTile[SizeX*SizeY]` and indexes every access as
  `x + y * m_sSizeY` â€” **the Y dimension is used as the row stride** (loader Map.cpp:525 and
  ~40 more sites, e.g. Map.cpp:186, Game.cpp:1407). Self-consistent, and invisible on square
  maps, but three shipped maps are non-square: `arejail`/`elvjail` 200Ã—120 and `bisle`
  274Ã—250 â€” see quirks #1.

Measured header values across all 79 server maps: sizes range 80Ã—80 (`fightzone4`) to
524Ã—524 (`middleland`); TILESIZE = 10 everywhere; only `arejail`, `elvjail` (200Ã—120) and
`bisle` (274Ã—250) are non-square.

Tile coordinate â†’ pixel: one tile = **32Ã—32 px**; the client converts with
`(tileX)*32 - 16`-style math (e.g. reference/original/Client/Game.cpp:40258-40259) and pans in 32px
steps (`ResponsePanningHandler`, Game.cpp:22527-22536).

**Modern mapping:** the asset compiler converts each `.amd` into a single JSON+binary map
asset consumed by *both* new client and server (one parser in `shared/`): header â†’ JSON
(width, height, provenance), tile records â†’ a tight binary blob (the 5 `int16`s as-is, or
split into layers). Attribute bits get named enum flags (`blocked`, `teleport`, `farm`);
`water` should be *baked by the compiler* from `floorSpriteId == 19` into an explicit flag so
the magic number dies at compile time. Reject non-square maps? No â€” fix the stride instead
and ledger the original aliasing behavior (quirk #1).

### 2.2 client static-map usage

`bGetIsLocateable` (MapData.cpp:956-969) mixes the two coordinate spaces: dynamic checks use
window-relative `m_pData[dX][dY]`, static walkability uses absolute `m_tile[sX][sY]` â€” by
design (static data is whole-map). The client treats `m_bIsMoveAllowed == false` as a wall
for local prediction only; the server is authoritative.

### 2.3 tile-sprite registry (what the `.amd` sprite ids mean)

`.amd` floor/object sprite ids index `m_pTileSpr[DEF_MAXTILES=1000]`
(reference/original/Client/Game.h:79). The registry is populated from named paks at fixed bases â€”
this table is the *only* binding between map data and pixels
(reference/original/Client/Game.cpp:3482-3532):

| base id | count | pak |
|---|---|---|
| 0 | 32 | `maptiles1` |
| 70 | 27 | `Sinside1` |
| 100 | 46 | `Trees1` |
| 150 | 46 | `TreeShadows` (tree id +50 = its shadow sheet, drawn together, Game.cpp:2277-2281) |
| 200 | 10 | `objects1` |
| 211 | 5 | `objects2` |
| 216 | 4 | `objects3` |
| 220 | 2 | `objects4` |
| 223 | 3 | `Tile223-225` |
| 226 | 4 | `Tile226-229` |
| 230 | 9 | `objects5` |
| 238 | 4 | `objects6` |
| 242 | 7 | `objects7` |
| 300 | 15 | `maptiles2` |
| 320 | 10 | `maptiles4` |
| 330 | 19 | `maptiles5` |
| 349 | 4 | `maptiles6` |
| 353 | 9 | `maptiles353-361` |
| 363 | 4 | `Tile363-366` |
| 367 | 1 | `Tile367-367` (fountains) |
| 370 | 12 | `Tile370-381` |
| 382 | 6 | `Tile382-387` |
| 388 | 15 | `Tile388-402` |
| 403 | 3 | `Tile403-405` |
| 406 | 16 | `Tile406-421` |
| 422 | 8 | `Tile422-429` |
| 430 | 14 | `Tile430-443` |
| 444 | 1 | `Tile444-444` |
| 445 | 17 | `Tile445-461` |
| 462 | 12 | `Tile462-473` |
| 474 | 5 | `Tile474-478` |
| 479 | 10 | `Tile479-488` |
| 489 | 34 | `Tile489-522` (Drunken City) |
| 523 | 8 | `Tile523-530` (Rampart) |
| 531 | 10 | `Tile531-540` (GodH + bridge) |
| 541 | 5 | `Tile541-545` (GodH) |
| 1+50, 5+50 | 2 | `structures1` sprites 1/5 loaded into shadow slots 51/55 (Game.cpp:3485-3486) |

Ids 100-145 (trees) get special draw paths: object ids `<100` or `>=200` draw as plain
objects; 100-199 are trees with shadow pairing and the "hide tree when it covers the player"
substitution table at Game.cpp:2268-2281 (low-detail mode swaps in canonical trunks
`m_pTileSpr[104/109/123/132]`, chosen by id ranges `<111`, `<123`, `<132`).

**Modern mapping:** the compiler must emit this registry as data
(`stage/maps/tile-registry.json`: id â†’ {pak, sprite, class: floor/object/tree/shadow}) and
validate every `.amd` id against it (report ids with no registered sprite â€” id 19 water, ids
46-69 etc. have gaps in the original too; unknown ids simply drew nothing via null check at
Game.cpp:2194).

### 2.4 server per-map `.txt` (`__bReadMapInfo`, reference/original/HGServer/Game.cpp:21925-23813)

Tokenized with seps `"= \t\n"`. Keyword â†’ record table (keyword match lines
Game.cpp:23620-23790; `[END-MAP-INFO]` stops parsing, 23786-23789). Fields are consumed in
order after each keyword:

| keyword | fields in order | stored in / notes |
|---|---|---|
| `teleport-loc` | srcX, srcY, destMapName(â‰¤10), destX, destY, dir | `CTeleportLoc` (cases at 21992-22067); dir 1-8 = facing after teleport, 5=south default |
| `waypoint` | index, x, y | `m_WaypointList[200]` (22071-22118); duplicate index = fatal |
| `npc` | name(â‰¤20), moveType, wp0â€¦wp9 (10 waypoint indices), namePrefixChar | spawns a fixed NPC at load (22120-22165); internal name = `XX<n>` with first char replaced by prefix (22162-22164). moveType per `DEF_MOVETYPE*`: the 2.24 data uses 1 (random) |
| `random-mob-generator` | enabled(0/1), level | map-wide mob gen level (22179-22206) |
| `maximum-object` | maxMobs | `m_iMaximumObject` (22208-22220) |
| `npc-avoidrect` | index, left, top, right, bottom | mob-gen exclusion rects `m_rcMobGenAvoidRect[50]` (22222-22295) |
| `spot-mob-generator` | index, type, then **type=1**: left, top, right, bottom, mobType, maxMobs; **type=2**: wp0â€¦wp9, mobType, maxMobs | (22297-22466; type switch at 22330-22333) |
| `map-location` | locationName(â‰¤10) | `m_cLocationName` â€” the *region* name the client uses for BGM/zone msgs |
| `initial-point` | index, x, y | spawn-in points `m_pInitialPoint[20]`; duplicate = fatal |
| `no-attack-area` | index, left, top, right, bottom | crusade no-attack rects `m_rcNoAttackRect[50]`; baked into tile attribute bits at load end (`_SetupNoAttackArea`, called 23809) |
| `fixed-dayornight-mode` | 0/1 | always-day flag |
| `fish-point` | index, x, y | `m_FishPointList[200]` |
| `max-fish` | n | concurrent fish cap |
| `type` | n | map type: 0 normal, 1 no-penalty-no-reward (`DEF_MAPTYPE_*`, Map.h:46-47) |
| `level-limit` | n | min level â€” actually an *upper* boundary for entry restriction pair |
| `mineral-generator` | enabled(0/1), level | mining |
| `mineral-point` | index, x, y | `m_MineralPointList[200]` |
| `max-mineral` | n | concurrent mineral cap |
| `upper-level-limit` | n | |
| `strategic-point` | index, side, value, x, y | crusade strategic points (sample header `//strategic-point-Num-Side-Value--X----Y`, middleland.txt) |
| `energy-sphere-creation-point` | index, type, x, y | |
| `energy-sphere-goal-point` | index, result, aresdenX, aresdenY, elvineX, elvineY | |
| `energy-sphere-auto-creation` | *(no fields)* | sets flag immediately (23715-23719) |
| `strike-point` | index, dX, dY, hp, effX1,effY1 â€¦ effX5,effY5, relatedMapName | 15 sub-cases (23005-23183 region) |
| `item-event` | index, itemName, amount, totalNum, month, day | **only 6 fields parsed** (23184-23260); the file's documented `type` and `mob_list â€¦ EOL` columns are dead tokens (quirk #11) |
| `mobevent-amount` | n | (23264-23277) |
| `ApocalypseMobGenType` | n | (23279-23289) |
| `ApocalypseBossMob` | npcID, rectX1, rectY1, rectX2, rectY2 | (23291+) |
| `DynamicGateType` / `DynamicGateCoord` | type / rect+destmap+dest coords | dynamic gates |
| `RecallImpossible`, `ApocalypseMap`, `CitizenLimit`, `HeldenianMap`, `HeldenianModeMap` | single value/flag | |
| `HeldenianTower` | typeID, side, x, y | `m_stHeldenianTower[200]` |
| `HeldenianWinningZone` | x, y | |
| `HeldenianGateDoor` | dir, x, y | `m_stHeldenianGateDoor[200]` |

Hardcoded name-based behavior (not in any file): maps whose *name* starts `fightzone` are
fight zones, name `icebound` gets snow (Game.cpp:21952-21956).

Measured data shape: max 91 `teleport-loc` per map (ARESDEN.TXT), well under the
`DEF_MAXTELEPORTLOC 200` cap (Map.h:25) â€” but note the index increments are unchecked
(quirk #6).

**Modern mapping:** compile each `.txt` into the same per-map JSON as Â§2.1 (sections:
`teleports[]`, `waypoints[]`, `staticNpcs[]`, `mobGenerators[]`, `points{fish,mineral,â€¦}`,
`crusade{}`, `heldenian{}`, `flags{}`). The name-prefix special cases (`fightzone*`,
`icebound`) become explicit JSON flags emitted by the compiler.

### 2.5 what travels over the wire (for completeness, owned by the protocol doc)

The client's dynamic view of a map is streamed (`iComposeInitMapData`,
reference/original/HGServer/Game.cpp:2382+, client `_ReadMapData`); the `.amd` is only the static
layer. The server also pushes entire config files to the client at login â€” see Â§3.1.

---

## 3. server data tables â€” `reference/original/Files/GameConfigs/`

All loaded in `CGame::bInit` (reference/original/HGServer/Game.cpp:796-920). The `_bDecode*` family
reads via a fixed `char cData[50000]` stack buffer (e.g. Game.cpp:8149-8161) â€” any config
over 50,000 bytes smashes the stack (largest shipped: Item3.cfg 22,061 B; see quirk #7).

### 3.1 Item.cfg / Item2.cfg / Item3.cfg â€” item stat table

Parser `_bDecodeItemConfigFileContents` (reference/original/HGServer/Game.cpp:8140-8520). Trigger
token: any token starting `Item` (8491); `[ENDITEMLIST]` stops (8496). The three files are
one logical table split for the 50,000-byte send limit; ids must be globally unique
(duplicate id = fatal, 8189-8195). Array `m_pItemConfigList[DEF_MAXITEMTYPES=5000]`
(Game.h:64) â€” **id unchecked against 5000**.

Record = 26 tokens after `Item =`:

| # | field | notes |
|---|---|---|
| 1 | IDnum | array index; also stored as `m_sIDnum` |
| 2 | Name | â‰¤20 chars; identity key for crafting/shops (`memcmp â€¦, 20`, Game.cpp:8532) |
| 3 | ItemType | use class (consume/equip/â€¦) |
| 4 | EquipPos | |
| 5 | ItemEffectType | |
| 6-11 | ItemEffectValue1â€¦6 | dice/values per effect type |
| 12 | MaxLifeSpan | |
| 13 | SpecialEffect | |
| 14 | Sprite | item-pak sheet id |
| 15 | SpriteFrame | frame in sheet |
| 16 | Price | **negative â‡’ `m_bIsForSale=false`, stored as `abs(price)`** (8357-8362) |
| 17 | Weight | |
| 18 | ApprValue | appearance value (equip visual variant) |
| 19 | Speed | |
| 20 | LevelLimit | |
| 21 | GenderLimit | field name typo'd `m_cGederLimit` in the error path (8412) |
| 22 | SpecialEffectValue1 | error msg calls it `SM_HitRatio` (8426) |
| 23 | SpecialEffectValue2 | error msg `L_HitRatio` (8438) |
| 24 | RelatedSkill | |
| 25 | Category | |
| 26 | ItemColor | error msg wrongly says `Category` (8474) |

Sample (reference/original/Files/GameConfigs/Item.cfg):
`Item = 1 Dagger 1 8 1 1 5 0 1 4 0 300 0 1 0 25 200 1 0 0 0 0 -10 7 1 0`.

**The same files are pushed verbatim to every client at login** via
`bSendClientConfig` â†’ `MSGID_ITEMCONFIGURATIONCONTENTS` (server Game.cpp:2274-2276,
2330-2380; raw file bytes after a 6-byte header). The client parses them with its own
26-field copy of the decoder into its `m_pItemConfigList`
(reference/original/Client/Game.cpp:2571-3046, dispatch at 3053-3055). So the item table is *shared
data with server-authoritative distribution* â€” the client's `contents` files do **not**
define item stats (client NetMessages.h:352 comment "unused by client" is stale).

**Modern mapping:** one `stage/items.json` compiled from all three files; symbolic ids per
decisions.md *item system direction*; the negative-priceâ†’not-for-sale encoding becomes an
explicit `forSale: false`. Wire push is replaced by a version/hash handshake (ledger entry â€”
byte-compat layer may still need to emit the legacy push).

### 3.2 NPC.cfg â€” monster/NPC stat table

Parser `_bDecodeNpcConfigFileContents` (reference/original/HGServer/Game.cpp:16444-16900). Trigger:
token starting `Npc` (16826). Entries fill `m_pNpcConfigList[DEF_MAXNPCTYPES=200]`
*sequentially* (not keyed by an id column); lookups are by name. 27 cases:

| # | field | # | field |
|---|---|---|---|
| 1 | Name (â‰¤20, fatal if longer, 16482-16487) | 15 | ActionLimit |
| 2 | sType (sprite/type id) | 16 | ActionTime (ms) |
| 3 | HitDice | 17 | ResistMagic |
| 4 | DefenseRatio | 18 | MagicLevel |
| 5 | HitRatio | 19 | DayOfWeekLimit |
| 6 | MinBravery | 20 | ChatMsgPresence |
| 7 | **ExpDiceMin** | 21 | TargetSearchRange |
| 8 | **ExpDiceMax** | 22 | RegenTime |
| 9 | **GoldDiceMin** | 23 | Attribute |
| 10 | **GoldDiceMax** | 24 | AbsDamage |
| 11 | AttackDiceThrow | 25 | MaxMana |
| 12 | AttackDiceRange | 26 | MagicHitRatio |
| 13 | Size | 27 | AttackRange |
| 14 | Side | â€” | *(28th column `AreaSize` in the file is never parsed)* |

âš  The file's own header comment (`;-----Name---Type--HitDice--DR--HR--MinBrvy--GoldMin--
GoldMax-ExpMin--ExpMax-â€¦`, NPC.cfg line 6) lists **Gold before Exp â€” the parser reads Exp
before Gold** (cases 7-10, Game.cpp:16545-16600). The parser is what shipped; the columns the
comment calls GoldMin/GoldMax are actually experience dice. Quirk #2.

**Modern mapping:** `stage/npcs.json`; rename fields to what the *parser* means; carry the
ignored `AreaSize` column into provenance notes only.

### 3.3 Magic.cfg â€” spell table

`_bDecodeMagicConfigFileContents` (reference/original/HGServer/Game.cpp:21127-21455). Trigger `magic`
(21429). `m_pMagicConfigList[DEF_MAXMAGICTYPE]` (Game.h:888), index = first field, duplicate
fatal, **no bound check**. 21 fields after `magic =`:
`id, name(â‰¤30, CMagic m_cName[31] Magic.h:58), type, delayTime, lastTime(duration),
v1(mana), v2, v3 (range pair), v4â€¦v6 (effect), v7â€¦v9, v10â€¦v12, intLimit, goldCost,
category, attribute`.
Sample: `magic = 0 Magic-Missile 1 0 0 8 1 1 1 8 0 0 0 0 0 0 0 18 100 1 2`.

### 3.4 Skill.cfg â€” skill table

`_bDecodeSkillConfigFileContents` (reference/original/HGServer/Game.cpp:21456-21630). Trigger `skill`
(21613). `m_pSkillConfigList[DEF_MAXSKILLTYPE=60]` (Client.h:36 server side too), index =
first field. 9 fields: `id, name(â‰¤20), type, value1â€¦value6`.
Sample: `skill = 0 Mining 1 1 6 0 0 0 0`.

### 3.5 potion.cfg â€” alchemy (potions) + crafting

`_bDecodePortionConfigFileContents` (reference/original/HGServer/Game.cpp:36073-36270). Two record
types into two arrays of `CPortion` (`m_pPortionConfigList` / `m_pCraftingConfigList`,
`DEF_MAXPORTIONTYPES=500` Game.h:104):

- trigger `potion` â€” compared with **5 bytes only** (`memcmp(token,"potion",5)`, 36246) so
  `potio*` anything matches;
- trigger `crafting` (8 bytes, 36251).

16 fields each: `index, name, sArray[0..11] (6 pairs of ingredient itemID + count;
-1 0 = empty slot), skillLimit (min alchemy skill), difficulty`.
Sample: `potion = 1 RedPotion 220 1 192 1 191 1 -1 0 -1 0 -1 0 20 10` â€” ingredient ids
reference Item.cfg ids (220 = water flask etc.).

### 3.6 Quest.cfg

`_bDecodeQuestConfigFileContents` (reference/original/HGServer/Game.cpp:39066-39440). Trigger `quest`.
`m_pQuestConfigList[DEF_MAXQUESTTYPE=200]` (Game.h:107), indexed by field 1, duplicate
fatal. 27 fields:

`index, side(1=aresden 2=elvine), type, targetType, maxCount, from(assigning NPC), minLevel,
maxLevel, requiredSkillNum, requiredSkillLevel, timeLimit, assignType,
rewardType1, rewardAmount1, rewardType2, rewardAmount2, rewardType3, rewardAmount3
(39264-39325), contribution, contributionLimit, responseMode, targetName(string),
x, y, range, questID, reqContribution (39336-39421)`.

Sample: `quest = 1 1 1 56 20 4 11 20 -1 -1 -1 -1 -1 100 90 200 90 100 2 20 1 arefarm 0 0 0 354 0`.

### 3.7 builditem.cfg â€” manufacturing recipes (server)

`_bDecodeBuildItemConfigFileContents` (reference/original/HGServer/Game.cpp:40107-40480). Trigger
`BuildItem` (40467). `m_pBuildItemList[DEF_MAXBUILDITEMS=300]` (Game.h:57), sequential. 23
fields: `name, skillLimit,` then 6 Ã— `(materialItemID, materialItemCount, materialItemValue)`
(40164-40390), then `averageValue (40392-40404), maxSkill (40406-40418), attribute
(40420-40429)`.

On record end the recipe is validated against the item table by **name** via `_bInitItemAttr`
(40434-40444); missing item = fatal. `m_iMaxValue` is computed, not stored:
`maxValue = Î£(materialItemValue[i] * 100)` (40440-40441).

Note the client has its *own* recipe file with a different schema (Â§5.4) â€” ids here,
names there.

### 3.8 DupItemID.cfg â€” duped-item kill list

`_bDecodeDupItemIDFileContents` (reference/original/HGServer/Game.cpp:41238-41380). Trigger
`DupItemID`. `m_pDupItemIDList[DEF_MAXDUPITEMID=100]` (Game.h:133). 6 fields:
`index, touchEffectType, touchEffectValue1, touchEffectValue2, touchEffectValue3, price(WORD)`.
Matches live items whose hidden `TouchEffect` serial triple equals an entry (dupe
fingerprint); price is the original value for logging. Sample:
`DupItemID = 1 2 20241 14678 9989 300000`.

### 3.9 Settings.cfg

`bReadSettingsConfigFile` (reference/original/HGServer/Game.cpp:5205-5493). Single-value keys, with
hard defaults applied when the parsed value is 0:

| key | var | default-if-0 / range note |
|---|---|---|
| `primary-drop-rate` | `m_iPrimaryDropRate` | "1..10000" (validation actually checks *string length* â‰¤10000 â€” vacuous, 5240) |
| `secondary-drop-rate` | `m_iSecondaryDropRate` | same vacuous check |
| `enemy-kill-mode` | `m_bEnemyKillMode` | `classic`/`CLASSIC` false, `deathmatch` true; anything else fatal |
| `enemy-kill-adjust` | `m_iEnemyKillAdjust` | EK per enemy kill |
| `admin-security` | `m_bAdminSecurity` | `on`/`off` |
| `monday-raid-time` â€¦ `sunday-raid-time` | `m_sRaidTime*` | minutes; 0 â†’ 3/3/3/3/10/45/60 (5324-5377) |
| `log-chat-settings` | `m_bLogChatOption` | player=1 gm=2 all=3 none=4 |
| `summonguild-cost` | `m_iSummonGuildCost` | gold |
| `slate-success-rate` | `m_sSlateSuccessRate` | %; 0 â†’ 14 (checked *after* logging, 5414-5419) |
| `character-stat-limit` | `m_sCharStatLimit` | 0 â†’ 200 |
| `character-skill-limit` | `m_sCharSkillLimit` | 0 â†’ 700 |
| `rep-drop-modifier` | `m_cRepDropModifier` | <0 â†’ 0 |
| `admin-security-code` | `m_cSecurityNumber` | â‰¤10 chars kept |
| `max-player-level` | `m_iPlayerMaxLevel` | 0 â†’ 180 |

The shipped file also contains `rare-drop-rate`, `jail-mode`, `farm-mode`,
`neutral-creatures` â€” **no parser reads these keys**; they are silently dead (quirk #9).

### 3.10 AdminList.cfg / AdminSettings.cfg / BannedList.cfg

- `AdminList.cfg`: `verified-admin = <GMName>` entries, `bReadAdminListConfigFile`
  (Game.cpp:50372-50439), `m_stAdminList[DEF_MAXADMINS=50]`. Length is clamped into a local
  `len` â€¦ which is then **ignored**; the `memcpy` uses `strlen(token)` (50414-50417) â€”
  overflow for names >10 chars (quirk #5).
- `BannedList.cfg`: `banned-ip = <ip>` entries (50441-50508), `DEF_MAXBANNED=500`; same
  clamp-then-ignore bug at 50483-50486. The server also *appends* to this file at runtime
  when banning (Game.cpp:397).
- `AdminSettings.cfg`: `Admin-Level-/<command> = <minAdminLevel>` â€” 43 keys mapped in
  `bReadAdminSetConfigFile` (Game.cpp:49034-49590, keyword table 49543-49590ish; full key
  list mirrors the shipped file: `/kill /revive /closecon /checkrep /who /energysphere
  /shutdownthisserverrightnow /setobservermode /shutup /attack /summondemon /summondeath
  /reservefightzone /createfish /teleport /checkip /polymorph /setinvi /setzerk /setfreeze
  /gns /setattackmode /unsummonall /unsummondemon /summonnpc /summonall /summonplayer
  /disconnectall /enableadmincreateitem /createitem /storm /weather /setstatus /goto
  /monstercount /setforcerecalltime /unsummonboss /clearnpc /time /send /summonguild
  /checkstatus /cleanmap`), each with a hardcoded default if the value string is empty/too
  long.

### 3.11 Crusade.cfg â€” crusade structure registry

`bReadCrusadeStructureConfigFile` (Game.cpp:5496-5619). Trigger `crusade-structure`.
`m_stCrusadeStructures[DEF_MAXCRUSADESTRUCTURES=300]` (GlobalDef.h:37). 5 fields:
`index, mapName, type, x, y`. Sample: `crusade-structure = 1 aresden 40 145 128`.

### 3.12 Schedule.cfg â€” event scheduling

`bReadScheduleConfigFile` (Game.cpp:47185-47370). Keys:

- `crusade-server-name = <name>` / `apocalypse-server-name = <name>` â€” if equal to this
  server's `game-server-name`, this HG instance is the war/apocalypse starter;
- `crusade-schedule = day hour minute` (day 0-6 = Sunday-based `wDayOfWeek`,
  match at 47031-47033) â†’ `m_stCrusadeWarSchedule[DEF_MAXSCHEDULE=10]`;
- `apocalypse-schedule-start` / `-end = day hour minute` â†’ `DEF_MAXAPOCALYPSE=7` slots;
- `Heldenian-schedule = day startHour startMin endHour endMin` â†’ `DEF_MAXHELDENIAN=10`.

âš  All four list types share **one** `iIndex` counter (47193, incremented at 47254, 47277,
47300, 47331) â€” interleaving types in the file burns slots in the other lists (quirk #8).

### 3.13 notice.txt and Noticement.txt

- `notice.txt` â€” rotating broadcast lines: tokens after `notify_msg` with seps `"=\t\n;"`
  (`bReadNotifyMsgListFile`, Game.cpp:33365-33427; â‰¤`DEF_MAXNOTIFYMSGS=300`). Every
  `DEF_NOTICETIME` a random entry (never the same twice in a row, 33440-33442) is broadcast;
  **never sent if â‰¤1 entries exist** (33435).
- `Noticement.txt` (shipped lowercase `noticement.txt`) â€” full news/help text pushed to the
  client at login (`RequestNoticementHandler(int)`, Game.cpp:41490-41525: raw file bytes after
  6-byte `MSGID_RESPONSE_NOTICEMENT|CONFIRM` header). The client writes the payload to
  `contents\contents1000.txt` and displays it as dialog page 1000
  (reference/original/Client/Game.cpp:22451-22472, F1 news). A size-compare variant
  (`RequestNoticementHandler(int, char*)`, 41449-41488, replying 6-byte CONFIRM when the
  client's reported file size matches) exists but its dispatch is commented out
  (Game.cpp:11553-11554); the client still sends `MSGID_REQUEST_NOTICEMENT` with its local
  file size on first connect (client Game.cpp:40304-40313) â€” effectively ignored.

### 3.14 GServer.cfg and GMaps.cfg (`reference/original/Files/`)

One parser, two modes: `bReadProgramConfigFile(cFn, ismaps)` (Game.cpp:4973-5203).

- `GServer.cfg` (`ismaps=false`): `game-server-name` (â‰¤10), `game-server-port`,
  `log-server-address` (â‰¤20), `internal-log-server-port`, `gate-server-address`,
  `gate-server-port`, `game-server-internal-address` (â‰¤15), `game-server-external-address`,
  `game-server-address`, `game-server-mode` (`lan`â†’1 / `internet`â†’2; empty = fatal,
  5196-5200), `gate-server-dns` / `log-server-dns` (`true`/else).
- `GMaps.cfg` (`ismaps=true`): repeated `game-server-map = <nameâ‰¤10>` â€” each immediately
  `_bRegisterMap`s (loads `.amd` + `.txt`, Â§2). Shipped file hosts all 79 maps in one
  instance.

### 3.15 server-written runtime data (formats it later re-reads)

| file | writer/reader | format |
|---|---|---|
| `Accounts\AscII<C>\<account>.txt` (`<C>` = ASCII code of first letter) | LoginServer (account create reference/original/HGServer/LoginServer.cpp:1002-1060; login 237-396; mutate 1090-1227) | text: `account-name = X`, `account-password = X`, `[CHARACTERS]`, â‰¤4 Ã— `account-character = <name>`; password change / char delete are done by raw byte splicing of the file (1160-1221) |
| `Characters\AscII<C>\<char>.txt` | save: LoginServer.cpp:1357-1400 + Game.cpp player save 5621-8139; load: `_bDecodePlayerDatafileContents` (Game.cpp:5621) | text key-value, ~80 `character-*`/`item-*`/`magic-mastery`/`skill-*` keys (full keyword table at Game.cpp:7279-7404), terminated `[EOF]`; items serialized as `character-item =` blocks with positions, equip flags as `item-equip-status`, etc. |
| `Guilds\AscII<C>\<guildname>.txt` | Game.cpp:4891 | guild roster text |
| `GameData\OccupyFlag.txt` | write 42922, read `_bDecodeOccupyFlagSaveFileContents` 37962 | crusade occupy flags (`flag = mapname x y side EKnum DOI` style records) |
| `GameData\CrusadeGUID.txt` | `bReadCrusadeGUIDFile` 44578: keys `crusade-GUID`, winner side | |
| `GameData\ApocalypseGUID.txt` / `HeldenianGUID.txt` | 51008 / 51065 | same single-value pattern |
| `GameLogs\*.txt` | 4697-4704 | append-only logs (not re-read) |
| `Character_<M>_<D>_<H>_<Min>\` dump dirs | Game.cpp:36673 | char-file backups |

**Modern mapping:** persistence is out of scope for the asset compiler (accounts/chars move
to a real store later), but the *formats* must be readable by a `tools/` importer for save
migration. The GUID files become rows in server state storage.

---

## 4. client data â€” `reference/original/Helbreath/CONTENTS/` (70 files)

Loaded in `CGame::bInit` (reference/original/Client/Game.cpp:615-755) or lazily per dialog.

### 4.1 login.cfg

`bReadLoginConfigFile("contents\\login.cfg")` (Game.cpp:14306-14377; call 625). Keys:
`log-server-address` (â‰¤15 chars), `log-server-port`, `game-server-port`;
`game-server-mode` parsing **commented out** (14363). Any failure silently falls back to
compiled-in `DEF_SERVER_IP`/`DEF_SERVER_PORT`/`DEF_GSERVER_PORT` (14371-14376; also the
stub `bReadIp`, 14298-14304). `reference/original/CONTENTS/LOGIN.CFG` is a standalone sample with the
same 3 keys.

### 4.2 ItemName.cfg â€” wire-name â†’ display-name map

`bReadItemNameConfigFile` (Game.cpp:22546-22604; call 630). Seps `"=\n"` (note: **no
space**): a line `Item=Dagger===================Dagger=` tokenizes as
`Item`, `Dagger`(origin name), `Dagger`(display name) â€” the `=` runs are collapsed padding.
Trigger: token starting `Item` (4-byte memcmp, 22592). Stored sequentially in
`m_pItemNameList[]` as `(m_cOriginName, m_cName)`. Display names therefore cannot contain
`=` or newline; spaces are fine (`Short Sword`).

### 4.3 MAGICCFG.TXT â€” client spell display config

`bInitMagicCfgList` (Game.cpp:8048-8199; call 637; path built as `contents\\magiccfg.txt`,
8065-8070). Trigger `magic`. `m_pMagicCfgList[DEF_MAXMAGICTYPE=100]` (Game.h:95), index =
field 1, duplicate id = fatal, **no bound check**. 9 fields:
`id, name, value1(manaCost), value2(reqInt), value3(goldCost), value4, value5(skipped),
value6(skipped), isVisible(0/1)` â€” cases 7 and 8 consume tokens without storing
(8156-8162). File header: `//-----Num-Name----ManaCost--ReqInt--Cost----OnMenu`.

### 4.4 SKILLCFG.TXT â€” client skill display config

`bInitSkillCfgList` (Game.cpp:8223-8331; call 642; `contents\\Skillcfg.txt`). Trigger
`skill`. `m_pSkillCfgList[DEF_MAXSKILLTYPE=60]` (Game.h:96). 5 fields:
`id, name, isUseable(0/1), useMethod`.

### 4.5 BItemcfg.txt â€” client crafting recipe display; CItemcfg.txt â€” dead file

`_bDecodeBuildItemContents` (Game.cpp:21959-21998) â†’ `__bDecodeBuildItemContents`
(22189-22303). Trigger `BuildItem` (9-byte memcmp). `m_pBuildItemList[DEF_MAXBUILDITEMS=100]`
(Game.h:98). 17 fields:
`name, skillLimit,` 6 Ã— `(elementName, elementCount)` (`xxx 0` = empty slot),
`sprH, sprFrame, maxSkill`.
This is the *display* duplicate of the server's builditem.cfg (Â§3.7) keyed by **names**
instead of item ids; the manufacturing dialog cross-checks inventory by name
(`_bCheckBuildItemStatus`, 22001-22187) and skill 13 (`m_cSkillMastery[13]`, 22015).

`CItemcfg.txt` (crafting/`CraftItem` lines, the Â§3.5 crafting recipes in name form) is
**referenced by no code in this client** â€” `grep Itemcfg` hits only `BItemcfg`
(Game.cpp:21977). Dead data shipped to players.

### 4.6 contents%d.txt â€” shop pages, dialog text, agreement, news

One numeric namespace, three loaders:

- **Shop inventories** â€” `_LoadShopMenuContents(cType)` â†’
  `contents<cType>.txt` (Game.cpp:7696-7728), parsed by
  `__bDecodeContentsAndBuildItemForSaleList` (7730-7850) into
  `m_pItemForSaleList[DEF_MAXMENUITEMS=140]` (Game.h:92). Trigger: token starting `Item`
  (**4-byte memcmp against "ItemForSale"**, 7836). 19 fields:
  `name, itemType, equipPos, (effectType skipped), effV1â€¦effV6, maxLifeSpan,
  (maxFixCount skipped), sprite, spriteFrame, price, weight, (apprValue skipped), speed,
  levelLimit` â€” skipped fields are consumed but not stored (7762-7765, 7794-7797,
  7814-7817). File header in contents1.txt:
  `;-------Name---Type--EPos--Effect--ETValue---MaxLife--MFixC--Sprite--SFrame--Price--Wgt--ApprV-Speed-LevelLimit`.
  Shipped shop pages: `contents1.txt`, `contents2.txt`, `contents907.txt`. The dialog-open
  path passes the server-chosen page id (EnableDialogBox case 11, Game.cpp:16855-16868).
  âš  The buy request sends the *name and stats the client read from this file*; the server
  re-derives the item by name â€” shop contents are client-side data with server-side price
  authority.
- **NPC talk / text pages** â€” `_LoadTextDlgContents(cType)` (17598-17642) and
  `_iLoadTextDlgContents2` (17646-17692): the whole file split on `\n` into
  `m_pMsgTextList[DEF_TEXTDLGMAXLINES=300]` lines, displayed verbatim in dialog 18. Page ids
  observed in data: 0-27 (system/agreement/news), 121-226 (quest/NPC talk), 500, 800-813
  (shop-keeper talk), 900-912, 1000 (news, see below), `Contents217-219` (uppercase C).
- **Agreement** â€” `_LoadAgreementTextContents(0)` (24067-24116) reads `contents0.txt`
  line-wise into `m_pAgreeMsgTextList`.
- **contents1000.txt** â€” *written* by the client from the server's Noticement push
  (22461-22464, see Â§3.13), then displayed via the text-dialog loader. The contents dir must
  be writable.

### 4.7 GameMsgList.txt â€” client UI message strings

`_LoadGameMsgTextContents` (17697-17748): split on `";\n"` into
`m_pGameMsgList[DEF_MAXGAMEMSGS=300]`; messages referenced by hard index all over the UI
(e.g. index 15/16 at 18188-18190). This is the closest thing the original has to a string
table; the trailing `;` per line is the separator, not content.

### 4.8 badword.txt and Curse.txt â€” XOR-obfuscated word lists

Both are obfuscated on disk and decoded to a temp file at startup, then deleted
(Game.cpp:736-749):

```
_iConvertFileXor(src, dst, key=35)            reference/original/Client/Misc.cpp:295-340
  bytes 0-9:   header, each non-zero byte XOR 20 (0x14) â†’ ASCII decimal payload length
  bytes 10-N:  payload, each byte XOR 35 (0x23)
  validation:  atoi(decodedHeader) must equal fileSize-10, else fail (Misc.cpp:331)
```

(Verified against the shipped files: `badword.txt` header `25 20 25` â†’ "141" = 151-10.)

- decoded `badword.tmp` â†’ `CGameMonitor::iReadBadWordFileList`
  (reference/original/Client/GameMonitor.cpp:27-60): tokens split on `"/,\t\n"` (so `/`-separated
  word lists), â‰¤`DEF_MAXBADWORD` entries; used as *prefix* match on names
  (`bCheckBadWord`, 62-75).
- decoded `Curse.tmp` â†’ `CCurse::LoadCurse` (reference/original/Client/Curse.cpp:28-49): line-wise;
  lines starting `$` or `;` are comments (the one real comment convention in the codebase);
  concatenated into a 7000-byte buffer used by the chat curse filter (with Shift-JIS
  awareness in `filterChar`, 51-76 â€” Japanese-build leftover).
- Startup integrity: a *raw* `CONTENTS\badword.txt` must exist (release builds) or the
  client exits (`bCheckImportantFile`, Game.cpp:8201-8208).

**Modern mapping (whole Â§4):** all of CONTENTS becomes compiled JSON: `stage/lang.json`
absorbs GameMsgList + dialog/agreement pages (string-ID map per decisions.md rule 3);
shops become `stage/shops.json` (compiler joins the 19-field page entries against the item
table and *reports* stat drift between contents pages and Item.cfg); ItemName.cfg display
names fold into the unified item schema; badword/curse lists become plain JSON arrays â€”
the XOR obfuscation is dropped (compiler decodes it once; document key 35/20 for the
importer only).

---

## 5. sounds & music

### 5.1 effect/voice WAVs â€” `reference/original/Helbreath/SOUNDS/` (227 files)

There is **no sound-id table file**; the table is the filename convention plus loader loops
(reference/original/Client/Game.cpp:4092-4105), all loaded at startup when sound is on:

| prefix | loaded ids | array | meaning |
|---|---|---|---|
| `C%d.wav` | 1-24 | `m_pCSound[]` | character voices/footsteps (24 files present) |
| `M%d.wav` | 1-156 | `m_pMSound[]` | monster + misc (151 files present; **M104, M136-M139 missing**) |
| `E%d.wav` | 1-53 | `m_pESound[]` | effects/UI/magic (52 files present; **E48 missing**) |

Arrays sized `DEF_MAXSOUNDEFFECTS=200` (Game.h:81, 828-830). Missing files load as silent
buffers (CSoundBuffer keeps a null DSB and `Play` no-ops) â€” the remake must tolerate the same
gaps. Playback: `PlaySound(cType,'C'|'M'|'E', iNum, iDist, lPan)`
(Game.cpp:20881-20915) with distance attenuation:
`vol = (m_cSoundVolume-100)*20 - 200*min(iDist,10)`, clamped to [-10000, 0], **skipped
entirely if vol â‰¤ -2000** (20896) â€” DirectSound hundredths-of-dB units. Buffers idle >30 s
are released (`ReleaseUnusedSprites`, 14398-14407).

WAV parsing (`CSoundBuffer::bCreateBuffer_LoadWavFileContents`,
reference/original/Client/SoundBuffer.cpp:103-160, header struct 12-27): assumes the **fixed canonical
44-byte PCM header** (`RIFF`,size,`WAVE`,`fmt `,16,1,channels,rate,bytes/sec,align,bits,
`DATA`,dataSize) â€” files with extra chunks (LIST/INFO, fact) would be misread. All shipped
WAVs are canonical.

### 5.2 music â€” `reference/original/Helbreath/MUSIC/` (11 WAVs, looped BGM)

Same `CSoundBuffer` path (single-load mode), looping, volume
`(m_cMusicVolume-100)*20` clamped [-10000,0] (`StartBGM`, Game.cpp:30947-30986). Track
selection is hardcoded on the current *location name* prefix (30959-30972):

| location prefix | file |
|---|---|
| (Xmas weather â‰¥4) | `music\Carol.wav` |
| `aresden` | `aresden.wav` |
| `elvine` | `elvine.wav` |
| `dglv`, `middled1`, `maze` | `dungeon.wav` |
| `middleland`, `inferniaA/B` | `middleland.wav` |
| `druncncity` | `druncncity.wav` |
| `abaddon` | `abaddon.wav` |
| anything else | `MainTm.wav` |

`Carol0/1/2.wav` exist on disk but are unreferenced by this client.

**Modern mapping:** miniaudio (decisions.md); compiler emits `stage/sounds.json` manifest
mapping symbolic ids (`"monster.slime.die"`) to files, preserving the C/M/E numeric ids as
provenance + a legacy-id lookup (combat code ports reference numeric ids). BGM map goes
data-driven: per-map `music` key emitted into the map JSON, replacing the prefix switch.

---

## 6. fonts â€” `reference/original/Helbreath/FONTS/` (.FNT) and what's actually used

**No code in the client or server references `.fnt`/`FONTS` at all** (verified by repo-wide
grep). The shipped files are Korean-client leftovers. Layout (from file sizes + hexdump;
no loader exists to confirm):

| file | size | inferred layout |
|---|---|---|
| `ENG00.FNT` | 2,048 B | 128 glyphs Ã— 16 B = 8Ã—16 px, 1bpp, 1 byte/row (glyph shapes visible in hexdump) |
| `ENG1.FNT`, `ENG2.FNT` | 4,096 B | 256 glyphs Ã— 16 B = 8Ã—16 px full codepage |
| `HAN3.FNT`, `Han4.fnt`, `Hangul00.fnt`, `Hangul01.fnt` | 11,520 B | 360 Ã— 32 B = 16Ã—16 px johab-style Hangul component sets (20 initialÃ—8 + 22 medialÃ—4 + 28 finalÃ—4 = 360) â€” classic KSSM layout, unconfirmed |

What the client actually renders text with:

1. **GDI font**: `CreateFont(16, â€¦, "Tahoma")` selected into the DirectDraw back-surface DC
   (reference/original/Client/DXC_ddraw.cpp:171-172, 584; `TextOut` wrapper 399-404). All `PutString*`
   text (Game.cpp:7989-8035) is GDI.
2. **Sprite font**: `sprfonts.pak` loaded at Game.cpp:675; drawn by the sprite-text routines
   around Game.cpp:7857-8047 with the static advance-width table `__cSpace[]`
   (Game.cpp:7853-7855) â€” per-ASCII-glyph widths baked in code, used for the stylized
   damage/level numbers and logo text.

**Modern mapping:** ignore `.FNT` (archive as provenance). Port: sprfonts.pak goes through
the normal sprite pipeline with `__cSpace` widths exported to its manifest; GDI Tahoma is
replaced by an SDL3-rendered TTF or a pre-baked bitmap font atlas â€” pick one in the client
design doc; the 1999 look depends on Tahoma-11px-ish metrics (ledger item).

---

## 7. remaining binaries & non-asset files

- `reference/original/Helbreath/search.dll` â€” runtime helper next to the client exe; no import
  reference in the client source we build (likely a launcher/anti-cheat artifact). Opaque â€”
  not ported.
- `reference/original/Client/StrTok.lib`, vendored `DDRAW/DINPUT/DSOUND` `.LIB`s â€” link-time only.
- `reference/original/Files/HGserver.exe` â€” prebuilt 2.24b server; correctness oracle for Â§3 behavior.
- `reference/original/Tools/*.rar|zip` â€” community editors (AnMap = map editor for Â§2 formats); useful
  for cross-checking `.amd` interpretation, not shipped data.

---

## 8. asset-compiler ingestion checklist (condensed)

| source | compiler output | shared by |
|---|---|---|
| SPRITES/*.pak | PNG sheets + JSON manifests (decisions.md pipeline) | client |
| MAPDATA/*.amd (client+server copies byte-compared first) | per-map JSON + tile blob; baked `water`/`blocked`/`teleport`/`farm` flags | client+server |
| Files/MAPDATA/*.txt | merged into per-map JSON (spawns, teleports, points) | server |
| GameConfigs/Item*.cfg + CONTENTS/ItemName.cfg | `items.json` (unified schema, symbolic ids) | shared |
| GameConfigs/NPC.cfg | `npcs.json` (parser-true field names) | server (+client display subset) |
| GameConfigs/Magic.cfg + CONTENTS/MAGICCFG.TXT | `magic.json` (server fields + client display flags) | shared |
| GameConfigs/Skill.cfg + CONTENTS/SKILLCFG.TXT | `skills.json` | shared |
| GameConfigs/potion.cfg | `alchemy.json` (potion+crafting) | server |
| GameConfigs/builditem.cfg + CONTENTS/BItemcfg.txt | `recipes.json` (join by item id, verify the two agree; report drift) | shared |
| GameConfigs/Quest.cfg | `quests.json` | server |
| GameConfigs/{Settings,Crusade,Schedule,Admin*,Banned*,DupItemID}.cfg, GServer/GMaps.cfg | `run/` server config JSONs (live config, not assets) | server |
| CONTENTS/contents*.txt, GameMsgList.txt | `lang.json` + `shops.json` + `dialog/*.json` | client |
| CONTENTS/badword.txt, Curse.txt (XOR-decoded) | `filters.json` | shared |
| SOUNDS/, MUSIC/ | files copied + `sounds.json` manifest with legacy-id map | client |
| notice.txt / noticement.txt | server runtime data (news), not compiled assets | server |

Compiler validations worth automating from day one: cross-file referential integrity
(potion/builditem ingredient ids exist in items; shop entries match item stats; map tile ids
exist in tile registry; teleport dest maps exist), bounds (every indexed record < its
original array cap), and byte-identical re-emit of legacy formats for the wire-compat layer.

---

## quirks and bugs

1. **Server tile array stride uses height, not width.** Every tile access is
   `m_pTile + x + y*m_sSizeY` including the loader (reference/original/HGServer/Map.cpp:525, plus
   ~40 sites e.g. Map.cpp:186, Game.cpp:1407, 23563). Self-consistent, but on the three
   non-square maps (`arejail`/`elvjail` 200Ã—120, `bisle` 274Ã—250) distinct coordinates alias
   the same `CTile` â€” e.g. on arejail tile (130,0) and (10,1) are the same memory. Collision,
   item drops and owner tracking on those maps are subtly scrambled (bounds stay inside the
   allocation because SizeX > SizeY in all three). Bug-for-bug ledger candidate: fix stride,
   note divergence on those 3 maps.
2. **NPC.cfg column comment contradicts the parser.** File header says
   `GoldMin GoldMax ExpMin ExpMax`; parser reads Exp dice first (cases 7-10,
   reference/original/HGServer/Game.cpp:16545-16600). Whatever the columns were *intended* to be, the
   shipped numbers feed Exp first â€” port the parser order. The trailing 28th column
   (`AreaSize`) is parsed by nothing (last case is 27 = AttackRange, 16800-16812).
3. **`memcmp` prefix-keyword matching everywhere.** `"Item",4` (server 8491, client 7836 vs
   literal `"ItemForSale"`), `"potion",5` (36246), `"npc",3` shadowed by later
   `"npc-avoidrect",13` (23631/23644 â€” correct only due to `if` order). A reordering "cleanup"
   would silently change parsing. The compiler must replicate exact precedence when reading
   legacy files.
4. **Negative price = not-for-sale encoding** in Item.cfg (Game.cpp:8357-8362): sign is a
   flag, magnitude is the price. Easy to mis-port.
5. **AdminList/BannedList buffer overflow**: length clamped into `len` then ignored â€”
   `memcpy(..., strlen(token))` into 10/20-byte fields (Game.cpp:50414-50417, 50483-50486).
   A >10-char `verified-admin` corrupts the admin list struct.
6. **Unchecked record indices**: item id vs `DEF_MAXITEMTYPES` (8183-8196), magic id vs 100,
   skill id vs 60 (client too: m_pMagicCfgList/m_pSkillCfgList writes at client
   Game.cpp:8098-8104, 8271-8277), map-point indices (`waypoint`, `initial-point`,
   `fish-point`, â€¦) vs their array caps, `iTeleportLocIndex++` vs `DEF_MAXTELEPORTLOC`
   (22064). Config files are trusted input.
7. **50,000-byte stack buffer for config reads** (`char cData[50000]`,
   Game.cpp:8149-8161 and clones at 41247-41256): `ReadFile` writes `dwFileSize` bytes into
   it unchecked â€” a config >50 KB is a stack smash. Same constant caps the
   config-push-to-client packets (`G_cData50000`).
8. **Schedule.cfg shares one index across all schedule lists** (Game.cpp:47193-47331):
   crusade/apocalypse/heldenian entries consume slots from a single counter, so files mixing
   types waste capacity and the "too many" warnings fire early.
9. **Settings.cfg dead keys**: `rare-drop-rate`, `jail-mode`, `farm-mode`,
   `neutral-creatures` are in the shipped file but matched by no parser keyword
   (parser table Game.cpp:5461-5480) â€” silently ignored; also the "1 to 10000" validations
   test `strlen(token)`, not the value (5240, 5255) â€” vacuously true.
10. **Noticement truncation latency**: the client writes `contents1000.txt` on both CONFIRM
    and REJECT (client Game.cpp:22458-22464) with `fwrite(cp, strlen(cp), 1, â€¦)` â€” an empty
    CONFIRM payload truncates the local news file to 0 bytes. Harmless only because the
    server's size-compare dispatch is commented out (server Game.cpp:11553-11554) and the
    always-push path (41490) always includes content. Re-enabling the size handshake would
    make the news dialog blank on alternate logins.
11. **item-event trailing columns unparsed**: the map `.txt` `item-event` records document
    `type` and a `mob_list â€¦ EOL` (middleland.txt header comment) but the parser stops after
    `day` (Game.cpp:23184-23260); the leftover tokens (`0 WereWolf Cyclops â€¦ EOL`) fall back
    into the keyword matcher and happen to match nothing.
12. **Client ignores `.amd` TILESIZE** and hard-assumes 10 bytes/tile
    (reference/original/Client/MapData.cpp:823-824) while the server honors the header value
    (Map.cpp:503,524) â€” a non-10 file desyncs client and server collision.
13. **XOR converter error path leaks**: `_iConvertFileXor` returns false on header/size
    mismatch *after* opening the destination file without closing it, leaking the handle and
    leaving a 0-byte tmp (Misc.cpp:320-332).
14. **Fixed 44-byte WAV header parse** (SoundBuffer.cpp:12-27, 115) â€” no chunk walking; any
    re-exported WAV with an extra chunk plays garbage. The remake's importer should
    re-canonicalize while copying.
15. **Missing sound files are load-time normal**: M104, M136-M139, E48 absent vs loader
    ranges C1-24/M1-156/E1-53 (Game.cpp:4092-4105) â€” silent no-op at play time. Don't
    "fix" by erroring.
16. **`DEF_MAXSOUNDEFFECTS` mismatch**: arrays sized 200 but loader fills only the ranges
    above; `ReleaseUnusedSprites` iterates all 200 slots (14398-14407) â€” fine, but any new
    id >156 must extend the loader, not just drop a file in.
17. **Error-message copy-paste lies**: Item.cfg field 26 (`m_cItemColor`) reports "Category"
    on error (8474); DupItemID errors say "magic number" (41285). Don't trust log text when
    porting â€” trust assignments.
18. **`m_cGederLimit`** (sic) and `Whether*` (sic, weather) field names â€” keep a rename map
    in the compiler, not the typos.
19. **Client name-keyed lookups are 20-byte `memcmp`s** (`_bInitItemAttr` server 8532,
    client recipe matching 22053): item names that share a 20-char prefix collide. Shipped
    data avoids this; the compiler should assert uniqueness of truncated names.
20. **Map name-based hardcoding** (`fightzone*`, `icebound`, BGM prefix table, `defaultmw`
    subdirectory) â€” behavior encoded in *names*, not data; all become explicit fields in
    compiled map JSON.

## open questions

- **`.FNT` exact layout** â€” no loader exists in this tree to verify the inferred
  8Ã—16 / 16Ã—16-johab layouts, glyph order, or whether `ENG1`/`ENG2` are codepage-437 or
  -949 ordered. Only needed if we ever want pixel-faithful Korean text; otherwise archive.
- **`search.dll`** â€” purpose unknown (no source, no import from the buildable client).
  Determine via PE inspection if it ever matters; assumed launcher-era anti-cheat.
- **Tile id gaps in the registry** (e.g. 32-69 except 50-shifted shadows, 146-149,
  196-199, 225/229 boundaries): which `.amd` files actually reference unregistered ids, and
  did the original render them as nothing by design? Needs a data sweep
  (compiler validation will answer this mechanically).
- **`m_iMaterialItemValue` semantics in builditem.cfg** (the third number of each material
  triple, all 0 in shipped data except via `m_iMaxValue` math at Game.cpp:40440-40441):
  used for "wegiht/quality" scoring in manufacturing â€” exact gameplay effect lives in the
  crafting handler, owned by the gameplay-systems analysis.
- **Map `.txt` modes 28-37 fine detail** (DynamicGateCoord field order, HeldenianTower side
  encoding): keyword and storage targets are documented above from the mode table; the
  per-case field order for these rarely-used Heldenian/apocalypse records was not
  read line-by-line. Verify before compiling `GodH`/`BtField`/`HRampart`.
- **Which contents page ids the server can request** (`EnableDialogBox(18, cTypeâ€¦)` call
  sites send page numbers through the wire) â€” full idâ†”purpose census belongs to the
  UI/dialog analysis; the loaders themselves are fully documented here.
- **`Files/MAPDATA` vs `Helbreath/MAPDATA` byte-equality** of the 79 shared `.amd` files â€”
  assumed identical (same loader semantics), not yet hash-verified. The compiler should diff
  them and prefer the server copy on mismatch.
- **Character/account file full schema** â€” keyword list located
  (reference/original/HGServer/Game.cpp:7279-7404) but per-key value formats (item blocks, mastery
  array encoding `magic-mastery = <96-char string?>`) are persistence-system scope; this doc
  covers only the container format.
