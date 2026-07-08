# refined analysis â€” verification rollup & index

Second-pass verification of the nine system dives in `reference/analysis/`. Each refined doc was
re-derived against the byte-frozen `reference/original/` tree: every load-bearing claim was re-checked
against source lines, errors were corrected, and listed open questions were either closed (with
evidence) or re-stated as bounded follow-ups. This file is the rollup â€” what changed, what is
still open, and the consolidated **cut-candidate list** for the user's scope decisions.

## how this layer relates to the originals

- **Originals are untouched.** The first-pass dives stay in `reference/analysis/*.md` (plus the
  consolidated `bugs-and-quirks.md`, the `inventory.md` survey, and the original
  `readme.md` index). Nothing in that directory was edited in this pass.
- **Refined docs supersede their namesakes** for porting work: `reference/analysis/refined/<key>.md`
  is the corrected, gap-closed version of `reference/analysis/<key>.md`. Read the refined doc; fall
  back to the original only for the wider prose context that was not re-walked.
- **Citations remain `relative/path:line`** against `reference/original/`. Where the refined doc moved a
  citation, the old line is noted as "was X, is Y" so the correction is auditable.
- **Provenance caveat still applies everywhere.** `reference/original/` is *not* vanilla 1999: the client
  is a Snoopy 3.51/3.82-lineage 800Ã—600 build (HUD moved to the bottom band; vanilla 640Ã—480
  geometry survives only as fossils), the server is a modified HGServer 2.24b with mod systems
  (majestic/Gizon, angels, enchanting, Heldenian, repair-all) and some IDA-reconstructed regions,
  and the login server is an integrated re-implementation. The shipped `Files/HGserver.exe` and
  the prebuilt client are the final correctness oracle for any region this pass could not pin
  from source.

## new docs produced alongside this pass

| doc | what it adds |
|---|---|
| `../notify-channel.md` | Unified server-composer â†” client-parser table for the `DEF_NOTIFY_*` channel: **182 opcode bodies** reconciled side-by-side. Surfaces **35 width/layout mismatches** (over-sends, header-only client reads, two structural cross-wires, one same-length semantic cross-wire). This is the authority for serializing notifies in the remake â€” see the *notify mismatches* section below. |
| `../method_tree.json` | Merged call-flow graph of the **original** source only (schema `hb-method-tree-v1`): 807 nodes / 808 edges, client=413 / server=394, 0 dangling stubs. Built from the two god files + support files. |
| `../method_tree.html` | Single-file vanilla-JS viewer for the graph above: projectâ†’systemâ†’owner tree, search, calls / called-by navigation, flow breadcrumb. Loads via `fetch` with a file-picker fallback. |

## per-doc verification table

Claims checked, errors corrected, and gap movement per refined doc. "Errors" are factual
corrections folded into the refined text; "gaps closed" were open questions this pass resolved
with evidence; "gaps remaining" are bounded follow-ups (rolled up at the end of this file).

| refined doc | claims checked | errors corrected | gaps closed | gaps remaining | cut-candidates tagged |
|---|--:|--:|--:|--:|--:|
| `rendering.md` | 33 | 3 | 4 | 5 | 7 |
| `client-core.md` | 41 | 4 | 1 | 8 | 12 |
| `client-ui.md` | 45 | 3 | 3 | 6 | 14 |
| `networking-protocol.md` | 42 | 6 | 4 | 7 | 13 |
| `server-game-logic.md` | 31 | 2 | 1 | 8 | 13 |
| `server-world.md` | 52 | 4 | 2 | 8 | 9 |
| `login-account.md` | 48 | 6 | 1 | 6 | 9 |
| `asset-formats.md` | 31 | 2 | 5 | 7 | 13 |
| `dead-code.md` | 52 | 7 | 3 | 5 | 20 |
| **total** | **375** | **37** | **24** | **60** | **110** |

### notable corrections (the ones that change a decision)

