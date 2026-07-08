# analysis docs â€” index

Documentation of the original 1999-era Helbreath source under `reference/original/` (community-fork
lineage: client 3.51/3.82 by Cleroth/Diuuude/Snoopy81, server HGServer 2.24b with integrated
login server). These docs are the reference base for the ground-up remake described in
`design/decisions.md`.

## how to use these docs

- **Start with `inventory.md`** for the lay of the land (directory topology, the two god files,
  region maps of both 44k/58k-line `Game.cpp`s), then read the system doc you are porting.
- **Citations are `relative/path:line`** against the byte-frozen `reference/original/` tree. The parsers
  and code are documented as authoritative; where data files and code disagree, the code wins
  and the disagreement is listed as a quirk.
- **Provenance caveat (applies everywhere):** this is *not* vanilla 1999 source. The client is a
  Snoopy 3.51-lineage build (800Ã—600 with the HUD moved into the bottom band); the server is a
  community-modified 2.24b derivative with mod systems (majestic/Gizon, angels, enchanting,
  Heldenian, repair-all) and some regions reconstructed from IDA decompiles. The shipped
  binaries (`reference/original/Files/HGserver.exe`, the prebuilt client) are the final correctness
  oracle for ambiguous regions.
- **`bugs-and-quirks.md` is the consolidated defect list** (177 entries, deduplicated across
  systems), each with location, severity and a preserve/fix recommendation. It feeds the
  bug-for-bug quirks ledger mandated by `design/decisions.md` â€” final preserve/fix decisions land
  in decisions.md as each system is ported; the per-doc "quirks and bugs" sections remain as
  in-context detail.
- Every doc ends with **open questions** (what that analysis could not determine); those are
  rolled up in the *open gaps* section below.
- "Modern mapping" paragraphs inside each doc translate original mechanisms to the agreed
  remake stack (SDL3 + miniaudio + shared/net per decisions.md) â€” they are suggestions, not
  settled decisions, unless decisions.md says otherwise.

## document index

| doc | covers |
|---|---|
| `inventory.md` | Survey of the whole `reference/original/` tree: directory topology, client/server source file rosters, functional region maps of both god files, asset/data inventories. |
| `rendering.md` | DirectDraw layer + CSprite blitters: surfaces, the dual 565/555 pixel paths, blend lookup tables, pakâ†’surface asset path, clipping/coordinate spaces, full per-routine draw catalog with exact per-pixel math and SDL3 mappings, night tinting, weather overlays. |
| `client-core.md` | Application skeleton: startup/shutdown, game-mode state machine, loading chain, frame loop/timing/frame-skip, input capture (keyboard/DirectInput mouse/text), DirectSound audio stack, timers, settings, the dead CalcSocket channel. |
| `client-ui.md` | In-game UI layer: dialog data model and z-order/focus rules, all 50+ dialog geometries and draw/click handlers, bottom HUD (icon/gauge panels), guide/full maps, chat, drag-drop item flow, tooltips, keyboard shortcuts. |
| `networking-protocol.md` | The byte-precision wire oracle: XSocket framing + XOR cipher, message header layout, login/character/enter-game handshake packets, in-game motion/common/chat/event/notify channels, master dispatch tables, dead serverâ†”server protocol. |
| `server-game-logic.md` | Authoritative game rules: tick architecture, stats/exp/leveling, the full melee/ranged damage pipeline, magic system (cast chance, resistance, all effect types), skills/SSN, items (attribute bits, equip, durability, upgrades, enchant), loot generation, alchemy/crafting/manufacturing, PK/criminal/reputation. |
| `server-world.md` | World simulation: tile model and map loading (.amd + per-map .txt), NPC templates and spawning, mob AI state machine, NPC interaction (shops/bank/quests), world events (crusade/apocalypse/heldenian/energy spheres), guilds, day-night/weather, dynamic objects, fishing/mining/farming, teleports, economy flows. |
| `login-account.md` | Account/login flow end to end: socket topology, on-disk account and character file formats (field-exact), account/char create/delete/password packets, char-list wire layout, loginâ†’game handoff, security analysis. |
| `asset-formats.md` | Every file format the game reads/writes: shared parsing machinery, .pak summary, .amd maps + tile-sprite registry, all GameConfigs tables (Item/NPC/Magic/Skill/potion/Quest/builditem/â€¦), client CONTENTS files, sounds/music, fonts, plus the asset-compiler ingestion checklist. |
| `dead-code.md` | Dead/vestigial/commented-out code: orphaned files, never-called methods, the collapsed multi-server architecture, #ifdef gates and _DEBUG divergences, client/server twin-file duplication metrics, cut-content hints (quest system, teleport NPCs, feedback card). |
| `bugs-and-quirks.md` | Consolidated, deduplicated bug/quirk ledger input: 177 entries across all systems with location, severity, and preserve/fix recommendations per the bug-for-bug strategy. |

