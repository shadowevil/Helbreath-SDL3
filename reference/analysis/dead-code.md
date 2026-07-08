# dead & vestigial code â€” reference/original/Client + reference/original/HGServer

Survey of dead, vestigial, commented-out, version-gated, debug-leftover, and copy-paste-duplicated
code in the 1999/2004-era Helbreath sources under `reference/original/`. Scope is the two buildable
subprojects only: `reference/original/Client/` (Win32+DirectX game client) and `reference/original/HGServer/` (game
server 2.24b with integrated login server). Vendored libs (`Client/CxImage/`, `Client/jpeg/`) are
out of scope.

Method notes:
- "Never called" claims were verified by concatenating every `.cpp` in each project and grepping
  for call sites (`name(` outside the `CGame::name(` definition). Where a definition sits inside a
  `/* ... */` block it is flagged as commented-out, not merely uncalled.
- The codebase is a *community fork chain*: original Korean source (Soph, 1998) â†’ HBX/HBXtreme
  team (Zero, KLKS, Hypnotoad, ArchAngel) â†’ Cleroth/Diuuude/Snoopy81 client rework targeting the
  3.51/3.82 protocol â†’ a "Locobans / hb-zion.com" server repackage. Most dead code is the seam
  scar tissue between these layers. Provenance tags are literally in the source: `Snoopy` appears
  187Ã— and `CLEROTH` 33Ã— in `reference/original/Client/Game.cpp`.

Cross-cutting terminology (aligns with `design/decisions.md`): the two god files are
`reference/original/Client/Game.cpp` (~44k lines) and `reference/original/HGServer/Game.cpp` (~58k lines); the four
protocol megafunctions are client `bSendCommand`/`NotifyMsgHandler` and server
`MsgProcess`/`SendNotifyMsg`.

---

## 1. orphaned / empty source files (compiled but inert, or not compiled at all)

These `.cpp`/`.h` files exist in the directory and several are even listed in the project files,
yet contribute nothing.

### server: stub classes that subclass CGame and do nothing

- **`reference/original/HGServer/CrusadeCore.cpp` / `.h`** (24 lines each) and the typo-duplicate
  **`reference/original/HGServer/rusadeCore.cpp` / `.h`** (19/22 lines). Both declare a class deriving from
  `CGame` (`class CCrusadeCore : public CGame` at `CrusadeCore.h:15`; `class CrusadeCore : public
  CGame` at `rusadeCore.h:14`). `CCrusadeCore` has one empty method `void Test(){}`
  (`CrusadeCore.cpp:21`). Neither class is referenced anywhere (`grep CCrusadeCore Game.cpp Game.h
  Wmain.cpp` â†’ 0 hits). `rusadeCore.*` is the classic "file got created with a clipped name"
  artifact â€” note the missing leading `C`. **Neither is in `HGserver.vcxproj`'s compile list** â€”
  they are pure repo litter.
- **`reference/original/HGServer/Structure.cpp` / `.h`** (19/20 lines): `class CStructure` with empty ctor/dtor
  and no members at all. Not compiled, never referenced. Intended to back a "build structures"
  crusade/quest feature (see Quest.h `DEF_QUESTTYPE_BUILDSTRUCTURE` below) that never landed.
- **`reference/original/HGServer/IrcBot.cpp` / `.h`** (33/12 lines): `class CIrcBot` with a hard-coded
  `bConnect("24.49.159.152",3000,...)` and a `SendTestMessage()` that sends the literal
  `"[KLKS]2Win"` (`IrcBot.cpp:42`). `WM_ONBOTSOCKETEVENT` is defined (`UserMessages.h:9` =
  `WM_USER+2000`) but `CIrcBot` is never instantiated and the file is not in the vcxproj. Abandoned
  IRC-announce bot from the KLKS era; the hard-coded IP is a personal box. **Modern mapping:** drop
  entirely; if a chat bridge is ever wanted, a Discord/IRC webhook from the server's event bus.

### server: empty translation units

- **`reference/original/HGServer/Quest.cpp`** â€” 0 bytes. `reference/original/HGServer/Quest.h` (75 lines) is a real
  data-holder (`class CQuest`) and *is* used, but its ctor/dtor are commented out in the header
  (`Quest.h:69-70`: `//CQuest();` / `//virtual ~CQuest();`), so the `.cpp` is empty. The remake
  should keep `CQuest` as a POD/struct (it is effectively one) â€” see the quest-type enum in Â§6.
- **`reference/original/HGServer/NpcItem.cpp`** â€” 0 bytes. The real implementation lives in
  **`TempNpcItem.cpp`** (26 lines) which, confusingly, opens with the comment
  `// StrTok.cpp: implementation of the CStrTok class.` (`TempNpcItem.cpp:1`) and implements
  `CNpcItem` (declared in `TempNpcItem.h`, header guard `AFX_NPCITEM_H`). So we have three names for
  one concept: empty `NpcItem.cpp`, real `TempNpcItem.cpp`, class `CNpcItem`, header `TempNpcItem.h`.
  `CNpcItem` *is* used (`Game.h:872 class CNpcItem * m_pTempNpcItem[DEF_MAXNPCITEMS]`,
  `DEF_MAXNPCITEMS`=1000). **Modern mapping:** one `NpcLootEntry` struct in `shared/game`, one file,
  one name.

### client: orphaned platform stub + unused COM scaffolding

- **`reference/original/Client/DXC_dsound.cpp` / `.h`**: `class DXC_dsound` has empty ctor/dtor and no members
  (`DXC_dsound.h:13-17`). Never referenced anywhere in the client; actual sound goes through
  `class YWSound m_DSound` (`Game.h:827`) + `SoundBuffer`. Dead DirectSound wrapper skeleton that was
  superseded by `YWSound` but left in the build. **Modern mapping:** miniaudio (per decisions.md).
- **`reference/original/Client/CNTREVNT.H`**: defines `class CWebEventSink : public IDispatch` â€” a full COM
  `IDispatch` event sink for an embedded web/ActiveX control. Listed in `Client.dsp` but **not** in
  `Client.vcxproj`; `CWebEventSink` is referenced nowhere in any `.cpp`. Leftover from an abandoned
  in-client web-browser/embedded-IE panel (likely the "feedback card" / news panel; see Â§3).