- **`networking-protocol.md` / `notify-channel.md` â€” `DEF_NOTIFY_HP` (0x0B07) sends two DWORDs
  (HP + HungerStatus), not one int HP** (HGServer/Game.cpp:15600-15609). The client
  `NotifyMsg_HP` width matches (8 bytes) but stores field #2 into `m_iMP`, so server *hunger*
  lands in client *MP* â€” a same-length semantic cross-wire. Pick canonical HP-channel semantics
  before serializing.
- **`dead-code.md` â€” three "removed" features are actually LIVE** and must be kept:
  `AdminOrder_SummonGuild` (live def Game.cpp:49967, called from `/summonguild` 9530 â€” a
  copy-paste fork, one dead twin + one live), `ApplyCombatKilledPenalty` (live, PK death penalty,
  called 8Ã—), and `bCalculateEnduranceDecrement` (live bool twin supersedes the commented void â€”
  durability loss *is* handled on hit). Only `AdminOrder_CleanMap` is genuinely removed.
- **`server-game-logic.md` â€” the mage-hero-set +50 (Q31) is keyed on the TARGET's gear, not the
  attacker's** (Game.cpp:29737). Net effect: wearing the mage hero set makes you *easier* to hit
  with magic â€” almost certainly an inverted-condition bug. Decide preserve vs fix.
- **`login-account.md` â€” `character-loc-map = default` + `loc-x/y = -1` HARD-FAILS the loader**
  (unknown-map reject at Game.cpp:5687 fires before the `-1` initial-point resolution at
  4839-4840). Combined with the lost-starting-kit bug, freshly created characters cannot enter
  game in this build until the loc-map is patched to a real starting map.
