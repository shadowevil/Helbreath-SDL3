# notify channel â€” client parser table (MSGID_NOTIFY 0x0FA314D0)

System owner: networking-protocol. Scope: the **complete** client-side parse of every
`MSGID_NOTIFY` sub-message the original 1999 Helbreath 2.24b client handles. This is the
byte-precision companion to `reference/analysis/networking-protocol.md` Â§4.9, which documented the
framing and a representative dozen; this document enumerates **all** notify ids the client
parses, with exact byte layout consumed per case.

All citations are `reference/original/Client/Game.cpp:line` unless noted. ID values are from
`reference/original/Client/NetMessages.h` (notify block `:112-309`, plus `:16-19`,`:29`,`:47-50`).

---

## 1. dispatch & framing

- Carrier: one MSGID `MSGID_NOTIFY = 0x0FA314D0`, dispatched from `GameRecvMsgHandler`
  (`Game.cpp:3111` â†’ `NotifyMsgHandler(pData)`).
- Entry: `CGame::NotifyMsgHandler(char * pData)` (`Game.cpp:26072`). The discriminator is the
  16-bit `wMsgType` read at `wp = (WORD*)(pData + DEF_INDEX2_MSGTYPE); wEventType = *wp;`
  (`Game.cpp:26081-26082`). `DEF_INDEX2_MSGTYPE = 4`.
- **Body anchor:** every case that reads a body starts at `cp = pData + DEF_INDEX2_MSGTYPE + 2`,
  i.e. **payload offset 6** (after the 4-byte MSGID + 2-byte wMsgType sub-header). A handful use
  the literal `pData + 6` form (identical). In the tables below, **offset 0 = payload offset 6**
  (start of the notify body); add 6 to get the absolute payload offset.
- All multi-byte reads are little-endian raw pointer casts (`(WORD*)`, `(short*)`, `(int*)`,
  `(DWORD*)`) â€” host-LE assumed, matching the server writer. `memcpy(dst, cp, N)` copies N raw
  bytes (fixed-width, NUL-padded strings; not length-prefixed).
- **Zero-body notifies** (just the 6-byte sub-header, no body read) are listed in Â§4.
- The switch has **no `default:`** (the only `default` is *inside* the nested `DEF_NOTIFY_PARTY`
  sub-switch). An unknown `wMsgType` falls through the switch and returns with no action.

### convention in the layout tables

`off` = byte offset from body start (payload offset 6). `type` = the C read type and width.
`dst` = destination field. Widths: `BYTE`=1, `WORD`/`short`=2, `int`/`DWORD`=4, `char[N]`=N.

---

## 2. cases parsed inline in NotifyMsgHandler (with body)