- **`reference/original/Client/Cint.h` + `Cint.lib`**: `class CInt` â€” an obfuscated integer wrapper
  (stores `int* m_pValue` + `m_iKeyValue` + `unsigned long old`) intended as a memory-tamper guard
  for stats. Only ghost left in code: `//CInt _tmp_iStatus;` commented out at `Game.cpp:25`, with
  the live replacement `int _tmp_iStatus;` on the next line. The `.lib` is still linked
  (`Client.vcxproj:66 AdditionalDependencies â€¦ Cint.lib`) but the class is effectively unused.
  Anti-cheat vestige. **Modern mapping:** server-authoritative state; never trust client-side ints.
- **`reference/original/Client/GlobalVal.h`**: declares 5 globals (`G_iLevel`, `G_cWorldServerName[32]`,
  `G_cPlayerName[12]`, `G_cMapName[11]`, `G_cMapMessage[30]`). The header is `#include`d by no file
  (`grep GlobalVal.h *.cpp *.h` â†’ 0). The symbols it *defines* (not extern!) appear only here, so
  including it anywhere would also be an ODR landmine. Pure dead header. (Note: live globals live in
  `Wmain.cpp` instead, e.g. `G_cWorldServerName` has no live reader either.)

---

## 2. commented-out / never-called member functions

### server CGame methods never called (verified)

All of these are *defined* in `reference/original/HGServer/Game.cpp` but have **zero call sites** anywhere in
the server. Grouped by what they reveal.

**Banking â€” a whole inventoryâ†”bank transfer pair, dead:**
- `bPlayerItemToBank(int, short)` â€” `Game.cpp:21855`
- `bBankItemToPlayer(int, short)` â€” `Game.cpp:21895`

  Both are fully implemented (item-slot compaction, equip-release, `m_pItemInBankList[]` shuffling)
  yet never invoked. The live banking path uses different code; these are an earlier or alternate
  bank implementation left stranded. **Cut content hint:** confirms a player-bank existed; the
  remake's bank should reuse the *compaction logic* shown here (shift-down loop at
  `Game.cpp:21879`).

**NPC-dialog quest dispatch â€” five stubs that all `return -4`:**
- `_iTalkToNpcResult_GuildHall`, `_iTalkToNpcResult_GShop`, `_iTalkToNpcResult_BSmith`,
  `_iTalkToNpcResult_WHouse`, `_iTalkToNpcResult_WTower` â€” `Game.cpp:39669â€“39692`. Each takes 12
  out-params (quest type/mode/reward/contribution/target/x/y/range) and does nothing but
  `return -4;`. These are the unbuilt half of the **quest-giver-by-NPC-type system**: GuildHall,
  General Shop, Blacksmith, Warehouse, Watchtower NPCs were each meant to hand out quests. Only the
  signatures and the magic return code `-4` (= "no quest available", inferred) survive. Big cut
  content: a structured quest system keyed to building type.

**Heldenian war (siege event) â€” partly-decompiled, never wired:**
- `HeldenianWarStarter()` â€” `Game.cpp:55769`
- `HeldenianWarEnder()` â€” `Game.cpp:55791`
- `AutomatedHeldenianTimer()` â€” `Game.cpp:56082`
- `NotifyStartHeldenianMode()` â€” `Game.cpp:56270`

  These reference **IDA-decompiler placeholder member names** that were never renamed:
  `var_89C`, `var_8A0`, `var_88C`, `var_A38` (declared `bool var_89C, var_8A0;` at `Game.h:1160`
  and `int â€¦ var_A38, var_88C;` at `Game.h:1162`). They contain logic bugs from bad decompilation â€”
  e.g. `HeldenianWarStarter` has a `for` loop with no braces so only the first `if` is in the loop
  body (`Game.cpp:55777-55787`), and the time comparison uses `&&` where `||` is clearly intended
  (`Game.cpp:55781`). The live Heldenian path uses `GlobalStartHeldenianMode()` (called at
  `Game.cpp:30091`) and `UpdateHeldenianStatus()` instead. These four are abandoned reverse-
  engineered re-implementations. See Â§quirks.

**Other dead server methods:**
- `AddGizon(int)` â€” `Game.cpp:56324`. Grants `m_iGizonItemUpgradeLeft++` and pins exp to max-level
  table. ("Gizon" = the Gizon item-upgrade currency.) Never called â€” likely a debug/GM grant.
- `Effect_Damage_Spot_Type2(...)` â€” `Game.cpp:28636`, ~440 lines (next function starts at 29081).
  A full second copy of the AoE-damage routine; the live one is `Effect_Damage_Spot` and
  `Effect_Damage_Spot_DamageMove`. Copy-paste fork never hooked up. **Unify in remake.**
- `iGetNpcRelationship_SendEvent(int, int)` â€” `Game.cpp:35019`. Computes NPCâ†”player faction
  relationship (returns 0/2/7â€¦); duplicate of the live `iGetNpcRelationship`. Dead fork.
- `CalculateGuildEffect(int, char, short)` â€” `Game.cpp:17045`. Body is literally
  `// ### ERROR POINT! ìž„ì‹œë¡œ ë§‰ì•„ ë…¼ë‹¤.` ("temporarily blocked off") then `return;`. A guild combat
  bonus that was disabled because it crashed. **Cut content:** guild membership was meant to grant a
  combat effect.
- `SaveOccupyFlagData()` â€” `Game.cpp:42906`. Writes `GameData\OccupyFlag.txt`. Never called â†’ the
  middleland occupy-flag (territory control) persistence is dead; flags reset on restart.
- `_DeleteRandomOccupyFlag(int)` â€” `Game.cpp:42136`; `_CheckStrategicPointOccupyStatus(char)` â€”
  `Game.cpp:39921`. Both part of the occupy-flag/strategic-point territory system, uncalled.
- `_iGetSkillNumber(char*)` â€” `Game.cpp:21836`. Skill-nameâ†’index lookup, never called (skill index
  resolution happens inline elsewhere).
- `bCheckBadWord(char*)` â€” `Game.cpp:33165`. **Stub that does nothing**: walks the string with an
  empty loop body and `return false;` (`Game.cpp:33170-33177`). Server-side profanity filtering is
  off. (The *client* has a real one via `CGameMonitor`; see Â§5.)