## open gaps

Items the analysis could not (or deliberately did not) pin down. No dives failed outright; these
are bounded follow-ups. Grouped by owning doc.

### rendering
- `DrawEffects` (Client/Game.cpp:6671-7518) was sampled and grep-covered, not exhaustively
  tabulated per effect type; the full effect-type â†’ (effect pak, Put* routine, offset) table
  belongs in a future effects-system doc (see *missing coverage* below).
- Meaning of the 4 bytes between the frame table and BMP payload in each sprite record, the
  second DWORD of each 8-byte pak directory entry, and the contents of the 20-byte pak header /
  100-byte sprite header â€” opaque to the client code; needs pak-spec/paktool confirmation.
- Exact GDI `SetDIBitsToDevice` paletteâ†’565/555 rounding (the colorkey is derived
  post-conversion) was not verified against a real surface dump; affects the asset pipeline's
  RGB888â†’565 key-collision check.
- Per-dialog catalog of which UI coordinates are 640-based+SCREENX/SCREENY vs natively 800-based
  was deferred to the UI analysis for coordinate normalization (client-ui.md Â§2.2 now carries
  the table; remaining odd cases flagged there).
- Whether the 832Ã—632 PDBGS clip can ever crop the rightmost/bottom tile row at extreme scroll
  values was not exhaustively verified.
- Visual confirmation (against the prebuilt client) of the unconditional (5,5,5) additive grid
  and the snow-on-HUD-bar behavior on real hardware was not performed.

### client-core
- `search.dll` internals: binary-only; only its export contract
  (`__FindHackingDll__("CRCCHECK")` must return 1) is documentable.
- System-menu volume sliders and per-dialog mouse-wheel consumption (`m_DInput.m_sZ` reset
  discipline) live in the dialog batches (Game.cpp:32517-37867) â€” core doc covers only
  initialization (volumes start at 100, never persisted).
- `bSendCommand`'s full per-message byte layouts were intentionally left to the
  networking-protocol doc; core documents only its role and the random XOR key per send.
- `InitDataResponseHandler` position constants (`m_sPlayerX = pivotX+14+5`, view
  `(pivotX+7)*32-16`) were recorded literally but not derived/verified against the server's
  RESPONSE_INITDATA composer.
- The `DEF_USING_WIN_IME` input path (RichEdit window, Korean IME) is compiled out in this build
  and was only summarized.
- Whether `WM_CLOSE` during ONLOADING leaks the open pak file handle mid-CSprite-construction
  was not traced.
- `timeGetTime()` 49.7-day wraparound assumed irrelevant but unverified for long observer
  sessions.
- The retail (pre-fork) trigger for `DEF_GAMEMODE_ONVERSIONNOTMATCH` could not be determined
  from this source â€” needs the protocol side to identify the version-mismatch login response.

### client-ui
- GameDialog2.pak frame semantics (HUD bar frames 12/13/17/18, icon frames) are inferred from
  width math and call sites only â€” the pak was not frame-dumped, so fill direction
  (left-to-right vs right-to-left depletion) is unconfirmed.
- Per-frame meaning of DialogText.pak sprite 0 (ND_TEXT frames 0..22) is recorded from call
  sites only, not image inspection.
- Dialog 39 (give-item state holder, 291Ã—413, never drawn) â€” whether any surviving code path
  expects it to render was not fully traced.