| id (hex) | name | line | byte layout consumed (off:type â†’ dst) |
|---|---|---|---|
| 0x0A71 | msg_shard | 26085 | 0:WORDâ†’wType; 2:WORDâ†’wValue; 4:WORDâ†’wCount; 6:char[20]â†’cName; 26:char[10]â†’cDesc. Stored in `m_stShards[wType][wValue-1]`. **42-byte body.** |
| 0x0A72 | msg_fragment | 26115 | identical to msg_shard: 0:WORD wType; 2:WORD wValue; 4:WORD wCount; 6:char[20] name; 26:char[10] desc â†’ `m_stFragments[wType][wValue-1]`. **42 bytes.** |
| 0x0BF1 | DEF_NOTIFY_CRAFTING_FAIL | 26179 | 0:intâ†’iV1 (error reason 1/2/3). 4-byte body. |
| 0x0BF2 | DEF_NOTIFY_ANGELIC_STATS | 26201 | 0:intâ†’m_iAngelicStr; 4:intâ†’m_iAngelicInt; 8:intâ†’m_iAngelicDex; 12:intâ†’m_iAngelicMag. **16 bytes.** |
| 0x0BF4 | DEF_NOTIFY_ANGEL_FAILED | 26220 | 0:intâ†’iV1 (reason 1/2/3). 4 bytes. |
| 0x0BF6 | DEF_NOTIFY_SPELL_SKILL | 26241 | 0:BYTEÃ—DEF_MAXMAGICTYPE(100)â†’m_cMagicMastery[i]; then BYTEÃ—DEF_MAXSKILLTYPE(60)â†’m_cSkillMastery[i] (also m_pSkillCfgList[i]->m_iLevel). **160 bytes.** |
| 0x0BD4 | DEF_NOTIFY_APOCGATEOPEN | 26267 | 0:intâ†’m_iGatePositX; 4:intâ†’m_iGatePositY; 8:char[10]â†’m_cGateMapName. **18 bytes.** |
| 0x0BE2 | DEF_NOTIFY_QUESTCOUNTER | 26280 | 0:intâ†’(short)m_stQuest.sCurrentCount. **4 bytes** (int read, cast to short). |
| 0x0BE3 | DEF_NOTIFY_MONSTERCOUNT | 26287 | 0:shortâ†’sV1 (printed "Rest Monster :%d"). 2 bytes. |
| 0x0BD6 | DEF_NOTIFY_ABADDONKILLED | 26305 | 0:char[10]â†’cTxt (killer name; "Abaddon is destroyed by %s"). 10 bytes. |
| 0x0BEB | DEF_NOTIFY_HELDENIANVICTORY | 26349 | 0:shortâ†’sV1 â†’ ShowHeldenianVictory(sV1). 2 bytes. |
| 0x0BEC | DEF_NOTIFY_HELDENIANCOUNT | 26361 | 0:shortâ†’AresdenLeftTower; 2:shortâ†’ElvineLeftTower; 4:shortâ†’AresdenFlags; 6:shortâ†’ElvineFlags. **8 bytes** (each stored as int). |
| 0x0BB5 | DEF_NOTIFY_STATECHANGE_SUCCESS | 26402 | 0:BYTEÃ—100â†’m_cMagicMastery; then BYTEÃ—60â†’m_cSkillMastery (+m_pSkillCfgList level). **160 bytes** then recomputes LU_Point from local m_cLU_* deltas. |
| 0x0BAA | DEF_NOTIFY_SPAWNEVENT | 26458 | 0:BYTEâ†’(short)m_sMonsterID; 1:shortâ†’m_sEventX; 3:shortâ†’m_sEventY. **5 bytes.** |
| 0x0BA9 | DEF_NOTIFY_CHANGEPLAYMODE | 26471 | 0:char[10]â†’m_cLocation (sets aresden/citizen/hunter flags by memcmp). 10 bytes. |
| 0x0BA6 | DEF_NOTIFY_REQGUILDNAMEANSWER | 26499 | 0:shortâ†’sV1(rank); 2:shortâ†’sV2(slot); 4:char[20]â†’m_stGuildName[sV2].cGuildName. **24 bytes.** |
| 0x0BA7 | DEF_NOTIFY_FORCERECALLTIME | 26517 | 0:shortâ†’sV1 (seconds/20). 2 bytes. |
| 0x0BA4 | DEF_NOTIFY_GIZONITEMUPGRADELEFT | 26529 | 0:shortâ†’sV1â†’m_iGizonItemUpgradeLeft; 2:DWORDâ†’switch(*dwp) (msg select). **6 bytes.** |
| 0x0BA5 | DEF_NOTIFY_GIZONEITEMCHANGE | 26546 | 0:shortâ†’sV1(item idx); 2:BYTEâ†’m_cItemType; 3:WORDâ†’m_wCurLifeSpan; 5:shortâ†’m_sSprite; 7:shortâ†’m_sSpriteFrame; 9:BYTEâ†’m_cItemColor; 10:BYTEâ†’m_sItemSpecEffectValue2; 11:DWORDâ†’m_dwAttribute; 15:char[20]â†’m_cName. **35 bytes**, on m_pItemList[sV1]. |
| 0x0BA3 / 0x0BC0 | DEF_NOTIFY_ITEMATTRIBUTECHANGE (0x0BC0 aliased, same case) | 26591 | 0:shortâ†’sV1(item idx); 2:DWORDâ†’m_dwAttribute; 6:DWORDâ†’(if!=0)m_sItemSpecEffectValue1; 10:DWORDâ†’(if!=0)m_sItemSpecEffectValue2. **14 bytes.** |
| 0x0BA8 | DEF_NOTIFY_ITEMUPGRADEFAIL | 26631 | 0:shortâ†’sV1 (1/2/3 â†’ dialog 34 mode). 2 bytes. |
| 0x0BA2 | DEF_NOTIFY_PARTY | 26651 | header 0:shortâ†’sV1; 2:shortâ†’sV2; 4:shortâ†’sV3 (6 bytes), then **variable per sV1** â€” see Â§3. |
| 0x0BA1 | DEF_NOTIFY_CANNOTCONSTRUCT | 26789 | 0:shortâ†’sV1 â†’ CannotConstruct(sV1). 2 bytes. |
| 0x0BA0 | DEF_NOTIFY_TCLOC | 26800 | 0:shortâ†’TeleportLocX; 2:shortâ†’TeleportLocY; 4:char[10]â†’m_cTeleportMapName; 14:shortâ†’ConstructLocX; 16:shortâ†’ConstructLocY; 18:char[10]â†’m_cConstructMapName. **28 bytes.** |
| 0x0B9F | DEF_NOTIFY_CONSTRUCTIONPOINT | 26828 | 0:shortâ†’sV1(constructPt); 2:shortâ†’sV2(warContrib); 4:shortâ†’sV3(quietFlag). **6 bytes.** |
| 0x0B9D | DEF_NOTIFY_GRANDMAGICRESULT | 26888 | 0:WORDâ†’sV1; 2:WORDâ†’sV2; 4:WORDâ†’sV3; 6:char[10]â†’cTxt(name); 16:WORDâ†’sV4; 18:WORDâ†’sV5(count); then **sV5 conditional** WORDs sV6/sV7/sV8/sV9 (up to 4 more, 2 bytes each, gated by sV5>0). Min **20**, max **28 bytes.** |
| 0x0B9B | DEF_NOTIFY_METEORSTRIKECOMING | 26950 | 0:WORDâ†’sV1 â†’ MeteorStrikeComing(sV1). 2 bytes. |
| 0x0B97 | DEF_NOTIFY_MAPSTATUSNEXT | 26965 | â†’ AddMapStatusInfo(pData,false). See Â§5 (reads from `pData+6`). |
| 0x0B98 | DEF_NOTIFY_MAPSTATUSLAST | 26969 | â†’ AddMapStatusInfo(pData,true). See Â§5. |
| 0x0B95 | DEF_NOTIFY_LOCKEDMAP | 26973 | 0:shortâ†’sV1(seconds); 2:char[10]â†’cTxt(mapname). **12 bytes.** |
| 0x0B94 | DEF_NOTIFY_CRUSADE | 26990 | 0:intâ†’iV1(mode); 4:intâ†’iV2(duty); 8:intâ†’iV3; 12:intâ†’iV4. **16 bytes.** |
| 0x0B93 | DEF_NOTIFY_SPECIALABILITYSTATUS | 27043 | 0:shortâ†’sV1(op); 2:shortâ†’sV2(type); 4:shortâ†’sV3(sec). **6 bytes.** |
| 0x0B91 | DEF_NOTIFY_ENERGYSPHEREGOALIN | 27132 | 0:shortâ†’sV1; 2:shortâ†’sV2; 4:shortâ†’sV3; 6:char[20]â†’cTxt(name). **26 bytes.** |
| 0x0B90 | DEF_NOTIFY_ENERGYSPHERECREATED | 27186 | 0:shortâ†’sV1(X); 2:shortâ†’sV2(Y). **4 bytes.** |
| 0x0B81 | DEF_NOTIFY_QUERY_JOINPARTY | 27200 | 0:char[]â†’strcpy into m_stDialogBoxInfo[32].cStr (NUL-terminated string). Variable. |
| 0x0B80 | DEF_NOTIFY_RESPONSE_CREATENEWPARTY | 27208 | 0:shortâ†’(bool) â†’ dialog 32 mode 2/3. 2 bytes. |
| 0x1F13 | DEF_SEND_NPCHP | 27220 | 0:intâ†’iNpcHP; 4:intâ†’iNpcMaxHP. **8 bytes.** |
| 0x0B74 | DEF_NOTIFY_DAMAGEMOVE | 27230 | 0:shortâ†’m_sDamageMove; 2:shortâ†’m_sDamageMoveAmount. **4 bytes.** |
| 0x0B72 | DEF_NOTIFY_OBSERVERMODE | 27240 | 0:shortâ†’(*sp==1?on:off) sets m_bIsObserverMode + bSetOwner. **2 bytes** consumed. |
| 0x0B70 | DEF_NOTIFY_BUILDITEMSUCCESS | 27258 | 0:shortâ†’sV1(item/sprite); 2:shortâ†’sV2. **4 bytes** (EnableDialogBox 26). |
| 0x0B5B | DEF_NOTIFY_ITEMPOSLIST | 27373 | loop i=0..DEF_MAXITEMS-1 (50): 2Ã—short per item (sX,sY) clamped, â†’ m_pItemList[i]->m_sX/m_sY. **4Ã—50 = 200 bytes.** |
| 0x0B5A | DEF_NOTIFY_ENEMYKILLS | 27394 | 0:intâ†’m_iEnemyKillCount. 4 bytes. |
| 0x0B52 | DEF_NOTIFY_SUPERATTACKLEFT | 27428 | 0:shortâ†’(int)m_iSuperAttackLeft. 2 bytes. |
| 0x0B51 | DEF_NOTIFY_SAFEATTACKMODE | 27433 | 0:BYTEâ†’switch(*cp) (1 on / 0 off). 1 byte. |
| 0x0B50 | DEF_NOTIFY_IPACCOUNTINFO | 27447 | 0:char[]â†’strcpy cTemp (NUL-terminated). Variable. |
| 0x0B4F | DEF_NOTIFY_REWARDGOLD | 27454 | 0:DWORDâ†’m_iRewardGold. 4 bytes. |
| 0x0B4E | DEF_NOTIFY_SERVERSHUTDOWN | 27459 | 0:BYTEâ†’*cp (dialog 25 mode/enable). 1 byte. |
| 0x0B4C | DEF_NOTIFY_FISHCANCELED | 27475 | 0:WORDâ†’switch(*wp) (0/1/2). 2 bytes. |
| 0x0B76 | DEF_NOTIFY_FIGHTZONERESERVE | 27793 | 0:intâ†’switch(*ip) (-5..-1, 1..9). 4 bytes. |
| 0x0B08 | DEF_NOTIFY_NOTENOUGHGOLD | 27743 | 0:BYTEâ†’*cp (if>=0, m_bIsItemDisabled[*cp]=false). 1 byte. |

