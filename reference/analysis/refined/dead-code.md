# dead & vestigial code â€” reference/original/Client + reference/original/HGServer (refined)

Survey of dead, vestigial, commented-out, version-gated, debug-leftover, and copy-paste-duplicated
code in the 1999/2004-era Helbreath sources under `reference/original/`. Scope is the two buildable
subprojects only: `reference/original/Client/` (Win32+DirectX game client) and `reference/original/HGServer/` (game
server 2.24b with integrated login server). Vendored libs (`Client/CxImage/`, `Client/jpeg/`) are
out of scope.

This doc is almost entirely a **deletion guide**: it tells the remake what NOT to port. Per the
scope directive, most of what it catalogs is fork scar tissue, dead infrastructure, or
replace-with-modern systems. The few items that carry surviving game logic worth keeping are called
out explicitly. Each major finding carries a scope tag:
- **core-logic** â€” 1999-standard logic the remake must preserve (rare here; this is dead code).
- **fork-addition (cut candidate)** â€” non-standard fork extras; tag, do not decide.
- **replace-with-modern** â€” infrastructure the remake rebuilds (anti-cheat, multi-server, logging).

Method notes:
- "Never called" claims were verified by concatenating every `.cpp` in each project and grepping
  for call sites (`name(` outside the `CGame::name(` definition); a symbol with exactly one
  occurrence in `Game.cpp` is the definition only. Where a definition sits inside a `/* ... */`
  block it is flagged as commented-out, not merely uncalled.
- **Watch for live twins.** Several "dead" functions have a *second, live* copy elsewhere (old copy
  commented or renamed, new copy wired). This refined pass corrects two cases the original doc
  mis-tagged as fully removed (`AdminOrder_SummonGuild`, `ApplyCombatKilledPenalty` â€” see
  verification log). Always grep the bare name across the whole file before declaring removal.
- The codebase is a *community fork chain*: original Korean source (Soph, 1998) â†’ HBX/HBXtreme
  team (Zero, KLKS, Hypnotoad, ArchAngel) â†’ Cleroth/Diuuude/Snoopy81 client rework targeting the
  3.51/3.82 protocol â†’ a "Locobans / hb-zion.com" server repackage. Most dead code is the seam
  scar tissue between these layers. Provenance tags are literally in the source: `Snoopy` appears
  187Ã— and `CLEROTH` 33Ã— in `reference/original/Client/Game.cpp` (both counts verified exact).

Cross-cutting terminology (aligns with `design/decisions.md`): the two god files are
`reference/original/Client/Game.cpp` (~44k lines) and `reference/original/HGServer/Game.cpp` (~58k lines); the four
protocol megafunctions are client `bSendCommand`/`NotifyMsgHandler` and server
`MsgProcess`/`SendNotifyMsg`.

---

## 1. core-logic worth salvaging from the dead pile

Almost nothing here is *core game logic* â€” that is by definition why it is in a dead-code doc. The
exceptions, where a dead/disabled routine still encodes useful 1999-standard logic the remake
should reuse (not literally port):

- **Inventoryâ†”bank compaction logic** â€” the dead `bPlayerItemToBank` (`HGServer/Game.cpp:21855`)
  and `bBankItemToPlayer` (`:21895`) show the canonical shift-down compaction loop
  (`Game.cpp:21882`: `for (i=1; i<DEF_MAXITEMS; i++) if (m_pItemList[i-1]==0 && m_pItemList[i]!=0)
  swap-down`). They are uncalled â€” the **live** deposit path is `bSetItemToBankItem`
  (`Game.cpp:24763`, called from the bank-NPC flow) and the live withdraw compaction is at
  `Game.cpp:24640`/`:24701`. **The two implementations differ in slot semantics** (see Â§2): the dead
  pair releases equipment + compacts the inventory hole; the live path leaves the hole and only
  recalculates weight. Reuse the *compaction algorithm*, follow the *live* deposit's hole-handling
  for fidelity. **core-logic** (bank/inventory).

- **Armor durability-loss formula** â€” `CalculateEnduranceDecrement` (`HGServer/Game.cpp:53156`,
  commented out, ~70 lines) includes a hammer-skill (skill 14) special case (`:53229`). The decl is
  also commented (`Game.h:336`). It is *superseded*, not deleted: a live `bool
  bCalculateEnduranceDecrement` exists at `Game.cpp:53274` and is called at `Game.cpp:54204`/`:54211`.
  Port the **live** bool version; the commented void version documents the older formula for
  cross-checking. **core-logic** (combat/durability).

- **Quest type taxonomy** â€” `CQuest` (`HGServer/Quest.h`) + the 12-entry quest-type enum is fully
  defined even though the consuming code is dead (see Â§6 and the cut-content list). This is the
  cleanest surviving spec of the designed quest system. **fork-addition (cut candidate)** for the
  *feature*, but the enum is a useful design reference.

Everything else in this document is something to drop, replace, or unify â€” not preserve.

---

## 2. live-twin corrections (functions that look dead but are not)

These three are the trap cases. Two were mis-tagged as removed in the prior draft; this pass
verified live copies.

