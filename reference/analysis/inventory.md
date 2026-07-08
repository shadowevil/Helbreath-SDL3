# Helbreath 1999 Original Source Inventory

Survey of `C:\Users\ShadowEvil\source\repos4\Helbreath\original\` (read-only reference tree).
Per the root `reference/original/README.md`: Client 3.82 (800x600, Win10/11 compat fixes), HGServer 2.24b,
HB Server Files 3.51 (2.25a) configs/maps. Community-modified lineage ("Snoopy", "4LifeX" comments).

## 1. Directory Topology

```
reference/original/
â”œâ”€â”€ Client/            Game client (VC6 .dsp/.dsw upgraded to .vcxproj) â€” Win32 + DirectX (DirectDraw/DirectInput/DirectSound)
â”‚   â”œâ”€â”€ CxImage/       Bundled CxImage image library (BMP/GIF/JPG/PNG/PCX/TGA/TIFF codecs, own .vcxproj)
â”‚   â”œâ”€â”€ jpeg/          Bundled IJG libjpeg (C sources jc*/jd*, own .vcxproj)
â”‚   â””â”€â”€ Game/Release/  Build output only (Game.iobj, logs) â€” no sources
â”œâ”€â”€ HGServer/          Game server "HG" (single project; integrated login server, no separate LoginServer/Gate project)
â”œâ”€â”€ Helbreath/         CLIENT runtime data tree (what sits next to Game.exe)
â”‚   â”œâ”€â”€ CONTENTS/      70 text/cfg files: item/magic/skill cfg, NPC dialog "contents*.txt", LOGIN.CFG
â”‚   â”œâ”€â”€ FONTS/         7 bitmap fonts (.FNT) â€” English + Korean (Hangul)
â”‚   â”œâ”€â”€ MAPDATA/       79 client map files (.amd)
â”‚   â”œâ”€â”€ MUSIC/         11 .wav music tracks (per-zone BGM)
â”‚   â”œâ”€â”€ SOUNDS/        227 .WAV sound effects (C*/E*/M* naming = character/effect/monster)
â”‚   â”œâ”€â”€ SPRITES/       319 .pak sprite archives (custom PAK format)
â”‚   â””â”€â”€ search.dll     Runtime helper DLL
â”œâ”€â”€ Files/             SERVER runtime data tree (what sits next to HGserver.exe)
â”‚   â”œâ”€â”€ GameConfigs/   18 server cfg files (Item/NPC/Magic/Skill/Quest/Schedule/Admin/etc.)
â”‚   â”œâ”€â”€ MAPDATA/       158 files: server .amd maps + paired .txt spawn/teleport/event configs
â”‚   â”œâ”€â”€ GServer.cfg    Server network config (game/log/gate server addresses, ports)
â”‚   â”œâ”€â”€ GMaps.cfg      List of maps this HG instance hosts
â”‚   â””â”€â”€ HGserver.exe   Prebuilt server binary
â”œâ”€â”€ CONTENTS/          Single LOGIN.CFG (client login server address override)
â”œâ”€â”€ SPRITES/           2 extra .pak files (GameDialog2.pak, PartySprite.pak)
â”œâ”€â”€ Tools/             Community tool archives (.rar/.zip â€” AnMap map editor, Pak Builder, HB CharEdit, calculatorsâ€¦)
â””â”€â”€ README.md          Version notes, feature list, to-dos
```

There is **no separate LoginServer or GateServer project**. This HGServer 2.24b has the login
server compiled in (`reference/original/HGServer/LoginServer.cpp`, class `LoginServer`: account login,
character list/create/delete, password change, file-based account storage) and only *connects
out* to an optional gate/log server (`OnGateSocketEvent`, `bSendMsgToLS` in `Game.cpp`;
addresses in `Files/GServer.cfg`).

## 2. Client Sources (`reference/original/Client/`) â€” ~62k lines

Entry point: `Wmain.cpp` (`WinMain` line 151, `WndProc` line 54) creates the single global
`CGame` and pumps Windows messages into it.

| File | Lines | Role |
|---|---|---|
| `Game.cpp` / `Game.h` | 44,483 / 1,132 | God class `CGame` â€” everything (see section 4) |
| `MapData.cpp` / `.h` | 3,914 / 83 | Client map tile data, .amd loading, per-tile sprite tables |
| `Sprite.cpp` / `.h` | 3,153 / 105 | `CSprite` â€” PAK sprite loading + DirectDraw blitting (alpha, transparency) |
| `DXC_ddraw.cpp` / `.h` | 913 / 85 | DirectDraw wrapper (surfaces, flipping, fades) |
| `DXC_dinput.cpp` / `.h` | 93 / 31 | DirectInput (mouse) wrapper |
| `DXC_dsound.cpp` / `.h` | 19 / 20 | DirectSound wrapper stub |
| `SoundBuffer.cpp` / `.h` | 290 / 43 | Wave file â†’ DirectSound buffer management |
| `YWSound.cpp` / `.h` | 74 / 23 | Sound playback helper |
| `XSocket.cpp` / `.h` | 579 / 110 | WinSock async socket class with framing/buffering (shared design with server) |
| `NetMessages.h` | 554 | All `MSGID_*` / `DEF_*` packet IDs and notify-msg types |
| `Wmain.cpp` / `Winmain.h` | 371 / 15 | WinMain, window proc, message loop |
| `Misc.cpp` / `.h` | 404 / 42 | `CMisc` utilities (rects, dirs, string helpers) |
| `Curse.cpp` / `.h` | 183 / 24 | Korean profanity filter tables |
| `LAN_ENG.H` | 1,944 | All English UI strings (localization header) |
| `CNTREVNT.H` | 381 | Event/contents definitions |
| `GameMonitor.cpp` / `.h` | 75 / 35 | Anti-cheat/monitor stub |
| `MouseInterface.cpp` / `.h` | 64 / 33 | Mouse state buffer |
| `Mydib.cpp` / `.h` | 43 / 14 | DIB bitmap loader |
| `Tile.cpp` / `.h`, `TileSpr.cpp` / `.h` | 86+24 | Tile structures |
| `Item.cpp` / `.h` | 25 / 99 | `CItem` data class |
| `CharInfo.cpp` / `.h` | 25 / 30 | Character select info |
| `Magic.cpp` / `.h`, `Skill.cpp` / `.h` | ~20 ea | `CMagic`, `CSkill` data classes |
| `Effect.cpp` / `.h`, `Msg.cpp` / `.h`, `BuildItem.cpp` / `.h`, `ItemName.cpp` / `.h`, `MobCounter.cpp` / `.h`, `StrTok.cpp` / `.h` | small | Data holder classes |
| `ActionID.h`, `SpriteID.h` (114), `SoundID.h`, `DynamicObjectID.h`, `GlobalDef.h`, `GlobalVal.h` | small | Constant tables |
| `DDRAW.H` (5,557), `DINPUT.H` (2,314), `DSOUND.H` (936), `JPEGLIB.H` (1,096) + `.LIB` files | â€” | Vendored DirectX 3-era SDK headers/libs |

Sub-libraries: `Client/CxImage/` (~40 `xima*.cpp/h` codec files + `ximage.cpp/h` core) and
`Client/jpeg/` (71 IJG libjpeg `.c/.h` files) each build as static libs consumed by the client
(screenshot/PNG support).

## 3. Server Sources (`reference/original/HGServer/`) â€” ~67k lines

Entry point: `Wmain.cpp` (`WinMain` line 440, `WndProc` line 90) â€” the server is a Win32 GUI
app with a log window and timer-driven game loop.

| File | Lines | Role |
|---|---|---|
| `Game.cpp` / `Game.h` | 57,646 / 1,219 | God class `CGame` â€” entire game simulation (see section 5) |
| `LoginServer.cpp` / `.h` | 1,404 / 37 | Integrated account/login server: `RequestLogin`, `AccountLogIn`, `ResponseCharacter`, `CreateNewAccount`, `ChangePassword`, `DeleteCharacter`, file-based account saves |
| `Wmain.cpp` | 840 | WinMain, window proc, timers, global `CGame` |
| `Map.cpp` / `.h` | 881 / 264 | `CMap` â€” server tile occupancy, teleports, spawn spots, sector info |
| `Client.cpp` / `.h` | 674 / 421 | `CClient` â€” per-connection player state (stats, inventory arrays, flags) |
| `XSocket.cpp` / `.h` | 605 / 111 | Async WinSock wrapper (mirror of client's) |
| `NetMessages.h` | 551 | Packet/notify message ID definitions (mirror of client's) |
| `Misc.cpp` / `.h` | 368 / 33 | Utility class |
| `PartyManager.cpp` / `.h` | 308 / 50 | `CPartyManager` party membership ops |
| `DebugDialog.cpp` / `.h` | 123 / 18 | Debug window |
| `Npc.cpp` / `.h` | 89 / 169 | `CNpc` data class (AI state lives in Game.cpp) |
| `Item.cpp` / `.h` | 51 / 221 | `CItem` data class |
| `StrTok.cpp` / `.h` | 83 / 28 | Tokenizer used by all config parsers |
| `Quest.h` (75) / `Quest.cpp` (0!) | â€” | `CQuest` holder; logic in Game.cpp |
| `Magic.h`, `Skill.h`, `Fish.cpp/h`, `Mineral.cpp/h`, `Portion.cpp/h`, `BuildItem.cpp/h`, `Teleport.cpp/h`, `TeleportLoc.cpp/h`, `DynamicObject.cpp/h`, `DelayEvent.cpp/h`, `OccupyFlag.cpp/h`, `StrategicPoint.cpp/h`, `CrusadeCore.cpp/h` (+ typo dupes `rusadeCore.*`), `GuildsMan.cpp/h`, `Structure.cpp/h`, `TempNpcItem.cpp/h`, `MobCounter.cpp/h`, `Enchanting.cpp/h`, `Msg.cpp/h`, `Tile.cpp/h`, `IrcBot.cpp/h` | 12â€“75 ea | Thin data-holder classes; all behavior is in `Game.cpp` |
| `ActionID.h`, `MessageIndex.h`, `UserMessages.h`, `SkillNum.h` (empty), `NpcItem.cpp` (empty), `GlobalDef.h`, `Version.h` | small | Constants |

## 4. Client God File: `reference/original/Client/Game.cpp` (44,483 lines, 404 `CGame::` methods)

Functional regions (approximate line ranges; functions of one region interleave elsewhere â€”
ranges mark the dominant clusters):

| Region | Lines (approx.) | Key functions |
|---|---|---|
| Settings, init, main loop | 42â€“1117 | `ReadSettings` (42), `WriteSettings` (98), `bInit` (562), `Quit` (759), `UpdateScreen` dispatcher (848), `CalcViewPoint` (960), `OnGameSocketEvent` (993), client-side pathfind `cGetNextMoveDir` (1043) |
| Outbound packet composer | 1118â€“1920 | `bSendCommand` (1118) â€” single giant switch building every clientâ†’server packet |
| World rendering core | 1921â€“2570 | `DrawObjects` (1921) â€” tile/object/shadow draw order |
| Item config decode | 2571â€“3048 | `_bDecodeItemConfigFileContents` (2571), mob-kill counter UI (2930) |
| Inbound packet dispatch | 3049â€“3199 | `GameRecvMsgHandler` (3049), `ConnectionEstablishHandler` (3146) |
| Asset loading / loading screen | 3200â€“4125 | `UpdateScreen_OnMainMenu` (3200), `MakeSprite`/`MakeTileSpr`/`MakeEffectSpr` (3345â€“3389), `UpdateScreen_OnLoading` (3390) â€” hardcoded table of all 319 PAK loads |
| Timer + dialog mouse interaction | 4126â€“4669 | `OnTimer` (4126), `_bCheckDlgBoxClick` (4191), double-click (4349), item drag/drop release (4454â€“4669) |
| Guild UI + responses | 4670â€“5628 | `DlgBoxClick_GuildMenu` (5013), `InitPlayerCharacteristics` (5219), guild create/disband/ban handlers |
| Visual effects engine | 5629â€“7855 | `bAddNewEffect` (5629), `DrawEffects` (6671) â€” per-magic-type effect animation switch, `DrawEffectLights` (7519), shop list decode (7696) |
| Text/font rendering | 7857â€“8047 | `PutString_SprFont` (7857), `PutString` overloads, `PutAlignedString` |
| Magic/skill config load | 8048â€“8343 | `bInitMagicCfgList` (8048), `bInitSkillCfgList` (8223) |
| Character animation state machines | 8384â€“13438 | `DrawObject_OnAttack` (8384), `OnAttackMove` (8906), `OnMagic` (9447), `OnGetItem` (9693), `OnDamage` (9925), `OnDying` (10722), `OnDead` (11072), `OnMove` (11355), `OnDamageMove` (12026), `OnMove_ForMenu` (12472), `OnStop` (12838); `OnRun` later (15489) |
| Map data streaming | 13439â€“13586 | `_ReadMapData` (13439) â€” applies server tile diffs |
| Login-server socket + account flow | 13587â€“14409 | `LogEventHandler` (13587), `LogResponseHandler` (13704) â€” login/char-list/create/delete responses, `ChangeGameMode` (14283), `bReadLoginConfigFile` (14306) |
| Chat scroll + background | 14410â€“15488 | `ChatMsgHandler` (14423), `DrawBackground` (14563), `bEffectFrameCounter` (14610) |
| Dialog framework | 16040â€“17456 | `_iCheckDlgBoxFocus` (16040), `InitItemList` (16292), `DrawDialogBoxs` master dispatcher (16616), `EnableDialogBox` (16811), `DisableDialogBox` (17290) |
| Text input (IME) | 17965â€“18159 | `GetText` (17965/18000 â€” Korean/ASCII variants), `StartInputString` (18106) |
| Dialog drawing + click handlers, batch 1 | 17457â€“23313 | ~40 `DrawDialogBox_*` / `DlgBoxClick_*` pairs: IconPannel (17457/18551), NpcTalk (18871), Slates (18938), Chat (19067), ItemUpgrade (19120), LevelUpSettings (19242), Inventory (19505), CityhallMenu (20468), MagicShop (20820), exchange (21810â€“21934), crusade Commander/Constructor/Soldier clicks (18173â€“18488), plus interleaved `NotifyMsg_*` (22746â€“23181) and `CreateScreenShot` (23266) |
| Full-screen state renderers | 23314â€“26071 | `UpdateScreen_OnConnecting` (23314), `OnCreateNewCharacter` (23601), `OnAgreement` (24118), `OnCreateNewAccount` (24229), `OnLogin` (24648), `OnSelectServer` (24813), keyboard `OnKeyDown/Up` (24990â€“25523), `OnSelectCharacter` (25688), `OnQueryDeleteCharacter` (25970) |
| Server notification dispatch | 26072â€“27830 | `NotifyMsgHandler` (26072) â€” 1,700-line switch over every `DEF_NOTIFY_*` |
| Misc handlers + char dialogs | 27831â€“30447 | `RetrieveItemHandler` (28198), inventory/character double-clicks (28296â€“28742), `UpdateScreen_OnChangePassword` (28743), name drawing (29115â€“29329), `GetOfficialMapName` (29435), `NpcTalkHandler` (29817), `GetNpcName` (30008), `GetItemName` (30133) |
| In-game screen + command processing | 30448â€“32516 | `UpdateScreen_OnGame` (30448), `StartBGM` (30947), `MotionResponseHandler` (30988), `CommandProcessor` (31146) â€” 1,300-line mouse/keyboard â†’ action mapping |
| Dialog drawing batch 2 | 32517â€“37867 | `DrawDialogBox_Bank` (32517), `_Character` (32648), `_CityHallMenu` (33496), `_Exchange` (33796), `_GuildMenu` (34035), `_Magic` (34436), `_NpcActionQuery` (34733), `_Party` (35016), `_Quest` (35246), `_Shop` (35619), `_SkillDlg` (36053), `_SysMenu` (36670); `bItemDrop_*` (36862â€“37295); `DlgBoxClick_*` (37296â€“37867) |
| NotifyMsg_* handler farm | 37868â€“39854 | ~50 small `NotifyMsg_*` parsers: HP/MP/SP, exp, item obtained/purchased/repaired, level up, magic effect on/off, PK penalty, skill (37933â€“39854) |
| Init data + motion events | 39855â€“40543 | `DrawDialogBox_CrusadeJob` (39855), `InitDataResponseHandler` (40062), `MotionEventHandler` (40318) â€” other players' movement |
| Crusade UI | 40544â€“41509 | `DrawDialogBox_Commander` (40544), `_Constructor` (40881), `_Soldier` (41104), `GrandMagicResult` (41258), `_Help` (41454) |
| Item upgrade, shortcuts, equip | 41510â€“42156 | `DrawDialogBox_ItemUpgrade` (41510), `UseShortCut` (41840), `UseMagic` (41938), `ItemEquipHandler` (41989), `CheckActiveAura` (42095) |
| Majestic/stats, Heldenian, CMD hall | 42157â€“43005 | `DrawDialogBox_ChangeStatsMajestic` (42157), hero set (42571), `ShowHeldenianVictory` (42601), `DrawDialogBox_CMDHallMenu` (42752) |
| Special map FX + enchanting | 43006â€“44483 | `DrawDruncncity` (43020), `Abaddon_corpse` (43282), enchanting dialogs (43341â€“44334), shard/fragment names (44027â€“44183), Repair-All dialog (44335â€“44483) |

## 5. Server God File: `reference/original/HGServer/Game.cpp` (57,646 lines, ~506 `CGame::` methods)

| Region | Lines (approx.) | Key functions |
|---|---|---|
| Socket accept + init | 322â€“1058 | `bAcceptLogin` (322), `bAccept` (353), `OnClientSocketEvent` (446), `bInit` (498), `OnClientRead` (925) |
| Client motion handlers | 1059â€“1524 | `ClientMotionHandler` dispatch (1059), `iClientMotion_Move_Handler` (1237); attack (9983), get-item (12413), stop (13138), magic (17463) |
| Player login/init/teardown | 1525â€“2979 | `RequestInitPlayerHandler` (1525), `RequestInitDataHandler` (1624), `iComposeInitMapData` (2382), `DeleteClient` (2699) |
| Event broadcasting | 2980â€“4143 | `SendEventToNearClient_TypeA` (2980), `iComposeMoveMapData` (3464), `CheckClientResponseTime` (3795); `TypeB` overloads (13000â€“13137) |
| Log/login-server comms | 4144â€“4964 | `OnMainLogSocketEvent` (4144), `bSendMsgToLS` (4198) â€” giant message-relay switch, `InitPlayerData` (4788), `GameProcess` tick (4965) |
| Config file parsing | 4973â€“5620 | `bReadProgramConfigFile` (4973), `bReadSettingsConfigFile` (5205), crusade structures cfg (5496); plus decoders interleaved later: items (8140), NPCs (16444), magic (21127), skill (21456), potions (36073), quests (39066), builditem (40107), dup-item IDs (41238), admin/banned lists (49034â€“50583) |
| Player save-file serialization | 5621â€“8139 | `_bDecodePlayerDatafileContents` (5621), `_iComposePlayerDataFileContents` (7596) â€” character file format |
| Item/NPC attribute init | 8140â€“8959 | `_bDecodeItemConfigFileContents` (8140), `_bInitItemAttr` (8523), `bCreateNewNpc` (8649), `NpcProcess` AI tick (8960) |
| Chat + user/GM text commands | 9056â€“9982 | `ChatMsgHandler` (9056) â€” whisper, guild chat, `/command` parsing; `ChatMsgHandlerGSM` (9914) |
| Combat: attack handler | 9983â€“10203 | `iClientMotion_Attack_Handler` (9983) |
| NPC AI behaviors | 10204â€“11383 | server pathfind `cGetNextMoveDir` (10204), `NpcBehavior_Move` (10271), `TargetSearch` (10406), `NpcBehavior_Attack` (10504), `NpcKilledHandler` (11009), `NpcBehavior_Flee` (11309); `NpcBehavior_Stop` (27559), `NpcBehavior_Dead` (54933) |
| Message queue pump | 11384â€“12299 | `MsgProcess` (11384) â€” main packet dispatch switch, `bPutMsgQuene`/`bGetMsgQuene` (11900/11926), `ClientCommonHandler` (11952) |
| Item ops: drop/pickup/equip | 12300â€“12999 | `DropItemHandler` (12300), `iClientMotion_GetItem_Handler` (12413), `bEquipItemHandler` (12620) |
| Guild create/disband/join | 13200â€“13466 | request/response handlers; approve/reject (15776â€“15891), `SendGuildMsg` (17126) |
| Shop purchase + give item | 13467â€“14267 | `RequestPurchaseItemHandler` (13467), `GiveItemHandler` (13696) |
| Notification composer | 14268â€“15775 | `SendNotifyMsg` (14268) â€” 1,500-line switch composing every serverâ†’client notify packet |
| Death/kill handling | 15966â€“16443 | `ClientKilledHandler` (15966), `ReleaseItemHandler` (16279) |
| Regen + delay tick | 17032â€“17251 | `TimeManaPointsUp` (17051), `TimeStaminarPointsUp` (17082), `ToggleCombatModeHandler` (17223) |
| Gate-server comms | 17252â€“17462 | `OnGateSocketEvent` (17252), `SendMsgToGateServer` (17320); stock queue + `ServerStockMsgHandler` (43649â€“44192), `GSM_*` cross-server ops (44193+, 46761, 47497) |
| Magic system | 17531â€“21125 | `PlayerMagicHandler` (17531) â€” ~2,600-line switch over all 100 spells; `NpcMagicHandler` (20133), `RequestTeleportHandler` (20492) |
| Magic/skill config + training | 21127â€“21924 | decoders, `RequestStudyMagicHandler` (21638), `TrainSkillResponse` (21774), bank transfer (21855) |
| Map info file parsing | 21925â€“23814 | `__bReadMapInfo` (21925) â€” ~1,900 lines parsing MAPDATA .txt (spawns, teleports, events, strategic points), `Quit` (23815) |
| Leveling + stats | 23889â€“24556 | `bCheckLevelUp` (23931), `StateChangeHandler` (24006), `LevelUpSettingsHandler` (24261), fightzone reserve (24372) |
| Bank retrieve | 24557â€“24876 | `RequestRetrieveItemHandler` (24557), `bSetItemToBankItem` (24763, 29789) |
| PK penalty + rewards | 24877â€“25495 | `ApplyPKpenalty` (24877), `EnemyKillRewardHandler` (24989), `_PenaltyItemDrop` (25270), `GetRewardMoneyHandler` (25356) |
| Dynamic objects + SSN | 25496â€“25872 | `iAddDynamicObjectList` (25496), skill-point gain `CalculateSSN_*` (25613/25737) |
| Mob spawning | 25873â€“27363 | `MobGenerator` (25873) â€” ~1,000 lines, waypoints (26918), `DeleteNpc` (26991) |
| Item use | 27527â€“28146 | `ItemDepleteHandler` (27527), `UseItemHandler` (27630) â€” potions/scrolls/tools switch |
| Spot damage effects | 28147â€“29787 | `Effect_Damage_Spot` (28147), `..._DamageMove` (29081), HpUp/SpDown/SpUp spots, magic-resist checks (29704) |
| Skill use + delay events | 29893â€“31044 | `bCheckTotalSkillMasteryPoints` (29893), `bRegisterDelayEvent` (30137), `DelayEventProcessor` (30160), `DynamicObjectEffectProcessor` (30420), `UseSkillHandler` (30940) |
| Sell/repair economy | 31045â€“31724 | `ReqSellItemHandler` (31045), `ReqRepairItemHandler` (31552) |
| Player profile/social | 31758â€“32348 | whisper toggle (31837), profile (31922), `___RestorePlayerCharacteristics` (31987) |
| Equip effect calculation | 32349â€“32977 | `CalcTotalItemEffect` (32349) â€” per-item stat application |
| Criminal/hostility logic | 32978â€“33552 | `bAnalyzeCriminalAction` (32978), poison (33106), day/night (33179), reputation (33299), exp stock (33479) |
| Admin commands batch 1 | 33553â€“34016 | `AdminOrder_CallGuard/Kill/Revive/SummonDemon/SummonDeath/ReserveFightzone/CloseConn` |
| Guild user commands + fishing | 34016â€“34828 | ban guildsman (34016), `iCreateFish` (34267), `FishProcessor` (34404), `FishGenerator` (34698) |
| Weather + relationships | 34829â€“35672 | `WhetherProcessor` (34829), `iGetPlayerRelationship` (34908), NPC relationship (35002), `AdminOrder_Polymorph` (35216), attack-type check (35605) |
| Crafting: potions/crafting | 35673â€“36713 | `ReqCreatePortionHandler` (35673), potion cfg decode (36073), `ReqCreateCraftingHandler` (36275), `LocalSavePlayerData` (36654) |
| Mining | 36714â€“37102 | `MineralGenerator` (36714), `_CheckMiningAction` (36797) |
| Combat helpers + occupy flags | 37103â€“38402 | `NpcTalkHandler` (37103), weapon skill type (37227), `__bSetOccupyFlag` (37425), `GetOccupyFlagHandler` (37604), hero mantle (38078) |
| Item exchange (trade) | 38403â€“38923 | `ExchangeItemHandler` (38403), `ConfirmExchangeItem` (38577), `bAddItem` (38808) |
| Quest system | 38924â€“39855 | `_iTalkToNpcResult_Cityhall` (38924), quest cfg decode (39066), `__iSearchForQuest` (39457), accept/contents/completion (39521â€“39669) |
| Sub-log sockets + builditem | 39892â€“40756 | map initial points (39892), sub-log socket events (39943), builditem cfg (40107), `BuildItemHandler` crafting (40492) |
| Admin commands batch 2 | 40757â€“42226 | summon/unsummon (40800â€“41171), `AdminOrder_CreateItem` (41864), dup-item checks (41238â€“41448), noticement (41449), panning map data (41652), `RequestRestartHandler` (41751) |
| Party + energy sphere | 42227â€“42650 | `CreateNewPartyHandler` (42227), `EnergySphereProcessor` (42491); full party ops later (51206â€“52038) |
| Crusade war system | 42651â€“44767 | map sectors (42667), `LocalStartCrusadeMode` (42824), `CreateCrusadeStructures` (42932), summon war units (43117), `ServerStockMsgHandler` (43697), meteor strike damage (44238), construction points (44421) |
| Status flags + logging | 45012â€“46048 | `SetInvisibilityFlag`â€¦`SetIllusionMovementFlag` (45185â€“45484), `_bItemLog` (45500/45620), `GetExp` (45802), armor wear (45937) |
| Admin batch 3 + crusade logs | 46049â€“46360 | GoTo/MonsterCount/ForceRecall/ClearNpc, `_bCrusadeLog` (46293) |
| Slates + play mode | 46407â€“47018 | `ReqCreateSlateHandler` (46407), playing status (46673), anti-speedhack frequency checks (46901â€“47018) |
| Scheduler + crusade timer | 47019â€“47708 | `CrusadeWarStarter` (47019), `OnTimer` (47040), `bReadScheduleConfigFile` (47185), guild teleport (47427â€“47708) |
| Meteor strike + timeouts | 47709â€“48237 | `MeteorStrikeHandler` (47709), timeout/force-recall (47857â€“48059), multi-drop helper (48060) |
| NPC loot tables | 48238â€“49033 | `NpcDeadItemGenerator` (48238) â€” ~800-line per-mob drop tables |
| Admin config + GM balls | 49034â€“50916 | `bReadAdminSetConfigFile` (49034), admin Time/CheckRep/Push/SummonGuild (49599â€“49998), mana collection (49999), meteor effect calc (50060), item upgrade check (50327), admin/banned lists (50372â€“50583), Yellow/Red/BlueBall events (50622â€“50916) |
| Apocalypse event | 50917â€“51205 | `GlobalEndApocalypseMode` (50917), `LocalStartApocalypse` (50985), GUID files (51008â€“51183) |
| Party system (full) | 51206â€“52038 | create/join/dismiss/delete, `PartyOperationResultHandler` (51248), `PartyOperation` (51927) |
| Item upgrade (Xelima/Merien) | 52039â€“53029 | `RequestItemUpgradeHandler` (52039) â€” ~900 lines, `TimeHitPointsUp` (52923), hero items (52969) |
| Farming + endurance | 53030â€“53373 | `bPlantSeedBag` (53030), `_CheckFarmingAction` (53109), `bCalculateEnduranceDecrement` (53274) |
| Core damage formula | 53374â€“54711 | `iCalculateAttackEffect` (53374) â€” ~1,300 lines: hit/miss, criticals, resistances, item procs |
| Grand magic / mana collectors | 54712â€“55215 | mana collector NPC (54734), `MeteorStrikeMsgHandler` (54794), detector (54881), loot helper (54949), `StormBringer` (55216) |
| Heldenian war | 55309â€“56323 | character validation (55309), `LocalEndHeldenianMode` (55446), `HeldenianWarStarter` (55769), `LocalStartHeldenianMode` (55850), result calc (56186â€“56323) |
| Late additions | 56324â€“57646 | `ForceRecallProcess` (56332), `SkillCheck` (56386), lottery (56471), `SetSkillAll` (56520), angel items (56980â€“57161), enchant/disenchant system (57162â€“57421), shard/fragment names (57422â€“57546), Repair-All (57547â€“57646) |

Cross-checks: 58 `case MSGID_*` packet cases in client `Game.cpp`, 82 in server `Game.cpp`;
duplicated `NetMessages.h` (554 vs 551 lines) defines the shared wire protocol.

## 6. Game Data / Assets

### Client runtime tree (`reference/original/Helbreath/`)
- `SPRITES/` â€” 319 `.pak` sprite archives (custom PAK container of bitmap frames): monsters
  (`Slime.pak`, `Barlog.pak`â€¦), player bodies/equipment (`Bm.pak`, `Wm*`â€¦), effects, UI
  (`Dialog*.pak`), tiles (`Tile*.pak`, `Objects*.pak`). Plus `reference/original/SPRITES/` with 2 extra
  paks (`GameDialog2.pak`, `PartySprite.pak`).
- `MAPDATA/` â€” 79 `.amd` binary client maps (`ARESDEN.AMD`, `ELVINE.AMD`, `middleland.amd`, dungeon levelsâ€¦).
- `SOUNDS/` â€” 227 `.WAV` effects; `C*.WAV` (character), `E*.WAV` (effects/magic), `M*.WAV` (monsters).
- `MUSIC/` â€” 11 `.wav` BGM tracks (`MainTm.wav`, `aresden.wav`, `elvine.wav`, `dungeon.wav`â€¦).
- `FONTS/` â€” 7 bitmap fonts: `ENG00.FNT`, `ENG1/2.FNT`, `HAN3.FNT`, `Hangul00/01.fnt`.
- `CONTENTS/` â€” 70 text files served to/read by client: `ItemName.cfg` (item display names),
  `MAGICCFG.TXT`, `SKILLCFG.TXT`, `BItemcfg.txt`/`CItemcfg.txt` (build/craft items),
  `GameMsgList.txt`, `badword.txt`, `Curse.txt`, `LOGIN.CFG` (server IP), and ~55
  `contents*.txt` NPC-dialog/quest text pages.
- `search.dll` â€” runtime helper next to the client exe.

### Server runtime tree (`reference/original/Files/`)
- `GServer.cfg` â€” network topology: game/log/gate server addresses+ports, LAN mode.
- `GMaps.cfg` â€” list of `game-server-map =` entries this HG hosts (aresden, elvine, middleland, dungeonsâ€¦).
- `GameConfigs/` (18 files): `Item.cfg`/`Item2.cfg`/`Item3.cfg` (space-delimited item stat
  tables), `NPC.cfg` (mob stats), `Magic.cfg`, `Skill.cfg`, `Quest.cfg`, `potion.cfg`,
  `builditem.cfg`, `DupItemID.cfg`, `Schedule.cfg` (crusade/event scheduling),
  `Settings.cfg`, `AdminList.cfg`, `AdminSettings.cfg`, `BannedList.cfg`, `Crusade.cfg`,
  `notice.txt`, `noticement.txt`.
- `MAPDATA/` â€” 158 files: 79 server `.amd` maps + 79 paired `.txt` per-map configs
  (spawn spots, NPC lists, teleport links, strategic points; parsed by `__bReadMapInfo`).
- `HGserver.exe` â€” prebuilt 2.24b server binary.

### Other
- `reference/original/CONTENTS/LOGIN.CFG` â€” standalone client login config sample.
- `reference/original/Tools/` â€” community tooling archives: `AnMap.rar` (map editor), `HB Tools.rar`,
  `Contents Maker.rar`, `HB_CharEdit.rar`, `HBxTools.rar`, `HelCal.zip`, `Skill_Calc.zip`,
  `Dupe_Checker_by_HelbreathSS.tk.zip`.

## 7. Porting Observations

- Both `Game.cpp` files are single `CGame` classes; nearly all small `.cpp/.h` pairs are
  passive data holders, so the real module boundaries are the regions tabulated above.
- The wire protocol is fully described by the twin `NetMessages.h` files plus
  `bSendCommand` (client, 1118) / `MsgProcess` (server, 11384) / `SendNotifyMsg` (server,
  14268) / `NotifyMsgHandler` (client, 26072) â€” the four protocol megafunctions.
- Rendering is DirectDraw-era immediate blitting via `CSprite`/`DXC_ddraw`; sound is
  DirectSound via `SoundBuffer`/`YWSound`; both are thin and replaceable (SDL3 + miniaudio
  targets per port decisions).
- Server persistence is flat files (character saves via `_iComposePlayerDataFileContents`,
  accounts via `LoginServer::SaveAccountInfo`) â€” no database.