> **DEF_NOTIFY_PARTY note:** `0x0BC0` is decoded by the client as an alias of
> `DEF_NOTIFY_ITEMATTRIBUTECHANGE` (`case DEF_NOTIFY_ITEMATTRIBUTECHANGE: case 0x0BC0:` share
> the same block, `Game.cpp:26591-26592`). Comment calls it "Unknown msg, but real in client
> v3.51".

---

## 3. DEF_NOTIFY_PARTY (0x0BA2) variable sub-bodies

After the 6-byte header (sV1,sV2,sV3 shorts at off 0/2/4), the remainder depends on `sV1`
(`Game.cpp:26662`):

| sV1 | further bytes consumed | notes (line) |
|---|---|---|
| 1 | none beyond header (sV2 selects dialog action) | 26663 |
| 2 | none | 26681 â€” leave party |
| 4 | 6:char[10]â†’cTxt (member name), 10 bytes | 26689 â€” member join; sV2 sub-action |
| 5 | 6: loop i=1..sV3 of char[10] each advanced by **11** (cp+=11), i.e. 11Ã—sV3 bytes | 26726 â€” full member list. **stride 11, copies 10** (1 pad byte/member) |
| 6 | 6:char[10]â†’cTxt, 10 bytes | 26744 â€” member leave |
| 7 | none | 26776 |
| 8 | none | 26781 |
| default (other) | 6:shortâ†’sV4, 2 bytes | 26738 |

---

## 4. zero-body notifies (6-byte sub-header only, no body read)

These cases read nothing past `wMsgType`; they trigger UI/event-list/sound effects only.