- **`AdminOrder_SummonGuild` is LIVE, not removed.** The OLD copy is commented out
  (`HGServer/Game.cpp:49881â€“49965`, preceded by `// SUMMONGUILD Deleted` at `:49880`), but a
  **second, working** definition begins immediately after the `*/` at **`Game.cpp:49967`** and is
  called by the `/summonguild` chat command at **`Game.cpp:9530`** (gold-gated: costs 50 000 gold,
  requires `m_iGuildRank == 0` and `m_bIsCrusadeMode`). So this is a copy-paste fork (one dead, one
  live), *not* a cut GM command. **replace-with-modern** (GM/admin command â€” rebuild from scratch
  per decisions.md; the live logic is "guild-leader summons their guild during a crusade for
  50k gold").

- **`AdminOrder_CleanMap` IS genuinely removed.** Its definition is commented
  (`HGServer/Game.cpp:50510â€“50582`) AND its only call site is inside a commented `/*if
  (memcmp(cp, "/clearmap", 9)...)*/` block at `Game.cpp:9365â€“9370`. Truly dead. **replace-with-modern.**

- **`ApplyCombatKilledPenalty` is LIVE, not removed.** Only a *stale old signature* is commented at
  `Game.h:674` (`//void ApplyCombatKilledPenalty(int, char, bool=false)`); the **live** declaration
  is `Game.h:415` (`void ApplyCombatKilledPenalty(int, int, bool)`), the definition is at
  `Game.cpp:25212`, and it is called 8Ã— (`Game.cpp:16175, 16181, 16185, 16189, 16210, 16214, 16218,
  16222`) with penalty levels 1/2/3/6/12. **core-logic** (PK/death penalty) â€” keep. Do *not* treat
  the commented `Game.h:674` as a removed feature.

Lesson for porters: a commented declaration in `Game.h` often just means a signature was changed and
the old line left behind â€” the feature can still be fully live under a sibling signature.

---

## 3. orphaned / empty source files (compiled but inert, or not compiled at all)

These `.cpp`/`.h` files exist in the directory and several are even listed in project files, yet
contribute nothing. All **replace-with-modern** or pure drop.

### server: stub classes that subclass CGame and do nothing

- **`HGServer/CrusadeCore.cpp` / `.h`** (24 lines each) and the typo-duplicate
  **`HGServer/rusadeCore.cpp` / `.h`** (19/22 lines). Both declare a class deriving from `CGame`
  (`class CCrusadeCore : public CGame` at `CrusadeCore.h:15`; `class CrusadeCore : public CGame` at
  `rusadeCore.h:14`). `CCrusadeCore` has one empty method `void Test()` (declared `CrusadeCore.h:18`,
  empty body `CrusadeCore.cpp:21`). Neither class is referenced anywhere (`grep CCrusadeCore` â†’ 0
  hits). `rusadeCore.*` is the classic clipped-name artifact (missing leading `C`). **Neither is in
  `HGserver.vcxproj`'s compile list** (verified) â€” pure repo litter. Drop.
- **`HGServer/Structure.cpp` / `.h`** (19/20 lines): `class CStructure` with empty ctor/dtor and no
  members. Not compiled, never referenced. Intended to back a "build structures" crusade/quest
  feature (`DEF_QUESTTYPE_BUILDSTRUCTURE`, Â§6) that never landed. **fork-addition (cut candidate)** â€”
  the backing class for a designed-but-unbuilt quest type. Drop.
- **`HGServer/IrcBot.cpp` / `.h`** (33/12 lines): `class CIrcBot` hard-codes
  `bConnect("24.49.159.152",3000,...)` (`IrcBot.cpp:17`) and a `SendTestMessage()` that sends the
  literal `"[KLKS]2Win"` (`IrcBot.cpp:32`). `WM_ONBOTSOCKETEVENT` is defined (`UserMessages.h:9` =
  `WM_USER+2000`) but `CIrcBot` is never instantiated and the file is not in the vcxproj. Abandoned
  IRC-announce bot from the KLKS era; the hard-coded IP is a personal box.
  **replace-with-modern:** drop entirely; a Discord/IRC webhook from the server event bus if ever
  wanted. (Correction vs prior draft: the `"[KLKS]2Win"` send is at `IrcBot.cpp:32`, not 42 â€” the
  file is only 33 lines.)

### server: empty translation units

- **`HGServer/Quest.cpp`** â€” 0 bytes (verified). `HGServer/Quest.h` (75 lines) is a real data-holder
  (`class CQuest`) and *is* used, but its ctor/dtor are commented out in the header
  (`Quest.h:70-71`: `//CQuest();` / `//virtual ~CQuest();`), so the `.cpp` is empty. The remake
  should keep `CQuest` as a POD/struct (it is effectively one) â€” see the quest-type enum in Â§6.
- **`HGServer/NpcItem.cpp`** â€” 0 bytes (verified). The real implementation lives in
  **`TempNpcItem.cpp`** (26 lines) which, confusingly, opens with the comment
  `// StrTok.cpp: implementation of the CStrTok class.` (`TempNpcItem.cpp:1`) and implements
  `CNpcItem` (declared in `TempNpcItem.h`, header guard `AFX_NPCITEM_H`). So one concept has three
  names: empty `NpcItem.cpp`, real `TempNpcItem.cpp`, class `CNpcItem`, header `TempNpcItem.h`.
  `CNpcItem` *is* used (`Game.h:872 class CNpcItem * m_pTempNpcItem[DEF_MAXNPCITEMS]`,
  `DEF_MAXNPCITEMS`=1000 at `Game.h:60`). **Modern mapping:** one `NpcLootEntry` struct in
  `shared/game`, one file, one name.

### client: orphaned platform stub + unused COM scaffolding

- **`Client/DXC_dsound.cpp` / `.h`**: `class DXC_dsound` has empty ctor/dtor and no members
  (`DXC_dsound.h:12-18`). Never referenced; actual sound goes through `class YWSound m_DSound`
  (`Game.h:827`) + `SoundBuffer`. Dead DirectSound wrapper skeleton. **replace-with-modern:**
  miniaudio (per decisions.md).
- **`Client/CNTREVNT.H`**: defines `class CWebEventSink : public IDispatch` â€” a COM `IDispatch`
  event sink for an embedded web/ActiveX control. Listed in `Client.dsp` but **not** in
  `Client.vcxproj`; referenced nowhere. Leftover from an abandoned in-client web-browser/embedded-IE
  panel (likely the "feedback card" / news panel; see Â§3 networking and the FeedBackCard stubs).
  **fork-addition (cut candidate)** â€” drop.
- **`Client/Cint.h` + `Cint.lib`**: `class CInt` â€” an obfuscated integer wrapper (stores
  `int* m_pValue`, `int m_iKeyValue`, `unsigned long old`; `Cint.h:28-30`) intended as a
  memory-tamper guard for stats. Only ghost left in code: `//CInt _tmp_iStatus;` commented at
  `Client/Game.cpp:25`, with the live replacement `int _tmp_iStatus;` on the next line. The `.lib`
  is still linked (`Client.vcxproj:66 AdditionalDependencies â€¦ Cint.lib`) but the class is
  effectively unused. **replace-with-modern (anti-cheat):** server-authoritative state; never trust
  client-side ints. (`.lib` internals unconfirmed â€” open question.)
- **`Client/GlobalVal.h`**: **defines** (not extern!) 5 globals (`G_iLevel`, `G_cWorldServerName[32]`,
  `G_cPlayerName[12]`, `G_cMapName[11]`, `G_cMapMessage[30]`). Included by no file (`grep
  GlobalVal.h` â†’ 0). Including it anywhere would be an ODR landmine. Pure dead header. Drop.

---

## 4. dead networking subsystems (collapsed multi-server architecture)

**replace-with-modern** throughout â€” the remake's `loginserver` is deliberately a separate process
again (per decisions.md), so a *subset* of this protocol is revived as real `shared/net` messages;
the rest is obsolete.

The original Helbreath ran **multiple cooperating servers** (Login/DB, Gate, Log, optional Monitor).
This fork **collapsed everything into one `HGServer` process** with an *integrated* `LoginServer`
class over a loopback `XSocket` (`_lsock`, wired `Game.cpp:843-845` to
`m_cGameServerAddr:m_iLogServerPort` with `WM_ONLOGSOCKETEVENT`; the global `g_login` is the in-proc
login server, `Wmain.cpp:50`). The original multi-process plumbing is therefore **all dead**:

- **Main log-server socket** `m_pMainLogSock` â€” declaration commented (`Game.h:879`), init/teardown
  commented (`Game.cpp:157, 515, 622, 827-829`). `OnMainLogSocketEvent` body is entirely commented
  (def at `Game.cpp:4144`, doc'd region 4146-4182). The live `bSendMsgToLS` (`Game.cpp:4198`) now
  writes log lines to local files; its first ~25 lines are a commented sub-log-socket round-robin
  (`m_pSubLogSock[DEF_MAXSUBLOGSOCK]`, `DEF_MAXSUBLOGSOCK`=10 at `Game.h:110`), and ~half the body
  is commented `case MSGID_GAMEMASTERLOG / MSGID_GAMEITEMLOG / â€¦` socket-send blocks.
- **Gate-server socket** `m_pGateSock` â€” declaration commented (`Game.h:879`), init commented
  (`Game.cpp:835-837`), `OnGateSocketEvent` (def `Game.cpp:17252`) / `GateSocketMsgHandler` bodies
  fully commented (region 17256-17312). The **gate stock-message buffer** is dead in a telling way:
  `bStockMsgToGateServer` (`Game.cpp:43649`) â€” referenced from ~38 sites (the live-looking ones) â€”
  has its **entire body commented out** and just `return true;` (verified `:43649-43667`). Likewise
  `SendStockMsgToGateServer` (`Game.cpp:43668`) and `ServerStockMsgHandler` (`Game.cpp:43697`). So
  every `bStockMsgToGateServer(...)` call is a **no-op** â€” the buffer `m_cGateServerStockMsg`
  (`Game.h:1001`) is written nowhere. Many of those calls are themselves inside `/* */`
  (e.g. `Game.cpp:2739, 11212, 16257, 31830, 44462`). **Cut content:** multi-server world events
  (cross-server guild/crusade/apocalypse announcements).
- **`GSM_*` gate-server message opcodes** (server NetMessages.h only): `GSM_BEGINAPOCALYPSE 0x13`,
  `GSM_ENDAPOCALYPSE 0x14`, `GSM_REQUEST_SUMMONGUILD 0x15` (`:496-498`), `GSM_REQUEST_SUMMONALL
  0x16`, `GSM_ENDHELDENIAN 0x17`, `GSM_UPDATECONFIGS 0x18` (`:501`), `GSM_STARTHELDENIAN 0x19`
  (`:502`). All appear only in commented send-code. Dead inter-server event protocol.
- **Server DebugDialog** (`DebugDialog.cpp`, `class CDebugWindow`): a worker-thread modal dialog +
  `PacketData.txt` packet logger. The global `DbgWnd` is **declared** live (`Game.cpp:8`,
  `class CDebugWindow *DbgWnd;`) but **every call is commented** â€” `//DbgWnd->Startup()`
  (`Game.cpp:293`), `//DbgWnd->AddEventMsg(...)` throughout `MsgProcess`. 80 `DbgWnd` references
  total in `Game.cpp`, all calls commented. `DebugDialog.cpp` *is* compiled (`HGserver.vcxproj`) but
  never activated. **replace-with-modern:** structured logging behind the `DebugAgent` build config
  per decisions.md, not a Win32 dialog + thread.
- **A large family of `MSGID_*` constants is defined but never used in live code** (no uncommented
  reference in `HGServer/Game.cpp`, `LoginServer.cpp`, or `Client/Game.cpp`). These are the wire
  opcodes of the dead Login/DB/Gate/World servers. Notable: `MSGID_REGISTER_WORLDSERVER*`,
  `MSGID_WORLDSERVERACTIVATED`, `MSGID_REQUEST_REGISTERDBSERVER`/`_RESPONSE_REGISTERDBSERVER`,
  `MSGID_RESPONSE_REGISTERGAMESERVER`, `MSGID_GAMESERVERALIVE`/`_DOWN`/`_SHUTDOWNED`,
  `MSGID_MONITORALIVE`, `MSGID_TOTALGAMESERVERCLIENTS`,
  `MSGID_REQUEST_EXEC_1DOTBAT 0x3AE8370A`/`MSGID_REQUEST_EXEC_2DOTBAT 0x3AE8470A` (NetMessages.h
  :468-469 â€” **remote "run a .bat" admin commands**, an RCE-by-design relic),
  `MSGID_REQUEST_BLOCKACCOUNT`, `MSGID_REQUEST_FORCEDISCONECTACCOUNT`,
  `MSGID_REQUEST_CHECKACCOUNTPASSWORD`, `MSGID_ANNOUNCEACCOUNT`, `MSGID_IPINFOCHANGE`,
  `MSGID_REQUEST_IPTIME`/`_RESPONSE_IPTIME` (per-IP time-billing â€” Korean PC-bang hourly model),
  `MSGID_*OCCUPYFLAG*`, the `MSGID_*CONFIGURATIONCONTENTS` config-push-from-DB family (this fork
  reads cfg files locally), `MSGID_METEORSTRIKE`, `MSGID_COLLECTEDMANA`. **Modern mapping:** revive
  *only* the account-login/char-CRUD/password subset as real `shared/net` messages; drop
  world-server registration, IP-time billing, and remote-bat entirely.

---

## 5. fork-addition systems half-wired or disabled (cut candidates)

These are non-standard fork extras (decisions.md already names enchanting, NPC health bars, ground
item names as cuts). Tag, do not decide. Most are partially implemented â€” a strong signal they are
non-core.

- **Angel pet/mantle system (protocol 3.82) â€” half-implemented.** Server `GetAngelMantleHandler`
  (`HGServer/Game.cpp:56778`), `iAngelEquip` (`:56941`), `CheckAngelUnequip` (`:56963`) are all
  **commented out**, yet the client *sends* `DEF_REQUEST_ANGEL` (hard-coded NPC name `"Gail"`,
  `Client/Game.cpp:42980`) and the server's live `GetAngelHandler` (called `Game.cpp:11530`, def
  `:57014`) handles it. So the basic angel grant works but the equip/unequip economy was disabled.
  `m_iAngelicStr` etc. are live additive stat fields (`Game.cpp:12653` and many).
  **fork-addition (cut candidate).**
- **Enchanting (shard/fragment) system â€” live fork addition.** `CEnchanting` (`Enchanting.h`:
  `cName[21], cDesc[11], int iCount, DWORD dwType, dwValue`) is live (`Game.cpp:57183` etc.). The
  client's dead `GetShardDesc`/`GetFragmentDesc` (Â§7) are its label tables (verified: returns
  "crit"/"pd"/"right"/"agile"/"light"/"sharp"/"str"/"anc"/"cp"/"mana" and "pr"/"hr"/"dr"/â€¦).
  decisions.md already lists **enchanting as a confirmed cut**. **fork-addition (cut, decided).**