- Producers of `m_stDialogBoxInfo[22].sV1/sV2` (which server events select which Newmaps plate
  for the full-map dialog) were not traced.
- Scroll-thumb drag behavior for dialogs 14/15/21/48 (`bIsScrollSelected` set by focus, but only
  10/18/48 visibly consume `cLB` in draw) needs runtime verification.
- This is a Snoopy 3.51-lineage source: vanilla 640Ã—480 HUD geometry (yâ‰ˆ434) survives only as
  fossils (dialog 29 rect, bItemDrop_IconPannel) â€” an authoritative vanilla HUD layout would
  have to be reconstructed from pak frame sizes if desired.
- `m_stMCursor.sCursorFrame` producers (cursor shape per hover target) live in the
  world-interaction half of CommandProcessor and were not catalogued.
- Full interior geometry of every large dialog was catalogued at plate/anchor/major-hitbox
  level, not down to every text row â€” biggest remaining: `DrawDialogBox_Shop` (35619),
  `_Exchange` (33796), and the three crusade dialogs (40544/40881/41104).

### networking-protocol
- Complete per-notify byte-layout table for all ~170 `DEF_NOTIFY_*` sub-bodies â€” only the
  framing and ~a dozen representative sub-bodies are documented; a full pass over the 1500-line
  `SendNotifyMsg` (HGServer/Game.cpp:14268) and the ~50 client `NotifyMsg_*` parsers is still
  needed before the remake serializes notifies.
- Full `SendNotifyMsg` argument-to-wire mapping (sV1..sV9 + pString + pString2 widths per case)
  not exhaustively enumerated.
- `iComposeMoveMapData` exact per-direction edge-strip ix/iy ranges (HGServer/Game.cpp:3464) â€”
  per-tile encoding confirmed, precise dimensions per direction not tabulated.
- Dead-owner (0x02) NPC sub-record field widths not byte-diffed against the client reader (only
  the live-owner branch fully verified).
- Whether any `cKey != 0` send path accidentally double-applies the XOR cipher â€” verified
  `pGetRcvDataPointer` decrypts once and `bDecode` is a no-op, but not every server `iSendMsg`
  call was audited.
- Gate/log/world-server live wire body formats (MSGID_PARTYOPERATION, MSGID_REQUEST_PLAYERDATA,
  GSM_* envelopes) â€” all stubbed/commented in 2.24b; values catalogued but bodies only partially
  reconstructable; the original separate LoginServer/GateServer binaries are not in this tree.
- `m_wEnterGameType` / character-slot indexing authority â€” unclear if the slot index is ever
  authoritative on the wire (the server appears to re-derive from the account file).

### server-game-logic
- Server lineage identification: a diff against vanilla 2.24b is needed to split retail rules
  from mod rules (char-point limit, drop rates, enchant system, kill broadcast, Gizon upgrades,
  hunger floor) before the quirks ledger is finalized.
- `bGetItemNameWhenDeleteNpc` (Game.cpp:54949) â€” the ~270-line fixed/boss single-drop ID table
  complementing `NpcDeadItemGenerator` was not fully extracted.
- `Effect_Damage_Spot_Type2` and `Effect_Damage_Spot_DamageMove` (Game.cpp:28636, 29081) â€”
  assumed Effect_Damage_Spot plus knockback; exact line-level differences not audited.
- Slate combination result distribution (`ReqCreateSlateHandler`, Game.cpp:46407) not traced.
- `m_iHitRatio` persistence/drift audit (incrementally mutated on skill up/down and saved, never
  recomputed) requires a save-file format check.
- `m_iSpellCount` pre-cast lifecycle vs client protocol (possible false "Spell Hack"
  disconnects) needs protocol-level tracing with the client message flow.
- Active build flags of the shipped `Files/HGserver.exe` (DEF_TESTSERVER Ã—100 SSN, DEF_TAIWANLOG)
  unknown without binary inspection.
- Crusade/Heldenian mechanics, guild ops, exchange/trade, bank, quests, fishing/mineral
  generators and GM commands are covered only where they intersect combat/items (see *missing
  coverage*).