| id (hex) | name | line |
|---|---|---|
| 0x0BED | DEF_NOTIFY_SLATE_BERSERK | 26145 |
| 0x0BEE | DEF_NOTIFY_LOTERY_LOST | 26150 |
| 0x0BEF | DEF_NOTIFY_0BEF (no-op; comment says may crash) | 26154 |
| 0x0BF0 | DEF_NOTIFY_CRAFTING_SUCCESS | 26159 |
| 0x0BF5 | DEF_NOTIFY_ANGEL_RECEIVED | 26237 |
| 0x0BD1 | DEF_NOTIFY_NORECALL | 26255 |
| 0x0BD2 | DEF_NOTIFY_APOCGATESTARTMSG | 26259 |
| 0x0BD3 | DEF_NOTIFY_APOCGATEENDMSG | 26263 |
| 0x0BD5 | DEF_NOTIFY_APOCGATECLOSE (resets gate locals, no read) | 26296 |
| 0x0BD7 | DEF_NOTIFY_APOCFORCERECALLPLAYERS | 26301 |
| 0x0BE5 | DEF_NOTIFY_0BE5 (no-op; disassembly comment only) | 26314 |
| 0x0BE9 | DEF_NOTIFY_RESURRECTPLAYER (EnableDialogBox 50) | 26329 |
| 0x0BE6 | DEF_NOTIFY_HELDENIANTELEPORT | 26333 |
| 0x0BE7 | DEF_NOTIFY_HELDENIANEND | 26337 |
| 0x0BE8 | DEF_NOTIFY_0BE8 | 26341 |
| 0x0BEA | DEF_NOTIFY_HELDENIANSTART | 26345 |
| 0x0BC1 | DEF_NOTIFY_SLATE_CREATESUCCESS | 26378 |
| 0x0BC2 | DEF_NOTIFY_SLATE_CREATEFAIL | 26381 |
| 0x0BD8 | DEF_NOTIFY_SLATE_INVINCIBLE | 26384 |
| 0x0BD9 | DEF_NOTIFY_SLATE_MANA | 26388 |
| 0x0BE0 | DEF_NOTIFY_SLATE_EXP | 26392 |
| 0x0BE1 | DEF_NOTIFY_SLATE_STATUS | 26396 |
| 0x0BB6 | DEF_NOTIFY_STATECHANGE_FAILED (recomputes LU locally) | 26431 |
| 0x0BB4 | DEF_NOTIFY_SETTING_FAILED | 26437 |
| 0x0BB2 | DEF_NOTIFY_AGRICULTURENOAREA | 26448 |
| 0x0BB1 | DEF_NOTIFY_AGRICULTURESKILLLIMIT | 26451 |
| 0x0BB0 | DEF_NOTIFY_NOMOREAGRICULTURE | 26455 |
| 0x0B9E | DEF_NOTIFY_NOMORECRUSADESTRUCTURE | 26883 |
| 0x0B9C | DEF_NOTIFY_METEORSTRIKEHIT | 26959 |
| 0x0B92 | DEF_NOTIFY_SPECIALABILITYENABLED | 27124 |
| 0x0B71 | DEF_NOTIFY_BUILDITEMFAIL | 27291 |
| 0x0B68 | DEF_NOTIFY_QUESTCOMPLETED | 27302 |
| 0x0B67 | DEF_NOTIFY_QUESTABORTED | 27318 |
| 0x0B61 | DEF_NOTIFY_EXCHANGEITEMCOMPLETE | 27344 |
| 0x0B60 | DEF_NOTIFY_CANCELEXCHANGEITEM | 27352 |
| 0x0B5D | DEF_NOTIFY_NOTFLAGSPOT | 27369 |
| 0x0B56 | DEF_NOTIFY_PORTIONSUCCESS | 27412 |
| 0x0B55 | DEF_NOTIFY_PORTIONFAIL | 27416 |
| 0x0B54 | DEF_NOTIFY_LOWPORTIONSKILL | 27420 |
| 0x0B53 | DEF_NOTIFY_NOMATCHINGPORTION | 27424 |
| 0x0B43 | DEF_NOTIFY_ADMINUSERLEVELLOW | 27540 |
| 0x0B77 | DEF_NOTIFY_NOGUILDMASTERLEVEL | 27544 |
| 0x0B78 | DEF_NOTIFY_SUCCESSBANGUILDMAN | 27547 |
| 0x0B79 | DEF_NOTIFY_CANNOTBANGUILDMAN | 27550 |
| 0x0B40 | DEF_NOTIFY_TOBERECALLED | 27562 |
| 0x0B31 | DEF_NOTIFY_ITEMSOLD (DisableDialogBox 23) | 27594 |
| 0x0B26 | DEF_NOTIFY_CANNOTITEMTOBANK | 27644 |
| 0x0B13 | DEF_NOTIFY_SKILLTRAINFAIL (empty case) | 27788 |
| 0x0B38 | DEF_NOTIFY_TRAVELERLIMITEDLEVEL | 27688 |
| 0x0B18 | DEF_NOTIFY_LIMITEDLEVEL | 27692 |
| 0x0B05 | DEF_NOTIFY_CANNOTCARRYMOREITEM | 27736 |

---

## 5. cases dispatched to NotifyMsg_* / handler helpers (with body)

Each row: the case in `NotifyMsgHandler` â†’ the helper function and its parse. Helper bodies also
anchor at `pData + DEF_INDEX2_MSGTYPE + 2` (= payload off 6) unless noted (`AddMapStatusInfo`,
`NotifyMsg_ForceDisconn` use the literal `pData + 6`, identical).