- `SetTimeOut(int)` / `CheckTimeOut(int)` â€” `Game.cpp:47857` / `47886`. "HBest force recall code"
  (auto-recall players after a configured raid-time). Uncalled; the live force-recall path is
  `ForceRecallProcess()` + `SetForceRecallTime()`. Reads per-weekday config `m_sRaidTimeMondayâ€¦Sunday`
  (parsed at `Game.cpp:5324`), which *is* live config but consumed only by these dead functions â€”
  i.e. the raid-time settings are parsed and stored but effectively ignored. See Â§quirks (missing
  `default:` in the weekday switch leaves `forcedIn` uninitialized).
- `CreateNewPartyHandler(int)` â€” `Game.cpp:42227`. Wraps `bCreateNewParty()`; the live party path
  calls into `PartyOperation`/`JoinPartyHandler` instead. Dead party-creation entry point.

**Commented-out method definitions (inside `/* */`, never compiled):**
- `OpenApocalypseGate(int)` â€” `Game.cpp:50909` (commented). Apocalypse-event gate opener.
- `GetAngelMantleHandler`, `iAngelEquip`, `CheckAngelUnequip` â€” `Game.cpp:56778 / 56941 / 56963`
  (all commented). The **Angel pet/mantle system (protocol 3.82)** server side is commented out,
  even though the client *sends* `DEF_REQUEST_ANGEL` (`Client/Game.cpp:42980-42995`, hard-coded NPC
  name `"Gail"`) and the server's live `GetAngelHandler` (called `Game.cpp:11530`) handles it. So
  the equip/unequip lifecycle is half-implemented. **Cut content:** Angels were added but the
  mantle equip/unequip economy was disabled. `m_iAngelicStr` etc. are live additive stat fields
  (`Game.cpp:12653` and many).
- `CalculateEnduranceDecrement(...)` â€” `Game.cpp:53156` (commented, ~70 lines). Armor durability-
  loss formula including a hammer-skill (skill 14) special case (`Game.cpp:53229`). Disabled â†’
  durability decrement is handled differently or not at all on hit. Declaration also commented at
  `Game.h:336`.
- `AdminOrder_SummonGuild` â€” `Game.cpp:49881` (commented, ~85 lines); `AdminOrder_CleanMap` â€”
  `Game.cpp:50510` (commented, ~73 lines). Two GM commands removed. "SUMMONGUILD Deleted" is noted
  inline in the dead gate-server parser (`Game.cpp:43712`).
- `GlobalStartApocalypseMode` â€” `Game.cpp:56046` (commented).
- `StormBringer(int, short, short)` â€” `Game.cpp:55216`, **commented out** (`/*void CGame::StormBringer`),
  with an inline `//ArchAngel Fix` note. Yet the Changes.txt claims StormBringer was "Fixed â€¦ now
  does ranged damage" in 2.07. The spell's damage is actually applied elsewhere; this standalone
  handler is dead.

**Commented-out declarations in `Game.h` (features removed at the header):**
`Game.h:323` `_bDecodeNpcItemConfigFileContents`; `Game.h:326` `UpdateHeldenianStatus` (decl
commented though the def is live â€” mismatch); `Game.h:422-423` `bReadTeleportConfigFile` /
`RequestTeleportD2Handler`; `Game.h:434` `bCheckClientInvisibility`; `Game.h:674`
`ApplyCombatKilledPenalty`; `Game.h:762` `bCreateNewNpc`; `Game.h:891`
`m_pTeleportConfigList[DEF_MAXTELEPORTTYPE]`.

### client CGame methods never called (verified)

- `bReadIp()` â€” `Client/Game.cpp:14298`. Hard-codes `m_cLogServerAddr = DEF_SERVER_IP`
  (`"127.0.0.1"`, `GlobalDef.h:24`), `m_iLogServerPort = DEF_SERVER_PORT` (2848),
  `m_iGameServerPort = DEF_GSERVER_PORT` (9900). **Never called** because of a **casing bug**: the
  live call site at `Game.cpp:630` invokes `bReadIP()` (capital P) â€” a *different* identifier â€” and
  that call is itself dead-gated under `#else` of `#ifdef DEF_USE_LOGIN` (which is defined, so the
  `#else` branch is dropped). So the default-IP fallback path is doubly dead; the client always
  reads `contents\login.cfg` via `bReadLoginConfigFile`. See Â§quirks.
- `DlgBoxClick_FeedBackCard(short, short)` â€” `Client/Game.cpp:20815`, empty body `{}`.
- `DrawDialogBox_FeedBackCard(short, short)` â€” `Client/Game.cpp:32645`, empty body `{}`.
  These two are the only survivors of a **"feedback card" dialog** that was ripped out â€” confirmed
  by `Game.h:993` `//int m_iFeedBackCardIndex; // removed by Snoopy`. The empty stubs and the
  `CWebEventSink` COM class (Â§1) together suggest an in-client web feedback/news panel was cut.
- `NotifyMsg_BanGuildMan(char*)` â€” `Client/Game.cpp:5374`. Fully implemented guild-ban notify
  parser (rebuilds `m_cLocation`/citizen flags), but never dispatched from `NotifyMsgHandler`.
  Note the server *does* send the colliding `DEF_COMMONTYPE_BANGUILD` (0x0A26) message
  (`HGServer/Game.cpp:34064`), but the client routes guild-ban through `DEF_NOTIFY_â€¦BANGUILDMAN`
  paths instead, leaving this parser orphaned. See Â§quirks for the 0x0A25/0x0A26 collision.
- `_DrawBlackRect(int)` â€” `Client/Game.cpp:20917`. Draws a shrinking black border frame using cursor
  sprite frame 12 around the 640Ã—480 view (hard-coded `464`, `624` = 480-16, 640-16). A
  screen-transition/letterbox effect, never called. **Modern mapping:** SDL3 render target + a
  shader/alpha fade.
- `GetShardDesc(DWORD)` / `GetFragmentDesc(DWORD)` â€” `Client/Game.cpp:44123 / 44152`. Map
  enchant-shard/fragment type constants to short label strings ("crit","pd","right",â€¦ and
  "pr","hr","dr",â€¦). Never called â€” the enchant UI labels items some other way. Useful as a
  **decoded enumâ†’label table** for the remake's enchanting system (see the SHARD_*/FRAGMENT_*
  constants used here).