- The embedded per-spell numeric table is summarized from Magic.cfg; the per-NPC drop genLevel
  table covers all listed types but the Npc.cfg gold-dice cross-reference is not included.

### server-world
- Apocalypse gate/boss-wave driver: DynamicGateType/DynamicGateCoord/ApocalypseMobGenType/
  ApocalypseBossMob are parsed and stored but the live spawn/teleport driver was not located
  (candidate code at Game.cpp:11233-11247 is commented out and references `sub_428CD0`); needs
  comparison with a cleaner 3.51 source or a pass over teleport-on-step paths.
- Energy-sphere knockback movement (which attack handler moves the sphere NPC and by how much)
  lives inside `iCalculateAttackEffect`/`Effect_Damage_Spot` and was not traced.
- `SendCollectedMana` and `_bNpcBehavior_ManaCollector`/`_bNpcBehavior_Detector` internals (mana
  amounts per tick, detector alarm rules) â€” regions ~41510+/44472+ not read.
- `Crusade.cfg` record format (`bReadCrusadeStructureConfigFile`) and full
  `CreateCrusadeStructures` placement details â€” only partially read (42932-43000).
- `Quest.cfg` format (`_bDecodeQuestConfigFileContents` ~39698+) and `__iSearchForQuest`
  selection weights â€” quest flow documented, table format not.
- Server-side consumers of `m_cDayOrNight` beyond the client notification were not exhaustively
  verified across the 58k-line file.
- IDA-named heldenian state flags var_88C/var_89C/var_8A0/var_A38: initialization sites not
  fully traced; meanings inferred only.
- Fightzone reservation lifecycle: `FightzoneReserveProcessor` is an empty stub but ticket
  handlers exist â€” vestigial status unconfirmed.
- `sMobEventAmount` (default 15) appears to have no reader; its only setter is the broken
  mobevent-amount keyword â€” likely dead, unverified.
- `m_stDynamicGateCoords[10]` (Map.h:190-195) appears write-only â€” multi-gate support possibly
  dead data.

### login-account
- Could not cross-check this re-implemented login server against an authentic 1999 Log Server
  (none in the tree) or against the prebuilt `Files/HGserver.exe` â€” which byte layouts are
  wire-compatible with the shipped binary vs only with rebuilt source is undetermined.
