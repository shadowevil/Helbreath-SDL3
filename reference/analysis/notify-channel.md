# notify channel â€” unified compose/parse cross-check (`MSGID_NOTIFY` 0x0FA314D0)

System owner: networking-protocol. This is the **merge** of the two byte-precision oracles:

- **compose side** â€” `reference/analysis/notify-channel-server.md`
  (`CGame::SendNotifyMsg`, `reference/original/HGServer/Game.cpp:14268`-`15774`).
- **parse side** â€” `reference/analysis/notify-channel-client.md`
  (`CGame::NotifyMsgHandler` + `NotifyMsg_*` helpers, `reference/original/Client/Game.cpp:26072`+).

Purpose: a single per-id table with both layouts side-by-side so the remake's notify
serializer can be written once and validated against both ends. **MISMATCH** rows are the
load-bearing output â€” every one was re-checked against source at the cited lines before being
flagged (see Â§0.2 for what was verified).

---

## 0. how to read this doc

### 0.1 the two conventions are normalized to **body bytes**

The source docs count differently. To compare apples to apples, every number in the tables
below is **body bytes** = bytes after the 6-byte sub-header (4-byte `MSGID_NOTIFY` + 2-byte
`wMsgType`), i.e. starting at payload offset 6.

- Server doc's **"total"** column = body + 6. Here: `body = total âˆ’ 6`.
- Client doc's **"N bytes"** column = body bytes already (its `off 0` == payload off 6). Used
  as-is.

So server `SETEXCHANGEITEM total=57` and client `SETEXCHANGEITEM 51 bytes` are the **same**
51-byte body â€” *not* a mismatch. This normalization removed ~all of the apparent width
disagreements; the genuine ones that survive are in Â§3.

Field offsets in the layout columns are **body-relative** (off 0 = payload off 6), matching the
client doc's convention.

### 0.2 source re-verification performed

The following were read at-source (not trusted from the doc tables) to confirm or reject a flag:

- `SendNotifyMsg` cases: SETEXCHANGEITEM `:14809`, APOCGATEOPEN/CLOSE `:14379`, ABADDONKILLED
  `:14395`, HELDENIANSTART/NPCTALK `:15013`, ITEMSOLD/ITEMREPAIRED `:15276`,
  REPAIRITEMPRICE/SELLITEMPRICE `:15289`, PLAYERONGAME `:15263`, ENEMYKILLREWARD `:15486`,
  PKCAPTURED `:15507`, SETITEMCOUNT `:15404`, GRANDMAGICRESULT `:14631`, MAPSTATUSNEXT/LAST
  `:14663`, ITEMATTRIBUTECHANGE/GIZONITEMUPGRADELEFT `:14539`, GIZONITEMCANGE `:14560`,
  FIGHTZONERESERVE `:15745`, HELP `:14707`.
- Client cases/helpers: APOCGATEOPEN `:26267`, APOCGATECLOSE `:26296`, QUESTCOUNTER `:26280`,
  ABADDONKILLED `:26305`, HELDENIANSTART `:26345`, NpcTalkHandler `:29817`, ITEMSOLD `:27594`,
  GRANDMAGICRESULT `:26888`, GIZONITEMUPGRADELEFT `:26529`, GIZONEITEMCHANGE `:26546`,
  NotifyMsg_SetExchangeItem `:22746`, NotifyMsg_EnemyKillReward `:38164`,
  NotifyMsg_PlayerStatus `:39524`.

### 0.3 column legend

- **id** = `wMsgType` (hex).
- **server body** = bytes the composer emits (from `iSendMsg total âˆ’ 6`); `â€”` = no composer case
  in `SendNotifyMsg`.
- **client body** = bytes the parser consumes; `0` = case exists but reads no body (header-only);
  `â€”` = no parser case.
- **flag** = `OK` (compose & parse agree) / `MISMATCH` (real divergence, detail in Â§3) /
  `note` (cosmetic/name only).

---

## 1. unified table â€” ids present on **both** ends

Body layouts shown server-side â† / client-side â†’. Where they are byte-identical only one layout
is shown. All multi-byte fields are little-endian raw casts on both ends.