| id (hex) | name | helper (line) | byte layout consumed |
|---|---|---|---|
| 0x0BF3 | DEF_NOTIFY_CURLIFESPAN | NotifyMsg_CurLifeSpan (27866) | 0:intâ†’iItemIndex; 4:intâ†’(WORD)m_pItemList[idx]->m_wCurLifeSpan. **8 bytes.** |
| 0x0B97/0x0B98 | MAPSTATUSNEXT/LAST | AddMapStatusInfo (17919) | from pData+6: 0:char[10]â†’m_cStatusMapName; 10:shortâ†’sIndex; 12:BYTEâ†’cTotal; then cTotalÃ—{BYTE type, short sX, short sY, BYTE side}=6 bytes each. **13 + 6Ã—cTotal bytes.** |
| 0x0B58 | DEF_NOTIFY_ADMINIFO | NotifyMsg_AdminInfo (21758) | from pData+6: 0:intÃ—5 (iV1..iV5). **20 bytes.** |
| 0x0B5F | DEF_NOTIFY_SETEXCHANGEITEM | NotifyMsg_SetExchangeItem (22746) | 0:short sDir; 2:short sSprite; 4:short sSpriteFrame; 6:int iAmount; 10:BYTE cColor; 11:short sCurLife; 13:short sMaxLife; 15:short sPerformance; 17:char[20] itemName; 37:char[10] charName; 47:DWORD dwAttribute. **51 bytes.** |
| 0x0A08 | DEF_COMMONTYPE_DISMISSGUILDAPPROVE | NotifyMsg_DismissGuildApprove (22811) | 0:char[20] name; 20: skip 2 bytes; 22:char[10] location. **32 bytes** (sets aresden/citizen/hunter). |
| 0x0A09 | DEF_COMMONTYPE_DISMISSGUILDREJECT | NotifyMsg_DismissGuildReject (22851) | 0:char[20] name. **20 bytes.** |
| 0x0B59 | DEF_NOTIFY_DOWNSKILLINDEXSET | NotifyMsg_DownSkillIndexSet (22861) | 0:WORDâ†’(short)m_iDownSkillIndex. **2 bytes.** |
| 0x0B48 | DEF_NOTIFY_FISHCHANCE | NotifyMsg_FishChance (22874) | 0:WORDâ†’(int)dialog24.sV1. **2 bytes.** |
| 0x0B0B | DEF_NOTIFY_GUILDDISBANDED | NotifyMsg_GuildDisbanded (22886) | 0:char[20] guildName; 20:char[10] location. **30 bytes.** |
| 0x0B4D | DEF_NOTIFY_WHETHERCHANGE | NotifyMsg_WhetherChange (22925) | 0:BYTEâ†’m_cWhetherStatus. **1 byte.** |
| 0x0B41 | DEF_NOTIFY_TIMECHANGE | NotifyMsg_TimeChange (22939) | 0:BYTEâ†’G_cSpriteAlphaDegree (switch 1/2/3). **1 byte.** |
| 0x0B2F | DEF_NOTIFY_REPAIRITEMPRICE | NotifyMsg_RepairItemPrice (22956) | 0:DWORD wV1; 4:DWORD wV2; 8:DWORD wV3; 12:DWORD wV4; 16:char[20] name. **36 bytes.** |
| 0x0B2D | DEF_NOTIFY_SELLITEMPRICE | NotifyMsg_SellItemPrice (22979) | 0:DWORD wV1; 4:DWORD wV2; 8:DWORD wV3; 12:DWORD wV4; 16:char[20] name. **36 bytes.** |
| 0x0B03 | DEF_NOTIFY_QUERY_DISMISSGUILDREQPERMISSION | NotifyMsg_QueryDismissGuildPermission (23003) | 0:char[10] name. **10 bytes.** |
| 0x0B02 | DEF_NOTIFY_QUERY_JOINGUILDREQPERMISSION | NotifyMsg_QueryJoinGuildPermission (23014) | 0:char[10] name. **10 bytes.** |
| 0x0B66 | DEF_NOTIFY_QUESTCONTENTS | NotifyMsg_QuestContents (23025) | 0:shortÃ—9 â†’ sWho,sQuestType,sContribution,sTargetType,sTargetCount,sX,sY,sRange,(bool)bIsQuestCompleted; 18:char[20] targetName. **38 bytes.** |
| 0x0B37 | DEF_NOTIFY_PLAYERPROFILE | NotifyMsg_PlayerProfile (23063) | 0:char[]â†’strcpy cTemp (NUL-terminated, '_'â†’' '). Variable. |
| 0x0B46 | DEF_NOTIFY_NOTICEMSG | NotifyMsg_NoticeMsg (23075) | 0:char[]â†’strcpy (NUL-terminated). Variable. |
| 0x0B5E | DEF_NOTIFY_OPENEXCHANGEWINDOW | NotifyMsg_OpenExchageWindow (23085) | identical layout to SETEXCHANGEITEM: sDir(2),sSprite(2),sSpriteFrame(2),iAmount(4),cColor(1),sCurLife(2),sMaxLife(2),sPerformance(2),itemName(20),charName(10),dwAttribute(4). **51 bytes.** |
| 0x0A06 | DEF_COMMONTYPE_JOINGUILDAPPROVE | NotifyMsg_JoinGuildApprove (23155) | 0:char[20] name; 20:shortâ†’m_iGuildRank. **22 bytes.** |
| 0x0A07 | DEF_COMMONTYPE_JOINGUILDREJECT | NotifyMsg_JoinGuildReject (23172) | 0:char[20] name. **20 bytes.** |
| 0x0B57 | DEF_NOTIFY_NPCTALK | NpcTalkHandler (29817) | 0:shortÃ—9 â†’ sType,sResponse,iAmount,iContribution,iTargetType,iTargetCount,iX,iY,iRange (18 bytes); 18:char[20] rewardName; 38:char[20] targetName. **58 bytes** consumed (remainder is dialog rendering). |
| 0x0B62 | DEF_NOTIFY_CANNOTGIVEITEM | NotifyMsg_CannotGiveItem (37933) | 0:WORD wItemIndex; 2:int iAmount; 6:char[20] name. **26 bytes.** |
| 0x0B64 | DEF_NOTIFY_DROPITEMFIN_COUNTCHANGED | NotifyMsg_DropItemFin_CountChanged (37961) | 0:WORD wItemIndex; 2:int iAmount. **6 bytes.** |
| 0x0B0D | DEF_NOTIFY_CANNOTJOINMOREGUILDSMAN | NotifyMsg_CannotJoinMoreGuildsMan (37983) | 0:char[10] name. **10 bytes.** |
| 0x0B0F | DEF_NOTIFY_DISMISSGUILDSMAN | NotifyMsg_DismissGuildsMan (37998) | 0:char[10] name. **10 bytes.** |
| 0x0B44 | DEF_NOTIFY_CANNOTRATING | NotifyMsg_CannotRating (38012) | 0:WORD wTime. **2 bytes.** |
| 0x0B2E | DEF_NOTIFY_CANNOTREPAIRITEM | NotifyMsg_CannotRepairItem (38027) | 0:WORD wV1(itemIdx); 2:WORD wV2(reason). **4 bytes.** |
| 0x0B2C | DEF_NOTIFY_CANNOTSELLITEM | NotifyMsg_CannotSellItem (38057) | 0:WORD wV1(itemIdx); 2:WORD wV2(reason 1-4). **4 bytes.** |
| 0x0B32 | DEF_NOTIFY_CHARISMA | NotifyMsg_Charisma (38102) | 0:DWORDâ†’(int)m_iCharisma. **4 bytes.** |
| 0x0B1F | DEF_NOTIFY_DROPITEMFIN_ERASEITEM | NotifyMsg_DropItemFin_EraseItem (38122) | 0:WORD sItemIndex; 2:int iAmount. **6 bytes** (then EraseItem). |
| 0x0B1C | DEF_NOTIFY_ENEMYKILLREWARD | NotifyMsg_EnemyKillReward (38164) | 0:DWORD iExp; 4:DWORD iEnemyKillCount; 8:char[10] name; 18:char[20] guildName; 38:short sGuildRank; 40:short iWarContribution. **42 bytes.** |
| 0x0B47 | DEF_NOTIFY_EVENTFISHMODE | NotifyMsg_EventFishMode (38244) | 0:WORD wPrice; 2:WORD sSprite; 4:WORD sSpriteFrame; 6:char[20] name. **26 bytes.** |
| 0x0B0A | DEF_NOTIFY_EXP | NotifyMsg_Exp (38274) | 0:DWORDâ†’m_iExp; 4:int (read, discarded â€” old m_iRating, commented). **8 bytes consumed.** |
| 0x0B75 | DEF_NOTIFY_FORCEDISCONN | NotifyMsg_ForceDisconn (38300) | from pData+6: 0:WORD wpCount (read, value unused). **2 bytes.** |
| 0x0B63 | DEF_NOTIFY_GIVEITEMFIN_COUNTCHANGED | NotifyMsg_GiveItemFin_CountChanged (38323) | 0:WORD wItemIndex; 2:int iAmount; 6:char[20] name. **26 bytes.** |
| 0x0B1D | DEF_NOTIFY_GIVEITEMFIN_ERASEITEM | NotifyMsg_GiveItemFin_EraseItem (38349) | 0:WORD sItemIndex; 2:int iAmount; 6:char[20] name. **26 bytes** (then EraseItem). |
| 0x0B73 | DEF_NOTIFY_GLOBALATTACKMODE | NotifyMsg_GlobalAttackMode (38400) | 0:BYTEâ†’switch(*cp) (0/1). **1 byte** (cp++ after). |
| 0x0B07 | DEF_NOTIFY_HP | NotifyMsg_HP (38420) | 0:DWORDâ†’m_iHP; 4:DWORDâ†’m_iMP (reads HP at off6 abs, MP at off10 abs). **8 bytes.** |
| 0x0B39 | DEF_NOTIFY_HUNGER | NotifyMsg_Hunger (38453) | 0:BYTEâ†’m_iHungerStatus. **1 byte.** |
| 0x0B65 | DEF_NOTIFY_ITEMCOLORCHANGE | NotifyMsg_ItemColorChange (38468) | 0:short sItemIndex; 2:short sItemColor. **4 bytes.** |
| 0x0B20 | DEF_NOTIFY_ITEMDEPLETED_ERASEITEM | NotifyMsg_ItemDepleted_EraseItem (38499) | 0:WORD sItemIndex; 2:BYTEâ†’(bool)bIsUseItemResult, then **cp+=2** (advances 2, so 1 pad byte). **4 bytes** (then EraseItem). |
| 0x0B17 | DEF_NOTIFY_ITEMLIFESPANEND | NotifyMsg_ItemLifeSpanEnd (38569) | 0:short sEquipPos; 2:short sItemIndex. **4 bytes.** |
| 0x0B01 | DEF_NOTIFY_ITEMOBTAINED | NotifyMsg_ItemObtained (38594) | 0:skip 1 byte (cp++); 1:char[20] name; 21:DWORD dwCount; 25:BYTE itemType; 26:BYTE equipPos; 27:BYTE(bool) isEquipped; 28:short levelLimit; 30:BYTE genderLimit; 31:WORD curLifeSpan; 33:WORD weight; 35:short sprite; 37:short spriteFrame; 39:BYTE itemColor; 40:BYTE specEV2; 41:DWORD attribute. **45 bytes.** |
| 0x0B06 | DEF_NOTIFY_ITEMPURCHASED | NotifyMsg_ItemPurchased (38734) | 0:skip 1 byte; 1:char[20] name; 21:DWORD dwCount; 25:BYTE itemType; 26:BYTE equipPos; 27:BYTE isEquipped; 28:short levelLimit; 30:BYTE genderLimit; 31:WORD curLifeSpan; 33:WORD weight; 35:short sprite; 37:short spriteFrame; 39:BYTE itemColor; 40:WORD wCost. **42 bytes** (note: no attribute field; ends with cost WORD). |
| 0x0B5C | DEF_NOTIFY_ITEMRELEASED | NotifyMsg_ItemReleased (38855) | 0:short sEquipPos; 2:short sItemIndex. **4 bytes.** |
| 0x0B30 | DEF_NOTIFY_ITEMREPAIRED | NotifyMsg_ItemRepaired (38880) | 0:DWORD dwItemID; 4:DWORD dwLife. **8 bytes.** |
| 0x0B19 | DEF_NOTIFY_ITEMTOBANK | NotifyMsg_ItemToBank (38905) | 0:BYTE cIndex; 1:skip 1 byte; 2:char[20] name; 22:DWORD dwCount; 26:BYTE itemType; 27:BYTE equipPos; 28:BYTE isEquipped; 29:short levelLimit; 31:BYTE genderLimit; 32:WORD curLifeSpan; 34:WORD weight; 36:short sprite; 38:short spriteFrame; 40:BYTE itemColor; 41:short itemEffectValue2; 43:DWORD attribute; 47:BYTE specEffectValue2. **48 bytes.** |
| 0x0B09 | DEF_NOTIFY_KILLED | NotifyMsg_Killed (39010) | 0:char[20] attackerName. **20 bytes** (name read, then fixed message shown). |
| 0x0B16 | DEF_NOTIFY_LEVELUP | NotifyMsg_LevelUp (39036) | 0:intÃ—7 â†’ m_iLevel,m_iStr,m_iVit,m_iDex,m_iInt,m_iMag,m_iCharisma. **28 bytes.** |
| 0x0BB3 | DEF_NOTIFY_SETTING_SUCCESS | NotifyMsg_SettingSuccess (39113) | 0:intÃ—7 â†’ m_iLevel,m_iStr,m_iVit,m_iDex,m_iInt,m_iMag,m_iCharisma. **28 bytes.** |
| 0x0B28 | DEF_NOTIFY_MAGICEFFECTOFF | NotifyMsg_MagicEffectOff (39148) | 0:WORDâ†’(short)sMagicType; 2:WORDâ†’(short)sMagicEffect. **4 bytes.** |
| 0x0B27 | DEF_NOTIFY_MAGICEFFECTON | NotifyMsg_MagicEffectOn (39247) | 0:WORDâ†’(short)sMagicType; 2:DWORDâ†’(short)sMagicEffect; 6:DWORDâ†’(short)sOwnerH. **10 bytes** (note: effect/owner are DWORD-wide on the wire, truncated to short). |
| 0x0B11 | DEF_NOTIFY_MAGICSTUDYFAIL | NotifyMsg_MagicStudyFail (39352) | 0:BYTE cFailCode; 1:BYTE cMagicNum; 2:char[30] name; 32:int iCost; 36:int iReqInt. **40 bytes** (a 3rd int iReqStr is commented out). |
| 0x0B10 | DEF_NOTIFY_MAGICSTUDYSUCCESS | NotifyMsg_MagicStudySuccess (39390) | 0:BYTE cMagicNum; 1:char[30] name. **31 bytes.** |
| 0x0B14 | DEF_NOTIFY_MP | NotifyMsg_MP (39404) | 0:DWORDâ†’(int)m_iMP. **4 bytes.** |
| 0x0B0E | DEF_NOTIFY_NEWGUILDSMAN | NotifyMsg_NewGuildsMan (39422) | 0:char[10] name. **10 bytes.** |
| 0x0B1B | DEF_NOTIFY_PKCAPTURED | NotifyMsg_PKcaptured (39432) | 0:WORD iPKcount; 2:WORD iLevel; 4:char[10] name; 14:DWORD iRewardGold; 18:DWORD iExp. **22 bytes.** |
| 0x0B1A | DEF_NOTIFY_PKPENALTY | NotifyMsg_PKpenalty (39462) | 0:DWORDÃ—8 â†’ iExp,iStr,iVit,iDex,iInt,iMag,iChr,iPKcount. **32 bytes.** |
| 0x0B42 | DEF_NOTIFY_PLAYERSHUTUP | NotifyMsg_PlayerShutUp (39507) | 0:WORD wTime; 2:char[10] name. **12 bytes.** |
| 0x0B33 | DEF_NOTIFY_PLAYERONGAME | NotifyMsg_PlayerStatus(true) (39524) | 0:char[10] name; 10:char[10] mapName; 20:WORD dx; 22:WORD dy. **24 bytes.** |
| 0x0B34 | DEF_NOTIFY_PLAYERNOTONGAME | NotifyMsg_PlayerStatus(false) (39524) | same 24-byte layout (mapName/dx/dy still read, only name used). |
| 0x0B69 | DEF_NOTIFY_QUESTREWARD | NotifyMsg_QuestReward (39552) | 0:short sWho; 2:short sFlag; 4:int iAmount; 8:char[20] rewardName; 28:intâ†’m_iContribution. **32 bytes.** |
| 0x0B45 | DEF_NOTIFY_RATINGPLAYER | NotifyMsg_RatingPlayer (39612) | 0:BYTE cValue; 1:char[10] name; 11:skip 4 bytes (cp+=4, old m_iRating). **15 bytes consumed.** |
| 0x0B24 | DEF_NOTIFY_SERVERCHANGE | NotifyMsg_ServerChange (39640) | 0:char[10] mapName; 10:char[15] worldServerAddr; 25:int worldServerPort. **29 bytes** (reconnects LSock). |
| 0x0B25 | DEF_NOTIFY_SETITEMCOUNT | NotifyMsg_SetItemCount (39683) | 0:WORD sItemIndex; 2:DWORD dwCount; 6:BYTE(bool) bIsItemUseResponse. **7 bytes.** |
| 0x0B2B | DEF_NOTIFY_SHOWMAP | NotifyMsg_ShowMap (39705) | 0:WORD w1; 2:WORD w2. **4 bytes.** |
| 0x0B23 | DEF_NOTIFY_SKILL | NotifyMsg_Skill (39719) | 0:WORDâ†’(short)sSkillIndex; 2:WORDâ†’(short)sValue. **4 bytes.** |
| 0x0B12 | DEF_NOTIFY_SKILLTRAINSUCCESS | NotifyMsg_SkillTrainSuccess (39771) | 0:BYTE cSkillNum; 1:BYTE cSkillLevel. **2 bytes.** |
| 0x0B2A | DEF_NOTIFY_SKILLUSINGEND | NotifyMsg_SkillUsingEnd (39787) | 0:WORD wResult (0/1). **2 bytes** (read, cp not advanced). |
| 0x0B15 | DEF_NOTIFY_SP | NotifyMsg_SP (39804) | 0:DWORDâ†’(int)m_iSP. **4 bytes.** |
| 0x0B29 | DEF_NOTIFY_TOTALUSERS | NotifyMsg_TotalUsers (39821) | 0:WORDâ†’(int)iTotal. **2 bytes.** |
| 0x0B35 | DEF_NOTIFY_WHISPERMODEON | NotifyMsg_WhisperMode(true) (39830) | 0:char[10] name. **10 bytes.** |
| 0x0B36 | DEF_NOTIFY_WHISPERMODEOFF | NotifyMsg_WhisperMode(false) (39830) | 0:char[10] name. **10 bytes.** |
| 0x0A68 | DEF_NOTIFY_MOBKILLS | NotifyMsg_MobKillCount (2930) | **Not in NotifyMsgHandler** â€” dispatched directly from GameRecvMsgHandler (`Game.cpp:3056`) as its own MSGID. 0:BYTE total (read as `(short)*cp` then `cp+=2`, so 1 byte value + 1 pad); then totalÃ—{short iKillCount, short iNextCount, short iLevel, char[20] cNpcName}=26 bytes each. **2 + 26Ã—total bytes.** |
| 0x0B27sub | DEF_NOTIFY_REPAIRALLPRICES | NotifyMsg_RepairAllPrices (44335) | 0:short totalItemRepair; then totalÃ—{BYTE index, short price}=3 bytes each. **2 + 3Ã—total bytes.** (case in handler `Game.cpp:27612`) |

