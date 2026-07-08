# asset & data file formats â€” original helbreath (client 3.51-era + HGServer 2.24b)

System: **asset-formats** (verified/refined). Every file format the original game reads (and
the few it writes), with byte/field layouts, parser locations, and how the remake's asset
compiler should ingest each one. Terminology follows `design/decisions.md`. All paths relative
to repo root; line numbers refer to the byte-frozen source under `reference/original/`.

This is the **refined** pass: every byte-layout table and ~30 other factual claims were
re-checked field-by-field against the parsers (see *verification log* at the end). Format-
defining facts were read directly out of the parsers, not inferred from the data files. Where
data files and parser disagree, the parser is authoritative and the disagreement is a *quirk*.

**Scope tagging (per `design/decisions.md` scope directive).** Every file format below is tagged:

- **core-logic** â€” 1999-standard data the remake's game logic needs (maps, items, NPCs, magic,
  skills, alchemy, sounds, fonts). Bug-for-bug fidelity of *parse semantics* applies where the
  game depends on them; the *byte container* is replaced by compiled JSON.
- **fork-addition (cut candidate)** â€” non-standard fork extras (Heldenian/Apocalypse map records,
  DynamicGate, energy-sphere, crusade-structure registry, slate, dup-item kill list). Tagged,
  not decided.
- **replace-with-modern** â€” infra the remake rebuilds (account/character/guild persistence, GM
  admin config, ban lists, server-written runtime GUID/occupy files). Document the *logic that
  must survive*, not the byte container.

The format machinery itself (Â§A) is **core-logic**: the compiler must reproduce its semantics
to read the legacy data at all.

---

## A. shared parsing machinery (read this first) â€” core-logic

Nearly every text format below is parsed by the same pattern:

1. The whole file is read into memory (`CreateFile`+`GetFileSize` for the size, then
   `fopen(..., "rt")` + one `fread`; some `_bDecode*` use a `ReadFile` into a fixed stack buffer
   â€” see quirk #7).
2. A custom tokenizer `CStrTok` splits it (reference/original/Client/StrTok.cpp:11-79, byte-identical
   class on the server). Separators are per-call-site; `0x0D` followed by `0x0A` is **always** a
   separator (StrTok.cpp:72), and a NUL byte terminates a token (StrTok.cpp:71). Tokens are
   capped at 256 bytes (`m_cToken[256]`, StrTok.h:22) â€” no overflow check on token length.
3. A `cReadModeA`/`cReadModeB` state machine: when idle, each token is tested with `memcmp`
   against keyword strings; on match, the next N tokens are consumed as that record's fields.

Consequences the remake's compiler must reproduce or deliberately reject:

- **There is no comment syntax.** `//`-style comments survive only because their tokens fail
  every keyword `memcmp`. Original data authors knew this: comment headers use underscores
  (`//item-event_=_index____item_name...`, reference/original/Files/MAPDATA/middleland.txt) to keep a
  comment word from tokenizing into a live keyword. (The one real comment convention is
  `$`/`;`-prefixed lines in the XOR-obfuscated Curse list, Â§6 â€” Curse.cpp.)
- **Keyword matching is prefix matching.** `memcmp(token, "Item", 4)` fires on *any* token
  starting with `Item`; `memcmp(token, "npc", 3)` fires on `npc-avoidrect` too. The parser only
  works because the longer keyword's `if` comes **later** in the same pass and overwrites the
  mode (verified: `npc`,3 at reference/original/HGServer/Game.cpp:23631 vs `npc-avoidrect`,13 at
  Game.cpp:23644). **Order of the `if`s is load-bearing.**
- `=` is just another separator; `key = value`, `key value`, and `key=value` are identical.
- Numeric fields are validated by `_bGetIsStringIsNumber` (reference/original/Client/Game.cpp:8334; same
  helper server-side) which accepts digits and `-` only; failure usually hard-aborts the whole
  file load.
- Record indices read from the file (`atoi(token)`) are used as raw array subscripts with **no
  upper-bound check** in most decoders (items, magic, skills, potions, map points) â€” hostile or
  typo'd config files can write out of bounds. See quirks.

**Modern mapping:** the asset compiler (`tools/`) parses these legacy formats once, with a strict
tokenizer that reproduces the semantics above (including prefix-match keyword resolution where
data depends on it), then emits versioned JSON (`nlohmann/json` per decisions.md) into `stage/`.
The game never parses legacy text at runtime. Every diagnostic the original silently ignored
(unknown key, out-of-range index, trailing unparsed tokens) becomes at least a warning.

---

## B. sprite archives â€” `.pak` (summary; canonical doc is decisions.md) â€” core-logic

The `.pak` format, pixel processing classes, colorkey rule and blend semantics are already
decided and documented in `design/decisions.md` (Â§ *asset pipeline*, Â§ *engine
transparency/blend semantics*) and implemented in `tools/paktool`. Summary with engine-side
citations only â€” **do not re-derive from here**:

- 319 paks in `reference/original/Helbreath/SPRITES/` (+ `GameDialog2.pak`, `PartySprite.pak` in
  `reference/original/SPRITES/`). All payloads are 8bpp BMPs (paktool sweep, decisions.md *verification
  state*).
- Loader: `CSprite::CSprite` (reference/original/Client/Sprite.cpp:22-47) â€” re-verified field-by-field:
  - file offset **20**: `int` total sprite count, read by the three `Make*Spr` helpers
    (`SetFilePointer(...,20,...)` then `ReadFile(...,4,...)`, reference/original/Client/Game.cpp:3352-3353,
    3367-3368, 3382-3383). Path is `sprites\\<name>.pak`.
  - offset `24 + N*8`: 8-byte per-sprite directory entry, first 4 bytes = `int` start offset of
    sprite N (`SetFilePointer(hPakFile, 24 + sNthFile*8, ...)`, Sprite.cpp:36-37);
  - at `start+100`: `int m_iTotalFrame` (Sprite.cpp:39-40), then `12*frames` bytes of frame
    records (`stBrush` = 6 shorts `sx, sy, szx, szy, pvx, pvy` = source rect + pivot,
    Sprite.cpp:42-43);
  - bitmap payload begins at `start + 108 + 12*frames` (`m_dwBitmapFileStartLoc = iASDstart +
    (108 + (12*m_iTotalFrame))`, Sprite.cpp:41).
- Colorkey = first pixel of the decoded sheet (`m_wColorKey = *wp`, Sprite.cpp:80, inside
  `_pMakeSpriteSurface` after locking the surface).
- Empty sprites (frameCount=0) are legitimate; loaders must tolerate them (decisions.md).
- Client opens paks by hard-coded name at fixed registry slots: `MakeSprite` â†’ `m_pSprite[]`,
  `MakeTileSpr` â†’ `m_pTileSpr[]`, `MakeEffectSpr` â†’ `m_pEffectSpr[]`
  (reference/original/Client/Game.cpp:3345-3392). The tile registry table matters for maps â€” see Â§1.3.
- Anti-tamper: release startup requires `SPRITES\TREES1.PAK` and (release only)
  `CONTENTS\badword.txt` to exist; both size checks are commented out
  (reference/original/Client/Game.cpp:8201-8221, `bCheckImportantFile`).

**Modern mapping:** PNG runtime format + JSON manifest per decisions.md; pak ingestion is paktool
+ the asset compiler. Nothing further here.

---

## 1. maps â€” core-logic (Heldenian/Apocalypse map records are fork-additions, tagged in Â§1.4)

Two consumers read the same binary `.amd` map files: the client (render/movement prediction)
and the server (authoritative collision/teleport/farm/water). The server additionally reads a
per-map `.txt` spawn/config file. The client never reads the `.txt`.

File inventory:

| dir | contents |
|---|---|
| `reference/original/Helbreath/MAPDATA/` | 79 client `.amd` (`ARESDEN.AMD` â€¦ `middleland.amd`) |
| `reference/original/Files/MAPDATA/` | 158 files = 79 server `.amd` (incl. `maze.AMD`) + 79 `.txt` (incl. 8 uppercase `.TXT`) |

**Verified: the 79 client `.amd` are byte-identical (MD5) to their server counterparts.** All 79
pairs hashed equal; the compiler may use either copy (prefer the server copy by convention; no
diff to ledger). Closes a prior open gap.

Map name â†’ file: the server iterates `GMaps.cfg` entries and opens `mapdata\<name>.amd` /
`mapdata\<name>.txt` (reference/original/HGServer/Map.cpp:467-470, Game.cpp:21958-21961). The client
receives the map name in `MSGID_RESPONSE_INITDATA` and opens `mapdata\<name>.amd`
(reference/original/Client/Game.cpp:40231-40241); special case: a map name starting `defaultmw` loads
`mapdata\mw\defaultmw.amd` (Game.cpp:40234-40235) â€” that subdirectory does not exist in this data
set. Windows' case-insensitive FS papers over the mixed-case file names.

### 1.1 `.amd` container (both sides)

```
offset 0:    256-byte ASCII header, NUL-padded. Parsed by replacing NULs with spaces and
             tokenizing with seps "= ,\t\n" (client, MapData.cpp:860) / "= \t\n" (server,
             Map.cpp). Recognized keys:
               MAPSIZEX = <int>     map width in tiles
               MAPSIZEY = <int>     map height in tiles
               TILESIZE = <int>     bytes per tile record (10 in every shipped file)
offset 256:  MAPSIZEX * MAPSIZEY tile records, row-major, X fastest (for y: for x:),
             TILESIZE bytes each.
```

Per-tile record (TILESIZE = 10), little-endian:

| bytes | type | meaning |
|---|---|---|
| 0-1 | `short` | tile (floor) sprite id â†’ `m_pTileSpr[]` index (Â§1.3) |
| 2-3 | `short` | tile sprite frame |
| 4-5 | `short` | object (overlay) sprite id, 0 = none |
| 6-7 | `short` | object sprite frame |
| 8 | attribute bits | `0x80` = movement blocked, `0x40` = teleport tile, `0x20` = farm tile (server only) |
| 9 | unused | not read by either side |

Client reader (reference/original/Client/MapData.cpp:832-850): reads bytes 0-7 as four `short`s, then
tests `(*cp) & 0x80` (blocked) and `(*cp) & 0x40` (teleport) on the byte at offset 8 (after four
`cp += 2`), then `cp += 2` to step over bytes 8-9. **Client ignores `0x20` (farm) and the
`TILESIZE` header value** (it bulk-reads `MAPSIZEX*MAPSIZEY*10`, MapData.cpp:823-824).

Server reader (reference/original/HGServer/Map.cpp:524-548): `ReadFile` of `m_sTileDataSize` bytes per
record, then `cTemp[8] & 0x80 / 0x40 / 0x20` â†’ `m_bIsMoveAllowed` / `m_bIsTeleport` / `m_bIsFarm`.
The server additionally derives **water**: a tile is water iff its floor sprite id (bytes 0-1, read
as `short *sp = &cTemp[0]`) equals **19** (`if (*sp == 19) pTile->m_bIsWater = true`, Map.cpp:543-548)
â€” used by fishing and Ice-Strike logic.

Parser asymmetries:

- The **client ignores `TILESIZE`** and bulk-reads `*10` (MapData.cpp:823-824); the **server
  honors it** per record (`m_sTileDataSize`, Map.cpp:503, 524). Any non-10 TILESIZE file would
  desync the two readers (none shipped). Quirk #12.
- The client keeps the full static map in `CTileSpr m_tile[752][752]` (MapData.h:65) â€” hard cap
  752Ã—752; plus a 60Ã—55 sliding window of dynamic state `m_pData` (MapData.h:26-27, 63) scrolled
  by `ShiftMapData` (MapData.cpp:892-954).
- The server allocates `new CTile[SizeX*SizeY]` (Map.cpp:519) and indexes every access as
  `x + y * m_sSizeY` â€” **the Y dimension is used as the row stride** (loader Map.cpp:525 and ~40
  more sites, e.g. Map.cpp:186, 762, Game.cpp:1407, 23563). Self-consistent, invisible on square
  maps, but three shipped maps are non-square: `arejail`/`elvjail` 200Ã—120 and `bisle` 274Ã—250 â€”
  see quirk #1.

Measured header values across all 79 server maps: sizes range 80Ã—80 (`fightzone4`) to 524Ã—524
(`middleland`); TILESIZE = 10 everywhere; only `arejail`, `elvjail` (200Ã—120) and `bisle`
(274Ã—250) are non-square.

Tile coordinate â†’ pixel: one tile = **32Ã—32 px**; the client converts with `(tileX)*32 - 16`-style
math (e.g. reference/original/Client/Game.cpp:40258-40259) and pans in 32px steps (`ResponsePanningHandler`,
Game.cpp:22527-22536).

**Modern mapping:** the asset compiler converts each `.amd` into the compiled `.map` format
(spec + rationale in `decisions.md` â†’ "map data & .map format"; one shared reader in `shared/`).
Planar deflated sections, **floor tiles and attributes only** â€” `floor_id`, `floor_frame`,
`attributes`, `provenance`. **Objects (id/frame), the region plane, and the teleport flag are
all dropped from the `.map`** (user directive 2026-06-13): object data is read only for
provenance during conversion, never emitted; objects go to a `<name>.mapobj.json` sidecar and
teleport tiles to a `<name>.maptele.json` sidecar, both server-owned (imported into `world.db`).
Attribute bits get named enum flags (`blocked`, `farm`); `water` is *baked by the compiler*
from `floorSpriteId == 19` into an explicit flag so the magic number dies at compile time
(**teleport is no longer a `.map` attribute** â€” see the sidecar above). Do not reject
non-square maps â€” fix the stride and ledger the original aliasing (quirk #1). (The shelved
seamless-world experiment that consumed this data is in `design/world-composition-trial.md`.)

### 1.2 client static-map usage

`bGetIsLocateable` (MapData.cpp:956-969) mixes the two coordinate spaces: dynamic checks use
window-relative `m_pData[dX][dY]`, static walkability uses absolute `m_tile[sX][sY]` â€” by design
(static data is whole-map). The client treats `m_bIsMoveAllowed == false` as a wall for local
prediction only; the server is authoritative.

### 1.3 tile-sprite registry (what the `.amd` sprite ids mean)

`.amd` floor/object sprite ids index `m_pTileSpr[DEF_MAXTILES=1000]` (reference/original/Client/Game.h:79).
The registry is populated from named paks at fixed bases â€” this table is the *only* binding
between map data and pixels (verified field-by-field, reference/original/Client/Game.cpp:3482-3532):

| base id | count | pak |
|---|---|---|
| 0 | 32 | `maptiles1` |
| 51, 55 | 2 | `structures1` sprites 1/5 loaded into shadow slots `1+50`/`5+50` (Game.cpp:3485-3486) |
| 70 | 27 | `Sinside1` |
| 100 | 46 | `Trees1` |
| 150 | 46 | `TreeShadows` (tree id +50 = its shadow sheet, drawn together) |
| 200 | 10 | `objects1` (Snoopy: 8â†’10) |
| 211 | 5 | `objects2` |
| 216 | 4 | `objects3` |
| 220 | 2 | `objects4` (Snoopy: 1â†’2) |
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

(Verified: `maptiles1`, `Sinside1`, `Trees1`, `TreeShadows`, `objects1..7`, `Tile*`, `maptiles*`
all load at the bases/counts shown. The `structures1` slots are loaded individually into the
shadow band at 51/55, not via `MakeTileSpr`.)

Ids 100-145 (trees) get special draw paths: object ids `<100` or `>=200` draw as plain objects;
100-199 are trees with shadow pairing and the "hide tree when it covers the player" substitution
table at Game.cpp:2268-2281 (low-detail mode swaps in canonical trunks `m_pTileSpr[104/109/123/132]`,
chosen by id ranges `<111`, `<123`, `<132`).

**Modern mapping:** the compiler validates every `.amd` id against this registry (report ids
with no registered sprite â€” id 19 water, ids 46-69 etc. have gaps in the original too; unknown
ids drew nothing via the null check at Game.cpp:2194). For the **object-free `.map`** decision
(`decisions.md` â†’ "map data & .map format"), the registry the runtime client map renderer
needs is only the **floor-id â†’ pak/sprite** subset; the object/tree/shadow classes are kept
for conversion-time validation/provenance and do not become renderable map content (objects
are extracted to a `<name>.mapobj.json` sidecar for the server). The full per-class registry
remains the faithful record of the original id space.

### 1.4 server per-map `.txt` (`__bReadMapInfo`, reference/original/HGServer/Game.cpp:21925-23813)

Tokenized with seps `"= \t\n"`. Keyword â†’ record table (keyword `if` block Game.cpp:23620-23790;
`[END-MAP-INFO]` stops parsing at 23786-23789). Fields are consumed in order after each keyword.
**core-logic** rows (teleport/waypoint/npc/mob-gen/points/initial-point/no-attack/type/limits)
are listed first; **fork-addition (cut candidate)** rows (crusade/energy-sphere/Heldenian/
Apocalypse/DynamicGate) are grouped at the bottom of the table and flagged.

Core-logic records:

| keyword | case | fields in order | stored in / notes |
|---|---|---|---|
| `teleport-loc` | 1 | srcX, srcY, destMapName(â‰¤10), destX, destY, dir | `CTeleportLoc`; dir 1-8 = facing after teleport, 5=south default |
| `waypoint` | 2 | index, x, y | `m_WaypointList[200]`; duplicate index = fatal |
| `npc` | 3 | name(â‰¤20), moveType, wp0â€¦wp9 (10 waypoint indices), namePrefixChar | spawns a fixed NPC at load; internal name = `XX<n>` with first char replaced by prefix. 2.24 data uses moveType 1 (random) |
| `random-mob-generator` | 4 | enabled(0/1), level | map-wide mob gen level |
| `maximum-object` | 5 | maxMobs | `m_iMaximumObject` |
| `npc-avoidrect` | 6 | index, left, top, right, bottom | mob-gen exclusion rects `m_rcMobGenAvoidRect[50]` |
| `spot-mob-generator` | 7 | index, type; **type=1**: left, top, right, bottom, mobType, maxMobs; **type=2**: wp0â€¦wp9, mobType, maxMobs | type switch in-parser |
| `map-location` | 8 | locationName(â‰¤10) | `m_cLocationName` â€” the *region* name the client uses for BGM/zone msgs (drives Â§5.2) |
| `initial-point` | 9 | index, x, y | spawn-in points `m_pInitialPoint[20]`; duplicate = fatal |
| `no-attack-area` | 10 | index, left, top, right, bottom | rects `m_rcNoAttackRect[50]`; baked into tile attribute bit 3 at load end (`_SetupNoAttackArea`, called 23809 â€” see Â§1.5) |
| `fixed-dayornight-mode` | 11 | 0/1 | always-day flag |
| `fish-point` | 12 | index, x, y | `m_FishPointList[200]` |
| `max-fish` | 13 | n | concurrent fish cap |
| `type` | 14 | n | map type: 0 normal, 1 no-penalty-no-reward (`DEF_MAPTYPE_*`, Map.h:46-47) |
| `level-limit` | 15 | n | min level (lower boundary of an entry-restriction pair) |
| `mineral-generator` | 16 | enabled(0/1), level | mining |
| `mineral-point` | 17 | index, x, y | `m_MineralPointList[200]` |
| `max-mineral` | 18 | n | concurrent mineral cap |
| `upper-level-limit` | 19 | n | upper boundary of the entry-restriction pair |
| `item-event` | 24 | index, itemName, amount, totalNum, month, day | **only 6 fields parsed** (Game.cpp:23184-23260); the file's documented `type` + `mob_list â€¦ EOL` columns are dead tokens (quirk #11) |

Fork-addition (cut candidate) records â€” tagged, not decided. These cover crusade war, energy
spheres, Heldenian and Apocalypse events, all of which are 2.24b mod content (not vanilla 1999):

| keyword | case | fields in order | tag |
|---|---|---|---|
| `strategic-point` | 20 | index, side, value, x, y | crusade â€” fork-addition |
| `energy-sphere-creation-point` | 21 | index, type, x, y | crusade/energy-sphere â€” fork-addition |
| `energy-sphere-goal-point` | 22 | index, result, aresdenX, aresdenY, elvineX, elvineY | fork-addition |
| `strike-point` | 23 | index, dX, dY, hp, effX1,effY1 â€¦ effX5,effY5, relatedMapName | crusade structure HP â€” fork-addition (region 23005-23183) |
| `mobevent-amount` | 25 | n | apocalypse â€” fork-addition (likely dead, see quirk note) |
| `ApocalypseMobGenType` | 26 | n â†’ `m_iApocalypseMobGenType` | apocalypse â€” fork-addition |
| `ApocalypseBossMob` | 27 | npcID, rectX1, rectY1, rectX2, rectY2 | apocalypse â€” fork-addition (verified 23291-23344) |
| `DynamicGateType` | 28 | type â†’ `m_cDynamicGateType` | fork-addition (verified 23347-23357) |
| `DynamicGateCoord` | 29 | rectX1, rectY1, rectX2, rectY2, destMapName, tgtX, tgtY (**7 fields**) | fork-addition (verified 23359-23434) |
| `RecallImpossible` | 30 | 0/1 â†’ `m_bIsRecallImpossible` | core-ish flag, kept with maps |
| `ApocalypseMap` | 31 | 0/1 â†’ `m_bIsApocalypseMap` | apocalypse â€” fork-addition |
| `CitizenLimit` | 32 | 0/1 â†’ `m_bIsCitizenLimit` | fork-addition |
| `HeldenianMap` | 33 | 0/1 â†’ `m_bIsHeldenianMap` | heldenian â€” fork-addition |
| `HeldenianTower` | 34 | typeID, side, x, y â†’ `m_stHeldenianTower[]` (**4 fields**) | heldenian â€” fork-addition (verified 23484-23528) |
| `HeldenianModeMap` | 35 | n â†’ `m_cHeldenianModeMap` | heldenian â€” fork-addition |
| `HeldenianWinningZone` | 36 | x, y (**2 fields**; the tile-attribute write is commented out at 23571) | heldenian â€” fork-addition (verified 23542-23576) |
| `HeldenianGateDoor` | 37 | dir, x, y â†’ `m_stHeldenianGateDoor[]` (**3 fields**) | heldenian â€” fork-addition (verified 23578-23613) |
| `energy-sphere-auto-creation` | â€” | *(no fields)* â€” sets a flag immediately (23715-23719) | fork-addition |

(Modes 28-37 were a prior open gap; now read case-by-case. The field orders above are confirmed
from the parser. Keyword-prefix collisions among the `Heldenian*` family are **not** a problem:
each `memcmp` uses the keyword's full length, so `HeldenianMap`(12) â‰  `HeldenianModeMap`(16) etc.
Order is only load-bearing for the genuine prefix pair `npc`(3)/`npc-avoidrect`(13).)

Hardcoded name-based behavior (not in any file): maps whose *name* starts `fightzone` are fight
zones, name `icebound` gets snow (Game.cpp:21952-21956).

Measured data shape: max 91 `teleport-loc` per map (ARESDEN.TXT), well under `DEF_MAXTELEPORTLOC
200` (Map.h:25) â€” but index increments are unchecked (quirk #6).

**Modern mapping:** compile each `.txt` into the same per-map JSON as Â§1.1 (sections:
`teleports[]`, `waypoints[]`, `staticNpcs[]`, `mobGenerators[]`, `points{fish,mineral,â€¦}`,
`flags{}`). The crusade/energy-sphere/Heldenian/Apocalypse sections compile only if those systems
ship (cut decision pending); emit them behind a feature gate so cutting them later is a config
flip, not a recompile. The name-prefix special cases (`fightzone*`, `icebound`) become explicit
JSON flags.

### 1.5 `CTile.m_iAttribute` runtime bits (decoded)

The `.amd` byte-8 bits feed *static* tile flags (Â§1.1). A separate **runtime** `int m_iAttribute`
(Tile.h:43) carries crusade/no-magic state, decoded from the read masks:

- **bit 1 (0x01)** = own-side protection (crusade)
- **bit 2 (0x02)** = enemy-side protection (crusade)
- **bit 3 (0x04)** = no-attack / no-magic area

`_SetupNoAttackArea` (reference/original/HGServer/Map.cpp:752-775, called from `__bReadMapInfo` at
Game.cpp:23809) ORs **0x04** into every tile inside each `no-attack-area` rect (whole map when a
rect's `top == -10`). Queried via `iGetAttribute(x,y,mask)` (Map.cpp:783-791): masks seen are
`0x05` (own-side OR no-magic â€” block self-targeted magic/attacks, Game.cpp:17745, 28288, 28772,
29209) and `0x06` (enemy-side OR no-magic â€” Game.cpp:19416-19417, 53853-53854). Bits 0x01/0x02 are
*set* at runtime by crusade structure capture (gameplay-systems scope; fork-addition). This is the
runtime tile attribute â€” distinct from item `m_dwAttribute & 0x01` ("Custom-Item" flag), which is
unrelated. Closes a prior open gap on bit meanings.

### 1.6 what travels over the wire (owned by the protocol doc)

The client's dynamic view of a map is streamed (`iComposeInitMapData`, reference/original/HGServer/
Game.cpp:2382+, client `_ReadMapData`); the `.amd` is only the static layer. The server also
pushes entire config files to the client at login â€” see Â§2.1.

---

## 2. server data tables â€” `reference/original/Files/GameConfigs/` â€” core-logic (except where tagged)

All loaded in `CGame::bInit` (reference/original/HGServer/Game.cpp:796-920). The `_bDecode*` family reads
via a fixed `char cData[50000]` stack buffer (verified for Item at Game.cpp:8149-8161 and Magic at
21136-21148) â€” any config over 50,000 bytes smashes the stack (largest shipped: Item3.cfg 22,061 B;
quirk #7).

### 2.1 Item.cfg / Item2.cfg / Item3.cfg â€” item stat table â€” core-logic

Parser `_bDecodeItemConfigFileContents` (reference/original/HGServer/Game.cpp:8140-8520). Trigger token: any
token starting `Item` (8491); `[ENDITEMLIST]` stops (8496). The three files are one logical table
split for the 50,000-byte send limit; ids must be globally unique (duplicate id = fatal, 8189-8195).
Array `m_pItemConfigList[DEF_MAXITEMTYPES=5000]` (Game.h:64) â€” **id unchecked against 5000**.

Record = 26 tokens after `Item =` (case numbers re-verified against the cReadModeB chain):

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
| 16 | Price | **negative â‡’ `m_bIsForSale=false`, stored as `abs(price)`** (verified 8357-8362) |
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

**The same files are pushed verbatim to every client at login** via `bSendClientConfig` â†’
`MSGID_ITEMCONFIGURATIONCONTENTS` (server Game.cpp:2274-2276, 2330-2380; raw file bytes after a
6-byte header). The client parses them with its own 26-field copy of the decoder into its
`m_pItemConfigList` (reference/original/Client/Game.cpp:2571-3046, dispatch at 3053-3055). So the item table
is *shared data with server-authoritative distribution* â€” the client's `contents` files do **not**
define item stats (client NetMessages.h:352 comment "unused by client" is stale).

**Modern mapping:** one `stage/items.json` compiled from all three files; symbolic ids per
decisions.md *item system direction*; the negative-priceâ†’not-for-sale encoding becomes an explicit
`forSale: false`. Wire push is **replace-with-modern** â€” a version/hash handshake replaces the raw
push (ledger entry â€” the byte-compat layer may still need to emit the legacy push for the oracle).

### 2.2 NPC.cfg â€” monster/NPC stat table â€” core-logic

Parser `_bDecodeNpcConfigFileContents` (reference/original/HGServer/Game.cpp:16444-16900). Trigger: token
starting `Npc` (16826). Entries fill `m_pNpcConfigList[DEF_MAXNPCTYPES=200]` *sequentially* (not
keyed by an id column); lookups are by name. 27 cases:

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

âš  Quirk #2 re-verified: the file header comment (`;-----Name---Type--HitDice--DR--HR--MinBrvy--
GoldMin--GoldMax-ExpMin--ExpMax-â€¦`, NPC.cfg line 6) lists Gold before Exp, but the parser reads
**Exp first** (case 7 = `m_iExpDiceMin` at Game.cpp:16555, case 8 = ExpDiceMax 16567, case 9 =
`m_iGoldDiceMin` 16579, case 10 = GoldDiceMax 16591). The parser is what shipped â€” port parser
order; the columns the comment labels GoldMin/GoldMax are actually experience dice.

**Modern mapping:** `stage/npcs.json`; rename fields to what the *parser* means; carry the ignored
`AreaSize` column into provenance notes only.

### 2.3 Magic.cfg â€” spell table â€” core-logic

`_bDecodeMagicConfigFileContents` (reference/original/HGServer/Game.cpp:21127-21455). Trigger
`memcmp(token,"magic",5)` (21429). `m_pMagicConfigList[DEF_MAXMAGICTYPE]` (Game.h:888), index =
first field, duplicate fatal (21172-21178), **no bound check** on `atoi(token)` (21172, 21179).
**21 fields** (verified: cReadModeB cases 1-21, last = `m_iAttribute` at case 21, Game.cpp:21409-21420):
`id, name(â‰¤30, CMagic m_cName[31] Magic.h:58), type, delayTime, lastTime(duration), v1(mana), v2,
v3 (range pair), v4â€¦v6 (effect), v7â€¦v9, v10â€¦v12, intLimit, goldCost, category, attribute`.
Sample: `magic = 0 Magic-Missile 1 0 0 8 1 1 1 8 0 0 0 0 0 0 0 18 100 1 2`.

### 2.4 Skill.cfg â€” skill table â€” core-logic

`_bDecodeSkillConfigFileContents` (reference/original/HGServer/Game.cpp:21456-21630). Trigger `skill`
(21613). `m_pSkillConfigList[DEF_MAXSKILLTYPE=60]`, index = first field. 9 fields:
`id, name(â‰¤20), type, value1â€¦value6`. Sample: `skill = 0 Mining 1 1 6 0 0 0 0`.

### 2.5 potion.cfg â€” alchemy (potions) + crafting â€” core-logic

`_bDecodePortionConfigFileContents` (reference/original/HGServer/Game.cpp:36073-36270). Two record types
into two arrays of `CPortion` (`m_pPortionConfigList` / `m_pCraftingConfigList`,
`DEF_MAXPORTIONTYPES=500`):

- trigger `potion` â€” compared with **5 bytes only** (`memcmp(token,"potion",5)`, verified 36246)
  so `potio*` anything matches (quirk #3);
- trigger `crafting` (8 bytes, verified 36251).

16 fields each: `index, name, sArray[0..11] (6 pairs of ingredient itemID + count; -1 0 = empty
slot), skillLimit (min alchemy skill), difficulty`.
Sample: `potion = 1 RedPotion 220 1 192 1 191 1 -1 0 -1 0 -1 0 20 10`.

### 2.6 Quest.cfg â€” core-logic (field semantics for `__iSearchForQuest` weights are server-world scope)

`_bDecodeQuestConfigFileContents` (reference/original/HGServer/Game.cpp:39066-39440). Trigger `quest`.
`m_pQuestConfigList[DEF_MAXQUESTTYPE=200]`, indexed by field 1, duplicate fatal. 27 fields:
`index, side(1=aresden 2=elvine), type, targetType, maxCount, from(assigning NPC), minLevel,
maxLevel, requiredSkillNum, requiredSkillLevel, timeLimit, assignType, rewardType1, rewardAmount1,
rewardType2, rewardAmount2, rewardType3, rewardAmount3 (39264-39325), contribution,
contributionLimit, responseMode, targetName(string), x, y, range, questID, reqContribution
(39336-39421)`.
Sample: `quest = 1 1 1 56 20 4 11 20 -1 -1 -1 -1 -1 100 90 200 90 100 2 20 1 arefarm 0 0 0 354 0`.

### 2.7 builditem.cfg â€” manufacturing recipes (server) â€” core-logic

`_bDecodeBuildItemConfigFileContents` (reference/original/HGServer/Game.cpp:40107-40480). Trigger `BuildItem`
(40467). `m_pBuildItemList[DEF_MAXBUILDITEMS=300]`, sequential. 23 fields: `name, skillLimit,` then
6 Ã— `(materialItemID, materialItemCount, materialItemValue)`, then `averageValue (case 21,
40392-40404), maxSkill (case 22, 40406-40418), attribute (case 23, 40420-40429)`.

On record end the recipe is validated against the item table by **name** via `_bInitItemAttr`
(40435, missing item = fatal). `m_iMaxValue` is computed, not stored: `maxValue = Î£(materialItemValue[i]
* 100)` for i 0..5 (verified 40440-40441). Note the client has its *own* recipe file with a
different schema (Â§4.5) â€” ids here, names there.

### 2.8 DupItemID.cfg â€” duped-item kill list â€” **fork-addition / replace-with-modern (anti-cheat)**

`_bDecodeDupItemIDFileContents` (reference/original/HGServer/Game.cpp:41238-41380). Trigger `DupItemID`.
`m_pDupItemIDList[DEF_MAXDUPITEMID=100]`. 6 fields: `index, touchEffectType, touchEffectValue1,
touchEffectValue2, touchEffectValue3, price(WORD)`. Matches live items whose hidden `TouchEffect`
serial triple equals an entry (dupe fingerprint); price logged. Sample: `DupItemID = 1 2 20241 14678
9989 300000`. This is duped-item detection â€” anti-cheat infrastructure the remake rebuilds; the
*logic that survives* is "items carry a hidden serial triple, and known-bad serials are
confiscated," not the file format.

### 2.9 Settings.cfg â€” server tunables â€” mix (drop/stat/level = core-logic; EK/admin = replace-with-modern)

`bReadSettingsConfigFile` (reference/original/HGServer/Game.cpp:5205-5493). Single-value keys, with hard
defaults applied when the parsed value is 0 (raid-time defaults verified at Game.cpp:5324-5377):

| key | var | default-if-0 / range note |
|---|---|---|
| `primary-drop-rate` | `m_iPrimaryDropRate` | "1..10000" (validation actually checks *string length* â‰¤10000 â€” vacuous, 5240) |
| `secondary-drop-rate` | `m_iSecondaryDropRate` | same vacuous check |
| `enemy-kill-mode` | `m_bEnemyKillMode` | `classic`/`CLASSIC` false, `deathmatch` true; else fatal |
| `enemy-kill-adjust` | `m_iEnemyKillAdjust` | EK per enemy kill |
| `admin-security` | `m_bAdminSecurity` | `on`/`off` |
| `monday-raid-time` â€¦ `sunday-raid-time` | `m_sRaidTime*` | minutes; 0 â†’ Mon/Tue/Wed/Thu 3, Fri 10, Sat 45, Sun 60 (verified 5324-5377) |
| `log-chat-settings` | `m_bLogChatOption` | player=1 gm=2 all=3 none=4 |
| `summonguild-cost` | `m_iSummonGuildCost` | gold |
| `slate-success-rate` | `m_sSlateSuccessRate` | %; 0 â†’ 14 (checked *after* logging, 5414-5419) |
| `character-stat-limit` | `m_sCharStatLimit` | 0 â†’ 200 |
| `character-skill-limit` | `m_sCharSkillLimit` | 0 â†’ 700 |
| `rep-drop-modifier` | `m_cRepDropModifier` | <0 â†’ 0 |
| `admin-security-code` | `m_cSecurityNumber` | â‰¤10 chars kept |
| `max-player-level` | `m_iPlayerMaxLevel` | 0 â†’ 180 |

The shipped file also contains `rare-drop-rate`, `jail-mode`, `farm-mode`, `neutral-creatures` â€”
**no parser reads these keys**; silently dead (quirk #9). Drop/stat/skill/level tunables are
core-logic the remake keeps as config; the EK-mode and admin-security keys are
replace-with-modern.

### 2.10 AdminList.cfg / AdminSettings.cfg / BannedList.cfg â€” replace-with-modern (GM/admin + bans)

- `AdminList.cfg`: `verified-admin = <GMName>` entries, `bReadAdminListConfigFile` (Game.cpp:50372-
  50439), `m_stAdminList[DEF_MAXADMINS=50]`. Length is clamped into a local `len` â€¦ then
  **ignored**; the `memcpy` uses `strlen(token)` (50414-50417) â€” overflow for names >10 chars
  (quirk #5).
- `BannedList.cfg`: `banned-ip = <ip>` entries (50441-50508), `DEF_MAXBANNED=500`; same
  clamp-then-ignore bug at 50483-50486. The server also *appends* to this file at runtime when
  banning (Game.cpp:397).
- `AdminSettings.cfg`: `Admin-Level-/<command> = <minAdminLevel>` â€” 43 keys mapped in
  `bReadAdminSetConfigFile` (Game.cpp:49034-49590), each with a hardcoded default if the value
  string is empty/too long. Full key list mirrors the shipped file (`/kill /revive /closecon
  /checkrep /who /energysphere /shutdownthisserverrightnow /setobservermode /shutup /attack
  /summondemon /summondeath /reservefightzone /createfish /teleport /checkip /polymorph /setinvi
  /setzerk /setfreeze /gns /setattackmode /unsummonall /unsummondemon /summonnpc /summonall
  /summonplayer /disconnectall /enableadmincreateitem /createitem /storm /weather /setstatus /goto
  /monstercount /setforcerecalltime /unsummonboss /clearnpc /time /send /summonguild /checkstatus
  /cleanmap`).

The remake rebuilds GM/admin from scratch (decisions.md). Surviving logic: an admin-level
gate per command; document the *command set* (above), not the per-key file layout.

### 2.11 Crusade.cfg â€” crusade structure registry â€” fork-addition (cut candidate)

`bReadCrusadeStructureConfigFile` (Game.cpp:5496-5619). Trigger `crusade-structure`.
`m_stCrusadeStructures[DEF_MAXCRUSADESTRUCTURES=300]` (GlobalDef.h:37). 5 fields: `index, mapName,
type, x, y`. Sample: `crusade-structure = 1 aresden 40 145 128`.

### 2.12 Schedule.cfg â€” event scheduling â€” fork-addition (crusade/apocalypse/heldenian)

`bReadScheduleConfigFile` (Game.cpp:47185-47370). Keys:

- `crusade-server-name = <name>` / `apocalypse-server-name = <name>` â€” if equal to this server's
  `game-server-name`, this HG instance is the war/apocalypse starter;
- `crusade-schedule = day hour minute` (day 0-6 = Sunday-based `wDayOfWeek`) â†’
  `m_stCrusadeWarSchedule[DEF_MAXSCHEDULE=10]`;
- `apocalypse-schedule-start` / `-end = day hour minute` â†’ `DEF_MAXAPOCALYPSE=7` slots;
- `Heldenian-schedule = day startHour startMin endHour endMin` â†’ `DEF_MAXHELDENIAN=10`.

âš  All four list types share **one** `iIndex` counter (47193, incremented at 47254, 47277, 47300,
47331) â€” interleaving types in the file burns slots in the other lists (quirk #8). Whole file is
fork-addition; cut decision pending.

### 2.13 notice.txt and Noticement.txt â€” core-logic (broadcast/news content) / replace-with-modern (delivery)

- `notice.txt` â€” rotating broadcast lines: tokens after `notify_msg` with seps `"=\t\n;"`
  (`bReadNotifyMsgListFile`, Game.cpp:33365-33427; â‰¤`DEF_MAXNOTIFYMSGS=300`). Every `DEF_NOTICETIME`
  a random entry (never the same twice in a row, 33440-33442) is broadcast; **never sent if â‰¤1
  entries exist** (33435).
- `Noticement.txt` (shipped lowercase `noticement.txt`) â€” full news/help text pushed to the client
  at login (`RequestNoticementHandler(int)`, Game.cpp:41490-41525: raw file bytes after 6-byte
  `MSGID_RESPONSE_NOTICEMENT|CONFIRM` header). The client writes the payload to
  `contents\contents1000.txt` and displays it as dialog page 1000 (reference/original/Client/Game.cpp:22451-
  22472, F1 news). A size-compare variant (`RequestNoticementHandler(int, char*)`, 41449-41488)
  exists but its dispatch is commented out (Game.cpp:11553-11554); the client still sends
  `MSGID_REQUEST_NOTICEMENT` with its local file size on first connect (client Game.cpp:40304-
  40313) â€” effectively ignored. Quirk #10.

### 2.14 GServer.cfg and GMaps.cfg (`reference/original/Files/`) â€” replace-with-modern (server topology) / core (map list)

One parser, two modes: `bReadProgramConfigFile(cFn, ismaps)` (Game.cpp:4973-5203).

- `GServer.cfg` (`ismaps=false`): `game-server-name` (â‰¤10), `game-server-port`,
  `log-server-address` (â‰¤20), `internal-log-server-port`, `gate-server-address`, `gate-server-port`,
  `game-server-internal-address` (â‰¤15), `game-server-external-address`, `game-server-address`,
  `game-server-mode` (`lan`â†’1 / `internet`â†’2; empty = fatal, 5196-5200), `gate-server-dns` /
  `log-server-dns` (`true`/else). The multi-server topology is replace-with-modern.
- `GMaps.cfg` (`ismaps=true`): repeated `game-server-map = <nameâ‰¤10>` â€” each immediately
  `_bRegisterMap`s (loads `.amd` + `.txt`, Â§1). Shipped file hosts all 79 maps in one instance.
  The map list is core data.

### 2.15 server-written runtime data â€” replace-with-modern (persistence)

| file | writer/reader | format |
|---|---|---|
| `Accounts\AscII<C>\<account>.txt` (`<C>` = ASCII code of first letter) | LoginServer (create LoginServer.cpp:1002-1060; login 237-396; mutate 1090-1227) | text: `account-name`, `account-password`, `[CHARACTERS]`, â‰¤4 Ã— `account-character`; password/char-delete done by raw byte splicing (1160-1221) |
| `Characters\AscII<C>\<char>.txt` | save: LoginServer.cpp:1357-1400 + Game.cpp:5621-8139; load: `_bDecodePlayerDatafileContents` (Game.cpp:5621) | text key-value, ~80 `character-*`/`item-*`/`magic-mastery`/`skill-*` keys (table Game.cpp:7279-7404), terminated `[EOF]` |
| `Guilds\AscII<C>\<guildname>.txt` | Game.cpp:4891 | guild roster text |
| `GameData\OccupyFlag.txt` | write 42922, read `_bDecodeOccupyFlagSaveFileContents` 37962 | crusade occupy flags |
| `GameData\CrusadeGUID.txt` | `bReadCrusadeGUIDFile` 44578 | `crusade-GUID`, winner side |
| `GameData\ApocalypseGUID.txt` / `HeldenianGUID.txt` | 51008 / 51065 | single-value pattern |
| `GameLogs\*.txt` | 4697-4704 | append-only logs (not re-read) |
| `Character_<M>_<D>_<H>_<Min>\` dump dirs | Game.cpp:36673 | char-file backups |

**Modern mapping:** persistence is **replace-with-modern**. The surviving logic is *what state a
character/account carries* (the ~80-key schema), not the text container; a `tools/` importer reads
the legacy files for save migration. Crusade/apocalypse/heldenian GUID files are fork-addition
state.

---

## 3. (reserved)

(Section renumbered from the original doc's Â§3-server-tables, now Â§2; kept blank to preserve the
mental "configs vs client-contents" split.)

---

## 4. client data â€” `reference/original/Helbreath/CONTENTS/` (70 files) â€” core-logic (display data)

Loaded in `CGame::bInit` (reference/original/Client/Game.cpp:615-755) or lazily per dialog.

### 4.1 login.cfg â€” replace-with-modern (server endpoint)

`bReadLoginConfigFile("contents\\login.cfg")` (Game.cpp:14306-14377; call 625). Keys:
`log-server-address` (â‰¤15), `log-server-port`, `game-server-port`; `game-server-mode` parsing
**commented out** (14363). Any failure silently falls back to compiled-in `DEF_SERVER_IP`/
`DEF_SERVER_PORT`/`DEF_GSERVER_PORT` (14371-14376). `reference/original/CONTENTS/LOGIN.CFG` is a standalone
sample with the same 3 keys.

### 4.2 ItemName.cfg â€” wire-name â†’ display-name map â€” core-logic

`bReadItemNameConfigFile` (Game.cpp:22546-22604; call 630). Seps `"=\n"` (note: **no space**): a
line `Item=Dagger===================Dagger=` tokenizes as `Item`, `Dagger`(origin name),
`Dagger`(display name) â€” the `=` runs are collapsed padding. Trigger: token starting `Item` (4-byte
memcmp, 22592). Stored sequentially in `m_pItemNameList[]` as `(m_cOriginName, m_cName)`. Display
names cannot contain `=` or newline; spaces are fine (`Short Sword`).

### 4.3 MAGICCFG.TXT â€” client spell display config â€” core-logic

`bInitMagicCfgList` (Game.cpp:8048-8199; call 637; path `contents\\magiccfg.txt`). Trigger `magic`.
`m_pMagicCfgList[DEF_MAXMAGICTYPE=100]` (Game.h:95), index = field 1, duplicate id = fatal, **no
bound check**. 9 fields: `id, name, value1(manaCost), value2(reqInt), value3(goldCost), value4,
value5(skipped), value6(skipped), isVisible(0/1)` â€” cases 7 and 8 consume tokens without storing
(8156-8162). Header: `//-----Num-Name----ManaCost--ReqInt--Cost----OnMenu`.

### 4.4 SKILLCFG.TXT â€” client skill display config â€” core-logic

`bInitSkillCfgList` (Game.cpp:8223-8331; call 642; `contents\\Skillcfg.txt`). Trigger `skill`.
`m_pSkillCfgList[DEF_MAXSKILLTYPE=60]` (Game.h:96). 5 fields: `id, name, isUseable(0/1), useMethod`.

### 4.5 BItemcfg.txt â€” client crafting recipe display; CItemcfg.txt â€” dead â€” core-logic

`_bDecodeBuildItemContents` (Game.cpp:21959-21998) â†’ `__bDecodeBuildItemContents` (22189-22303).
Trigger `BuildItem` (9-byte memcmp). `m_pBuildItemList[DEF_MAXBUILDITEMS=100]` (Game.h:98). 17
fields: `name, skillLimit,` 6 Ã— `(elementName, elementCount)` (`xxx 0` = empty slot), `sprH,
sprFrame, maxSkill`. This is the *display* duplicate of the server's builditem.cfg (Â§2.7) keyed by
**names** instead of item ids; the manufacturing dialog cross-checks inventory by name
(`_bCheckBuildItemStatus`, 22001-22187) and skill 13 (`m_cSkillMastery[13]`, 22015).

`CItemcfg.txt` is **referenced by no code in this client** â€” `grep Itemcfg` hits only `BItemcfg`
(Game.cpp:21977). Dead data shipped to players.

### 4.6 contents%d.txt â€” shop pages, dialog text, agreement, news â€” core-logic

One numeric namespace, three loaders:

- **Shop inventories** â€” `_LoadShopMenuContents(cType)` â†’ `contents<cType>.txt` (Game.cpp:7696-7728,
  path built as `contents\\contents%d.txt`), parsed by `__bDecodeContentsAndBuildItemForSaleList`
  (7730-7850) into `m_pItemForSaleList[DEF_MAXMENUITEMS=140]` (Game.h:92). Trigger:
  `memcmp(token,"ItemForSale",4)` â€” **4 bytes only** (7836; quirk #3) â€” with the `DEF_MAXMENUITEMS`
  bound check at 7837. **19 fields** (verified cases 1-19): `name, itemType, equipPos, (effectType
  skipped, case 4), effV1â€¦effV6, maxLifeSpan, (maxFixCount skipped, case 12), sprite, spriteFrame,
  price, weight, (apprValue skipped, case 17), speed, levelLimit` â€” skipped fields are consumed but
  not stored (commented assignments at 7763, 7795, 7815). Header in contents1.txt:
  `;-------Name---Type--EPos--Effect--ETValue---MaxLife--MFixC--Sprite--SFrame--Price--Wgt--ApprV-Speed-LevelLimit`.
  Shipped shop pages: `contents1.txt`, `contents2.txt`, `contents907.txt`. The dialog-open path
  passes the server-chosen page id (EnableDialogBox case 11, Game.cpp:16855-16868).
  âš  The buy request sends the *name and stats the client read from this file*; the server
  re-derives the item by name â€” shop contents are client-side data with server-side price
  authority.
- **NPC talk / text pages** â€” `_LoadTextDlgContents(cType)` (17598-17642) and
  `_iLoadTextDlgContents2` (17646-17692): the whole file split on `\n` into
  `m_pMsgTextList[DEF_TEXTDLGMAXLINES=300]`, displayed verbatim in dialog 18. Page ids observed in
  data: 0-27 (system/agreement/news), 121-226 (quest/NPC talk), 500, 800-813 (shop-keeper talk),
  900-912, 1000 (news), `Contents217-219` (uppercase C).
- **Agreement** â€” `_LoadAgreementTextContents(0)` (24067-24116) reads `contents0.txt` line-wise
  into `m_pAgreeMsgTextList`.
- **contents1000.txt** â€” *written* by the client from the server's Noticement push (22461-22464,
  Â§2.13), then displayed via the text-dialog loader. The contents dir must be writable.

### 4.7 GameMsgList.txt â€” client UI message strings â€” core-logic

`_LoadGameMsgTextContents` (17697-17748): split on `";\n"` into `m_pGameMsgList[DEF_MAXGAMEMSGS=300]`;
messages referenced by hard index all over the UI (e.g. index 15/16 at 18188-18190). The closest
thing the original has to a string table; the trailing `;` per line is the separator, not content.

### 4.8 badword.txt and Curse.txt â€” XOR-obfuscated word lists â€” core-logic (filters) / replace-with-modern (obfuscation)

Both are obfuscated on disk and decoded to a temp file at startup, then deleted (loaded with key 35
at Game.cpp:737, 744; deleted 742, 749):

```
_iConvertFileXor(src, dst, cKey=35)            reference/original/Client/Misc.cpp:295-339
  bytes 0-9:   header. Each byte up to the first NUL is XOR 20 (0x14); the decoded ASCII decimal
               is the payload length. (Loop stops at first NUL, Misc.cpp:327-330.)
  bytes 10-N:  payload, each byte XOR cKey=35 (0x23) (Misc.cpp:318-319).
  validation:  atoi(decodedHeader) must equal fileSize-10 (Misc.cpp:331), else return false.
```

Verified live against the shipped `badword.txt`: file size 151; first 3 header bytes 0x25 0x20 0x25
(decimal 37 32 37); XOR 0x14 â†’ "141" = 151-10. Decode confirmed. (The doc's earlier "each non-zero
byte XOR 20" wording is imprecise â€” the loop XORs **bytes until the first NUL**, which for the
shipped files happens to be the 3 non-zero header digits.)

- decoded `badword.tmp` â†’ `CGameMonitor::iReadBadWordFileList` (reference/original/Client/GameMonitor.cpp:27-60):
  tokens split on `"/,\t\n"` (so `/`-separated word lists), â‰¤`DEF_MAXBADWORD` entries; used as
  *prefix* match on names (`bCheckBadWord`, 62-75).
- decoded `Curse.tmp` â†’ `CCurse::LoadCurse` (reference/original/Client/Curse.cpp:28-49): line-wise; lines
  starting `$` or `;` are comments (the one real comment convention in the codebase); concatenated
  into a 7000-byte buffer used by the chat curse filter (Shift-JIS aware in `filterChar`, 51-76 â€”
  Japanese-build leftover).
- Startup integrity: a *raw* `CONTENTS\badword.txt` must exist (release builds) or the client exits
  (`bCheckImportantFile`, Game.cpp:8201-8208).

**Modern mapping (whole Â§4):** all of CONTENTS becomes compiled JSON: `stage/lang.json` absorbs
GameMsgList + dialog/agreement pages (string-ID map per decisions.md rule 3); shops become
`stage/shops.json` (compiler joins the 19-field page entries against the item table and *reports*
stat drift vs Item.cfg); ItemName.cfg display names fold into the unified item schema;
badword/curse lists become plain JSON arrays â€” the XOR obfuscation is dropped (compiler decodes
once; document key 35/20 for the importer only).

---

## 5. sounds & music â€” core-logic

### 5.1 effect/voice WAVs â€” `reference/original/Helbreath/SOUNDS/` (227 files)

There is **no sound-id table file**; the table is the filename convention plus loader loops
(verified reference/original/Client/Game.cpp:4092-4105), all loaded at startup when sound is on:

| prefix | loaded ids | array | meaning |
|---|---|---|---|
| `C%d.wav` | 1-24 | `m_pCSound[]` | character voices/footsteps (24 files present) |
| `M%d.wav` | 1-156 | `m_pMSound[]` | monster + misc (151 files present; **M104, M136-M139 missing**) |
| `E%d.wav` | 1-53 | `m_pESound[]` | effects/UI/magic (52 files present; **E48 missing**) |

Arrays sized `DEF_MAXSOUNDEFFECTS=200` (Game.h:81). Missing files load as silent buffers
(CSoundBuffer keeps a null DSB and `Play` no-ops) â€” the remake must tolerate the same gaps.

Playback: **`PlaySound(char cType, int iNum, int iDist, long lPan)`** â€” note **one** `cType`
parameter holding the `'C'|'M'|'E'` selector (verified signature at reference/original/Client/Game.cpp:20881;
the earlier doc's `PlaySound(cType,'C'|'M'|'E', iNum, ...)` wrongly implied two leading args).
Distance attenuation (20888-20894): `iVol = (m_cSoundVolume-100)*20; iVol += -200*iDist;` with
`iDist` clamped to â‰¤10 â€” i.e. `vol = (m_cSoundVolume-100)*20 - 200*min(iDist,10)`, then clamped to
[-10000, 0]. **Playback is skipped entirely when `vol â‰¤ -2000`** (the play branch is `if (iVol >
-2000)`, 20896) â€” DirectSound hundredths-of-dB units. Buffers idle >30 s are released
(`ReleaseUnusedSprites`, 14398-14407).

WAV parsing (`CSoundBuffer::bCreateBuffer_LoadWavFileContents`, reference/original/Client/SoundBuffer.cpp:103-
160, header struct 12-27): assumes the **fixed canonical 44-byte PCM header** (`RIFF`,size,`WAVE`,
`fmt `,16,1,channels,rate,bytes/sec,align,bits,`DATA`,dataSize) â€” files with extra chunks
(LIST/INFO, fact) would be misread. All shipped WAVs are canonical (quirk #14).

### 5.2 music â€” `reference/original/Helbreath/MUSIC/` (11 WAVs, looped BGM) â€” core-logic

Same `CSoundBuffer` path (single-load mode), looping, volume `(m_cMusicVolume-100)*20` clamped
[-10000,0] (`StartBGM`, verified Game.cpp:30947-30986). Track selection is hardcoded on the current
*location name* prefix (30959-30972):

| location prefix | file |
|---|---|
| (Xmas: `m_bIsXmas && m_cWhetherEffectType >= 4`) | `music\Carol.wav` |
| `aresden` | `aresden.wav` |
| `elvine` | `elvine.wav` |
| `dglv`, `middled1`, `maze` | `dungeon.wav` |
| `middleland`, `inferniaA`, `inferniaB` | `middleland.wav` |
| `druncncity` | `druncncity.wav` |
| `abaddon` | `abaddon.wav` |
| anything else | `MainTm.wav` |

`Carol0/1/2.wav` exist on disk but are unreferenced by this client.

**Modern mapping:** miniaudio (decisions.md); compiler emits `stage/sounds.json` mapping symbolic
ids (`"monster.slime.die"`) to files, preserving the C/M/E numeric ids as provenance + a legacy-id
lookup (combat code references numeric ids). BGM map goes data-driven: per-map `music` key emitted
into the map JSON, replacing the prefix switch.

---

## 6. fonts â€” `reference/original/Helbreath/FONTS/` (.FNT) â€” core-logic (provenance only)

**No code in the client or server references `.fnt`/`FONTS` at all** (verified by repo-wide grep).
The shipped files are Korean-client leftovers. Sizes verified on disk:

| file | size | layout |
|---|---|---|
| `ENG00.FNT` | 2,048 B | **128 glyphs Ã— 16 B = 8Ã—16 px, 1bpp, 1 byte/row, ASCII-codepoint order â€” CONFIRMED** (glyph 0x41='A' at byte 65Ã—16 renders a recognizable A bitmap) |
| `ENG1.FNT`, `ENG2.FNT` | 4,096 B | 256 glyphs Ã— 16 B = 8Ã—16 px full codepage (extended-range ordering CP-437 vs CP-949 still unconfirmed) |
| `HAN3.FNT`, `Han4.fnt`, `Hangul00.fnt`, `Hangul01.fnt` | 11,520 B | 360 Ã— 32 B = 16Ã—16 px johab-style Hangul component sets (20 initialÃ—8 + 22 medialÃ—4 + 28 finalÃ—4 = 360) â€” classic KSSM layout, unconfirmed |

What the client actually renders text with:

1. **GDI font**: `CreateFont(16, â€¦, "Tahoma")` selected into the DirectDraw back-surface DC
   (reference/original/Client/DXC_ddraw.cpp:171-172, 584; `TextOut` wrapper 399-404). All `PutString*` text
   (Game.cpp:7989-8035) is GDI.
2. **Sprite font**: `sprfonts.pak` loaded at Game.cpp:675; drawn by the sprite-text routines around
   Game.cpp:7857-8047 with the static advance-width table `__cSpace[]` (Game.cpp:7853-7855) â€” per-
   ASCII-glyph widths baked in code, used for the stylized damage/level numbers and logo text.

**Modern mapping:** ignore `.FNT` (archive as provenance). Port: sprfonts.pak goes through the
normal sprite pipeline with `__cSpace` widths exported to its manifest; GDI Tahoma is replaced by
an SDL3-rendered TTF or a pre-baked bitmap font atlas â€” pick one in the client design doc; the 1999
look depends on Tahoma-11px-ish metrics (ledger item).

---

## 7. remaining binaries & non-asset files

- `reference/original/Helbreath/search.dll` â€” runtime helper next to the client exe; no import reference in
  the buildable client source (likely launcher/anti-cheat). Opaque â€” not ported. **replace-with-
  modern** (anti-cheat rebuilt; nothing to preserve).
- `reference/original/Client/StrTok.lib`, vendored `DDRAW/DINPUT/DSOUND` `.LIB`s â€” link-time only.
- `reference/original/Files/HGserver.exe` â€” prebuilt 2.24b server; correctness oracle for Â§2 behavior.
- `reference/original/Tools/*.rar|zip` â€” community editors (AnMap = map editor for Â§1 formats); useful for
  cross-checking `.amd` interpretation, not shipped data.

---

## 8. asset-compiler ingestion checklist (condensed)

| source | compiler output | shared by | tag |
|---|---|---|---|
| SPRITES/*.pak | PNG sheets + JSON manifests (decisions.md pipeline) | client | core |
| MAPDATA/*.amd (client/server copies are byte-identical â€” verified) | per-map JSON + tile blob; baked `water`/`blocked`/`teleport`/`farm` flags | client+server | core |
| Files/MAPDATA/*.txt | merged into per-map JSON (spawns, teleports, points; crusade/heldenian behind feature gate) | server | core + fork-addition |
| GameConfigs/Item*.cfg + CONTENTS/ItemName.cfg | `items.json` (unified schema, symbolic ids) | shared | core |
| GameConfigs/NPC.cfg | `npcs.json` (parser-true field names) | server (+client display subset) | core |
| GameConfigs/Magic.cfg + CONTENTS/MAGICCFG.TXT | `magic.json` (server fields + client display flags) | shared | core |
| GameConfigs/Skill.cfg + CONTENTS/SKILLCFG.TXT | `skills.json` | shared | core |
| GameConfigs/potion.cfg | `alchemy.json` (potion+crafting) | server | core |
| GameConfigs/builditem.cfg + CONTENTS/BItemcfg.txt | `recipes.json` (join by item id/name, verify agreement, report drift) | shared | core |
| GameConfigs/Quest.cfg | `quests.json` | server | core |
| GameConfigs/Crusade/Schedule/DupItemID.cfg | feature-gated event/anti-cheat config | server | fork-addition / replace-with-modern |
| GameConfigs/{Settings,Admin*,Banned*}.cfg, GServer/GMaps.cfg | `run/` server config JSONs (live config, not assets) | server | mix (drop/level core; admin/topology replace) |
| CONTENTS/contents*.txt, GameMsgList.txt | `lang.json` + `shops.json` + `dialog/*.json` | client | core |
| CONTENTS/badword.txt, Curse.txt (XOR-decoded) | `filters.json` | shared | core |
| SOUNDS/, MUSIC/ | files copied + `sounds.json` manifest with legacy-id map | client | core |
| notice.txt / noticement.txt | server runtime data (news), not compiled assets | server | core content |

Compiler validations worth automating from day one: cross-file referential integrity
(potion/builditem ingredient ids exist in items; shop entries match item stats; map tile ids exist
in tile registry; teleport dest maps exist), bounds (every indexed record < its original array
cap), and byte-identical re-emit of legacy formats for the wire-compat layer.

---

## quirks and bugs

1. **Server tile array stride uses height, not width.** Every tile access is `m_pTile + x +
   y*m_sSizeY` including the loader (reference/original/HGServer/Map.cpp:525, plus ~40 sites e.g. Map.cpp:186,
   762, Game.cpp:1407, 23563). Self-consistent, but on the three non-square maps (`arejail`/`elvjail`
   200Ã—120, `bisle` 274Ã—250) distinct coordinates alias the same `CTile`. Collision, item drops and
   owner tracking on those maps are subtly scrambled (bounds stay inside the allocation because
   SizeX > SizeY in all three). Ledger candidate: fix stride, note divergence on those 3 maps.
   **core-logic** quirk.
2. **NPC.cfg column comment contradicts the parser.** Header says `GoldMin GoldMax ExpMin ExpMax`;
   parser reads Exp dice first (cases 7-10, Game.cpp:16555-16591). Port the parser order. The
   trailing 28th column (`AreaSize`) is parsed by nothing. **core-logic.**
3. **`memcmp` prefix-keyword matching everywhere.** `"Item",4` (server 8491, client shop 7836 vs
   literal `"ItemForSale"`), `"potion",5` (36246), `"npc",3` shadowed by later `"npc-avoidrect",13`
   (23631/23644 â€” correct only due to `if` order). The Heldenian keyword family does NOT collide
   (full-length memcmps differ). A reordering "cleanup" would silently change parsing. **core-logic.**
4. **Negative price = not-for-sale encoding** in Item.cfg (Game.cpp:8357-8362): sign is a flag,
   magnitude is the price. **core-logic.**
5. **AdminList/BannedList buffer overflow**: length clamped into `len` then ignored â€”
   `memcpy(..., strlen(token))` into 10/20-byte fields (Game.cpp:50414-50417, 50483-50486). A
   >10-char `verified-admin` corrupts the admin list. **replace-with-modern** (admin/bans rebuilt).
6. **Unchecked record indices**: item id vs `DEF_MAXITEMTYPES` (8189-8195), magic id vs 100, skill
   id vs 60 (client too: Game.cpp:8098-8104, 8271-8277), map-point indices (`waypoint`,
   `initial-point`, `fish-point`, â€¦) vs caps, `iTeleportLocIndex++` vs `DEF_MAXTELEPORTLOC`. Config
   files are trusted input. **core-logic** (compiler must bounds-check).
7. **50,000-byte stack buffer for config reads** (`char cData[50000]`, Game.cpp:8149-8161 and clones
   e.g. Magic 21136): `ReadFile` writes `dwFileSize` bytes unchecked â€” a config >50 KB is a stack
   smash. Same constant caps the config-push-to-client packets. **replace-with-modern** (the compiler
   reads with a heap buffer; the wire-compat layer keeps the 50k cap).
8. **Schedule.cfg shares one index across all schedule lists** (Game.cpp:47193-47331). **fork-addition.**
9. **Settings.cfg dead keys**: `rare-drop-rate`, `jail-mode`, `farm-mode`, `neutral-creatures` are
   shipped but matched by no parser keyword â€” silently ignored; the "1 to 10000" validations test
   `strlen(token)`, not the value (5240) â€” vacuous. **core-logic** (drop-rate intent unclear; the
   dead `rare-drop-rate` suggests a feature was planned).
10. **Noticement truncation latency**: the client writes `contents1000.txt` on both CONFIRM and
    REJECT (client Game.cpp:22458-22464) with `fwrite(cp, strlen(cp), 1, â€¦)` â€” an empty CONFIRM
    truncates the local news file to 0 bytes. Harmless only because the size-compare dispatch is
    commented out (server Game.cpp:11553-11554). Re-enabling the size handshake would blank the news
    dialog on alternate logins. **core-logic.**
11. **item-event trailing columns unparsed**: the map `.txt` `item-event` records document `type`
    and `mob_list â€¦ EOL` (middleland.txt header) but the parser stops after `day` (Game.cpp:23184-
    23260); leftover tokens fall back into the keyword matcher and match nothing. **core-logic.**
12. **Client ignores `.amd` TILESIZE** and hard-assumes 10 bytes/tile (MapData.cpp:823-824) while
    the server honors the header (Map.cpp:503,524) â€” a non-10 file desyncs client/server collision.
    **core-logic.**
13. **XOR converter error path leaks**: `_iConvertFileXor` returns false on header/size mismatch
    *after* opening the destination file (Misc.cpp:320) without closing it (returns at 332), leaking
    the handle and leaving a 0-byte tmp. **core-logic** (importer should close on every path).
14. **Fixed 44-byte WAV header parse** (SoundBuffer.cpp:12-27, 115) â€” no chunk walking; any
    re-exported WAV with an extra chunk plays garbage. The importer should re-canonicalize while
    copying. **core-logic.**
15. **Missing sound files are load-time normal**: M104, M136-M139, E48 absent vs loader ranges
    C1-24/M1-156/E1-53 (Game.cpp:4092-4105) â€” silent no-op at play time. Don't "fix" by erroring.
    **core-logic.**
16. **`DEF_MAXSOUNDEFFECTS` mismatch**: arrays sized 200 but loader fills only the ranges above;
    `ReleaseUnusedSprites` iterates all 200 â€” fine, but any new id >156 must extend the loader, not
    just drop a file in. **core-logic.**
17. **Error-message copy-paste lies**: Item.cfg field 26 (`m_cItemColor`) reports "Category" on
    error (8474); DupItemID errors say "magic number" (41285). Trust assignments, not log text.
    **core-logic.**
18. **`m_cGederLimit`** (sic) and `Whether*` (sic, weather) field names â€” keep a rename map in the
    compiler, not the typos. **core-logic.**
19. **Name-keyed lookups are 20-byte `memcmp`s** (`_bInitItemAttr` server 8532, client recipe
    matching): item names sharing a 20-char prefix collide. Shipped data avoids this; the compiler
    should assert uniqueness of truncated names. **core-logic.**
20. **Map name-based hardcoding** (`fightzone*`, `icebound`, BGM prefix table, `defaultmw`
    subdirectory) â€” behavior encoded in *names*, not data; all become explicit fields in compiled
    map JSON. **core-logic.**

---

## verification log

Re-checked field-by-field against the byte-frozen parsers (every byte-layout table + 15+ other
claims). Outcome per check:

**Byte-layout tables â€” all verified correct:**

- `.pak` loader (Sprite.cpp:36-43, Game.cpp:3352-3353): offset 20 = sprite count; 24+N*8 = dir entry
  (first 4 = start); start+100 = total frames; start+108+12*frames = bitmap; colorkey `*wp`
  (Sprite.cpp:80). **Exact.**
- `.amd` per-tile record â€” client (MapData.cpp:832-850) and server (Map.cpp:524-548): 4 shorts +
  byte-8 attr bits (0x80/0x40/0x20) + water == floor id 19. Client ignores 0x20 and TILESIZE.
  **Exact.**
- Tile-sprite registry (Game.cpp:3482-3532): all bases/counts/pak names. **Exact.** (Refined the
  `structures1` 51/55 slot note and added the Snoopy 8â†’10 / 1â†’2 count comments.)
- Item.cfg 26-field record incl. negative-price encoding (8357-8362). **Exact.**
- NPC.cfg 27 fields, Exp-before-Gold (cases 7-10 at 16555/16567/16579/16591). **Exact** (quirk #2
  confirmed).
- Magic.cfg 21 fields (last = m_iAttribute, case 21 at 21409-21420). **Exact.**
- Contents shop `ItemForSale` 19-field parser with skipped cases 4/12/17 (7747-7828). **Exact.**
- XOR converter (Misc.cpp:295-339): header XOR 20 / payload XOR 35 / validate fileSize-10.
  **Verified live** by decoding shipped badword.txt (151 â†’ "141"). **Refined** the "non-zero byte"
  wording to "bytes until first NUL."

**Other claims spot-checked (â‰¥15):**

1. StrTok separators: `0x0D`+`0x0A` separator, NUL terminates (StrTok.cpp:71-72). âœ“
2. StrTok `m_cToken[256]` cap (StrTok.h:22). âœ“
3. `npc`/`npc-avoidrect` load-bearing `if` order (23631/23644). âœ“
4. Sound loader ranges C1-24 / M1-156 / E1-53 (Game.cpp:4093-4104). âœ“
5. PlaySound volume formula + skip-at-â‰¤-2000 (20888-20896). âœ“ â€” **but found a doc error:** the
   signature is `PlaySound(char cType, int iNum, int iDist, long lPan)` (one cType arg), not the
   doc's `PlaySound(cType,'C'|'M'|'E', iNum, ...)`. Fixed in Â§5.1.
6. StartBGM locationâ†’file table incl. Xmas condition (30959-30972). âœ“
7. Settings.cfg raid-time defaults 3/3/3/3/10/45/60 (5324-5377). âœ“
8. potion `memcmp 5` / crafting `memcmp 8` (36246/36251). âœ“
9. badword/Curse XOR key 35 call sites + delete-after (737-749). âœ“
10. badword integrity check + TREES1 anti-tamper, size checks commented out (8201-8221). âœ“
11. item-event = 6 fields, trailing columns dead (23184-23260). âœ“ (quirk #11)
12. Magic.cfg duplicate-id-fatal + no bound check (21172-21179). âœ“
13. builditem `m_iMaxValue = Î£(value*100)`, validate-by-name fatal (40435-40441). âœ“
14. `_LoadShopMenuContents` path `contents\\contents%d.txt` (7696-7728). âœ“
15. `_SetupNoAttackArea` sets tile bit 0x04; iGetAttribute masks 0x05/0x06 (Map.cpp:752-791,
    Game.cpp:17745 etc.). âœ“ â€” decoded the bit meanings (gap closed).

**Errors found and fixed in this refined version:**

- **PlaySound signature** (Â§5.1): original doc implied a 5-arg form `PlaySound(cType, 'C'|'M'|'E',
  iNum, iDist, lPan)`. Actual: `PlaySound(char cType, int iNum, int iDist, long lPan)` â€” `cType` IS
  the 'C'/'M'/'E' selector. Corrected.
- **XOR header description** (Â§4.8): "each non-zero byte XOR 20" â†’ "bytes until first NUL XOR 20"
  (the loop is `while(pHeader[i])`). Corrected and reconfirmed by live decode.

**Gaps closed (were open questions in the original doc):**

- Map `.txt` modes 28-37 (DynamicGate*, Heldenian*, Apocalypse*) read case-by-case; field orders
  tabulated in Â§1.4 (DynamicGateCoord = 7 fields, HeldenianTower = 4, WinningZone = 2, GateDoor =
  3; verified Game.cpp:23279-23613).
- `CTile.m_iAttribute` runtime bits decoded: 0x01 own-side, 0x02 enemy-side, 0x04 no-magic; set by
  `_SetupNoAttackArea`, queried via masks 0x05/0x06 (Â§1.5).
- `.amd` client-vs-server byte-equality: all 79 pairs MD5-identical (no diff to ledger).
- `.FNT` ENG00 layout positively confirmed (8Ã—16, 1bpp, ASCII order) by rendering glyph 'A'.
- builditem `m_iMaterialItemValue` storage confirmed (case 20, value[5] at 40385; maxValue math at
  40440-40441) â€” its *gameplay* effect remains gameplay-systems scope.

**Not re-verified (carried forward):**

- `.FNT` extended-range ordering for ENG1/ENG2 (CP-437 vs CP-949) and the Hangul johab layout â€” no
  loader exists; only ENG00 ASCII order was positively confirmed.
- `search.dll` internals â€” PE inspection out of scope.
- Character/account full per-key value formats â€” persistence-system scope (container only here).
- Contents page-id â†’ purpose census â€” UI/dialog analysis scope.
- The exact GDI paletteâ†’565/555 rounding feeding the pak colorkey (rendering doc's gap, not this
  doc's).

## open questions

- **`.FNT` extended layout** â€” ENG00 confirmed (8Ã—16, 1bpp, ASCII order); ENG1/ENG2 (256-glyph)
  codepage ordering and the 360-glyph johab Hangul layout remain inferred from size only. Needed
  only for pixel-faithful Korean text; otherwise archive.
- **`search.dll`** â€” purpose unknown (no source, no import from the buildable client). PE inspection
  out of scope; assumed launcher-era anti-cheat (replace-with-modern).
- **Tile id gaps in the registry** (32-69 except 50-shifted shadows, 146-149, 196-199, 225/229
  boundaries): which `.amd` files actually reference unregistered ids, and did the original render
  them as nothing by design? The compiler's tile-id validation pass answers this mechanically.
- **`m_iMaterialItemValue` gameplay effect in builditem.cfg** â€” storage confirmed (case 20; all 0
  in shipped data, surfacing only via the `maxValue` math); the manufacturing/quality effect lives
  in the crafting handler (gameplay-systems analysis).
- **Map `.txt` crusade/energy-sphere field orders** â€” `strategic-point`, `energy-sphere-*`,
  `strike-point` (cases 20-23) keyword/storage are documented but those rarely-used records were
  not read line-by-line (Heldenian/Apocalypse/DynamicGate cases 26-37 now ARE). Verify the crusade
  cases before compiling crusade-enabled maps â€” only if crusade ships (cut decision pending).
- **Which contents page ids the server can request** (`EnableDialogBox(18, cTypeâ€¦)` sends page
  numbers over the wire) â€” full idâ†”purpose census belongs to the UI/dialog analysis; the loaders
  are fully documented here.
- **Character/account file full schema** â€” keyword list located (Game.cpp:7279-7404) but per-key
  value formats (item blocks, `magic-mastery` string encoding) are persistence-system scope
  (replace-with-modern); this doc covers only the container format.