### commented-out code blocks worth noting

- **Client `DrawObject_OnMagic` frame-remap table** â€” `Client/Game.cpp:9548-9578` (commented). A
  `switch(_tmp_cFrame)` collapsing animation frames 15â€“23 down to 14/15. Disabled magic-cast
  animation frame remapping; explains why some cast frames may look off.
- **Client char-select stat parsing** â€” `Client/Game.cpp:13764-13799`, `13886-13921` (commented).
  The char-list packet parser has the per-character `m_sStr/m_sVit/m_sDex/m_sInt/m_sMag/m_sChr`
  reads commented out (only `m_iApprColor` etc. still read, `Game.cpp:13800`). So `CCharInfo`'s stat
  fields (`CharInfo.h:21`) are **written nowhere and read nowhere** on the char-select screen â€” the
  server stopped sending per-char stats in the char list, and the client stopped parsing them, but
  the struct fields remain. Dead struct members.
- **Server x86 disassembly pasted as comments** â€” `HGServer/Game.cpp:1425-1437` (OllyDbg/IDA
  `.text:00406037 mov [ebp+var_C1C],0 â€¦`) inside `ClientMotionHandler`, and the Sprite/character-
  color routine disassembly at `Client/Game.cpp:43026-43067` and `43069-43276` (208 lines of
  `00401100 SUB ESP,1C0 â€¦ ; colore le personage`). These are **reverse-engineering work notes** left
  in the source â€” the team was decompiling the original 3.5x binary and pasting asm to guide
  re-implementation. Pure noise for the remake; but they document that the colorization routine and
  the motion handler were RE'd, not ported from original C++.

---

## 3. dead networking subsystems (separate-process architecture, compiled out)

The original Helbreath ran **multiple cooperating servers** (Login/DB server, Gate server, Log
server, optional Monitor). This fork **collapsed everything into one `HGServer` process** with an
*integrated* `LoginServer` class talking over a loopback `XSocket` (`_lsock`, wired
`Game.cpp:843-845` to `m_cGameServerAddr:m_iLogServerPort`; the global `g_login` is the in-proc
login server, `Wmain.cpp:50`). The original multi-process plumbing is therefore **all dead**:

- **Main log-server socket** `m_pMainLogSock` â€” declaration commented (`Game.h:879`), all init/teardown
  commented (`Game.cpp:157, 515, 622, 827-829`). `OnMainLogSocketEvent` is an entirely commented body
  (`Game.cpp:4146-4182`). The live `bSendMsgToLS` (`Game.cpp:4198`) now writes log lines to local
  files instead of a socket; its first ~25 lines are a commented sub-log-socket round-robin
  (`m_pSubLogSock[DEF_MAXSUBLOGSOCK]`, `DEF_MAXSUBLOGSOCK`=10, `Game.h:110/962`), and ~half the
  function body is commented `case MSGID_GAMEMASTERLOG / MSGID_GAMEITEMLOG / â€¦` socket-send blocks.
- **Gate-server socket** `m_pGateSock` â€” declaration commented (`Game.h:879`), init commented
  (`Game.cpp:835-837`), `OnGateSocketEvent`/`GateSocketMsgHandler` bodies fully commented
  (`Game.cpp:17256-17312`). The **gate stock-message buffer** is dead in a telling way:
  `bStockMsgToGateServer` (`Game.cpp:43649`) â€” called from ~30 live-looking sites â€” has its **entire
  body commented out** and just `return true;`. Likewise `SendStockMsgToGateServer` (`Game.cpp:43668`)
  and `ServerStockMsgHandler` (`Game.cpp:43697`, the 488-line one). So dozens of
  `bStockMsgToGateServer(...)` calls across the file are **no-ops** â€” the buffer `m_cGateServerStockMsg`
  (`Game.h:1001`) is written to nowhere. Many of those calls are themselves inside `/* */`
  (e.g. `Game.cpp:2739, 11212, 16257, 31830, 44462`) â€” partial gate-event broadcasting that was the
  mechanism for cross-server guild/crusade/apocalypse announcements. **Cut content:** multi-server
  world events.
- **`GSM_*` gate-server message opcodes** (server NetMessages.h only): `GSM_BEGINAPOCALYPSE 0x13`,
  `GSM_ENDAPOCALYPSE 0x14`, `GSM_REQUEST_SUMMONGUILD 0x15`, `GSM_REQUEST_SUMMONALL 0x16`,
  `GSM_ENDHELDENIAN 0x17`, `GSM_UPDATECONFIGS 0x18`, `GSM_STARTHELDENIAN 0x19`. All only appear in
  commented send-code (`Game.cpp:55438, 55823, â€¦`). Dead inter-server event protocol.
- **Server DebugDialog** (`DebugDialog.cpp`, `class CDebugWindow`): a worker-thread modal dialog +
  `PacketData.txt` packet logger. The global `DbgWnd` is declared (`Game.cpp:8`) but **every** call
  is commented â€” `//DbgWnd->Startup()` (`Game.cpp:293`), `//DbgWnd->AddEventMsg(...)` throughout
  `MsgProcess` (`Game.cpp:11435-â€¦`). 80 commented `DbgWnd` references total, 0 live. Even though
  `DebugDialog.cpp` *is* compiled (`HGserver.vcxproj`), it is never activated. Debug leftover.
  **Modern mapping:** structured logging (spdlog-style) behind a `DebugAgent` build config per
  decisions.md, not a Win32 dialog + thread.