---

## 6. quirks & remake notes (notify-specific)

- **Body anchor is uniform** at payload offset 6; there is no per-notify length field â€” the
  client trusts the frame size and the implicit per-id layout. The remake's notify codec must
  carry the `wMsgType` discriminator and reproduce each fixed layout exactly.

- **Width truncation on the wire.** Several notifies read a wider field than they store:
  `MAGICEFFECTON` reads sMagicEffect/sOwnerH as **DWORD** (4 bytes each) but stores `short`
  (`Game.cpp:39256-39260`); `QUESTCOUNTER` reads an `int` into a `short`. The server writer must
  match the *read* width (4/4/etc.), not the destination width. Preserve the wire widths in the
  table above, not the C variable types.

- **Padding bytes.** `ITEMDEPLETED_ERASEITEM` reads 1 byte (bool) then `cp+=2` (skips a pad byte,
  `Game.cpp:38513-38514`). `ITEMOBTAINED`/`ITEMPURCHASED`/`ITEMTOBANK` skip a leading 1 byte
  (`cp++`) before the name. `DEF_NOTIFY_PARTY` sV1==5 member-list copies 10 bytes but strides 11
  per member (`cp+=11`, `Game.cpp:26734`). `MOBKILLS` reads a 1-byte count but strides 2.
  `RATINGPLAYER` reads cValue(1)+name(10) then skips 4 (old m_iRating). These off-by-one strides
  are load-bearing for frame alignment â€” keep them or fix **both** ends.