- **Gizon item-upgrade currency.** `AddGizon(int)` (`HGServer/Game.cpp:56324`) grants
  `m_iGizonItemUpgradeLeft++` and pins exp to the max-level table; never called (likely a debug/GM
  grant). The live Gizon-upgrade path is elsewhere. **fork-addition (cut candidate).**
- **Heldenian siege event â€” two parallel implementations.** Four IDA-decompiled functions are
  abandoned and never wired: `HeldenianWarStarter()` (`Game.cpp:55769`), `HeldenianWarEnder()`
  (`:55791`), `AutomatedHeldenianTimer()` (`:56082`), `NotifyStartHeldenianMode()` (`:56270`). They
  use never-renamed IDA placeholders `var_89C`, `var_8A0` (`Game.h:1160`), `var_A38`, `var_88C`
  (`Game.h:1162`) and contain decompilation bugs (see Â§9, quirk 4). The **live** Heldenian path is
  `GlobalStartHeldenianMode()` (called `Game.cpp:30091`) + `UpdateHeldenianStatus()`.
  **fork-addition (cut candidate)** for the whole Heldenian event; if kept, derive from the live
  path, never the IDA functions.
- **Apocalypse event gate driver.** `OpenApocalypseGate(int)` (`Game.cpp:50909`, commented) and
  `GlobalStartApocalypseMode(int,char*,DWORD)` (`Game.cpp:56046`, commented â€” but a *live*
  zero-arg `GlobalStartApocalypseMode()` is called at `Game.cpp:30084`/`51179`). The gate-opener is
  dead; the mode trigger is live. **fork-addition (cut candidate).**
- **Occupy-flag / strategic-point territory control â€” persistence dead.** `SaveOccupyFlagData()`
  (`Game.cpp:42906`, writes `GameData\OccupyFlag.txt`), `_DeleteRandomOccupyFlag(int)` (`:42136`),
  `_CheckStrategicPointOccupyStatus(char)` (`:39921`) â€” all uncalled. Flags reset on restart.
  **fork-addition (cut candidate).**
- **`StormBringer` spell handler â€” dead.** `StormBringer(int,short,short)` is **commented out**
  (the `/*` opens at `Game.cpp:55215`, def at `:55216`) with an inline `//ArchAngel Fix` note. The
  spell's damage is applied elsewhere; this standalone handler is dead. Changes.txt claims
  StormBringer was "Fixed â€¦ now does ranged damage" in 2.07 â€” that fix lives in the live damage path,
  not here. **fork-addition (cut candidate).**