- **A large family of `MSGID_*` constants is defined but never used in live code** (verified: no
  uncommented reference in `HGServer/Game.cpp`, `LoginServer.cpp`, or `Client/Game.cpp`). These are
  the wire opcodes of the dead Login/DB/Gate/World servers. Notable ones:
  `MSGID_REGISTER_WORLDSERVER`, `MSGID_REGISTER_WORLDSERVERSOCKET`,
  `MSGID_REGISTER_WORLDSERVER_GAMESERVER`, `MSGID_WORLDSERVERACTIVATED`,
  `MSGID_REQUEST_REGISTERDBSERVER`/`MSGID_RESPONSE_REGISTERDBSERVER`,
  `MSGID_RESPONSE_REGISTERGAMESERVER`, `MSGID_GAMESERVERALIVE`/`MSGID_GAMESERVERDOWN`/
  `MSGID_GAMESERVERSHUTDOWNED`, `MSGID_MONITORALIVE`, `MSGID_TOTALGAMESERVERCLIENTS`,
  `MSGID_REQUEST_EXEC_1DOTBAT`/`MSGID_REQUEST_EXEC_2DOTBAT` (remote "run a .bat" admin commands!),
  `MSGID_REQUEST_BLOCKACCOUNT`, `MSGID_REQUEST_FORCEDISCONECTACCOUNT`,
  `MSGID_REQUEST_CHECKACCOUNTPASSWORD`, `MSGID_ANNOUNCEACCOUNT`, `MSGID_IPINFOCHANGE`,
  `MSGID_REQUEST_IPTIME`/`MSGID_RESPONSE_IPTIME` (per-IP time-billing â€” the Korean PC-bang hourly
  model), `MSGID_*OCCUPYFLAG*` (occupy-flag persistence to DB server),
  `MSGID_NPCITEMCONFIGCONTENTS`/`MSGID_NPCCONFIGURATIONCONTENTS`/`MSGID_QUESTCONFIGURATIONCONTENTS`/
  `MSGID_SKILLCONFIGURATIONCONTENTS`/`MSGID_PORTIONCONFIGURATIONCONTENTS`/
  `MSGID_BUILDITEMCONFIGURATIONCONTENTS`/`MSGID_DUPITEMIDFILECONTENTS`/
  `MSGID_NOTICEMENTFILECONTENTS` (config-push-from-DB-server â€” this fork reads cfg files locally
  instead), `MSGID_METEORSTRIKE`, `MSGID_COLLECTEDMANA`. **Modern mapping:** the remake's
  `loginserver` is deliberately a separate process again (per decisions.md), so a *subset* of these
  (account login, char list/create/delete, password) should be revived as real `shared/net`
  messages; the rest (world-server registration, IP-time billing, remote-bat) are obsolete and
  should be dropped or redesigned.

---

## 4. version-gated / `#ifdef`-gated code

### server preprocessor gates

- **`DEF_TESTSERVER`** â€” defined-then-commented at `Game.h:202` (`//#define DEF_TESTSERVER`). Gates:
  - `Game.cpp:948-952` (commented anyway) a "TEST SERVER MODE" banner in `DisplayInfo`.
  - `Game.cpp:25749-25751`: `iValue = iValue *100;` â€” a **100Ã— skill-gain multiplier** for test
    servers, inside the skill-up routine. Changes.txt 2.07 confirms: "Enabled 'Test Server' so â€¦
    skills will be raised faster". Off in shipping builds.
- **`DEF_TAIWANLOG`** â€” never defined (`grep` finds no `#define`). Gates Taiwanese-region item/spell
  logging at `Game.cpp:19539-19552`, `19858-19860`, `40722-40725`. Dead region-specific telemetry.
- **`DEF_LOCALNPCNAME`** â€” never defined. `Game.cpp:16026-16030`: when defined, NPC attacker names
  would be sent as `"NPCNPCNPC@%d"` (type id) instead of the real localized name â€” a comment marks
  it `v2.14 NPC ì´ë¦„ ì¤‘ë°œí™”ë¥¼ ìœ„í•œ ê²ƒ` ("for NPC-name de-duplication/localization"). Dead i18n switch.
- **`NO_MSGSPEEDCHECK`** â€” *defined* (`Game.h:204`) but **referenced nowhere** (`grep` 0 hits in any
  `.cpp`). A speed-hack/flood check was meant to be `#ifndef NO_MSGSPEEDCHECK`-gated; the guard
  define survived but the guarded code was deleted. So packet-rate anti-cheat is gone. **Modern
  mapping:** decisions.md already calls for rate limiting in `shared/net`.

### client preprocessor gates (`GlobalDef.h:33-37`)

```
//#define DEF_USING_WIN_IME    // line 33 â€” OFF: Win IME for unicode/Korean input
#define DEF_MAKE_ACCOUNT       // line 34 â€” ON:  in-client account creation
//#define DEF_SELECTSERVER     // line 35 â€” OFF: multi-world server-select screen
#define DEF_USE_LOGIN          // line 36 â€” ON:  read login.cfg for server IP
#define DEF_COMMA_GOLD         // line 37 â€” ON:  thousands separators on gold (1,200,000)
```

- **`DEF_USING_WIN_IME` (OFF):** all Korean/IME input handling is compiled out â€” `Game.h:58`,
  `Wmain.cpp:171/210` (Riched20.dll load), and ~6 sites in `Game.cpp` (17964, 18075, 18101, 18114,
  18133, 18155, 25357, 934). The shipping client is **English-only**, no IME composition. Note the
  fork's English strings even include profanity (`LAN_ENG.H:4` "Fuck! the fucking thing fucked upâ€¦"
  for `UPDATE_SCREEN_ON_CONNECTING4`). **Modern mapping:** SDL3 `SDL_StartTextInput`/`SDL_TEXTINPUT`
  gives proper IME for free; decisions.md `lang.json` handles locales.
- **`DEF_SELECTSERVER` (OFF):** the multi-world-server selection screen is disabled. When off,
  `ChangeGameMode(DEF_GAMEMODE_ONSELECTSERVER)` is rewritten to `â€¦ONLOGIN`/`â€¦ONMAINMENU`
  (`Game.cpp:14289-14299`, `24731-24735`, `24796-24800`). `UpdateScreen_OnSelectServer()`
  (`Game.cpp:24813`) and the `MSG_WORLDNAME2 "APOCALYPSE Server"` / `MSG_WORLDNAME3 "3rd Server"`
  strings (`LAN_ENG.H:19-20`) are dead. The client hard-codes a single world `"WS1"` /
  `NAME_WORLDNAME1` ("ABADDON Server"). **Cut content:** the fork advertised three worlds (ABADDON /
  APOCALYPSE / 3rd) but only ships one.