- **ITEMOBTAINED vs ITEMPURCHASED vs ITEMTOBANK** are three *different* item layouts (45 / 42 /
  48 bytes). PURCHASED has **no attribute DWORD** and ends with a `wCost` WORD; OBTAINED ends with
  `attribute` DWORD; TOBANK inserts an `itemEffectValue2` short before attribute and a trailing
  `specEffectValue2` byte. Do not unify them blindly.

- **0x0BC0** is decoded as an alias of `ITEMATTRIBUTECHANGE` (0x0BA3); both share one case body.

- **MOBKILLS (0x0A68)** and the login/event MSGIDs are *not* sub-types of MSGID_NOTIFY â€” MOBKILLS
  arrives as its own top-level MSGID and is listed here only because its parser is a `NotifyMsg_*`
  function and the protocol doc cross-references it.

- **No-body cases dominate** (52 of them, Â§4): mostly canned event-list strings / sounds / dialog
  toggles. They still occupy a `wMsgType` value and must round-trip as a 6-byte frame.

- **Discrepancy vs server NetMessages.h** (per protocol doc Â§4.9): the server copy omits some
  client-only ids (`HELDENIANVICTORY` 0x0BEB, `LOTERY_LOST` 0x0BEE, `ANGELIC_STATS` 0x0BF2, etc.).
  Use the **client** list above as the superset for the remake.

### count

- Top-level `case` labels in the `NotifyMsgHandler` switch (depth-1, verified by tab-indent scan
  of `Game.cpp:26084-27828`): **178**. These resolve to ~176 distinct notify ids â€” 0x0BA3 and
  0x0BC0 share one block, and the four `DEF_COMMONTYPE_*` guild labels (0x0A06-0x0A09) reuse the
  notify dispatch. Every one is documented above:
  - Â§2 inline with-body: **~47 ids**
  - Â§3 DEF_NOTIFY_PARTY variable sub-bodies: **1 id, 8 sub-cases**
  - Â§4 zero-body (6-byte header only): **52 ids**
  - Â§5 helper-delegated with-body: **~73 ids** (including the 2 reached via their own MSGID path,
    MOBKILLS 0x0A68 and REPAIRALLPRICES).
- Net: **178 notify cases documented**, of which **~120 parse a body** (with exact byte layout
  tabulated) and **~52 are header-only**. The remaining few are aliases/duplicates noted inline.