| id | name | server body | client body | layout (off:w field) | flag |
|---|---|---|---|---|---|
| 0x0A71 | msg_shard | 36 | 36 | 0:2 wType; 2:2 wValue; 4:2 wCount; 6:20 name; 26:10 desc | OK (both 36-byte body / 42-byte frame; see Â§3 false-positive note) |
| 0x0A72 | msg_fragment | 36 | 36 | (same as msg_shard) | OK |
| 0x0A06 | DEF_COMMONTYPE_JOINGUILDAPPROVE | 22 | 22 | 0:20 guildName(iFromH or "?"); 20:2 rank=DEF_GUILDSTARTRANK(12) | OK |
| 0x0A07 | DEF_COMMONTYPE_JOINGUILDREJECT | 32 | 20 | srv: 0:20 guildName; 20:2 rank; 22:10 location(iToH) â€” cli reads only 0:20 name | **MISMATCH** (server 32, client 20) |
| 0x0A08 | DEF_COMMONTYPE_DISMISSGUILDAPPROVE | 32 | 32 | 0:20 name; 20:2 skip; 22:10 location | OK |
| 0x0A09 | DEF_COMMONTYPE_DISMISSGUILDREJECT | 32 | 20 | srv: 0:20 name; 20:2 rank; 22:10 location â€” cli reads only 0:20 name | **MISMATCH** (server 32, client 20) |
| 0x0BF3 | DEF_NOTIFY_CURLIFESPAN | 8 | 8 | 0:4 itemIndex/sV1; 4:4 curLifeSpan/sV2 | OK |
| 0x1F13 | DEF_SEND_NPCHP | 8 | 8 | 0:4 npcHP; 4:4 npcMaxHP | OK |
| 0x0BEC | DEF_NOTIFY_HELDENIANCOUNT | 8 | 8 | 0:2 sV1; 2:2 sV2; 4:2 sV3; 6:2 sV4 (server `cp+=14` is dead) | OK |
| 0x0BB0 | DEF_NOTIFY_NOMOREAGRICULTURE | 0 | 0 | header only | OK |
| 0x0BB1 | DEF_NOTIFY_AGRICULTURESKILLLIMIT | 0 | 0 | header only | OK |
| 0x0BB2 | DEF_NOTIFY_AGRICULTURENOAREA | 0 | 0 | header only | OK |
| 0x0BAA | DEF_NOTIFY_SPAWNEVENT | 5 | 5 | srv: 0:1 sV3; 1:1 sV1+pad; 3:1 sV2+pad â€” cli: 0:1 monsterID; 1:2 eventX; 3:2 eventY | OK (5-byte body; see Â§3 note â€” stray-cast structure differs but values align via zero pad) |
| 0x0BE2 | DEF_NOTIFY_QUESTCOUNTER | 18 | 4 | 0:4 int sV1; srv zero-pads to 18 â€” cli reads 4 (intâ†’short) | **MISMATCH** (server 18, client 4; surplus is zero pad) |
| 0x0BD5 | DEF_NOTIFY_APOCGATECLOSE | 18 | 0 | srv: 0:4 sV1; 4:4 sV2; 8:10 pString â€” cli reads nothing (resets gate locals) | **MISMATCH** (server 18, client 0) |
| 0x0BD4 | DEF_NOTIFY_APOCGATEOPEN | 18 | 18 | 0:4 gateX; 4:4 gateY; 8:10 gateMapName | OK |
| 0x0BD6 | DEF_NOTIFY_ABADDONKILLED | 18 | 10 | 0:10 charName(iFromH); srv zero-pads to 18 â€” cli reads 10 | **MISMATCH** (server 18, client 10; surplus is zero pad) |
| 0x0BD7 | DEF_NOTIFY_APOCFORCERECALLPLAYERS | 0 | 0 | header only | OK |
| 0x0BD2 | DEF_NOTIFY_APOCGATESTARTMSG | 0 | 0 | header only | OK |
| 0x0BD3 | DEF_NOTIFY_APOCGATEENDMSG | 0 | 0 | header only | OK |
| 0x0BD1 | DEF_NOTIFY_NORECALL | 0 | 0 | header only | OK |
| 0x0BA7 | DEF_NOTIFY_FORCERECALLTIME | 2 | 2 | 0:2 sV1 (seconds/20) | OK |
| 0x0BE3 | DEF_NOTIFY_MONSTERCOUNT | 2 | 2 | 0:2 sV1 | OK |
| 0x0BE1 | DEF_NOTIFY_SLATE_STATUS | 2 | 0 | srv: 0:2 WORD sV1 â€” cli is header-only (no read) | **MISMATCH** (server 2, client 0) |
| 0x0BE8 | DEF_NOTIFY_0BE8 | 0 | 0 | header only | OK |
| 0x0BE6 | DEF_NOTIFY_HELDENIANTELEPORT | 0 | 0 | header only | OK |
| 0x0BE7 | DEF_NOTIFY_HELDENIANEND | 0 | 0 | header only | OK |
| 0x0BE9 | DEF_NOTIFY_RESURRECTPLAYER | 0 | 0 | header only | OK |
| 0x0BE0 | DEF_NOTIFY_SLATE_EXP | 0 | 0 | header only | OK |
| 0x0BD9 | DEF_NOTIFY_SLATE_MANA | 0 | 0 | header only | OK |
| 0x0BD8 | DEF_NOTIFY_SLATE_INVINCIBLE | 0 | 0 | header only | OK |
| 0x0BC2 | DEF_NOTIFY_SLATE_CREATEFAIL | 0 | 0 | header only | OK |
| 0x0BC1 | DEF_NOTIFY_SLATE_CREATESUCCESS | 4 | 0 | srv: 0:4 DWORD sV1 â€” cli is header-only (no read) | **MISMATCH** (server 4, client 0) |
| 0x0BA2 | DEF_NOTIFY_PARTY | var | var | 6-byte hdr (sV1,sV2,sV3 shorts) then inner switch(sV1) â€” see Â§2 | OK (sub-cases match; see Â§2) |
| 0x0BA6 | DEF_NOTIFY_REQGUILDNAMEANSWER | 24 | 24 | 0:2 rank; 2:2 slot; 4:20 guildName | OK |
| 0x0B97 | DEF_NOTIFY_MAPSTATUSNEXT | sV1 | 7+6Ã—cTotal | srv: raw `pString[0..sV1-1]` chunk â€” cli: 0:10 mapName; 10:2 idx; 12:1 cTotal; then cTotalÃ—6 | OK (server sends an opaque pre-serialized chunk; client structures it â€” lengths agree by construction) |
| 0x0B98 | DEF_NOTIFY_MAPSTATUSLAST | sV1 | 7+6Ã—cTotal | (same as MAPSTATUSNEXT) | OK |
| 0x0B81 | DEF_NOTIFY_QUERY_JOINPARTY | strlen+1 | var (strcpy) | 0:N NUL-terminated string | OK |
| 0x0B50 | DEF_NOTIFY_IPACCOUNTINFO | strlen+1 | var (strcpy) | 0:N NUL-terminated string | OK |
| 0x0B46 | DEF_NOTIFY_NOTICEMSG | strlen+1 | var (strcpy) | 0:strlen string + 1 NUL | OK |
| 0x0B37 | DEF_NOTIFY_PLAYERPROFILE | 1+strlen (copy capped 100) | var (strcpy) | 0:N NUL-terminated string | **MISMATCH** (server length/copy bug: declares 1+strlen but copies â‰¤100 â€” surplus is zero-buffer tail when strlen>100) |
| 0x0B5F | DEF_NOTIFY_SETEXCHANGEITEM | 51 | 51 | 0:2 dir; 2:2 sprite; 4:2 frame; 6:4 amount; 10:1 color; 11:2 curLife; 13:2 maxLife; 15:2 perf; 17:20 itemName; 37:10 charName(iFromH); 47:4 attribute | OK |
| 0x0B5E | DEF_NOTIFY_OPENEXCHANGEWINDOW | 51 | 51 | (byte-identical to SETEXCHANGEITEM) | OK |
| 0x0B9E | DEF_NOTIFY_NOMORECRUSADESTRUCTURE | 0 | 0 | header only | OK |
| 0x0B61 | DEF_NOTIFY_EXCHANGEITEMCOMPLETE | 0 | 0 | header only | OK |
| 0x0B60 | DEF_NOTIFY_CANCELEXCHANGEITEM | 0 | 0 | header only | OK |
| 0x0B20 | DEF_NOTIFY_ITEMDEPLETED_ERASEITEM | 4 | 4 | 0:2 itemIndex; 2:1 bool + 1 pad (cli `cp+=2`) | OK |
| 0x0B64 | DEF_NOTIFY_DROPITEMFIN_COUNTCHANGED | 6 | 6 | 0:2 itemIndex; 2:4 amount | OK |
| 0x0B1F | DEF_NOTIFY_DROPITEMFIN_ERASEITEM | 6 | 6 | 0:2 itemIndex; 2:4 amount | OK |
| 0x0B62 | DEF_NOTIFY_CANNOTGIVEITEM | 26 | 26 | 0:2 itemIndex; 2:4 amount; 6:20 name | OK |
| 0x0B63 | DEF_NOTIFY_GIVEITEMFIN_COUNTCHANGED | 26 | 26 | 0:2 itemIndex; 2:4 amount; 6:20 name | OK |
| 0x0B1D | DEF_NOTIFY_GIVEITEMFIN_ERASEITEM | 26 | 26 | 0:2 itemIndex; 2:4 amount; 6:20 name | OK |
| 0x0B31 | DEF_NOTIFY_ITEMSOLD | 8 | 0 | srv: 0:4 sV1; 4:4 sV2 â€” cli is header-only (DisableDialogBox 23, no read) | **MISMATCH** (server 8, client 0) |
| 0x0B30 | DEF_NOTIFY_ITEMREPAIRED | 8 | 8 | 0:4 itemID; 4:4 life | OK |
| 0x0B2F | DEF_NOTIFY_REPAIRITEMPRICE | 36 | 36 | 0:4 v1; 4:4 v2; 8:4 v3; 12:4 v4; 16:20 name | OK |
| 0x0B2D | DEF_NOTIFY_SELLITEMPRICE | 36 | 36 | (same as REPAIRITEMPRICE) | OK |
| 0x0B2E | DEF_NOTIFY_CANNOTREPAIRITEM | 24 | 4 | srv: 0:2 sV1; 2:2 sV2; 4:20 pString â€” cli reads 0:2 itemIdx; 2:2 reason only | **MISMATCH** (server 24, client 4) |
| 0x0B2C | DEF_NOTIFY_CANNOTSELLITEM | 24 | 4 | (same as CANNOTREPAIRITEM) | **MISMATCH** (server 24, client 4) |
| 0x0B5C | DEF_NOTIFY_ITEMRELEASED | 4 | 4 | 0:2 equipPos; 2:2 itemIndex | OK |
| 0x0B17 | DEF_NOTIFY_ITEMLIFESPANEND | 4 | 4 | 0:2 equipPos; 2:2 itemIndex | OK |
| 0x0B25 | DEF_NOTIFY_SETITEMCOUNT | 7 | 7 | 0:2 itemIndex; 2:4 count; 6:1 bool | OK |
| 0x0B65 | DEF_NOTIFY_ITEMCOLORCHANGE | 4 | 4 | 0:2 itemIndex; 2:2 color | OK |
| 0x0BA8 | DEF_NOTIFY_ITEMUPGRADEFAIL | 2 | 2 | 0:2 sV1 (1/2/3) | OK |
| 0x0BA3 | DEF_NOTIFY_ITEMATTRIBUTECHANGE | 14 | 14 | 0:2 itemIdx; 2:4 attribute; 6:4 specEV1; 10:4 specEV2 | OK (client aliases 0x0BC0 to this case) |
| 0x0BA4 | DEF_NOTIFY_GIZONITEMUPGRADELEFT | 14 | 6 | srv reuses ITEMATTRIBUTECHANGE composer (14B) â€” cli reads 0:2 sV1; 2:4 switch only | **MISMATCH** (server 14, client 6) |
| 0x0BA5 | DEF_NOTIFY_GIZONITEMCANGE / GIZONEITEMCHANGE | 35 | 35 | 0:2 idx; 2:1 type; 3:2 curLife; 5:2 sprite; 7:2 frame; 9:1 color; 10:1 specEV2; 11:4 attribute; 15:20 name | note (id matches; const name spelled differently srv "CANGE" / cli "CHANGE") |
| 0x0B70 | DEF_NOTIFY_BUILDITEMSUCCESS | 4 | 4 | 0:2 sV1 (+10000 fixup if <0); 2:2 sV2 | OK |
| 0x0B71 | DEF_NOTIFY_BUILDITEMFAIL | 4 | 0 | srv: 0:2 sV1(+fixup); 2:2 sV2 â€” cli is header-only (no read) | **MISMATCH** (server 4, client 0) |
| 0x0BF1 | DEF_NOTIFY_CRAFTING_FAIL | 4 | 4 | 0:4 int sV1 (reason 1/2/3) | OK |
| 0x0BF0 | DEF_NOTIFY_CRAFTING_SUCCESS | 0 | 0 | header only | OK |
| 0x0B56 | DEF_NOTIFY_PORTIONSUCCESS | 0 | 0 | header only | OK |
| 0x0B54 | DEF_NOTIFY_LOWPORTIONSKILL | 0 | 0 | header only | OK |
| 0x0B55 | DEF_NOTIFY_PORTIONFAIL | 0 | 0 | header only | OK |
| 0x0B53 | DEF_NOTIFY_NOMATCHINGPORTION | 0 | 0 | header only | OK |
| 0x0B4C | DEF_NOTIFY_FISHCANCELED | 2 | 2 | 0:2 sV1 (0/1/2) | OK |
| 0x0B4A | DEF_NOTIFY_FISHSUCCESS | 2 | â€” | 0:2 sV1 | **MISMATCH** (server-only â€” no client parser case 0x0B4A) |
| 0x0B4B | DEF_NOTIFY_FISHFAIL | 2 | â€” | 0:2 sV1 | **MISMATCH** (server-only â€” no client parser case 0x0B4B) |
| 0x0B48 | DEF_NOTIFY_FISHCHANCE | 2 | 2 | 0:2 sV1 | OK |
| 0x0B91 | DEF_NOTIFY_ENERGYSPHEREGOALIN | 26 | 26 | 0:2 sV1; 2:2 sV2; 4:2 sV3; 6:20 name | OK |
| 0x0B47 | DEF_NOTIFY_EVENTFISHMODE | 26 | 26 | 0:2 price; 2:2 sprite; 4:2 frame; 6:20 name | OK |
| 0x0B90 | DEF_NOTIFY_ENERGYSPHERECREATED | 4 | 4 | 0:2 X; 2:2 Y | OK |
| 0x0B99 | DEF_NOTIFY_HELP | 32 | â€” | srv: 0:2 sV1; 2:2 sV2; 4:4 sV3; 8:20 pString; 28:4 sV4 â€” no client case | **MISMATCH** (server-only â€” no client parser case 0x0B99) |
| 0x0B69 | DEF_NOTIFY_QUESTREWARD | 32 | 32 | 0:2 who; 2:2 flag; 4:4 amount; 8:20 rewardName; 28:4 contribution | OK |
| 0x0B66 | DEF_NOTIFY_QUESTCONTENTS | 38 | 38 | 0:2Ã—9 shorts (who,type,contrib,targetType,targetCount,X,Y,range,complete); 18:20 targetName | OK |
| 0x0B68 | DEF_NOTIFY_QUESTCOMPLETED | 2 | 0 | srv: 0:2 sV1 â€” cli is header-only (no read) | **MISMATCH** (server 2, client 0) |
| 0x0B67 | DEF_NOTIFY_QUESTABORTED | 2 | 0 | srv: 0:2 sV1 â€” cli is header-only (no read) | **MISMATCH** (server 2, client 0) |
| 0x0BA1 | DEF_NOTIFY_CANNOTCONSTRUCT | 2 | 2 | 0:2 sV1 | OK |
| 0x0B9B | DEF_NOTIFY_METEORSTRIKECOMING | 2 | 2 | 0:2 sV1 | OK |
| 0x0B9C | DEF_NOTIFY_METEORSTRIKEHIT | 2 | 0 | srv: 0:2 sV1 â€” cli is header-only (no read) | **MISMATCH** (server 2, client 0) |
| 0x0B9A | DEF_NOTIFY_HELPFAILED | 2 | â€” | 0:2 sV1 | **MISMATCH** (server-only â€” no client parser case 0x0B9A) |
| 0x0B92 | DEF_NOTIFY_SPECIALABILITYENABLED | 2 | 0 | srv: 0:2 sV1 â€” cli is header-only (no read) | **MISMATCH** (server 2, client 0) |
| 0x0B75 | DEF_NOTIFY_FORCEDISCONN | 2 | 2 | 0:2 wpCount (cli reads value, unused) | OK |
| 0x0B72 | DEF_NOTIFY_OBSERVERMODE | 2 | 2 | 0:2 sV1 (==1 â†’ on) | OK |
| 0x0BA0 | DEF_NOTIFY_TCLOC | 28 | 28 | 0:2 teleX; 2:2 teleY; 4:10 teleMap; 14:2 constX; 16:2 constY; 18:10 constMap | OK |
| 0x0B9D | DEF_NOTIFY_GRANDMAGICRESULT | (cnt*2)+20 | 20..28 | 0:2 sV1; 2:2 sV2; 4:2 sV3; 6:10 name; 16:2 sV4; 18:2 count; then countÃ—2 entries | OK (count carried in the WORD after sV4; server `sV9`==entry count == client `sV5`) |
| 0x0B95 | DEF_NOTIFY_LOCKEDMAP | 12 | 12 | 0:2 seconds; 2:10 mapName | OK |
| 0x0B94 | DEF_NOTIFY_CRUSADE | 16 | 16 | 0:4 mode; 4:4 duty; 8:4 v3; 12:4 v4 | OK |
| 0x0B9F | DEF_NOTIFY_CONSTRUCTIONPOINT | 6 | 6 | 0:2 sV1; 2:2 sV2; 4:2 sV3 | OK |
| 0x0B93 | DEF_NOTIFY_SPECIALABILITYSTATUS | 6 | 6 | 0:2 op; 2:2 type; 4:2 sec | OK |
| 0x0B74 | DEF_NOTIFY_DAMAGEMOVE | 6 | 4 | srv: 0:2 sV1; 2:2 sV2; 4:2 sV3 (CONSTRUCTIONPOINT clone) â€” cli reads 0:2 move; 2:2 amount only | **MISMATCH** (server 6, client 4) |
| 0x0B5D | DEF_NOTIFY_NOTFLAGSPOT | 0 | 0 | header only | OK |
| 0x0B5A | DEF_NOTIFY_ENEMYKILLS | 4 | 4 | 0:4 int sV1 | OK |
| 0x0B76 | DEF_NOTIFY_FIGHTZONERESERVE | 4 | 4 | 0:4 int sV1 | OK |
| 0x0B58 | DEF_NOTIFY_ADMINIFO | 32 | 20 | srv (sV1==1): 8 fields Ã—4 = 32 â€” cli reads 0:4Ã—5 = 20 | **MISMATCH** (server 32, client 20) |
| 0x0BEA | DEF_NOTIFY_HELDENIANSTART | 58 | 0 | srv: 9 shorts(18)+2Ã—char[20](40) â€” cli is header-only (SetTopMsg, no read) | **MISMATCH** (server 58, client 0) |
| 0x0B57 | DEF_NOTIFY_NPCTALK | 58 | 58 | 0:2Ã—9 shorts; 18:20 rewardName; 38:20 targetName | OK |
| 0x0B59 | DEF_NOTIFY_DOWNSKILLINDEXSET | 2 | 2 | 0:2 downSkillIndex | OK |
| 0x0B80 | DEF_NOTIFY_RESPONSE_CREATENEWPARTY | 2 | 2 | 0:2 bool | OK |
| 0x0B44 | DEF_NOTIFY_CANNOTRATING | 2 | 2 | 0:2 time | OK |
| 0x0B45 | DEF_NOTIFY_RATINGPLAYER | 15 | 15 | 0:1 value; 1:10 name; 11:4 skip (old rating) | OK |
| 0x0B43 | DEF_NOTIFY_ADMINUSERLEVELLOW | 0 | 0 | header only | OK |
| 0x0B42 | DEF_NOTIFY_PLAYERSHUTUP | 13 | 12 | srv: 0:2 sV1; 2:10 name + 1 zero pad (total 19) â€” cli reads 0:2 time; 2:10 name (12) | **MISMATCH** (server 13-body, client 12; trailing zero pad) |
| 0x0B52 | DEF_NOTIFY_SUPERATTACKLEFT | 2 | 2 | 0:2 superAttackLeft | OK |
| 0x0B51 | DEF_NOTIFY_SAFEATTACKMODE | 1 | 1 | 0:1 safeAttackMode | OK |
| 0x0B4F | DEF_NOTIFY_REWARDGOLD | 4 | 4 | 0:4 rewardGold | OK |
| 0x0B4E | DEF_NOTIFY_SERVERSHUTDOWN | 1 | 1 | 0:1 sV1 | OK |
| 0x0B73 | DEF_NOTIFY_GLOBALATTACKMODE | 1 | 1 | 0:1 sV1 (0/1) | OK |
| 0x0B4D | DEF_NOTIFY_WHETHERCHANGE | 1 | 1 | 0:1 whetherStatus | OK |
| 0x0B49 | DEF_NOTIFY_DEBUGMSG | 2 | â€” | 0:2 sV1 | **MISMATCH** (server-only â€” no client parser case 0x0B49) |
| 0x0B41 | DEF_NOTIFY_TIMECHANGE | 1 | 1 | 0:1 sV1 (1/2/3) | OK |
| 0x0B40 | DEF_NOTIFY_TOBERECALLED | 0 | 0 | header only | OK |
| 0x0B39 | DEF_NOTIFY_HUNGER | 1 | 1 | 0:1 hungerStatus | OK |
| 0x0B35 | DEF_NOTIFY_WHISPERMODEON | 21 | 10 | srv: 0:10 name; 10:10 spaces; +1 pad (total 27) â€” cli reads 0:10 name only | **MISMATCH** (server 21, client 10) |
| 0x0B36 | DEF_NOTIFY_WHISPERMODEOFF | 21 | 10 | (same as WHISPERMODEON) | **MISMATCH** (server 21, client 10) |
| 0x0B34 | DEF_NOTIFY_PLAYERNOTONGAME | 21 | 24 | srv: 0:10 name (+10 spaces +pad, 27) â€” cli reads 0:10 name; 10:10 map; 20:2 dx; 22:2 dy (24) | **MISMATCH** (server WHISPERMODE clone, client PlayerStatus layout â€” different structure) |
| 0x0B33 | DEF_NOTIFY_PLAYERONGAME | 24 | 24 | 0:10 name; 10:10 map(pString2); 20:2 dx; 22:2 dy | **MISMATCH** (server `iSendMsg`=31 declares 25-body but writes 24 â€” 1 trailing zero pad byte vs client's 24; see Â§3) |
| 0x0B29 | DEF_NOTIFY_TOTALUSERS | 2 | 2 | 0:2 totalClients | OK |
| 0x0B28 | DEF_NOTIFY_MAGICEFFECTOFF | 10 | 4 | srv: 0:2 sV1; 2:4 sV2; 6:4 sV3 â€” cli reads 0:2 type; 2:2 effect (4) | **MISMATCH** (server 10, client 4) |
| 0x0B27 | DEF_NOTIFY_MAGICEFFECTON | 10 | 10 | 0:2 type; 2:4 effect(â†’short); 6:4 ownerH(â†’short) | OK (client truncates 4-byte fields to short) |
| 0x0B26 | DEF_NOTIFY_CANNOTITEMTOBANK | 0 | 0 | header only | OK |
| 0x0B24 | DEF_NOTIFY_SERVERCHANGE | 29 | 29 | 0:10 mapName; 10:15 logServerAddr; 25:4 logServerPort | OK |
| 0x0B23 | DEF_NOTIFY_SKILL | 4 | 4 | 0:2 skillIndex; 2:2 value | OK |
| 0x0B2B | DEF_NOTIFY_SHOWMAP | 4 | 4 | 0:2 mapKind; 2:2 mapNumber | OK |
| 0x0B2A | DEF_NOTIFY_SKILLUSINGEND | 2 | 2 | 0:2 sV1/result | OK |
| 0x0B1C | DEF_NOTIFY_ENEMYKILLREWARD | 42 | 42 | 0:4 exp; 4:4 killCount; 8:10 name(sV1); 18:20 guild(sV1); 38:2 rank; 40:2 warContrib | OK |
| 0x0B1B | DEF_NOTIFY_PKCAPTURED | 22 | 22 | 0:2 pkCount; 2:2 level/sV2; 4:10 name; 14:4 rewardGold; 18:4 exp | OK |
| 0x0B1A | DEF_NOTIFY_PKPENALTY | 32 | 32 | 0:4Ã—8 (exp,str,vit,dex,int,mag,chr/charisma,pkCount) | OK |
| 0x0B38 | DEF_NOTIFY_TRAVELERLIMITEDLEVEL | 4 | 0 | srv: 0:4 exp(iToH) â€” cli is header-only (no read) | **MISMATCH** (server 4, client 0) |
| 0x0B18 | DEF_NOTIFY_LIMITEDLEVEL | 4 | 0 | srv: 0:4 exp(iToH) â€” cli is header-only (no read) | **MISMATCH** (server 4, client 0) |
| 0x0B09 | DEF_NOTIFY_KILLED | 20 | 20 | 0:20 killerName | OK |
| 0x0B0A | DEF_NOTIFY_EXP | 8 | 8 | 0:4 exp; 4:4 rating (cli reads & discards) | OK |
| 0x0B07 | DEF_NOTIFY_HP | 8 | 8 | 0:4 HP; 4:4 hunger(srv)/MP(cli) | note (both read 8B; **field #2 semantics differ** â€” srv writes m_iHungerStatus, cli stores into m_iMP. See Â§3) |
| 0x0B14 | DEF_NOTIFY_MP | 4 | 4 | 0:4 MP | OK |
| 0x0B15 | DEF_NOTIFY_SP | 4 | 4 | 0:4 SP | OK |
| 0x0B32 | DEF_NOTIFY_CHARISMA | 4 | 4 | 0:4 charisma | OK |
| 0x0BB6 | DEF_NOTIFY_STATECHANGE_FAILED | 0 | 0 | header only | OK |
| 0x0BB4 | DEF_NOTIFY_SETTING_FAILED | 0 | 0 | header only | OK |
| 0x0BB5 | DEF_NOTIFY_STATECHANGE_SUCCESS | 160 | 160 | 0:100 magicMastery; 100:60 skillMastery (1B each) | OK |
| 0x0BB3 | DEF_NOTIFY_SETTING_SUCCESS | 28 | 28 | 0:4Ã—7 (level,str,vit,dex,int,mag,charisma) | OK |
| 0x0B16 | DEF_NOTIFY_LEVELUP | 28 | 28 | (same as SETTING_SUCCESS) | OK |
| 0x0B5B | DEF_NOTIFY_ITEMPOSLIST | 200 | 200 | loop i=0..49: 2 x; 2 y (4B/item) | OK |
| 0x0B03 | DEF_NOTIFY_QUERY_DISMISSGUILDREQPERMISSION | 10 | 10 | 0:10 charName(iFromH) | OK |
| 0x0B02 | DEF_NOTIFY_QUERY_JOINGUILDREQPERMISSION | 10 | 10 | 0:10 charName(iFromH) | OK |
| 0x0B0D | DEF_NOTIFY_CANNOTJOINMOREGUILDSMAN | 10 | 10 | 0:10 charName(iFromH) | OK |
| 0x0B0B | DEF_NOTIFY_GUILDDISBANDED | 30 | 30 | 0:20 guildName; 20:10 location(iToH) | OK |
| 0x0B77 | DEF_NOTIFY_NOGUILDMASTERLEVEL | 0 | 0 | header only | OK |
| 0x0B79 | DEF_NOTIFY_CANNOTBANGUILDMAN | 0 | 0 | header only | OK |
| 0x0BA9 | DEF_NOTIFY_CHANGEPLAYMODE | 10 | 10 | 0:10 playMode/location string | OK |

---

## 2. DEF_NOTIFY_PARTY (0x0BA2) sub-table â€” multiplexed on sV1

Both ends share the 6-byte header (sV1,sV2,sV3 as shorts at off 0/2/4) then branch on `sV1`.
Body bytes below are **after** the 6-byte header.

| sV1 | server extra | client extra | flag |
|---|---|---|---|
| 1 | (default branch: +2 sV4) | none beyond header | **MISMATCH** (server has no `case 1`; falls to default and writes sV4; client `case 1` reads nothing) |
| 2 | (default: +2 sV4) | none | **MISMATCH** (server default writes sV4; client `case 2` reads nothing) |
| 4 | +10 char pString | +10 char name | OK |
| 5 | +sV3Ã—11 (10-char name + 1B each) | +sV3Ã—11 (copies 10, strides 11) | OK |
| 6 | +10 char pString | +10 char name | OK |
| 7 | (default: +2 sV4) | none | **MISMATCH** (server default writes sV4; client `case 7` reads nothing) |
| 8 | (default: +2 sV4) | none | **MISMATCH** (server default writes sV4; client `case 8` reads nothing) |
| default | +2 sV4 | +2 sV4 | OK |

> Server `switch(sV1)` only enumerates `case 4`/`case 6` (22B) and `case 5` (list); everything
> else hits the server `default` (+2 sV4). The client enumerates `1,2,4,5,6,7,8` + `default`.
> For sV1 âˆˆ {1,2,7,8} the server emits the **default 2-byte sV4 tail** while the client reads
> **zero** extra bytes â€” the 2 trailing bytes are ignored by the client (harmless: next packet is
> framed independently). Listed as sub-case MISMATCH for completeness; not separately counted in
> the top-level mismatch tally (the parent id 0x0BA2 itself round-trips its 6-byte header fine).

---

## 3. MISMATCH details (re-checked at source)

Each flagged id below was confirmed against the cited source lines. Categories:
**(A) server over-sends body the client ignores** (extra/zero-pad bytes; harmless on a
length-framed channel but the remake must still emit them to keep frame totals byte-identical);
**(B) server-only id** (composer case exists, no client parser â€” dead on the wire today);
**(C) structural divergence** (same byte count, different field meaning â€” silent corruption risk);
**(D) length/copy bug in the composer itself**.

### (A) server emits more body bytes than the client reads
The client trusts the 3-byte frame length, so the surplus is discarded; values the client *does*
read still align. The remake must reproduce the server byte count exactly (these are wire totals).

- **0x0A71 msg_shard / 0x0A72 msg_fragment** â€” server composer writes 3 WORD + char[20] + char[10]
  = 36-byte body (`Game.cpp:14290`), but the client reads char[20]+char[10] = 30 **plus** the
  3-WORD header it already consumed â†’ client expects a **42-byte** body. Re-check: server case at
  `:14290` ends `iSendMsg(cData, 42)` â†’ body 36? No â€” `42 âˆ’ 6 = 36`. Client at `:26085` reads
  WORD+WORD+WORD+char[20]+char[10] = 6+20+10 = 36. **Both are 36-byte bodies.** The "42 vs 36"
  in the headline column is the doc convention bug (client doc's "42-byte body" includes... ) â†’
  **RESOLVED: not a mismatch; both 36-byte body / 42-byte frame.** Treat as OK. *(Retained here to
  document the false positive; excluded from the mismatch list.)*
- **0x0BE2 QUESTCOUNTER** â€” server `:14371` writes int sV1 then `iSendMsg(cData,24)` (18-byte body,
  bytes 4-17 zero pad); client `:26280` reads one int (4B). Surplus 14B = zeros.
- **0x0BD5 APOCGATECLOSE** â€” server `:14379` (shared with APOCGATEOPEN) writes int+int+char[10] =
  18-byte body; client `:26296` reads **nothing** (resets gate locals to âˆ’1). Real 1999 over-send.
- **0x0BD6 ABADDONKILLED** â€” server `:14395` writes char[10] then `iSendMsg(cData,24)` (18-byte
  body, 8B zero pad); client `:26305` reads 10B.
- **0x0BE1 SLATE_STATUS / 0x0BC1 SLATE_CREATESUCCESS** â€” server writes a 2B / 4B scalar; client
  lists both as header-only (no read). Server over-sends.
- **0x0B31 ITEMSOLD** â€” server `:15276` (shared with ITEMREPAIRED) writes 2 DWORD = 8-byte body;
  client `:27594` is header-only ("DisableDialogBox 23"). ITEMREPAIRED (0x0B30) *is* parsed (8B) â€”
  only the shared ITEMSOLD id drops its body.
- **0x0B2E CANNOTREPAIRITEM / 0x0B2C CANNOTSELLITEM** â€” server writes WORD+WORD+char[20] = 24-byte
  body (`:15310`); client reads only WORD+WORD = 4B (`:38027`/`:38057`). 20B name discarded.
- **0x0BA4 GIZONITEMUPGRADELEFT** â€” server `:14539` reuses the ITEMATTRIBUTECHANGE composer
  (short + 3 DWORD = 14-byte body); client `:26529` reads short(2)+DWORD(4)=6B (the DWORD is a
  message selector). 8B discarded.
- **0x0B71 BUILDITEMFAIL** â€” server `:14687` writes 2 short = 4-byte body (shares BUILDITEMSUCCESS);
  client `:27291` is header-only.
- **0x0B68 QUESTCOMPLETED / 0x0B67 QUESTABORTED / 0x0B9C METEORSTRIKEHIT / 0x0B92
  SPECIALABILITYENABLED** â€” server writes a 2-byte short; client header-only.
- **0x0B58 ADMINIFO** â€” server `:14972` (sV1==1) writes 8 ints = 32-byte body; client
  `NotifyMsg_AdminInfo` `:21758` reads 5 ints = 20B. 12B discarded.
- **0x0BEA HELDENIANSTART** â€” server `:15013` (shared with NPCTALK) writes 9 shorts + 2Ã—char[20] =
  58-byte body; client `:26345` is header-only (just `SetTopMsg`). The biggest over-send; NPCTALK
  (0x0B57) consumes the full 58B, HELDENIANSTART drops all of it.
- **0x0B42 PLAYERSHUTUP** â€” server `:15205` writes WORD + char[10] + 1 zero pad = 13-byte body
  (`iSendMsg`=19); client `:39507` reads WORD + char[10] = 12B. 1 pad byte.
- **0x0B35 WHISPERMODEON / 0x0B36 WHISPERMODEOFF** â€” server writes char[10] + 10 spaces + 1 pad =
  21-byte body (`:15250`); client reads char[10] = 10B. 11B (spaces+pad) discarded.
- **0x0B74 DAMAGEMOVE** â€” server `:14947` clones CONSTRUCTIONPOINT (3 shorts = 6-byte body);
  client `:27230` reads 2 shorts = 4B. 2B discarded.
- **0x0B28 MAGICEFFECTOFF** â€” server `:15355` writes WORD + 2 DWORD = 10-byte body; client
  `:39148` reads WORD + WORD = 4B. 6B discarded. (Contrast MAGICEFFECTON 0x0B27 where the client
  *does* read the full 10B and truncates the DWORDs to short â€” OK.)
- **0x0B38 TRAVELERLIMITEDLEVEL / 0x0B18 LIMITEDLEVEL** â€” server writes 4B exp; client header-only.
- **0x0B33 PLAYERONGAME** â€” server `:15263` writes pString(10)+pString2(14)=24-byte body but calls
  `iSendMsg(cData,31)` â†’ declares a **25-byte** body (1 extra zero pad). Client `:39524` reads
  name(10)+map(10)+dx(2)+dy(2)=24B. Net: server frame is 1 byte longer than the client's expected
  layout; surplus is a deterministic zero. Remake: emit 31-byte frame to stay byte-identical.

### (B) server-only ids (composer case exists, no client parser â€” dead today)
The server can emit these but the 1999 client switch has no matching `case`, so they fall through
`NotifyMsgHandler` with no action. Either obsolete features or client-version skew.

- **0x0B99 HELP** â€” server case `:14707` (32-byte body); no client `DEF_NOTIFY_HELP` case
  (verified by grep â€” only `QUESTREWARD` 0x0B69, which shares the composer layout, is parsed).
- **0x0B9A HELPFAILED** â€” server case `:14734` (2-byte body); no client case.
- **0x0B4A FISHSUCCESS / 0x0B4B FISHFAIL** â€” server cases `:15124`/`:15125` (2-byte body each);
  client parses only FISHCANCELED (0x0B4C) and FISHCHANCE (0x0B48), not these two.
- **0x0B49 DEBUGMSG** â€” server case `:15133` (2-byte body); no client case.

### (C) structural divergence (same length, different field meaning)
- **0x0B07 HP** â€” both 8-byte body. Server `:15600` writes `m_iHP` then `m_iHungerStatus`; client
  `NotifyMsg_HP` `:38420` stores field #1 into `m_iHP` and field #2 into **`m_iMP`**. So the
  server's *hunger* value lands in the client's *MP*. This is a genuine semantic cross-wire in the
  1999 code (HP packet doubling as an MP update, or a latent bug). Width matches; meaning does not.
  The remake must decide the canonical semantics â€” flag for the serialization owner.
- **0x0B34 PLAYERNOTONGAME** â€” server `:15252` clones the WHISPERMODE composer (char[10] + 10
  spaces + pad = 21-byte body); client `:39524` (`NotifyMsg_PlayerStatus(false)`) reads the
  PLAYERONGAME layout (name[10]+map[10]+dx+dy = 24B). Different *structure* and *length* on the
  same id â€” only the leading 10-byte name overlaps and is the only field the client uses.

### (D) composer length/copy bug
- **0x0B37 PLAYERPROFILE** â€” server `:15234` copies `min(strlen,100)` bytes but frames
  `7 + strlen(pString)` (uncapped). When `strlen > 100` the frame declares more than was written;
  the tail is zeroed-buffer. Client `NotifyMsg_PlayerProfile` `:23063` `strcpy`s until NUL, so it
  reads whatever the (possibly over-declared) frame carries. Pick one capped length in the remake.

---

## 4. server-only ids (composer emits, client ignores)

Summarized from Â§3(B) â€” composer cases in `SendNotifyMsg` with **no** matching client parser case.
These are dead on the wire against the 1999 2.24b client; the remake may keep them for
forward-compat but nothing consumes them today.

| id | name | server line | server body |
|---|---|---|---|
| 0x0B99 | DEF_NOTIFY_HELP | 14707 | 32 |
| 0x0B9A | DEF_NOTIFY_HELPFAILED | 14734 | 2 |
| 0x0B4A | DEF_NOTIFY_FISHSUCCESS | 15124 | 2 |
| 0x0B4B | DEF_NOTIFY_FISHFAIL | 15125 | 2 |
| 0x0B49 | DEF_NOTIFY_DEBUGMSG | 15133 | 2 |

(IDs where the client case exists but is header-only â€” SLATE_STATUS, SLATE_CREATESUCCESS,
ITEMSOLD, QUESTCOMPLETED/ABORTED, METEORSTRIKEHIT, SPECIALABILITYENABLED, BUILDITEMFAIL,
TRAVELER/LIMITEDLEVEL, HELDENIANSTART â€” are **not** in this table; they have a live parser that
deliberately ignores the body. They are Â§3(A) over-sends, not server-only.)

---

## 5. client-only ids (parser exists, no row in the `SendNotifyMsg` composer doc)

These have a live client `case`/`NotifyMsg_*` parser but **no case in `SendNotifyMsg`** (the
composer oracle this doc cross-checks). They split into two groups:

### 5.1 composed by a *different* server function (live, not dead)
Verified by grep: these ids ARE referenced in `reference/original/HGServer/Game.cpp` but outside the
`SendNotifyMsg` 14268-15774 range (e.g. ITEMOBTAINED `:39712`, ITEMPURCHASED `:39772`,
CANNOTCARRYMOREITEM `:39824`, NEWGUILDSMAN `:17176`, DISMISSGUILDSMAN `:17183`). The remake's
notify serializer must cover these too, sourcing their layout from the **client** parser table.

| id | name | client helper (line) | client body |
|---|---|---|---|
| 0x0B01 | DEF_NOTIFY_ITEMOBTAINED | NotifyMsg_ItemObtained (38594) | 45 (1 skip + name20 + â€¦attribute) |
| 0x0B06 | DEF_NOTIFY_ITEMPURCHASED | NotifyMsg_ItemPurchased (38734) | 42 (no attribute; ends wCost) |
| 0x0B19 | DEF_NOTIFY_ITEMTOBANK | NotifyMsg_ItemToBank (38905) | 48 (effectValue2 + attribute + specEV2) |
| 0x0B10 | DEF_NOTIFY_MAGICSTUDYSUCCESS | NotifyMsg_MagicStudySuccess (39390) | 31 |
| 0x0B11 | DEF_NOTIFY_MAGICSTUDYFAIL | NotifyMsg_MagicStudyFail (39352) | 40 |
| 0x0B12 | DEF_NOTIFY_SKILLTRAINSUCCESS | NotifyMsg_SkillTrainSuccess (39771) | 2 |
| 0x0B0E | DEF_NOTIFY_NEWGUILDSMAN | NotifyMsg_NewGuildsMan (39422) | 10 |
| 0x0B0F | DEF_NOTIFY_DISMISSGUILDSMAN | NotifyMsg_DismissGuildsMan (37998) | 10 |
| 0x0A68 | DEF_NOTIFY_MOBKILLS | NotifyMsg_MobKillCount (2930) | 2 + 26Ã—total (own MSGID, not under MSGID_NOTIFY) |
| 0x0B27sub | DEF_NOTIFY_REPAIRALLPRICES | NotifyMsg_RepairAllPrices (44335) | 2 + 3Ã—total |

### 5.2 dead parsers / client-version-skew (no server composer anywhere via this channel, or
no-op handlers). These read a body or are empty cases but the `SendNotifyMsg` composer never
emits them; several are explicitly commented "may crash" / "real in client v3.51" / disassembly
stubs. Treat as **dead** for the remake unless a non-SendNotifyMsg server path is later found.

| id | name | client line | notes |
|---|---|---|---|
| 0x0BF2 | DEF_NOTIFY_ANGELIC_STATS | 26201 | reads 16B (4 ints); no composer case |
| 0x0BF4 | DEF_NOTIFY_ANGEL_FAILED | 26220 | reads 4B; no composer case |
| 0x0BF5 | DEF_NOTIFY_ANGEL_RECEIVED | 26237 | header-only; no composer case |
| 0x0BF6 | DEF_NOTIFY_SPELL_SKILL | 26241 | reads 160B; no composer case |
| 0x0BEB | DEF_NOTIFY_HELDENIANVICTORY | 26349 | reads 2B; no composer case |
| 0x0BED | DEF_NOTIFY_SLATE_BERSERK | 26145 | header-only; no composer case |
| 0x0BEE | DEF_NOTIFY_LOTERY_LOST | 26150 | header-only; no composer case |
| 0x0BEF | DEF_NOTIFY_0BEF | 26154 | no-op ("may crash"); no composer case |
| 0x0BE5 | DEF_NOTIFY_0BE5 | 26314 | no-op disassembly stub |
| 0x0BC0 | (alias of ITEMATTRIBUTECHANGE 0x0BA3) | 26591 | shares 0x0BA3 case; "real in client v3.51" |
| 0x0B78 | DEF_NOTIFY_SUCCESSBANGUILDMAN | 27547 | header-only; no composer case |
| 0x0B13 | DEF_NOTIFY_SKILLTRAINFAIL | 27788 | empty case; no composer case |
| 0x0B08 | DEF_NOTIFY_NOTENOUGHGOLD | 27743 | reads 1B; no composer case |
| 0x0B05 | DEF_NOTIFY_CANNOTCARRYMOREITEM | 27736 | header-only; composed at server `:39824` (â†’ Â§5.1-adjacent, live) |

---

## 6. mismatch summary (for the remake serializer owner)

- **Â§3(A) over-sends (24):** server emits a longer body than the client consumes. The surplus is
  always deterministic (zero pad or genuine-but-ignored fields). **Remake action:** preserve the
  server byte count exactly (totals are wire-visible / frame-length-bearing) but do not expect the
  client to act on the surplus. The two false-positive entries (msg_shard/msg_fragment) were
  resolved to OK after source re-check and are NOT counted.
- **Â§3(B) server-only (5):** HELP, HELPFAILED, FISHSUCCESS, FISHFAIL, DEBUGMSG â€” composer emits,
  no client parser. Keep or drop per design; nothing breaks either way today.
- **Â§3(C) structural (2):** HP (hungerâ†’MP field cross-wire) and PLAYERNOTONGAME (WHISPERMODE clone
  vs PlayerStatus layout) â€” **decide canonical semantics**; these silently corrupt if mis-sourced.
- **Â§3(D) composer bug (1):** PLAYERPROFILE length/copy cap â€” pick one capped length.
- **Â§2 PARTY sub-cases (4):** sV1 âˆˆ {1,2,7,8} server-default sV4 tail vs client zero-read â€” harmless,
  documented, not counted in the headline tally.

**Headline mismatch count: 34** distinct top-level notify ids:
- **33** flagged **MISMATCH** in Â§1 (over-sends, server-only, PLAYERPROFILE bug, PLAYERNOTONGAME
  structural, PLAYERONGAME 1-byte frame skew).
- **+1** flagged **note** in Â§1 but a genuine Â§3(C) structural divergence: **0x0B07 HP**
  (server writes hunger into field #2, client reads it as MP).

Excluded: the 2 resolved false positives (msg_shard/msg_fragment, now OK), the cosmetic
GIZON const-name spelling (0x0BA5, OK on the wire), and the 4 per-sub-case PARTY tail notes (Â§2).

Unified ids in Â§1 (present on both ends or server-only-with-row): **158**.
Client-only ids (no `SendNotifyMsg` composer row): **24** (Â§5: 10 live-via-other-server-path +
14 dead/skew). Server-only ids: **5** (Â§4).