- **`rendering.md` â€” pak byte layout fully resolved** (was three open questions): directory-entry
  second DWORD = record length (offset+length == next offset, verified across four paks; last
  entry offset+length == file size); 20-byte header = ASCII `<Pak file header>` + pad; 100-byte
  sprite header = ASCII `<Sprite File Header>` + uninitialized bytes (the client's "Sprite
  Confirm" comment was a guess); the 4 pre-BMP bytes are zero padding, BMP starts at `BM`. Matches
  the PakTool / PAKLibC reference format in decisions.md.
- **`client-core.md` â€” `GameRecvMsgHandler` is a 23-case switch, not 25**; the camera-shake RNG
  is `degree - (rand()%degree)*2` (C precedence), not `degree - rand()%(degree*2)` â€” different
  range/distribution, gated on rendered frames only.
- **`networking-protocol.md` â€” char-list reader walks `cp` continuously with no per-record
  re-anchor**, which is exactly why the 8-vs-4-byte appr-color width mismatch propagates to every
  character after the first (CONFIRM path corrected to Game.cpp:13810-13909).

## notify-channel mismatches (35 opcodes need a canonical decision)

`../notify-channel.md` unified 182 opcodes and found 35 serverâ†”client disagreements. None are
silent corruption in the common case (the over-sends land in zeroed tail buffers and the
header-only client cases simply ignore the body), but every one needs a single canonical body
chosen before the remake serializes it. Grouped by failure mode:

- **Same-length semantic cross-wire (decide semantics):** `0x0B07` HP (hungerâ†’MP, above).
- **Structural mismatch (layouts disagree, not just width):** `0x0B34` PLAYERNOTONGAME (server
  clones the WHISPERMODE 21-byte body, client uses a 24-byte PlayerStatus layout â€” only the
  leading 10-byte name overlaps); `0x0B33` PLAYERONGAME (1-byte frame skew: iSendMsg declares 25,
  content is 24).
- **Server over-sends, client reads a prefix (cut the tail):** `0x0A07`/`0x0A09` guild
  join/dismiss reject (32â†’20), `0x0BD5` APOCGATECLOSE (18â†’0), `0x0BD6` ABADDONKILLED (18â†’10),
  `0x0BA4` GIZONITEMUPGRADELEFT (14â†’6), `0x0B2E`/`0x0B2C` CANNOT-REPAIR/SELL-ITEM (24â†’4, discards
  20-byte name), `0x0B58` ADMINIFO (32â†’20), `0x0BEA` HELDENIANSTART (58â†’0, largest over-send),
  `0x0B42` PLAYERSHUTUP (13â†’12), `0x0B35`/`0x0B36` WHISPERMODE on/off (21â†’10), `0x0B28`
  MAGICEFFECTOFF (10â†’4), `0x0B74` DAMAGEMOVE (6â†’4), `0x0BE2` QUESTCOUNTER (18â†’4).
- **Client is header-only, server still writes a body (drop the body or wire it up):** `0x0BE1`
  SLATE_STATUS, `0x0BC1` SLATE_CREATESUCCESS, `0x0B31` ITEMSOLD, `0x0B71` BUILDITEMFAIL, `0x0B68`
  QUESTCOMPLETED, `0x0B67` QUESTABORTED, `0x0B9C` METEORSTRIKEHIT, `0x0B92`
  SPECIALABILITYENABLED, `0x0B38` TRAVELERLIMITEDLEVEL, `0x0B18` LIMITEDLEVEL.
- **Server-only (no client parser case exists at all):** `0x0B4A`/`0x0B4B` FISHSUCCESS/FISHFAIL,
  `0x0B99` HELP, `0x0B9A` HELPFAILED, `0x0B49` DEBUGMSG.
- **Composer bug (fix while porting):** `0x0B37` PLAYERPROFILE â€” composer copies `min(strlen,100)`
  but frames `7+strlen`; when `strlen>100` the frame over-declares and the tail is zeroed buffer.
  Pick one capped length.

Note that several of these opcodes (SLATE_*, GIZON*, HELDENIAN*, APOC*, ABADDONKILLED) are
**fork-addition cut candidates** below â€” if those subsystems are cut, the mismatch is moot.

---

## consolidated cut-candidate list

The remake wants **logic, not bells-and-whistles** (decisions.md scope directive). Three
classifications, aggregated across all nine refined docs:

- **fork-addition (cut candidate)** â€” community-mod content layered onto the 1999 base; default
  is **cut** unless the user opts in.
- **replace-with-modern** â€” keep the *behavior contract* but rebuild the implementation (anti-
  cheat, persistence, GM tooling, DirectX/GDI/registry/IME platform layers, plaintext-password
  auth, server-to-server envelopes). Analysis captures "what logic must survive," not byte
  formats.
- **core-logic** â€” the rules the remake must reproduce (bug-for-bug where flagged). **Not a cut
  candidate** â€” listed at the end for completeness so nothing falls through.

**110 cut-candidate features** total (fork-addition + replace-with-modern). `core-logic` entries
are the keep-list and are excluded from that count.

### fork-addition (cut candidates)

Mod systems. Several are already marked cut in decisions.md (enchanting, NPC health bars, ground
item names) â€” re-confirmed here and extended.

**Enchanting** (decisions.md: already cut)
- Client enchant dialogs (Ctrl+E â†’ dialogs 58/54, rects Game.cpp:498-543) â€” *client-core*
- Enchanting system UI (dialogs 44/49/54/58, `bItemDrop_Enchanting`, 609px width hack) â€” *client-ui*
- Enchant system + crafting skill 18 + enchanting skill 20 â€” *server-game-logic*
- Enchanting channels (ENCHANTITEM/UPGRADEENCHANT/DISENCHANTITEM 0x0A73-75, shard/fragment msgs) â€” *networking*
- Enchanting shard/fragment system (CEnchanting, GetShardDesc/GetFragmentDesc tables) â€” *dead-code*

**Angels / Angelic stats**
- Angels / Angelic stats in HP/MP/SP & equip-weight formulas, angelic-pendant equip side effects â€” *client-ui*
- Crafting/Angels pak preload (interface2.pak sprite 3 CRAFTING, V3.82 Snoopy) â€” *client-core*
- Angelic stats / angel pendants (AngelicStr/Mag/Int/Dex bonuses) â€” *server-game-logic*
- Angels channel (DEF_REQUEST_ANGEL 0x0FC9421E, DEF_NOTIFY_ANGELIC_STATS 0x0BF2 client-only) â€” *networking*
- Angel pet/mantle system 3.82 (GetAngelMantleHandler/iAngelEquip/CheckAngelUnequip; live DEF_REQUEST_ANGELâ†’"Gail", GetAngelHandler) â€” *dead-code*

**Majestic / Gizon item upgrade**
- Majestic (MJ) stat system UI (dialog 42, majestic branch of dialog 34, MJ-point cost formula) â€” *client-ui*
- Gizon/majestic points + stat respec + DarkKnight Gizon upgrades â€” *server-game-logic*
- Gizon item upgrade (GIZONITEMUPGRADELEFT, GIZONITEMCANGE notifies) â€” *networking*
- Gizon item-upgrade currency (AddGizon grant) â€” *dead-code*
- gizon-item-upgade-left / war-contribution / super-attack-left etc. character fields (mod residue) â€” *login-account*

**Crusade / Heldenian / Apocalypse world events**
- Crusade job auto-popup (OnTimer 5s) + crusade-flag animation (m_iDrawFlag) â€” *client-core*
- Apocalypse gate + infernia/druncncity map-effect overlays + fork BGM (inferniaA/B, druncncity, abaddon) â€” *client-core*
- Crusade UI (dialogs 33/36/37/38, duty HUD icon, ND_CRUSADE markers, (524*dx)/279 mapping) â€” *client-ui*
- Heldenian UI (dialog 51 CMD hall / Gail teleports, Telescope2 minimaps) â€” *client-ui*
- Heldenian/crusade combat multipliers (duty-1 bonuses, fight-zone +1/3) â€” *server-game-logic*
- Crusade total war (CrusadeWarStarter, construction kits, mana economy, meteor strike, occupation, settlement) â€” *server-world*
- Apocalypse mode (LocalStart/EndApocalypse, ApocalypseEnder; gate driver dead/commented) â€” *server-world*
- Heldenian / Raid-of-Heldenian (tower battle + castle siege, Gail teleporter, settlement â€” most decompiler-damaged subsystem) â€” *server-world*
- Heldenian additions (HELDENIAN_SCROLL/TP_LIST/TP, COUNT/VICTORY/TELEPORT/END notifies) â€” *networking*
- Apocalypse extras (APOCGATEOPEN/CLOSE/FORCERECALL/START/END, GSM_BEGIN/ENDAPOCALYPSE) â€” *networking*
- Heldenian siege event (dead IDA copies; live GlobalStartHeldenianMode path) â€” *dead-code*
- Apocalypse event gate driver (OpenApocalypseGate dead; GlobalStartApocalypseMode trigger live) â€” *dead-code*
- Occupy-flag / strategic-point territory persistence (SaveOccupyFlagData et al., all dead) â€” *dead-code*
- StormBringer spell standalone handler (commented, "ArchAngel Fix") â€” *dead-code*
- Map .txt Heldenian records (cases 33-37) / Apocalypse records (cases 26-31) / DynamicGate (28-29) / crusade records â€” *asset-formats*
- Crusade.cfg structure registry; Schedule.cfg crusade/apoc/heldenian scheduling â€” *asset-formats*

**Energy spheres / raids / guild glue (server-world)**
- Energy spheres (server-wide soccer: EnergySphereProcessor, goal scoring) â€” *server-world*
- Raid timers / force-recall on hostile territory (SetForceRecallTime, per-day windows) â€” *server-world*
- Guild in-process glue (GUID-by-date-sum, GSM_SetGuildTeleportLoc/ConstructLoc LRU caches, crusade-only guild teleport, summoned war NPCs) â€” *server-world*
- Guild combat bonus (CalculateGuildEffect, disabled with "ERROR POINT" crash) â€” *dead-code*

**Slates / lottery / repair-all / misc mod content**
- Slates 3.51 combine minigame (dialog 40, bItemDrop_Slates, ND_INVENTORY frame 4) â€” *client-ui*
- Repair-all "50Cent" (dialog 52, m_stRepairAll) â€” *client-ui*
- Super-attack indicator (ALT-held mastery-100 ND_ICONPANNEL frame-3 overlay) â€” *client-ui*
- Crafting 3.82 UI (dialog 26 modes 7/8, interface2/3 CRAFTING sprite) â€” *client-ui*
- NPC / over-head HP bars (ND_PARTYSTATUS id 80, frames 18/19) â€” *client-ui* (decisions.md: already cut)
- Ancient-tablet slates + lottery â€” *server-game-logic*
- Boss multi-drop tier (Wyvern/Fire-Wyvern/Abaddon) â€” *server-game-logic*
- Server-wide kill broadcast â€” *server-game-logic*
- Repair-all batch handlers â€” *server-game-logic*
- DEF_CHARPOINTLIMIT = 1000 mod stat cap â€” *server-game-logic*
- Slate system channel (REQ_CREATESLATE 0x0A61, SLATE_* notifies) â€” *networking*
- NPC health bars channel (REQ_GETNPCHP 0x1F12, DEF_SEND_NPCHP 0x1F13) â€” *networking* (decisions.md: already cut)
- Lottery (DEF_NOTIFY_LOTERY_LOST 0x0BEE client-only) â€” *networking*
- Repair-all channel (REQ_REPAIRALL/CONFIRM/DELETE 0x0F10/13/12) â€” *networking*
- DupItemID.cfg duped-item kill list (hidden TouchEffect serial fingerprint) â€” *asset-formats* (listed replace-with-modern there; mod-detection residue)
- Quest-by-NPC-type system (CQuest 12-type enum, _iTalkToNpcResult_* âˆ’4 stubs, CStructure) â€” *dead-code*
- Paid-teleport-NPC config (CTeleport / bReadTeleportConfigFile, cut for map-.txt teleports) â€” *dead-code*
- IRC announce bot (CIrcBot, hard-coded 24.49.159.152:3000, "[KLKS]2Win") â€” *dead-code*
- In-client web feedback/news panel (CWebEventSink COM sink, FeedBackCard stubs, "removed by Snoopy") â€” *dead-code*
- Multi-world server-select screen (DEF_SELECTSERVER off; ABADDON/APOCALYPSE advertised, one ships) â€” *dead-code*

**Fork rendering / UI flourishes (rendering, client-core, login-account)**
- Unconditional (5,5,5) additive tile grid in DrawBackground (Game.cpp:14593-14600) â€” *rendering*
- Snow-on-the-lower-HUD-bar accumulation (flakes pinned at dY=426) â€” *rendering*
- DrawItemShadowBox gold-bordered item-slot highlight ("Snoopy addition") â€” *rendering*
- Fudged FPS counter (+256/frame, >>7, +6 floor) â€” *rendering*
- DEF_4XXP_PER_LVL level-140 XP-curve variant (commented off) â€” *client-core*
- WS1..WS14 multi-world server-select list (only WS1 accepted) â€” *login-account*
- reserved-fightzone-id ticket field in character record â€” *login-account*
- Account creation Email/Quiz/Answer + SSN/country/age fields (write-only, Korea-era residue) â€” *login-account*
- TestServer 100Ã— skill multiplier + TAIWANLOG/LOCALNPCNAME region telemetry â€” *dead-code*

### replace-with-modern

Keep the behavior contract, rebuild the implementation.

**Platform / device layer**
- DirectDraw display/surface plumbing (emulation-only mode, lock-once stale pointers, 800Ã—600Ã—16, 565/555 duality, RestoreSprites) â€” *rendering*
- GDI text-on-surface stack (Tahoma 16px, PutString shadow passes, _GetBackBufferDC) â€” *rendering*
- Screenshot via GDI BitBlt + .bmp path â€” *rendering*
- DirectDraw/DirectInput/DirectSound device layer + WinMain/WndProc pump â€” *client-core*
- CPU blend lookup tables (G_iAddTable31/63, G_lTrans*) â€” *client-core*
- Screenshots (CxImage/libjpeg JPEG output) â€” *client-core*
- GDI text rendering (TextOut/DrawText, Tahoma 16px, IME RichEdit) â†’ font atlas + SDL_StartTextInput â€” *client-ui*
- HUD letterbox geometry (resx/resy/addx 800Ã—600 scheme) â†’ true 640Ã—480 overlay, preserve gauge/stat mapping â€” *client-ui*
- System-menu volume sliders (dialog 19 â†’ DirectSound) â†’ miniaudio mixer, preserve 0..100 two channels â€” *client-ui*
- DirectSound wrapper skeleton (DXC_dsound, superseded by YWSound) â€” *dead-code*
- Korean IME input path (DEF_USING_WIN_IME off, Riched20.dll) â€” *dead-code*

**Auth / persistence / login transport**
- Flat-file account/character save formats (.txt, AscII<firstbyte> sharding) â€” *login-account*
- Plaintext password storage and comparison â€” *login-account*
- Single-shot TCP-per-operation login socket model (_lclients[2000] + WM_USER_* pump) â€” *login-account*
- SaveAccountInfo mode 2/3 memcpy surgery (dead) + live fstream rewrites â€” *login-account*
- CONFIRM handoff carrying server address/port/world-name (vestigial; client discards) â€” *login-account*
- Login / account / character-create / enter-game handshake + flat-file storage â€” *networking*
- Save/persistence touch-points (incl. m_iHitRatio incremental-save drift) â€” *server-game-logic*
- Account/Character/Guild .txt persistence + GameData GUID/OccupyFlag runtime files â€” *asset-formats*
- Event GUID / occupation persistence files (Crusade/Apocalypse/Heldenian GUID, OccupyFlag) â€” *server-world*

**Server-to-server topology / sharding**
- Server-to-server gate/log/world envelopes (GSM_* tags, MSGID_PARTYOPERATION, SAVEPLAYERDATA, REGISTERGAMESERVER) â€” *networking*
- Multi-HG world handoff (m_bIsOnServerChange reconnect, commented GSM_*/gate envelopes) â€” *server-world*
- Collapsed multi-server architecture (log/gate/DB/world sockets, GSM_* opcodes, dead MSGID_* family, DebugDialog logger) â€” *dead-code*
- GServer.cfg multi-server topology (log/gate/world addresses, server-mode) â€” *asset-formats*
- Item/config wire-push to client (MSGID_ITEMCONFIGURATIONCONTENTS raw-bytes distribution) â€” *asset-formats*
- Noticement/notice delivery handshake (size-compare push) â€” *asset-formats*
- IP-time billing / PC-bang hourly model (MSGID_REQUEST_IPTIME, EXEC_*DOTBAT) â€” *dead-code*

**Anti-cheat / GM tooling / moderation**
- search.dll __FindHackingDll__ CRC anti-cheat hook + dead CalcSocket watchdog â€” *client-core*
- Registry persistence (HKCU\Software\Siementech\Helbreath\Settings shortcut slots) â€” *client-core*
- login.cfg parser + compiled-in IP fallback â€” *client-core*
- XOR-35 badword/curse file obfuscation â€” *client-core*
- GM/admin entry (Ctrl+Q _DEBUG /enableadmincommand seed, admin command channel) â€” *client-ui*
- Anti-downer IP auto-ban on accept (>9 conns/IP â†’ permanent BannedList.cfg ban) â†’ rate-limit, do not ban shared IPs â€” *networking*
- GM/admin notices channel (MSGID_REQUEST_NOTICEMENT; handler commented out) â€” *networking*
- Anti-speedhack frequency checks (thresholds 450/1500/200ms are core feel; client-timestamp trust is not) â€” *server-game-logic*
- m_iSpellCount / m_bMagicConfirm pre-cast anti-cheat handshake â€” *server-game-logic*
- Item-log / hack-log sinks â€” *server-game-logic*
- GM/admin commands surfaced in world (/teleport, /goto, /energysphere, /setrecalltime, ManualStart*) â€” *server-world*
- DupItemID.cfg duped-item kill list â€” *asset-formats*
- AdminList.cfg / AdminSettings.cfg (43 GM-command level keys) / BannedList.cfg â€” *asset-formats*
- search.dll launcher/anti-cheat artifact â€” *asset-formats*
- GM/admin commands (AdminOrder_SummonGuild live, CleanMap removed, /enableadmincommand) â€” *dead-code*
- Anti-cheat suite (CInt obfuscated ints, search.dll CRCCHECK, calc-socket heartbeat, bCheckImportantFile PAK-size check, server bCheckBadWord no-op, release-only client profanity filter) â€” *dead-code*

### core-logic (KEEP â€” not cut candidates)

The rules the remake must reproduce. Listed so they are not lost; excluded from the cut count.

- **rendering:** blend math (additive/50-mix/subtractive LUTs + per-channel formulas), item
  color-dye via PutSpriteRGB/PutTransSpriteRGB, night/day alpha-degree tint deltas (âˆ’3,âˆ’3,+2),
  projected shadow geometry, weather particle motion (rain/snow counts, 30ms tick), coordinate
  spaces + viewpoint easing + camera shake + animation cadence, pak/BMP byte layout +
  colorkey-from-first-pixel rule.
- **client-core:** game-mode state machine, frame loop / timing / frame-gating, animation frame
  tables, movement command pipeline + client-side prediction, command-gate cadence, keep-alive/
  lag thresholds; audio playback behavior (distance attenuation/cull, positional pan, polyphony,
  BGM table, weather rain loop); input semantics (act-on-key-release, potion keys, magic page,
  shortcut slots, double-click pixel-identical requirement).
- **networking:** XSocket transport + 3-byte framing + per-message XOR cipher (byte-compat
  mandated; cipher reproduced exactly, dead bDecode layer dropped); in-game gameplay channels
  (MOTION, COMMON, CHATMSG, EVENT_*, init/move map-data strips, status relationship encoding).
- **server-game-logic:** tick scheduler / dice / regen / hunger; exp curve / derived pools /
  leveling / stat allocation; melee/ranged combat pipeline (iCalculateAttackEffect); magic cast/
  resist/effect machinery + spell table; skills + SSN + 700-point cap + use-skills; item static
  data / m_dwAttribute bits / equip / durability / sell / repair / consumables; loot generator +
  fixed/boss single-drop tables; alchemy + manufacturing; PK classification / penalties /
  reputation / criminal guards.
- **server-world:** core world simulation â€” tile model + .amd loading, NPC templates/spawning,
  mob AI state machine, shops/bank/repair/citizenship, day-night/weather, dynamic objects,
  fishing/mining/farming, teleports, loot/drop tables, economy.
- **login-account:** derived starting-stat formulas, level-up point accounting, character-data
  field set + load-time validation bounds, starting inventory/skill kit, handshake state machine,
  XSocket framing + per-send XOR.
- **asset-formats:** .amd maps + tile-sprite registry, map .txt gameplay records, Item/NPC/Magic/
  Skill/potion/Quest/builditem config tables, CONTENTS display data, badword/curse word lists,
  SOUNDS/MUSIC + filename convention, .FNT fonts + sprfonts metrics.
- **dead-code (live core wrongly flagged as dead in pass 1 â€” KEEP):** inventory/bank compaction
  (live bSetItemToBankItem), armor durability-loss formula (live bCalculateEnduranceDecrement),
  combat-killed PK death penalty (ApplyCombatKilledPenalty), anti-combat-logging logout
  countdown, magic-cast animation frame remap, gold thousands-separator display.

---

## remaining open gaps

60 bounded follow-ups survive this pass. The full list lives in each refined doc's open-questions
block; the highest-leverage ones:

### blocked on prebuilt-binary / external-reference inspection (out of source scope)
- Which byte layouts match the **shipped** `Files/HGserver.exe` / prebuilt client vs only rebuilt
  source â€” undetermined for login, char-list appr-color width (8 vs 4), enter-game cmd_line, and
  the server-to-server envelopes (the authentic Log/Gate binaries are not in the tree).
- `search.dll` internals and `Cint.lib` anti-tamper logic â€” PE-only, not inspected.
- Active build flags of `Files/HGserver.exe` (DEF_TESTSERVER Ã—100 SSN, DEF_TAIWANLOG).
- Server lineage diff vs vanilla 2.24b to finalize which rules are retail vs mod (needed before
  the quirks ledger closes; also gates Q31 mage-hero intent).

### notify / protocol completeness
- Notify-channel unified 182 opcodes; **~145 of ~170 `DEF_NOTIFY_*` sub-bodies still not
  byte-tabulated** end to end â€” a full pass over the 1500-line SendNotifyMsg + ~50 NotifyMsg_*
  parsers is owed before serializing every notify. The 35 mismatches above are the known-disagree
  subset; the untabulated remainder may surface more.
- Full `SendNotifyMsg` sV1..sV9 + pString/pString2 width mapping per case.
- `cData_Srt`/`cData_Srt_Av` short-form per-action field order (sizes confirmed, fields not
  re-walked).
- Gate/log/world live-wire bodies (MSGID_PARTYOPERATION, REQUEST_PLAYERDATA, GSM_* envelopes) â€”
  stubbed in 2.24b, only partially reconstructable.
- `0x0BE5`/`0x0BE8` notify payloads â€” no live sender/parser; needs a 3.82 packet capture.

### per-system follow-ups (carried to the owning refined doc)
- **rendering:** GDI paletteâ†’565/555 rounding (feeds the colorkey collision check); full
  DrawEffects effect-type table (belongs to the deferred effects doc); 832Ã—632 PDBGS edge-tile
  crop at extreme scroll.
- **client-core:** InitData position constants vs the server RESPONSE_INITDATA composer;
  DEF_GAMEMODE_ONVERSIONNOTMATCH retail trigger; m_iNetLagCount thresholds vs server tolerance;
  WM_CLOSE-during-ONLOADING pak handle leak; timeGetTime 49.7-day wrap.
- **client-ui:** GameDialog2.pak / DialogText.pak frame-image semantics (paks not frame-dumped);
  cursor-shape producers; full interior text-row geometry of the largest dialogs; vanilla 1999
  HUD geometry (fossils only).
- **server-game-logic:** Effect_Damage_Spot_Type2/DamageMove line-level diffs; slate result
  distribution; m_iHitRatio save drift; m_iSpellCount false-disconnect cross-trace.
- **server-world:** energy-sphere knockback step; Crusade.cfg / Quest.cfg record formats;
  m_cDayOrNight server-side consumers; IDA heldenian state flags; fightzone-reservation lifecycle;
  full bGetItemNameWhenDeleteNpc table; m_cVar settlement semantics.
- **login-account:** G_cCmdLineTokenA meaning (popped and ignored); account-level limits ownership
  in stock 2.24b; reserved-fightzone-id / m_iReserveTime expiry arithmetic.
- **asset-formats:** .FNT extended-range ordering (ENG1/2 CP-437/949, johab Hangul â€” no loader);
  crusade/energy-sphere map .txt field orders (cases 20-23 not read line-by-line); unregistered
  tile-id references; contents page-id â†’ purpose census.

### missing coverage â€” systems no doc owns yet (unchanged from pass 1, plus this pass's deferral)
- **Effects-system dive was NOT run in this pass (deferred).** The full effect-type â†’ (effect
  pak, Put* routine, offset, sound) table for `bAddNewEffect`/`DrawEffects`
  (Client/Game.cpp:5629-7855) is still unwritten â€” flagged by rendering and required by the asset
  pipeline's per-sprite blend-class ground truth. Highest-priority missing doc.
- Character animation state machines (`DrawObject_On*`, Client/Game.cpp:8384-13438): per-action
  frame sequencing, equipment layering order, dye per body part.
- Party system (server CPartyManager + party ops region + PartyOperation envelope).
- Exchange/trade system (HGServer/Game.cpp:38403-38923 + client exchange dialogs).
- GM/admin command catalog (the three AdminOrder_* batches + 43 AdminSettings keys).
- Persistence-system doc (full per-key character/account save semantics; prerequisite for save
  migration) â€” deferred by both asset-formats and login-account.
- Quest-system tables (Quest.cfg field semantics + __iSearchForQuest weights).
- Prebuilt-binary inspection (`Files/HGserver.exe`, `Helbreath/search.dll`).