- **`DEF_MAKE_ACCOUNT` (ON):** account-creation/agreement screens. `Game.h:525`, `Game.cpp:851-934`
  (the `UpdateScreen_OnAgreement`/`OnCreateNewAccount` switch â€” note `OnAgreement` body is commented
  `//unused by HBx server..` at `Game.cpp:856`), and PAK-load fixups (`Game.cpp:3290, 3320, 3417,
  3423` â€” the latter `// CLEROTH - ACC - Snoopy: fixed to use without special pak`), and
  `Game.cpp:24065-24646` (a 581-line region). Live, but the agreement sub-screen inside it is dead.
- **`DEF_COMMA_GOLD` (ON):** gold thousands-separator display, `Game.cpp:19486`. Live cosmetic.

### `_DEBUG` vs release divergences (behavioral, not just asserts)

These change shipping behavior and matter for fidelity:
- **Logout countdown timer:** `_DEBUG` lets you log out almost instantly (count 1), release forces
  an ~11-second wait. `Wmain.cpp:66-71` and `Game.cpp:29091-29095` (`m_cLogOutCount = 1` vs `11`).
  The release 11-tick countdown is the **anti-combat-logging** delay. Keep in remake (server-side).
- **"Test Server" label:** `_DEBUG` paints `"Test Server"` over the world-name on the char-select /
  server screens (`Game.cpp:25841`, `36741`); release shows the real world name.
- **Status hex overlay:** `_DEBUG` prints `Status: 0x%.8X` over players (`Game.cpp:29143`, `29323`)
  and a tile/mouse coordinate readout `M(x,y) T(tx,ty)` (`Game.cpp:30830`, formula
  `(m_sViewPointX+msX)/32`). Debug HUD. **Modern mapping:** the `DebugAgent` build config.
- **Single-instance mutex** `"0543kjg3j31%"` only in release (`Wmain.cpp:192-209`).
- **`bCheckImportantFile`** only checks `CONTENTS\badword.txt` existence in release
  (`Game.cpp:8204`); the `TREES1.PAK` size check (anti-tamper) is commented with the note
  `// inutile ca peut se modifierâ€¦` (French: "useless, can be modified without changing size").
- Debug `AddEventList("Teleport ???")` / `"charged teleport ?"` toasts at `Game.cpp:37871, 37905,
  42722` â€” developer breadcrumbs in the teleport-list parsers.

---

## 5. duplication patterns the remake should unify