- **Guild combat bonus â€” disabled because it crashed.** `CalculateGuildEffect(int,char,short)`
  (`Game.cpp:17045`) body is literally `// ### ERROR POINT! ìž„ì‹œë¡œ ë§‰ì•„ ë…¼ë‹¤.` ("temporarily blocked
  off") then `return;` (verified `:17047-17048`). Guild membership was meant to grant a combat
  effect; the formula is gone. **fork-addition (cut candidate)** â€” formula unrecoverable from source.

---

## 6. cut content: designed-but-unbuilt systems (data structures survive)

These dead structs/enums document features that were designed but never wired. Useful as design
references; **fork-addition (cut candidate)** unless noted.

- **Quest-by-NPC-type dispatch â€” five `return -4` stubs.** `_iTalkToNpcResult_GuildHall`,
  `_GShop`, `_BSmith`, `_WHouse`, `_WTower` (`HGServer/Game.cpp:39670, 39675, 39680, 39685, 39690`)
  each take 12 out-params (quest type/mode/reward/contribution/target/x/y/range) and do nothing but
  `return -4;` (verified all five). GuildHall, General Shop, Blacksmith, Warehouse, Watchtower NPCs
  were each meant to hand out quests; only the signatures and the magic return code `-4` (= "no quest
  available", inferred) survive.
- **`CQuest` (`Quest.h`) + 12-type quest enum** (verified all line numbers, `Quest.h:19-30`):
  - `DEF_QUESTTYPE_MONSTERHUNT 1` â€” ordinary monster hunt
  - `DEF_QUESTTYPE_MONSTERHUNT_TIMELIMIT 2` â€” timed monster hunt
  - `DEF_QUESTTYPE_ASSASSINATION 3` â€” assassination
  - `DEF_QUESTTYPE_DELIVERY 4` â€” deliver an item to a location
  - `DEF_QUESTTYPE_ESCORT 5` â€” escort a character
  - `DEF_QUESTTYPE_GUARD 6` â€” guard a place from monsters
  - `DEF_QUESTTYPE_GOPLACE 7` â€” go to a place / scout an enemy incursion
  - `DEF_QUESTTYPE_BUILDSTRUCTURE 8` â€” build-structure mission
  - `DEF_QUESTTYPE_SUPPLYBUILDSTRUCTURE 9` â€” supply a build-structure mission
  - `DEF_QUESTTYPE_STRATEGICSTRIKE 10` â€” strategic strike mission
  - `DEF_QUESTTYPE_SENDTOBATTLE 11` â€” send party to the battlefield
  - `DEF_QUESTTYPE_SETOCCUPYFLAG 12` â€” place a faction occupy-flag

  `CQuest` carries reward arrays `m_iRewardType[4]`/`m_iRewardAmount[4]` ("3 of 4 are selectable;
  index 0 is fixed", `Quest.h:53-55`), contribution caps, time limits, and an `m_iAssignType`
  (`-1` = any, `1` = only during Crusade, `Quest.h:51`). A substantial designed quest system the
  `_iTalkToNpcResult_*` stubs were meant to drive.
- **`CTeleport` (`Teleport.h`)** â€” full paid-teleport-NPC config (npc name, source/target map, dest
  x/y, gold cost, level range, side restriction both/elvine/aresden, civilian/neutral/criminal
  flags). Backed by the *commented* `m_pTeleportConfigList[DEF_MAXTELEPORTTYPE]` (`Game.h:891`) and
  dead `bReadTeleportConfigFile`/`RequestTeleportD2Handler` (`Game.h:422-423`, commented). The live
  teleport path is map-`.txt`-driven, so this config-file-driven teleport-NPC system is cut â€” the
  struct documents the intended feature (paid teleport NPCs with faction/alignment gating).
- **`CStructure`** (empty, Â§3) â€” missing backing class for `DEF_QUESTTYPE_BUILDSTRUCTURE`.
- **Client `CCharInfo` stat fields** (`CharInfo.h:22`: `m_sStr/m_sVit/m_sDex/m_sInt/m_sMag/m_sChr`)
  â€” written/read nowhere on the char-select screen (the parser at `Client/Game.cpp:13765+`/`13886+`
  has the per-char stat reads commented out). Dead struct members; the server stopped sending
  per-char stats in the char list.
- **Reverse-engineered notify opcodes the team didn't understand.** Server NetMessages.h:1-2 lists
  `// missing messages` `//0x0BE5, 0x0BE6, 0x0BE7, 0x0BE8, 0x0BEA`. Client defines two with guessed
  semantics: `DEF_NOTIFY_0BE5 0x0BE5 // Abbadon's related, thunder?` (`Client/NetMessages.h:286`)
  and `DEF_NOTIFY_0BE8 0x0BE8 // Characters will be recalled by force as Heldenian begins.` (`:290`).
  Treat as open questions, not implement blindly.
- **`m_cVar` (`Client.h:48`, server)** â€” a generic `char` scratch field on the server's `CClient`,
  repurposed as a crusade-side flag (`Game.cpp:2202`=1, `:2217`=2, `:2227` read). Code smell; rename
  to a typed crusade-duty enum in the remake. Not dead, but a porting trap.

---

## 7. client never-called member functions (verified)

All defined in `Client/Game.cpp`, zero call sites (each grep'd to exactly 1 occurrence).

- **`bReadIp()` â€” dead via a casing bug.** `bReadIp()` (`Client/Game.cpp:14298`) hard-codes
  `m_cLogServerAddr = DEF_SERVER_IP` (`"127.0.0.1"`, `GlobalDef.h:24`), `m_iLogServerPort =
  DEF_SERVER_PORT` (2848, `:25`), `m_iGameServerPort = DEF_GSERVER_PORT` (9900, `:26`). **Never
  called** because the live call site at `Game.cpp:630` invokes `bReadIP()` (capital P) â€” a
  *different* identifier â€” and that call is itself dead-gated under `#else` of `#ifdef DEF_USE_LOGIN`
  (which IS defined, `GlobalDef.h:36`, so the `#else` branch is dropped). Doubly dead; the client
  always reads `contents\login.cfg` via `bReadLoginConfigFile`. See Â§9 quirk 1.
- **`DlgBoxClick_FeedBackCard(short,short)`** (`Game.cpp:20815`, empty `{}`) and
  **`DrawDialogBox_FeedBackCard(short,short)`** (`Game.cpp:32645`, empty `{}`). The only survivors
  of a **"feedback card" dialog** that was ripped out â€” confirmed by `Game.h:993 //int
  m_iFeedBackCardIndex; // removed by Snoopy`. With the `CWebEventSink` COM class (Â§3) these suggest
  an in-client web feedback/news panel was cut. **fork-addition (cut).**
- **`NotifyMsg_BanGuildMan(char*)`** (`Game.cpp:5374`). Fully implemented guild-ban notify parser
  (rebuilds `m_cLocation`/citizen flags) but never dispatched from `NotifyMsgHandler`. The server
  *does* send the colliding `DEF_COMMONTYPE_BANGUILD` (0x0A26, `HGServer/Game.cpp:34064`) but the
  client routes guild-ban through `DEF_NOTIFY_â€¦BANGUILDMAN` paths, leaving this parser orphaned.
- **`_DrawBlackRect(int)`** (`Game.cpp:20917`). Draws a shrinking black border using cursor sprite
  frame 12 around the 640Ã—480 view (hard-coded `464`=480-16, `624`=640-16). A
  screen-transition/letterbox effect, never called. **replace-with-modern:** SDL3 render target +
  alpha fade.
- **`GetShardDesc(DWORD)`** (`Game.cpp:44123`) / **`GetFragmentDesc(DWORD)`** (`:44152`). Map
  enchant-shard/fragment type constants to short labels ("crit","pd","right",â€¦; "pr","hr","dr",â€¦).
  Never called â€” useful as a decoded enumâ†’label table for the enchanting system, which is itself a
  decided cut (Â§5).

### client commented-out code blocks worth noting

- **`DrawObject_OnMagic` frame-remap table** â€” `Client/Game.cpp:9548-9578` (commented). A
  `switch(_tmp_cFrame)` collapsing animation frames 15â€“23 down to 14/15. Disabled magic-cast
  animation frame remapping; explains why some cast frames may look off. **core-logic (animation)** â€”
  belongs in the future character-animation doc, not here.
- **Char-select stat parsing** â€” `Client/Game.cpp:13765-13799`, `13886-13921` (commented, two
  identical pastes). Per-character `m_sStr/m_sVit/â€¦` reads commented out (only `m_iApprColor` etc.
  still read). The server stopped sending per-char stats; the struct fields are dead (Â§6).
- **x86 disassembly pasted as comments** â€” `HGServer/Game.cpp:1425-1437` (motion handler) and
  `Client/Game.cpp:43026-43067`, `43069-43276` (208 lines, French `; colore le personage`). RE work
  notes; the motion handler and the character-colorize routine were decompiled from the 3.5x binary,
  not ported from clean source. Pure noise; a fidelity caveat (those systems are *approximations*).

---

## 8. version-gated / `#ifdef`-gated code

### server preprocessor gates

- **`DEF_TESTSERVER`** â€” defined-then-commented at `Game.h:202` (`//#define DEF_TESTSERVER`,
  verified). Gates a `Game.cpp:948-952` "TEST SERVER MODE" banner (commented anyway) and a **100Ã—
  skill-gain multiplier** `iValue = iValue *100;` inside the skill-up routine (`Game.cpp:25750`,
  `#ifdef` at `:25749`, `#endif` at `:25751`). Off in shipping builds.
  **replace-with-modern (test infra).**
- **`DEF_TAIWANLOG`** â€” never defined (no `#define`, verified). Gates Taiwanese-region item/spell
  logging at `Game.cpp:19539-19552`, `19858-19860`, `40722-40725`. Dead region telemetry.
- **`DEF_LOCALNPCNAME`** â€” never defined. `Game.cpp:16026-16030`: when defined, NPC attacker names
  would be sent as `"NPCNPCNPC@%d"` (type id) instead of the localized name (`v2.14` de-dup/i18n).
  Dead i18n switch.
- **`NO_MSGSPEEDCHECK`** â€” *defined* (`Game.h:204`) but **referenced nowhere** (0 hits in any `.cpp`,
  verified). A speed-hack/flood check was meant to be `#ifndef NO_MSGSPEEDCHECK`-gated; the guard
  survived but the guarded code was deleted. Packet-rate anti-cheat is gone.
  **replace-with-modern:** decisions.md already mandates rate limiting in `shared/net`.

### client preprocessor gates (`GlobalDef.h:33-37`, verified verbatim)

```
//#define DEF_USING_WIN_IME    // line 33 â€” OFF: Win IME for unicode/Korean input
#define DEF_MAKE_ACCOUNT       // line 34 â€” ON:  in-client account creation
//#define DEF_SELECTSERVER     // line 35 â€” OFF: multi-world server-select screen
#define DEF_USE_LOGIN          // line 36 â€” ON:  read login.cfg for server IP
#define DEF_COMMA_GOLD         // line 37 â€” ON:  thousands separators on gold (1,200,000)
```

- **`DEF_USING_WIN_IME` (OFF):** all Korean/IME input is compiled out â€” `Game.h:58`,
  `Wmain.cpp:171/210` (Riched20.dll load), ~6 sites in `Game.cpp` (17964, 18075, 18101, 18114,
  18133, 18155, 25357, 934). The shipping client is **English-only**, no IME composition. The fork's
  English strings even include profanity (`LAN_ENG.H:4 UPDATE_SCREEN_ON_CONNECTING4 = "Fuck! the
  fucking thing fucked up..."`, verified). **replace-with-modern:** SDL3
  `SDL_StartTextInput`/`SDL_TEXTINPUT` gives proper IME; decisions.md `lang.json` handles locales.
- **`DEF_SELECTSERVER` (OFF):** multi-world selection disabled. When off,
  `ChangeGameMode(DEF_GAMEMODE_ONSELECTSERVER)` is rewritten to `â€¦ONLOGIN`/`â€¦ONMAINMENU`
  (`Game.cpp:14289-14299`, `24731-24735`, `24796-24800`). `UpdateScreen_OnSelectServer()`
  (`:24813`) and `MSG_WORLDNAME2 "APOCALYPSE Server"` / `MSG_WORLDNAME3 "3rd Server"`
  (`LAN_ENG.H:19-20`, verified) are dead. The client hard-codes a single world (`NAME_WORLDNAME1`
  "ABADDON Server"). **fork-addition (cut):** advertised three worlds, ships one.
- **`DEF_MAKE_ACCOUNT` (ON):** account-creation/agreement screens. `Game.h:525`, `Game.cpp:851-934`
  (note the `OnAgreement` body is commented `//unused by HBx server..` at `Game.cpp:853`), PAK-load
  fixups (`Game.cpp:3290, 3320, 3417, 3423` â€” last is `// CLEROTH - ACC - Snoopy: fixed to use
  without special pak`), and the 581-line `Game.cpp:24065-24646` region. Live, but the agreement
  sub-screen inside is dead. **replace-with-modern (account creation flow).**
- **`DEF_COMMA_GOLD` (ON):** gold thousands-separator display, `Game.cpp:19486`. Live cosmetic.
  **core-logic** (presentation) â€” trivial.

### `_DEBUG` vs release divergences (behavioral, not just asserts)

These change shipping behavior and matter for fidelity. Client `Game.cpp` has **14** `_DEBUG` gates
(lines 153, 733, 4385, 8204, 25078, 25841, 29091, 29143, 29323, 30830, 36741, 37871, 37905, 42722 â€”
full enumeration; prior draft said "~12"):

- **Logout countdown timer (anti-combat-logging):** `_DEBUG` lets you log out almost instantly
  (count 1), release forces ~11 ticks (~11 s). `Wmain.cpp:66-71` and `Game.cpp:29091-29095`
  (`m_cLogOutCount = 1` vs `11`, verified). **core-logic** â€” keep the release 11-tick delay
  server-side.
- **Client-side profanity filter is RELEASE-ONLY.** `Client/Game.cpp:733` is `#ifndef _DEBUG`: the
  `CGameMonitor` badword filter and the `badword.txt`â†’`badword.tmp` XOR conversion (key 35) are
  constructed only in release builds. A debug client has *no* client-side filter. (Newly catalogued
  in this pass.)
- **`m_bToggleScreen`** defaults `true` in `_DEBUG`, `false` in release (`Game.cpp:153-157`).
  Windowed-mode toggle. (Newly catalogued.)
- **Debug admin-enable hotkey:** `_DEBUG`-only Ctrl+Q pre-fills chat with
  `/enableadmincommand 147258 ` (`Game.cpp:25078-25084`) â€” the admin password `147258` is exposed in
  debug builds. **replace-with-modern (anti-cheat / GM auth).** (Newly catalogued.)
- **"Test Server" label:** `_DEBUG` paints `"Test Server"` over the world-name on char-select/server
  screens (`Game.cpp:25841`, `36741`); release shows the real world name.
- **Status hex overlay:** `_DEBUG` prints `Status: 0x%.8X` over players (`Game.cpp:29143`, `29323`)
  and a tile/mouse readout `M(x,y) T(tx,ty)` (`Game.cpp:30830`, formula `(m_sViewPointX+msX)/32`).
  **replace-with-modern:** the `DebugAgent` build config.
- **`AddEventList("Press Inventory", 10)`** debug toast at `Game.cpp:4385`. (Newly catalogued.)
- **Teleport breadcrumbs:** `AddEventList("Teleport ???")` / `"charged teleport ?"` at
  `Game.cpp:37871, 37905, 42722` â€” developer toasts in the teleport-list parsers.
- **Single-instance mutex** `"0543kjg3j31%"` only in release (`Wmain.cpp:192-209`).
- **`bCheckImportantFile`** only checks `CONTENTS\badword.txt` existence in release (`Game.cpp:8204`
  `#ifndef _DEBUG`); the `TREES1.PAK` size check (anti-tamper) is commented at `Game.cpp:8213` with
  the note `// inutile ca peut se modifier sans changer la taille!` (French: "useless, can be
  modified without changing size"). Effectively no client integrity check.
  **replace-with-modern (anti-cheat).**

---

## 9. quirks and bugs (dead-code subset)

These feed the bug-for-bug quirks ledger; for dead code the recommendation is uniformly "do not
port; the bug is why it is dead."

1. **`bReadIP()` vs `bReadIp()` casing mismatch (dead fallback).** `Client/Game.cpp:630` calls
   `bReadIP()` (capital P); the only definition is `bReadIp()` (`:14298`, decl `Game.h:651`).
   Different identifiers; compiles only because it's in the `#else` of `#ifdef DEF_USE_LOGIN`
   (defined â†’ branch dropped). The hard-coded-IP fallback (`127.0.0.1`/2848/9900) is doubly
   unreachable; turning off `DEF_USE_LOGIN` would break the link. Latent build bug + dead code.
2. **0x0A25 opcode collision.** `DEF_COMMONTYPE_CLEARGUILDNAME` (`Client/NetMessages.h:80`) and
   `DEF_COMMONTYPE_REQ_GETOCCUPYFIGHTZONETICKET` (`:84`) are **both 0x0A25** (verified). The client
   only *sends* GETOCCUPYFIGHTZONETICKET (`Game.cpp:34286`) and the server only handles that case
   (`Game.cpp:12263`), so CLEARGUILDNAME is unreachable â€” but a live foot-gun.
3. **`MSGID_GAMEITEMLOG` == `MSGID_GAMECRUSADELOG` == `0x210A914F`.** `HGServer/NetMessages.h:520`
   & `:527` (verified). Both flow through `bSendMsgToLS` to file logs so currently harmless, but a
   real id clash before reviving log routing.
4. **`HeldenianWarStarter` braceless loop + wrong operator (decompilation bugs).** The `for (i=0;
   i<DEF_MAXSCHEDULE; i++)` at `Game.cpp:55778` has **no braces**, so only the immediately-following
   `if (m_bIsApocalypseMode) return;` (`:55779`) is the loop body; the rest runs once. And the
   schedule check at `:55781-55783` ANDs three time-equality tests (`day != â€¦ && hour != â€¦ && minute
   != â€¦`) where OR/equality is clearly intended. With the `var_89C/var_8A0` IDA names, a broken RE
   function â€” precisely why it's never called. Re-derive from `GlobalStartHeldenianMode`.
5. **Uninitialized `forcedIn` on a missing `default:`.** In `SetTimeOut` (`Game.cpp:47857`) and
   `CheckTimeOut` (`:47886`), `int forcedIn;` is assigned only in `case 0..6` of
   `switch(SysTime.wDayOfWeek)` with **no `default:`** (`:47871-47882`). `wDayOfWeek` is 0â€“6 so it's
   covered in practice, but read-uninitialized if out of range; both functions are dead anyway
   ("HBest force recall code" â€” auto-recall raid feature; live path is `ForceRecallProcess()` +
   `SetForceRecallTime()`; the per-weekday `m_sRaidTimeMondayâ€¦Sunday` config parsed at `Game.cpp:5324`
   is consumed only by these dead functions).
6. **`bCheckBadWord` server profanity filter is a no-op.** `HGServer/Game.cpp:33165` walks the
   string with an empty loop body (`:33170-33174`) and `return false;` (`:33176`). Server-side
   profanity/exploit-name filtering is off; with the client filter being release-only (Â§8), a debug
   or custom client bypasses all filtering. Security/abuse gap. **replace-with-modern:** one
   server-authoritative filter in `shared/game`.
7. **`GayDave` watermark.** `DisplayInfo` calls `GayDave(cDave, "Bobobob")` (`Game.cpp:954`) which
   builds a credit string ("Server by Locobans â€¦ www.hb-zion.com â€¦ TEST SERVER MODE") with a
   `memcpy(... 60)` of a fixed-length literal after a per-char pointer walk (`Game.cpp:973-1056`).
   Cosmetic/credits cruft; drop.
8. **`CNpc::m_vNpcItem.size()` / `.at()` â€” illegal "functions" in source.** `HGServer/Npc.cpp:65`
   and `:83` define `void CNpc::m_vNpcItem.size()` / `.at(int)` â€” raw IDA output (a
   `std::vector` member's methods misrendered as free functions, with `pTempNpcItem->8` at `:74` and
   `>> 5` at `:74`/`:88`). **Inside a `/* */` block** (opened `:63`, closed `:90`) so the build is
   fine. Documents that NPC loot was a `std::vector<CNpcItem>` in the original binary, reimplemented
   here as the `m_pTempNpcItem[1000]` array. Pure RE residue.
9. **`CMap::iAnalyze` is an empty shell.** `HGServer/Map.cpp:678` â€” `switch(cType){ case 1: /*find
   â€¦*/ break; } return 0;` with the only work commented to a bare `break` (`:683-692`). Never called;
   an AI/strategic-placement helper, stubbed and forgotten. `ClearSectorInfo` (`Map.cpp:724`) is
   complete but also never called (0 call sites in `Game.cpp`) â€” the sector heatmap is maintained by
   `ClearTempSectorInfo` (`:738`) instead.
10. **Disassembly shipped in source.** x86 asm comments in `HGServer/Game.cpp:1425-1437` (motion
    handler) and `Client/Game.cpp:43069-43276` (208 lines, char-colorize, `; colore le personage`).
    Those systems were reconstructed from the 3.5x binary, not ported â€” treat their behavior as
    *approximations*, a fidelity caveat.
11. **`NO_MSGSPEEDCHECK` guard defined, guarded code gone.** `Game.h:204` defines it; nothing is
    `#ifndef`'d on it (0 hits). The packet-flood/speed-hack check was deleted but the toggle left
    behind â€” the server has **no message-rate anti-cheat.** (decisions.md mandates rate limiting.)
12. **Remote-`.bat`-execution opcodes.** `MSGID_REQUEST_EXEC_1DOTBAT 0x3AE8370A` /
    `_2DOTBAT 0x3AE8470A` (`HGServer/NetMessages.h:468-469`) were a control-server feature to run
    `1.bat`/`2.bat` on the game server. Dead here (no handler), but a glaring RCE-by-design relic â€”
    must never be revived.
13. **`bStockMsgToGateServer(...)` calls look live but are no-ops.** ~38 references compile but the
    body is fully commented (`Game.cpp:43649`, returns `true`). Guild/crusade/apocalypse cross-server
    broadcasts silently don't happen. Anyone porting must not assume these events propagate.
14. **`bCheckImportantFile` PAK size anti-tamper disabled with a French shrug.** `Client/Game.cpp:8213`
    `// inutile ca peut se modifier sans changer la taille!` â€” the `TREES1.PAK` size check was
    disabled as bypassable. The remaining "important file" check only tests `badword.txt` existence,
    and only in release. Effectively no client integrity check. (Prior draft cited `:8214`; the
    comment is at `:8213`.)
15. **`search.dll` Caesar-cipher loader / anti-debug.** `Wmain.cpp:154-184`: the client decrypts
    `"rd`qbg-ckk"` by `+1` per char â†’ `search.dll` (`cRealName[i]++` at `:163`), `LoadLibrary`s it,
    and calls exported `__FindHackingDll__("CRCCHECK")` (`Wmain.cpp:122` and `:182`, import decl
    `:22`); if it returns â‰ 1 the client exits. Also a `wisetop` command-line backdoor disables the
    `G_pCalcSocket` heartbeat (`Game.cpp:4175`, the calc-socket pings every 5 s â€” `1000*5` at
    `Game.cpp:4174`). Dead-on-arrival anti-cheat (no `search.dll` in our tree); documents an external
    CRC/anti-debug DLL + periodic liveness ping. **replace-with-modern (anti-cheat).**

---

## 10. duplication patterns the remake should unify

The two projects share concepts via **copy-pasted twin files**, not a shared library â€” the single
biggest "unify in `shared/`" signal (decisions.md hard-rule #2). Measured divergence between
`Client/X` and `HGServer/X` (differing lines, whitespace-naive `diff`) â€” **every count below
re-verified exact**:

| twin file | differing lines | notes |
|---|---|---|
| `NetMessages.h` | 529 | wire protocol â€” see Â§9 for value collisions & ordering skew |
| `Misc.cpp` | 545 | utility grab-bag (`CMisc`); client adds rendering helpers, server adds file XOR |
| `XSocket.cpp` | 239 | async WinSock wrapper â€” should be one `shared/net` impl |
| `Item.h` | 212 | `CItem` data layout â€” must be byte-identical for save/wire; currently forked |
| `Tile.cpp` / `Tile.h` | 94 / 82 | tile cell struct â€” client vs server views of map cells |
| `Magic.h` | 87 | spell config struct |
| `XSocket.h` | 65 | socket class decl |
| `Msg.h` / `Msg.cpp` | 44 / 38 | `CMsg` string-list node |
| `BuildItem.h` / `.cpp` | 29 / 28 | crafting recipe struct |
| `Misc.h` | 25 | |
| `StrTok.cpp` / `.h` | 23 / 8 | `CStrTok` tokenizer (also has a `.lib` in Client) |
| `Skill.h` | 23 | |
| `MobCounter.cpp` | 9 | |
| `ActionID.h` | 7 | animation/action enums |
| `DynamicObjectID.h` | 3 | |

**Modern mapping:** every row collapses into one definition â€” `shared/net` (NetMessages, XSocket,
Msg framing), `shared/game` (Item, Magic, Skill, BuildItem, Tile, ActionID, DynamicObjectID,
MobCounter), `shared/util` (Misc, StrTok). The protocol constants in particular **must** be
single-sourced; today they drift (Â§9). Use C++20 `enum class` + `std::format` instead of `#define`
opcode soup and `wsprintf`.

**Intra-file copy-paste forks** to unify while porting (one parameterized function each):
- Server: `Effect_Damage_Spot` vs dead `Effect_Damage_Spot_Type2` (`Game.cpp:28636`, ~440 lines,
  next fn at 29081) vs `Effect_Damage_Spot_DamageMove` â€” one AoE-damage function. **core-logic.**
- Server: `iGetNpcRelationship` vs dead `iGetNpcRelationship_SendEvent` (`Game.cpp:35019`, returns
  0/2/7â€¦) â€” one relationship function. **core-logic.**
- Server: live `AdminOrder_SummonGuild` (`Game.cpp:49967`) vs the commented older copy (`:49882`) â€”
  delete the dead copy; the live one is the `/summonguild` handler.
- Client: `ResponseTeleportList` (`Game.cpp:37868`) vs `ResponseHeldenianTeleportList` (`:42719`) â€”
  near-identical teleport-list parsers (both open with the `#ifdef _DEBUG AddEventList("Teleport
  ???")` + `m_iTeleportMapCount = *ip` loop). One parser parameterized by list type.
- The two char-select stat-parse blocks (`Game.cpp:13765`, `13886`) â€” the same dead code pasted
  twice; delete both.

**Bad-word / profanity filtering exists in three forms, two dead, and the live one is release-only:**
client `CGameMonitor` (`GameMonitor.cpp`, loads XOR-decrypted `badword.tmp`, key 35) and client
`CCurse` (`Curse.cpp`, loads `Curse.tmp`) are live **only in release** (`Client/Game.cpp:733`
`#ifndef _DEBUG`); the server `bCheckBadWord` (`Game.cpp:33165`) is a do-nothing stub. Client-side
filtering is trivially bypassed (and absent in debug). **replace-with-modern:** one
server-authoritative filter in `shared/game`.

Server dead party-creation entry point: `CreateNewPartyHandler(int)` (`Game.cpp:42227`) wraps
`bCreateNewParty()`; the live path is `PartyOperation`/`JoinPartyHandler`. Dead.

Server dead skill-name lookup: `_iGetSkillNumber(char*)` (`Game.cpp:21836`) â€” never called; skill
index resolution happens inline elsewhere.

---

## verification log

**Method:** every line citation below was opened or grepped against the byte-frozen `reference/original/`
tree. ~50 distinct factual checks. "OK" = matched source exactly.

Byte-layout / wire-format checks (this is a dead-code doc; no struct byte tables, but protocol
constants and collisions were verified):
- 0x0A25 collision: `Client/NetMessages.h:80` (CLEARGUILDNAME) & `:84` (GETOCCUPYFIGHTZONETICKET)
  both 0x0A25 â€” **OK.**
- `MSGID_GAMEITEMLOG`==`MSGID_GAMECRUSADELOG`==`0x210A914F` at `HGServer/NetMessages.h:520,527` â€”
  **OK.**
- `0x0BE5`/`0x0BE8` at `Client/NetMessages.h:286,290`; server "missing messages" at
  `HGServer/NetMessages.h:1-2` â€” **OK.**
- `GSM_*` opcodes 0x13â€“0x19 at `HGServer/NetMessages.h:496-502` â€” **OK.**
- `MSGID_REQUEST_EXEC_1DOTBAT 0x3AE8370A`/`_2DOTBAT 0x3AE8470A` at `:468-469` â€” **OK.**
- `DEF_SERVER_IP`="127.0.0.1"/`DEF_SERVER_PORT`=2848/`DEF_GSERVER_PORT`=9900 at `GlobalDef.h:24-26` â€”
  **OK.**
- `WM_ONBOTSOCKETEVENT`=`WM_USER+2000` at `UserMessages.h:9` â€” **OK.**

Orphaned files / sizes: CrusadeCore.cpp/.h (24/24 lines), rusadeCore.cpp/.h (19/22), Structure
(19/20), IrcBot (33/12), Quest.cpp (0 bytes), NpcItem.cpp (0 bytes), TempNpcItem.cpp (26) â€” all
**OK.** None of CrusadeCore/rusadeCore/IrcBot/Structure in `HGserver.vcxproj` â€” **OK.** DebugDialog
IS compiled â€” **OK.**

Never-called server methods (grep count = 1 = def only): `bPlayerItemToBank`:21855,
`bBankItemToPlayer`:21895, `CalculateGuildEffect`:17045, `bCheckBadWord`:33165,
`_iTalkToNpcResult_GuildHall`:39670 (â€¦`_WTower`:39690, all `return -4`), `HeldenianWarStarter`:55769,
`HeldenianWarEnder`:55791, `AutomatedHeldenianTimer`:56082, `NotifyStartHeldenianMode`:56270,
`AddGizon`:56324, `Effect_Damage_Spot_Type2`:28636, `iGetNpcRelationship_SendEvent`:35019,
`SaveOccupyFlagData`:42906, `_DeleteRandomOccupyFlag`:42136, `_CheckStrategicPointOccupyStatus`:39921,
`_iGetSkillNumber`:21836, `SetTimeOut`:47857, `CheckTimeOut`:47886, `CreateNewPartyHandler`:42227 â€”
all **OK.**

Never-called client methods (count = 1): `bReadIp`:14298, `DlgBoxClick_FeedBackCard`:20815,
`DrawDialogBox_FeedBackCard`:32645, `NotifyMsg_BanGuildMan`:5374, `_DrawBlackRect`:20917,
`GetShardDesc`:44123, `GetFragmentDesc`:44152 â€” all **OK.**

Other verified: `bReadIP()` casing bug at `Client/Game.cpp:630` inside `#else`/`#ifdef DEF_USE_LOGIN`
â€” **OK.** Twin-file diff counts (all 15 rows) â€” **OK, exact.** `Snoopy`Ã—187 / `CLEROTH`Ã—33 in
`Client/Game.cpp` â€” **OK.** `DEF_TESTSERVER` commented `Game.h:202`; 100Ã— skill mult `Game.cpp:25750`
â€” **OK.** `NO_MSGSPEEDCHECK` defined `Game.h:204`, 0 refs â€” **OK.** GlobalDef gates 33-37 verbatim â€”
**OK.** Logout count 1/11 `Game.cpp:29091-29095` â€” **OK.** search.dll `+1` cipher + CRCCHECK
`Wmain.cpp:122/182`, wisetop backdoor `Game.cpp:4175`, calc socket 5s `1000*5` `:4174` â€” **OK.**
Npc.cpp IDA residue `:63-90` â€” **OK.** `iAnalyze` shell `Map.cpp:678`, `ClearSectorInfo`:724 (0
calls) â€” **OK.** GayDave `Game.cpp:954` â€” **OK.** `m_cVar` `Client.h:48`, repurposed `:2202/2217/2227`
â€” **OK.** Quest enum `Quest.h:19-30` â€” **OK.** CEnchanting fields `Enchanting.h` â€” **OK.** DEF_REQUEST_ANGEL
+ "Gail" `Client/Game.cpp:42980` â€” **OK.** Cint.lib in `Client.vcxproj:66`, `//CInt _tmp_iStatus;`
`Game.cpp:25` â€” **OK.** _lsock wiring `Game.cpp:843-845`, g_login `Wmain.cpp:50` â€” **OK.**

**Errors found and fixed in this refined version:**
1. **`AdminOrder_SummonGuild` was wrongly tagged "GM command removed/commented (~85 lines)."** A
   **live** second definition exists at `HGServer/Game.cpp:49967` and is called by the `/summonguild`
   chat command at `Game.cpp:9530` (50k-gold guild-summon during crusade). Only the OLD copy
   (`:49881-49965`) is commented. The "Two GM commands removed" claim is now corrected: only
   `AdminOrder_CleanMap` is genuinely removed (def commented `:50510-50582`, sole call site also
   commented `:9365-9370`). Moved to Â§2 as a live-twin correction; also resolves prior open question.
2. **`ApplyCombatKilledPenalty` was wrongly listed under "features removed at the header"
   (`Game.h:674`).** It is **live**: live decl `Game.h:415`, def `Game.cpp:25212`, called 8Ã— at
   `Game.cpp:16175/16181/16185/16189/16210/16214/16218/16222` (penalty levels 1/2/3/6/12). The
   `Game.h:674` line is only a *stale old signature* left commented. Corrected in Â§2; removed from the
   "removed declarations" list.
3. **IrcBot citation impossible.** Prior draft cited `IrcBot.cpp:42` for the `"[KLKS]2Win"` send, but
   the file is 33 lines; the send is at `:32` and `bConnect("24.49.159.152",3000)` at `:17`. Fixed.
4. **Off-by-one / minor citation drifts corrected:** `bCheckImportantFile` French comment is at
   `Client/Game.cpp:8213` (prior draft `:8214`); `CCharInfo` stat fields are at `CharInfo.h:22`
   (prior draft `:21`); `OnAgreement` "unused by HBx server" comment is at `Game.cpp:853` (prior draft
   `:856`); `HeldenianWarStarter`'s braceless `for` is at `:55778` with body `if` at `:55779` (prior
   quirk text said `:55777`); `Quest.h` commented ctor/dtor are at `:70-71` (prior `:69-70`);
   `StormBringer`'s `/*` opens at `:55215`, def at `:55216` (prior inline cite implied the `/*` was on
   the def line). `CalculateEnduranceDecrement` is *superseded by a live bool twin* (`:53274`, called
   `:54204/54211`), not simply "handled differently or not at all" â€” sharpened in Â§1.

**Gaps closed in this pass:**
- Resolved the open question "whether commented `AdminOrder_*` survive under another name" â€” **yes
  for SummonGuild** (live at `:49967`), no for CleanMap.
- Full enumeration of the 14 client `_DEBUG` gates (prior "~12"); newly catalogued four: windowed
  toggle (`:153`), release-only client profanity filter (`:733` `#ifndef _DEBUG`), `Press Inventory`
  toast (`:4385`), and the `/enableadmincommand 147258` debug hotkey (`:25078`).
- Partially closed the bank-pair byte-diff question: the dead `bPlayerItemToBank`/`bBankItemToPlayer`
  do **not** match the live path's slot semantics â€” the dead pair releases equipment + compacts the
  inventory hole (`:21873`, `:21882`); the live `bSetItemToBankItem` (`:24763`) leaves the hole and
  only recalculates weight (`iCalcTotalWeight`, `:24790`) before sending `DEF_NOTIFY_ITEMTOBANK`
  inline. Reconcile toward the live behavior for fidelity.

**Remaining unverified (carried to open questions):**
- Cannot inspect `Cint.lib`, `search.dll`, or `Files/HGserver.exe` build flags (binary/PE â€” out of
  scope).
- 0x0BE5/0x0BE8 payload layout (no live sender/parser; needs a 3.82 capture).
- `CalculateGuildEffect` original formula (body deleted).
- Per-opcode revive-vs-drop classification of the 65+ dead multi-server `MSGID_*` (depends on
  unsettled loginserver design).

---

## open questions

- **Exact semantics of the RE'd notify opcodes 0x0BE5 and 0x0BE8.** The source flags them as guesses
  (`Client/NetMessages.h:286` "Abbadon's related, thunder?", `:290` "recalled by force as Heldenian
  begins"). Neither side has a live sender/parser; needs a packet capture against a real 3.82 server
  or the 3.82 client binary.
- **Which dead multi-server `MSGID_*` the remake's separate `loginserver` actually needs.** 65+
  unused opcodes enumerated; classifying each "revive vs drop" requires the login/account-flow design
  not yet settled in decisions.md (account login, char CRUD, password â€” and possibly IP-time billing
  â€” are candidates; world-server registration and remote-bat are obsolete).
- **`CalculateGuildEffect` formula.** Disabled with "ERROR POINT"; only the crash note remains. Does
  it correspond to a known live-Helbreath guild combat bonus, and what was the formula? Body gone.
- **`Cint.lib` contents.** `class CInt` is declared (`Cint.h`) and linked (`Client.vcxproj:66`), but
  its `Get/Set/operator=` obfuscation logic lives in the compiled `.lib`. Confirm it's truly inert
  before dropping the link dependency (PE/binary inspection â€” out of scope here).
- **`search.dll` purpose/behavior.** No source, no buildable imports beyond `__FindHackingDll__`;
  not inspected at the PE level. Its CRC/anti-debug logic is unknowable from this tree.
- **Remaining trivial `_DEBUG` toasts.** The 14 client gates are now fully enumerated and the
  load-bearing ones characterized; a couple of the toast-only sites (37871/37905/42722) were
  confirmed inert in release but not byte-traced for side effects.

(Resolved since the prior draft: the "do the dead bank functions match the live path byte-for-byte"
question â€” answered: no, slot semantics differ; see verification log. The "do commented `AdminOrder_*`
survive under another live name" question â€” answered: SummonGuild is live at `:49967`.)