- Could not confirm whether any shipped client build Pops appr-color as 8 bytes (which would
  make GetCharList's u64 correct); only the `int` client field is visible in source.
- The meaning/use of `G_cCmdLineTokenA` (120 bytes in ENTERGAME, 50 in CREATENEWACCOUNT) was not
  fully traced; `RequestEnterGame` pops it and ignores it.
- Could not run the server to confirm whether a freshly created character with
  `character-loc-map = default` and `loc-x/y = -1` resolves to a map initial point or hard-fails
  the loader (compounded by the lost-starting-kit bug, bugs-and-quirks L1).
- Account-level limits beyond the 4-character cap (IP concurrent-account limits, BannedList.cfg
  bans, anti-downer >9 conns/IP, penalty-block-date time bans) live in the game-socket accept
  path / char loader; their original ownership in stock 2.24b is unclear.
- `reserved-fightzone-id` / `m_iReserveTime` expiry date arithmetic (Game.cpp:7499-7508) was not
  fully traced to where it is set.

### asset-formats
- Exact `.FNT` binary layout unverified: no loader exists anywhere in the tree; the 8Ã—16 ASCII /
  360-glyph 16Ã—16 johab layouts are inferred from file sizes and hexdump only.
- `search.dll` purpose unknown (no source, no imports from buildable client code); not inspected
  at the PE level.
- Map `.txt` modes 28-37 (DynamicGateCoord, HeldenianTower/GateDoor/WinningZone,
  ApocalypseBossMob rect order) documented from the keyword table and storage targets but not
  read case-by-case; verify before compiling GodH/BtField/HRampart.
- `builditem.cfg` `m_iMaterialItemValue` semantics (third number per material triple): only the
  `m_iMaxValue = Î£(value*100)` formula was traced; gameplay effect lives in the manufacturing
  handler.
- Byte-equality of the 79 client vs server `.amd` copies assumed, not hash-verified; the
  compiler should diff and prefer the server copy.
- Full per-key value formats of character save files (item blocks, magic-mastery string
  encoding) located (HGServer/Game.cpp:7279-7404) but deferred to a persistence-system analysis;
  only the container format is documented.
- Complete census of contents page id â†’ purpose (which dialog/NPC requests which page over the
  wire) deferred to the UI/dialog analysis; all loaders and observed ids are documented.
- `CTile.m_iAttribute` runtime bit semantics (crusade zone/side bits set by `_SetupNoAttackArea`)
  noted as runtime-only, not fully decoded into bit meanings.

### dead-code
- Exact payload semantics of the reverse-engineered notify opcodes 0x0BE5 and 0x0BE8 â€” the
  source itself flags them as guesses (Client/NetMessages.h:286,290); neither side has a live
  sender/parser, so layout needs a 3.82 packet capture.
- Whether the dead banking pair `bPlayerItemToBank`/`bBankItemToPlayer` (Game.cpp:21855/21895)
  matches the live MSGID-driven bank path byte-for-byte; confirmed uncalled but slot semantics
  not diffed.
- Per-opcode revive-vs-drop classification of the 65+ unused multi-server `MSGID_*` constants;
  needs the loginserver/account-flow design not yet settled in decisions.md.
- The original formula behind `CalculateGuildEffect` (Game.cpp:17045) â€” body deleted, only the
  "ERROR POINT" crash note survives.
- Contents of the linked `Cint.lib` (CInt obfuscated-int anti-tamper) â€” compiled logic lives in
  the .lib binary; not confirmed fully inert.
- Full enumeration of trivial `_DEBUG`-only client toasts â€” load-bearing ones captured; ~12
  `_DEBUG` sites exist and a few minor ones were not individually verified.
- Whether the commented-out `AdminOrder_SummonGuild`/`AdminOrder_CleanMap` GM commands survive
  under a different live name â€” not exhaustively proven absent.

### missing coverage (systems no doc owns yet)

Noticed while cross-checking the docs against `inventory.md`'s region maps:

- **Effects system doc** â€” the full effect-type â†’ (pak, blend routine, offsets, sounds) table
  for `bAddNewEffect`/`DrawEffects` (Client/Game.cpp:5629-7855); flagged by rendering and needed
  by the asset pipeline's blend-class ground truth.
- **Character animation state machines** â€” the ~5k-line `DrawObject_On*` region
  (Client/Game.cpp:8384-13438): per-action frame sequencing, equipment layering order, dye
  application per body part. Touched by rendering/client-core only in passing.
- **Party system** â€” server `CPartyManager` (PartyManager.cpp) + the full party ops region
  (HGServer/Game.cpp:51206-52038) and the in-process `PartyOperation` envelope; referenced by
  game-logic (exp split) and networking (MSGID values) but owned by neither.
- **Exchange/trade system** â€” HGServer/Game.cpp:38403-38923 plus the client exchange dialogs;
  only the UI grid and a few handlers are documented.
- **GM/admin command catalog** â€” the three AdminOrder_* batches (HGServer/Game.cpp:33553+,
  40757+, 46049+) and the 43 AdminSettings keys; only config parsing is documented.
- **Persistence-system doc** â€” full per-key character/account save semantics (item-block fields,
  mastery encodings, validation/repair rules on load), explicitly deferred by both
  asset-formats and login-account; prerequisite for save migration.
- **Quest system tables** â€” Quest.cfg field semantics and `__iSearchForQuest` weights (flagged
  by server-world); the designed-but-cut quest types are catalogued in dead-code Â§6.
- **Prebuilt binaries** â€” `Files/HGserver.exe` and `Helbreath/search.dll` were not inspected
  (build flags, login wire compatibility, anti-cheat behavior); several gaps above depend on
  them.
- **Vendored libs** â€” `Client/CxImage/` and `Client/jpeg/` deliberately out of scope (used only
  for screenshots; dropped in the remake).