The two projects share concepts via **copy-pasted twin files**, not a shared library. This is the
single biggest "unify in `shared/`" signal (decisions.md hard-rule #2). Measured divergence between
`Client/X` and `HGServer/X` (differing lines, whitespace-naive `diff`):

| twin file | differing lines | notes |
|---|---|---|
| `NetMessages.h` | 529 | wire protocol â€” see Â§quirks for value collisions & ordering skew |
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

**Modern mapping:** every row collapses into one definition in `shared/` â€” `shared/net`
(NetMessages, XSocket, Msg framing), `shared/game` (Item, Magic, Skill, BuildItem, Tile, ActionID,
DynamicObjectID, MobCounter), `shared/util` (Misc, StrTok). The protocol constants in particular
**must** be single-sourced; today they drift (see Â§quirks). Use C++20 `enum class` + `std::format`
instead of `#define` opcode soup and `wsprintf`.

**Intra-file copy-paste forks** to unify while porting:
- Server: `Effect_Damage_Spot` vs the dead `Effect_Damage_Spot_Type2` vs `Effect_Damage_Spot_DamageMove`
  â€” one parameterized AoE-damage function.
- Server: `iGetNpcRelationship` vs dead `iGetNpcRelationship_SendEvent` â€” one relationship function.
- Client: `ResponseTeleportList` (`Game.cpp:37868`) vs `ResponseHeldenianTeleportList`
  (`Game.cpp:42719`) â€” **near-identical** teleport-list packet parsers (both begin with the same
  `#ifdef _DEBUG AddEventList("Teleport ???")` + `m_iTeleportMapCount = *ip` loop). One parser
  parameterized by list type.
- The two char-select stat-parse blocks (`Game.cpp:13764`, `13886`) are the same dead code pasted
  twice.

**Bad-word / profanity filtering exists in three forms, two dead:** client `CGameMonitor`
(`GameMonitor.cpp`, real, loads XOR-decrypted `badword.tmp`, key 35) and client `CCurse`
(`Curse.cpp`, real, loads `Curse.tmp`) are both live on the client; the server `bCheckBadWord`
(`Game.cpp:33165`) is a do-nothing stub. Client-side-only filtering is trivially bypassed. **Modern
mapping:** one server-authoritative filter in `shared/game`.

---

## 6. dead data structures / constants that hint at cut content

- **`CQuest` (`Quest.h`) + quest-type enum** â€” the enum is fully defined even though most consuming
  code is dead (Â§2). Korean comments translated:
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
  `CQuest` also carries reward arrays `m_iRewardType[4]/m_iRewardAmount[4]` with the comment
  "3 of 4 are selectable; index 0 is fixed", contribution caps, time limits, and an
  `m_iAssignType` (`-1` any, `1` only during Crusade). This is a **substantial designed quest
  system** that the `_iTalkToNpcResult_*` stubs (Â§2) were supposed to drive. Strong remake content.
- **`CTeleport` (`Teleport.h`)** â€” full teleport-NPC config (npc name, source/target map, dest x/y,
  gold cost, level range, side restriction "both/elvine/aresden", civilian/neutral/criminal flags).
  Backed by the *commented* `m_pTeleportConfigList[DEF_MAXTELEPORTTYPE]` and dead
  `bReadTeleportConfigFile`. The live teleport path is map-`.txt`-driven instead, so this
  config-file-driven teleport-NPC system is cut â€” but the struct documents the intended feature set
  (paid teleport NPCs with faction/alignment gating).
- **`CEnchanting` (`Enchanting.h`)** â€” `cName[21]`, `cDesc[11]`, `iCount`, `dwType`, `dwValue`.
  This one **is live** (`Game.cpp:57183` etc., the shard/fragment enchant system). The client's dead
  `GetShardDesc`/`GetFragmentDesc` (Â§2) are its label tables. Keep.
- **`CStructure`** (empty, Â§1) â€” the missing backing class for `DEF_QUESTTYPE_BUILDSTRUCTURE`.
- **Server-only `DEF_NOTIFY_*` the client never parses an explicit case for** but the client *does*
  handle the Heldenian/quest ones (`Client/Game.cpp:26280` QUESTCOUNTER, `26345` HELDENIANSTART,
  `26458` SPAWNEVENT) â€” these were added in lockstep by Snoopy. However note the documented
  **"missing messages" comment** at `HGServer/NetMessages.h:1-2`: `0x0BE5, 0x0BE6, 0x0BE7, 0x0BE8,
  0x0BEA`. Client defines them with guessed semantics: `DEF_NOTIFY_0BE5 0x0BE5 // Abbadon's related,
  thunder?` (`Client/NetMessages.h:286`) and `DEF_NOTIFY_0BE8 0x0BE8 // recalled by force as
  Heldenian begins` (`:290`). These are **reverse-engineered-but-not-understood opcodes** â€” the
  remake should treat them as open questions, not implement them blindly.
- **`m_cVar` (`Client.h:48`)** â€” a generic `char` scratch field on the server's `CClient`, repurposed
  as a crusade-side flag (`Game.cpp:2202/2217/2227`). Poorly named survivor; not dead but a code
  smell. Rename to a typed crusade-duty enum in the remake.
- **`m_sStr/m_sVit/â€¦` in client `CCharInfo` (`CharInfo.h:21-26`)** â€” written/read nowhere (Â§2).
  Dead struct fields.

---

## quirks and bugs

1. **`bReadIP()` vs `bReadIp()` casing mismatch (dead fallback path).**
   `Client/Game.cpp:630` calls `bReadIP()` (capital P) but the only definition is `bReadIp()`
   (`Game.cpp:14298`, decl `Game.h:651`). They are different identifiers; the call compiles only
   because it's in the `#else` of `#ifdef DEF_USE_LOGIN` (which is defined â†’ branch dropped). Net
   effect: the hard-coded-IP fallback (`127.0.0.1`/2848/9900) is doubly unreachable, and if anyone
   ever turned off `DEF_USE_LOGIN` the client wouldn't link. Latent build bug + dead code.
   *Location:* `reference/original/Client/Game.cpp:630` and `:14298`.

2. **0x0A25 opcode collision in the wire protocol.** In both headers `DEF_COMMONTYPE_CLEARGUILDNAME`
   (client `:80`) / and `DEF_COMMONTYPE_REQ_GETOCCUPYFIGHTZONETICKET` are **both 0x0A25**
   (`Client/NetMessages.h:80,84`; `HGServer/NetMessages.h:94`). The client only ever *sends*
   GETOCCUPYFIGHTZONETICKET (`Game.cpp:34286`) and the server only handles that case
   (`Game.cpp:12263`), so CLEARGUILDNAME(0x0A25) is effectively unreachable â€” but it's a live
   foot-gun: any code sending CLEARGUILDNAME would trigger the occupy-ticket handler.
   *Location:* `reference/original/Client/NetMessages.h:80` & `:84`.

3. **`MSGID_GAMEITEMLOG` and `MSGID_GAMECRUSADELOG` are the same value `0x210A914F`.**
   `HGServer/NetMessages.h:520` & `:527`. Item logging and crusade logging share an opcode; whichever
   `case` comes first in any dispatch wins. Both flow through `bSendMsgToLS` to file logs so it's
   currently harmless, but it's a real id clash to resolve before reviving log routing.
   *Location:* `reference/original/HGServer/NetMessages.h:520,527`.

4. **`HeldenianWarStarter` braceless loop + wrong operator (decompilation bugs).**
   `HGServer/Game.cpp:55777` â€” `for (i = 0; i < DEF_MAXSCHEDULE; i++)` has **no braces**, so only the
   immediately-following `if (m_bIsApocalypseMode) return;` is the loop body; the rest runs once. And
   `:55781` ANDs three time-equality checks (`day != â€¦ && hour != â€¦ && minute != â€¦`) where the start
   condition clearly needs OR/equality logic. Combined with the IDA `var_89C/var_8A0` names, this is
   a broken reverse-engineered function â€” which is precisely why it's never called. Don't port;
   re-derive from `GlobalStartHeldenianMode` (the live path).
   *Location:* `reference/original/HGServer/Game.cpp:55769-55790`.

5. **Uninitialized `forcedIn` on a missing `default:` in the raid-time switches.**
   In both `SetTimeOut` (`Game.cpp:47857`) and `CheckTimeOut` (`Game.cpp:47886`), `int forcedIn;` is
   assigned only in `case 0..6` of `switch(SysTime.wDayOfWeek)` with **no `default:`**. `wDayOfWeek`
   is 0â€“6 so it's covered in practice, but `forcedIn` is read uninitialized if the value were ever
   out of range, and the functions are dead anyway. Symptom of the abandoned auto-recall feature.
   *Location:* `reference/original/HGServer/Game.cpp:47871-47882`.

6. **`bCheckBadWord` server profanity filter is a no-op.** `HGServer/Game.cpp:33165` loops over the
   string doing nothing and returns `false`. Profanity/exploit-name filtering is therefore
   client-only (`CGameMonitor`/`CCurse`), trivially bypassed by a custom client. Security/abuse gap.
   *Location:* `reference/original/HGServer/Game.cpp:33165`.

7. **`GayDave` watermark builder writes 60 bytes past a per-char pointer walk.** `DisplayInfo` calls
   `GayDave(cDave, "Bobobob")` (`Game.cpp:954`) which copies a long credit string one byte at a time,
   then on the last write does `memcpy(wdap, "       ********** TEST SERVER MODE **********  â€¦", 60)`
   (`Game.cpp:1055`) into a `char[350]` after ~90 single-byte advances â€” fine for size, but the
   final string is 60 bytes copied from a literal that may be shorter, reading/writing fixed 60.
   It's a juvenile, fragile credit watermark ("Server by Locobans â€¦ www.hb-zion.com â€¦ TEST SERVER
   MODE"); decoded full string in Â§nothing â€” see `Game.cpp:973-1056`. Cosmetic/credits cruft; drop.
   *Location:* `reference/original/HGServer/Game.cpp:973-1056`.

8. **`CNpc::m_vNpcItem.size()` / `.at()` are syntactically illegal "functions" left in source.**
   `reference/original/HGServer/Npc.cpp:65-89` defines `void CNpc::m_vNpcItem.size()` and
   `void CNpc::m_vNpcItem.at(int)` â€” these are raw IDA decompiler output (a `std::vector` member's
   methods misrendered as free functions, with `pTempNpcItem->8` and `>> 5` artifacts). They are
   **inside a `/* */` block** (opened `:63`) so they don't break the build, but they document that
   NPC loot was a `std::vector<CNpcItem>` in the original binary that this fork reimplemented as the
   `m_pTempNpcItem[1000]` array. Pure RE residue.
   *Location:* `reference/original/HGServer/Npc.cpp:63-90`.

9. **`CMap::iAnalyze` is an empty shell behind a real signature.** `Map.cpp:678` â€” `switch(cType){
   case 1: /* find â€¦ */ break; }` then `return 0;` with the only meaningful work commented to a bare
   `break`. The Korean comment says it should "analyze the current war situation and return an
   appropriate position." Never called; an AI/strategic-placement helper that was stubbed and
   forgotten. `ClearSectorInfo` (`Map.cpp:724`) is a complete function that's also never called â€”
   the sector-activity heatmap (`m_stSectorInfo`) is maintained by `ClearTempSectorInfo` instead.
   *Location:* `reference/original/HGServer/Map.cpp:678` & `:724`.

10. **Disassembly and reverse-engineering notes shipped in source.** x86 asm pasted as comments in
    `HGServer/Game.cpp:1425-1437` (motion handler) and `Client/Game.cpp:43026-43276` (208 lines of
    the character-colorize routine, French comment `; colore le personage`). Indicates these systems
    were reconstructed from the 3.5x binary, not ported from clean source â€” so their behavior should
    be treated as *approximations* of the original, a fidelity caveat for the remake.
    *Location:* `reference/original/Client/Game.cpp:43069-43276`.

11. **`NO_MSGSPEEDCHECK` guard defined, guarded code gone.** `Game.h:204` defines it; nothing is
    `#ifndef`'d on it. The packet-flood/speed-hack check was deleted but the toggle left behind, so
    the server has **no message-rate anti-cheat**. (decisions.md already mandates rate limiting.)
    *Location:* `reference/original/HGServer/Game.h:204`.

12. **Remote-`.bat`-execution opcodes in the protocol.** `MSGID_REQUEST_EXEC_1DOTBAT` /
    `MSGID_REQUEST_EXEC_2DOTBAT` (server NetMessages.h) were a control-server feature to run
    `1.bat`/`2.bat` on the game server. Dead here (no handler), but a glaring RCE-by-design relic â€”
    must never be revived. *Location:* `reference/original/HGServer/NetMessages.h` (EXEC_*DOTBAT defines).

13. **`bStockMsgToGateServer(...)` calls look live but are no-ops.** ~30 call sites compile and run
    but the function body is fully commented (`Game.cpp:43649`, returns `true`). Reading the call
    sites suggests guild/crusade/apocalypse cross-server broadcasts happen; they silently don't.
    Anyone porting must not assume these events propagate. *Location:* `reference/original/HGServer/Game.cpp:43649`.

14. **`bCheckImportantFile` PAK size anti-tamper disabled with a French shrug.** `Client/Game.cpp:8214`
    comment `// inutile ca peut se modifier sans changer la taille!` â€” the team disabled the
    `TREES1.PAK` size check because it was bypassable. The remaining "important file" check only
    tests that `badword.txt` exists, and only in release. Effectively no client integrity check.
    *Location:* `reference/original/Client/Game.cpp:8201-8221`.

15. **`search.dll` Caesar-cipher loader / anti-debug.** `Wmain.cpp:154-184`: the client decrypts the
    string `"rd`qbg-ckk"` by `+1` per char â†’ `search.dll`, `LoadLibrary`s it, and calls exported
    `__FindHackingDll__("CRCCHECK")`; if it returns â‰ 1 the client silently exits. Also a `wisetop`
    command-line backdoor disables the `G_pCalcSocket` heartbeat (`Game.cpp:4175`). This is a dead-on-
    arrival anti-cheat for the remake (no `search.dll` ships in our tree) but documents that the
    original had an external CRC/anti-debug DLL and a periodic "calc socket" liveness ping
    (`Game.cpp:4173-4187`, every 5s). *Location:* `reference/original/Client/Wmain.cpp:154-184`,
    `reference/original/Client/Game.cpp:4173`.

## open questions

- **Exact semantics of the RE'd notify opcodes 0x0BE5 and 0x0BE8.** The source itself flags them as
  guesses (`Client/NetMessages.h:286` "Abbadon's related, thunder?", `:290` "recalled by force as
  Heldenian begins"). I could not confirm payload layout because neither side has a live
  sender/parser. Needs packet capture against a real 3.82 server or the 3.82 client binary.
- **Whether the dead banking pair (`bPlayerItemToBank`/`bBankItemToPlayer`) matches the live bank
  path byte-for-byte.** I located both as uncalled but did not diff their slot semantics against the
  live `MSGID`-driven bank handlers; the remake should reconcile before choosing one.
- **Which `MSGID_*` from the dead multi-server set the remake's separate `loginserver` actually
  needs.** I enumerated 65+ unused opcodes but classifying each as "revive vs drop" requires the
  login/account flow design that isn't settled in decisions.md (account login, char CRUD, password,
  and possibly IP-time billing are candidates).
- **Whether `CalculateGuildEffect` (disabled with "ERROR POINT") corresponds to a known guild combat
  bonus in live Helbreath, and what the formula was.** The body is gone; only the crash note remains.
- **The `Cint.lib` contents.** `class CInt` is declared (`Cint.h`) and the lib is linked, but I can't
  inspect the compiled obfuscation logic from source; its `Get/Set/operator=` are in the binary lib.
  Confirm it's truly inert before dropping the link dependency.
- **Full inventory of `_DEBUG`-only behavioral divergences.** I captured the load-bearing ones
  (logout countdown, test-server label, status overlay, mutex, file checks) but there are ~12 `_DEBUG`
  sites in the client; a couple are trivial toasts I did not individually verify as inert.
- **Whether any of the commented `AdminOrder_*` (SummonGuild, CleanMap) survive in a different live
  form.** They're commented at their definitions; I did not exhaustively prove no equivalent GM
  command exists under another name.
