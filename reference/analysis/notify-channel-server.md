# server notify channel (`MSGID_NOTIFY` â†’ `CGame::SendNotifyMsg`)

System owner: networking-protocol. Scope: the **entire** server-side notify composer
`CGame::SendNotifyMsg` (`reference/original/HGServer/Game.cpp:14268`-`15774`) plus the few helper
composers it shares state with. This is the byte-precision oracle for the remake's
notify channel (wire-compat mandate, see `reference/analysis/networking-protocol.md` Â§1.3).

All `MSGID_NOTIFY` packets share **one MSGID** and discriminate on `wMsgType`
(the `DEF_NOTIFY_*` / `msg_*` / a handful of `DEF_COMMONTYPE_*` / `DEF_SEND_NPCHP` ids).
This is the serverâ†’client mirror of the `DEF_COMMONTYPE_*` request channel in Â§4.3 of the
protocol doc.

## 0. framing & invariants (read first)

Function signature (`Game.cpp:14268`):

```c
void CGame::SendNotifyMsg(int iFromH, int iToH, WORD wMsgType,
    DWORD sV1, DWORD sV2, DWORD sV3, char * pString,
    DWORD sV4, DWORD sV5, DWORD sV6, DWORD sV7, DWORD sV8, DWORD sV9, char * pString2)
```

- `iToH` is the recipient client handle. **Guard:** `if (m_pClientList[iToH] == 0) return;` (`:14277`).
- Scratch buffer `char cData[1000]` is **zeroed** every call (`ZeroMemory`, `:14279`). Any
  field a case does not explicitly write is therefore sent as `0x00`. Cases that bump `cp`
  without writing (e.g. HELDENIANCOUNT's trailing `cp += 14`) emit zero padding.
- Fixed 6-byte sub-header (`Game.cpp:14281-14286`):

```
payload off  size  field        value / source
0            4     dwMsgID      MSGID_NOTIFY = 0x0FA314D0  (NetMessages.h:111)
4            2     wMsgType     the DEF_NOTIFY_* id (see each row)
6            ...   body         cp starts here (DEF_INDEX2_MSGTYPE + 2 = 6)
```

- Every case ends with `iSendMsg(cData, <total>)`. **`<total>` is the payload byte count
  including the 6-byte sub-header** (XSocket then prepends the 3-byte frame header and may
  XOR-encrypt; see protocol doc Â§1.1-1.2). The "total" column below is exactly this
  `iSendMsg` length argument.
- `iSendMsg` is called **plaintext / keyless inside `SendNotifyMsg`** â€” there is no `cKey`
  argument at any call site (compare `SendEventToNearClient_TypeA` which passes a key). So
  notify packets go out with `cKey = 0` (no XOR). Verified: every `iSendMsg(cData, N)` here
  is the 2-arg form.
- The `int *ip / short *sp / WORD *wp / DWORD *dwp` casts mean the **field width = the cast
  type**, regardless of the `DWORD` parameter type. Watch the `sVn â†’ (short)/(WORD)/(char)`
  narrowing: a `DWORD` source argument is truncated to the written width.
- Source-argument legend: `sV1..sV9` = the scalar args; `pString`/`pString2` = the two char
  pointers; `m_pClientList[iToH]->...` = pulled live from the **recipient** client;
  `m_pClientList[iFromH]->...` / `m_pClientList[sV1]->...` = pulled from another client.

> **Width note carried from the protocol doc:** several cases write `*cp = sVn;` after a
> `sp = (short*)cp;` cast (the cast is dead â€” the store is a single byte). These are flagged
> "1-byte store via stray short cast (BUG)" and the actual on-wire width is **1 byte**, but
> `cp` is then advanced by 2, leaving a zero pad byte. SPAWNEVENT is the canonical example.

---

## 1. complete notify table

Field rows are in wire order. `off` is the payload offset (sub-header occupies 0-5, body
starts at 6). "w" = width in bytes. Total = the `iSendMsg` length argument.

### 1.1 simple / fixed-size scalar notifies

| line | name | id (wMsgType) | total | body layout (off:w type â† source) |
|---|---|---|---|---|
| 14290 | `msg_shard` | 0x0A71 | 42 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:2 WORDâ†sV3; 12:20 charâ†pString; 32:10 charâ†pString2 |
| 14291 | `msg_fragment` | 0x0A72 | 42 | (identical to msg_shard) |
| 14313 | `DEF_NOTIFY_CURLIFESPAN` | 0x0BF3 | 14 | 6:4 intâ†sV1; 10:4 intâ†sV2 |
| 14314 | `DEF_SEND_NPCHP` | 0x1F13 | 14 | 6:4 intâ†sV1; 10:4 intâ†sV2  (HP bar; shares CURLIFESPAN body) |
| 14326 | `DEF_NOTIFY_HELDENIANCOUNT` | 0x0BEC | 14 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:2 WORDâ†sV3; 12:2 WORDâ†sV4; then `cp+=14` but total=14 so only off 6-13 are sent (off 12-13 = sV4) â€” **the +14 is dead; bytes 14..27 never transmitted** |
| 14349 | `DEF_NOTIFY_NOMOREAGRICULTURE` | 0x0BB0 | 6 | header only (no body) |
| 14350 | `DEF_NOTIFY_AGRICULTURESKILLLIMIT` | 0x0BB1 | 6 | header only |
| 14351 | `DEF_NOTIFY_AGRICULTURENOAREA` | 0x0BB2 | 6 | header only |
| 14356 | `DEF_NOTIFY_SPAWNEVENT` | 0x0BAA | 11 | 6:1 charâ†sV3; 7:1 charâ†sV1 (BUG: `*cp=sV1` via stray short cast, 1-byte store) +1 pad; 9:1 charâ†sV2 (same BUG) +1 pad. Net: 6=sV3, 7=sV1(lo), 8=0, 9=sV2(lo), 10=0 |
| 14371 | `DEF_NOTIFY_QUESTCOUNTER` | 0x0BE2 | 24 | 6:4 intâ†sV1; bytes 10-23 zero-padded (cp only advanced 4, total 24) |
| 14379 | `DEF_NOTIFY_APOCGATECLOSE` | 0x0BD5 | 24 | 6:4 intâ†sV1; 10:4 intâ†sV2; 14:10 charâ†pString; bytes 24.. none (total 24, so 14-23 = pString[0..9]) |
| 14380 | `DEF_NOTIFY_APOCGATEOPEN` | 0x0BD4 | 24 | (identical to APOCGATECLOSE) |
| 14395 | `DEF_NOTIFY_ABADDONKILLED` | 0x0BD6 | 24 | 6:10 charâ†m_pClientList[**iFromH**]->m_cCharName; bytes 16-23 zero pad |
| 14402 | `DEF_NOTIFY_APOCFORCERECALLPLAYERS` | 0x0BD7 | 6 | header only |
| 14403 | `DEF_NOTIFY_APOCGATESTARTMSG` | 0x0BD2 | 6 | header only |
| 14404 | `DEF_NOTIFY_APOCGATEENDMSG` | 0x0BD3 | 6 | header only |
| 14405 | `DEF_NOTIFY_NORECALL` | 0x0BD1 | 6 | header only |
| 14409 | `DEF_NOTIFY_FORCERECALLTIME` | 0x0BA7 | 8 | 6:2 WORDâ†sV1 |
| 14419 | `DEF_NOTIFY_MONSTERCOUNT` | 0x0BE3 | 8 | 6:2 WORDâ†sV1 |
| 14420 | `DEF_NOTIFY_SLATE_STATUS` | 0x0BE1 | 8 | 6:2 WORDâ†sV1 |
| 14429 | `DEF_NOTIFY_0BE8` | 0x0BE8 | 6 | header only |
| 14430 | `DEF_NOTIFY_HELDENIANTELEPORT` | 0x0BE6 | 6 | header only |
| 14431 | `DEF_NOTIFY_HELDENIANEND` | 0x0BE7 | 6 | header only |
| 14432 | `DEF_NOTIFY_RESURRECTPLAYER` | 0x0BE9 | 6 | header only |
| 14433 | `DEF_NOTIFY_SLATE_EXP` | 0x0BE0 | 6 | header only |
| 14434 | `DEF_NOTIFY_SLATE_MANA` | 0x0BD9 | 6 | header only |
| 14435 | `DEF_NOTIFY_SLATE_INVINCIBLE` | 0x0BD8 | 6 | header only |
| 14439 | `DEF_NOTIFY_SLATE_CREATEFAIL` | 0x0BC2 | 6 | header only |
| 14443 | `DEF_NOTIFY_SLATE_CREATESUCCESS` | 0x0BC1 | 10 | 6:4 DWORDâ†sV1 |

### 1.2 `DEF_NOTIFY_PARTY` (0x0BA2) â€” multiplexed on sV1 (`Game.cpp:14453`)

`wMsgType = DEF_NOTIFY_PARTY`; an inner `switch(sV1)` selects the body. `sV1` is itself
re-emitted as the first body WORD (a party sub-opcode).

| sV1 | total | body layout |
|---|---|---|
| 4 or 6 | 22 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:2 WORDâ†sV3; 12:10 charâ†pString  (off 22 == end; 12-21 = pString) |
| 5 | 12 + sV3*11 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:2 WORDâ†sV3; 12:(sV3*11) charâ†pString (a packed list: sV3 entries Ã— 11 bytes â€” 10-char name + 1 byte) |
| default | 14 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:2 WORDâ†sV3; 12:2 WORDâ†sV4 |

### 1.3 string / variable-length notifies

| line | name | id | total | body layout |
|---|---|---|---|---|
| 14514 | `DEF_NOTIFY_REQGUILDNAMEANSWER` | 0x0BA6 | 30 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:20 charâ†pString |
| 14663 | `DEF_NOTIFY_MAPSTATUSNEXT` | 0x0B97 | 6+sV1 | 6:sV1 charâ†pString (sV1 = byte length of the map-status chunk) |
| 14669 | `DEF_NOTIFY_MAPSTATUSLAST` | 0x0B98 | 6+sV1 | 6:sV1 charâ†pString |
| 15092 | `DEF_NOTIFY_QUERY_JOINPARTY` | 0x0B81 | 6+strlen(pString)+1 | 6:N charâ†pString (`strcpy`, NUL-terminated, N=strlen+1) |
| 15093 | `DEF_NOTIFY_IPACCOUNTINFO` | 0x0B50 | 6+strlen(pString)+1 | 6:N charâ†pString (NUL-terminated) |
| 15169 | `DEF_NOTIFY_NOTICEMSG` | 0x0B46 | strlen(pString)+7 | 6:strlen charâ†pString; then 1 explicit `0` terminator |
| 15234 | `DEF_NOTIFY_PLAYERPROFILE` | 0x0B37 | 7+strlen(pString) | 6:min(strlen,100) charâ†pString; then 1 `0` terminator. NB: total uses **full** `strlen(pString)`, copy is capped at 100 â€” **mismatch if strlen>100** (declares more bytes than written; reads zero-buffer tail) |

### 1.4 exchange / give / drop / sell / repair item notifies

| line | name | id | total | body layout |
|---|---|---|---|---|
| 14809 | `DEF_NOTIFY_SETEXCHANGEITEM` | 0x0B5F | 57 | 6:2 shortâ†sV1; 8:2 shortâ†sV2; 10:2 shortâ†sV3; 12:4 intâ†sV4; 16:1 charâ†sV5; 17:2 shortâ†sV6; 19:2 shortâ†sV7; 21:2 shortâ†sV8; 23:20 charâ†pString; 43:10 charâ†m_pClientList[**iFromH**]->m_cCharName; 53:4 DWORDâ†sV9 |
| 14855 | `DEF_NOTIFY_OPENEXCHANGEWINDOW` | 0x0B5E | 57 | (byte-identical layout to SETEXCHANGEITEM) |
| 14803 | `DEF_NOTIFY_NOMORECRUSADESTRUCTURE` | 0x0B9E | 6 | header only |
| 14804 | `DEF_NOTIFY_EXCHANGEITEMCOMPLETE` | 0x0B61 | 6 | header only |
| 14805 | `DEF_NOTIFY_CANCELEXCHANGEITEM` | 0x0B60 | 6 | header only |
| 15419 | `DEF_NOTIFY_ITEMDEPLETED_ERASEITEM` | 0x0B20 | 10 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2 |
| 15431 | `DEF_NOTIFY_DROPITEMFIN_COUNTCHANGED` | 0x0B64 | 12 | 6:2 WORDâ†sV1; 8:4 intâ†sV2 |
| 15443 | `DEF_NOTIFY_DROPITEMFIN_ERASEITEM` | 0x0B1F | 12 | 6:2 WORDâ†sV1; 8:4 intâ†sV2 |
| 15455 | `DEF_NOTIFY_CANNOTGIVEITEM` | 0x0B62 | 32 | 6:2 WORDâ†sV1; 8:4 intâ†sV2; 12:20 charâ†pString |
| 15456 | `DEF_NOTIFY_GIVEITEMFIN_COUNTCHANGED` | 0x0B63 | 32 | (identical to CANNOTGIVEITEM) |
| 15471 | `DEF_NOTIFY_GIVEITEMFIN_ERASEITEM` | 0x0B1D | 32 | 6:2 WORDâ†sV1; 8:4 intâ†sV2; 12:20 charâ†pString |
| 15276 | `DEF_NOTIFY_ITEMSOLD` | 0x0B31 | 14 | 6:4 DWORDâ†sV1; 10:4 DWORDâ†sV2 |
| 15277 | `DEF_NOTIFY_ITEMREPAIRED` | 0x0B30 | 14 | 6:4 DWORDâ†sV1; 10:4 DWORDâ†sV2 |
| 15289 | `DEF_NOTIFY_REPAIRITEMPRICE` | 0x0B2F | 42 | 6:4 DWORDâ†sV1; 10:4 DWORDâ†sV2; 14:4 DWORDâ†sV3; 18:4 DWORDâ†sV4; 22:20 charâ†pString |
| 15290 | `DEF_NOTIFY_SELLITEMPRICE` | 0x0B2D | 42 | (identical to REPAIRITEMPRICE) |
| 15310 | `DEF_NOTIFY_CANNOTREPAIRITEM` | 0x0B2E | 30 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:20 charâ†pString |
| 15311 | `DEF_NOTIFY_CANNOTSELLITEM` | 0x0B2C | 30 | (identical to CANNOTREPAIRITEM) |
| 15567 | `DEF_NOTIFY_ITEMRELEASED` | 0x0B5C | 10 | 6:2 shortâ†sV1 (equip slot); 8:2 shortâ†sV2 (item index) |
| 15568 | `DEF_NOTIFY_ITEMLIFESPANEND` | 0x0B17 | 10 | (identical to ITEMRELEASED) |
| 15404 | `DEF_NOTIFY_SETITEMCOUNT` | 0x0B25 | 13 | 6:2 WORDâ†sV1 (item index); 8:4 DWORDâ†sV2 (count); 12:1 charâ†sV3 |
| 14791 | `DEF_NOTIFY_ITEMCOLORCHANGE` | 0x0B65 | 10 | 6:2 shortâ†sV1; 8:2 shortâ†sV2 |

### 1.5 upgrade / craft / portion / fish / mineral notifies

| line | name | id | total | body layout |
|---|---|---|---|---|
| 14531 | `DEF_NOTIFY_ITEMUPGRADEFAIL` | 0x0BA8 | 8 | 6:2 shortâ†sV1 |
| 14539 | `DEF_NOTIFY_ITEMATTRIBUTECHANGE` | 0x0BA3 | 20 | 6:2 shortâ†sV1 (`*sp=sV1`, 2-byte); 8:4 DWORDâ†sV2; 12:4 DWORDâ†sV3; 16:4 DWORDâ†sV4 |
| 14540 | `DEF_NOTIFY_GIZONITEMUPGRADELEFT` | 0x0BA4 | 20 | (identical to ITEMATTRIBUTECHANGE) |
| 14560 | `DEF_NOTIFY_GIZONITEMCANGE` | 0x0BA5 | 41 | 6:2 shortâ†sV1; 8:1 charâ†sV2; 9:2 shortâ†sV3; 11:2 shortâ†sV4; 13:2 shortâ†sV5; 15:1 charâ†sV6; 16:1 charâ†sV7; 17:4 DWORDâ†sV8; 21:20 charâ†pString |
| 14686 | `DEF_NOTIFY_BUILDITEMSUCCESS` | 0x0B70 | 10 | 6:2 shortâ†(sV1>=0 ? sV1 : sV1+10000); 8:2 shortâ†sV2 |
| 14687 | `DEF_NOTIFY_BUILDITEMFAIL` | 0x0B71 | 10 | (identical to BUILDITEMSUCCESS, same +10000 fixup) |
| 15061 | `DEF_NOTIFY_CRAFTING_FAIL` | 0x0BF1 | 10 | 6:4 intâ†sV1 |
| 15068 | `DEF_NOTIFY_CRAFTING_SUCCESS` | 0x0BF0 | 6 | header only |
| 15069 | `DEF_NOTIFY_PORTIONSUCCESS` | 0x0B56 | 6 | header only |
| 15070 | `DEF_NOTIFY_LOWPORTIONSKILL` | 0x0B54 | 6 | header only |
| 15071 | `DEF_NOTIFY_PORTIONFAIL` | 0x0B55 | 6 | header only |
| 15072 | `DEF_NOTIFY_NOMATCHINGPORTION` | 0x0B53 | 6 | header only |
| 15123 | `DEF_NOTIFY_FISHCANCELED` | 0x0B4C | 8 | 6:2 WORDâ†sV1 |
| 15124 | `DEF_NOTIFY_FISHSUCCESS` | 0x0B4A | 8 | 6:2 WORDâ†sV1 |
| 15125 | `DEF_NOTIFY_FISHFAIL` | 0x0B4B | 8 | 6:2 WORDâ†sV1 |
| 15141 | `DEF_NOTIFY_FISHCHANCE` | 0x0B48 | 8 | 6:2 WORDâ†sV1 |
| 15149 | `DEF_NOTIFY_ENERGYSPHEREGOALIN` | 0x0B91 | 32 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:2 WORDâ†sV3; 12:20 charâ†pString |
| 15150 | `DEF_NOTIFY_EVENTFISHMODE` | 0x0B47 | 32 | (identical to ENERGYSPHEREGOALIN) |
| 14790 | `DEF_NOTIFY_ENERGYSPHERECREATED` | 0x0B90 | 10 | 6:2 shortâ†sV1; 8:2 shortâ†sV2 |

### 1.6 quest / help notifies

| line | name | id | total | body layout |
|---|---|---|---|---|
| 14707 | `DEF_NOTIFY_HELP` | 0x0B99 | 38 | 6:2 shortâ†sV1; 8:2 shortâ†sV2; 10:4 intâ†sV3; 14:20 charâ†pString; 34:4 intâ†sV4 |
| 14708 | `DEF_NOTIFY_QUESTREWARD` | 0x0B69 | 38 | (identical to HELP) |
| 14747 | `DEF_NOTIFY_QUESTCONTENTS` | 0x0B66 | 44 | 6:2 shortâ†sV1; 8:2 shortâ†sV2; 10:2 shortâ†sV3; 12:2 shortâ†sV4; 14:2 shortâ†sV5; 16:2 shortâ†sV6; 18:2 shortâ†sV7; 20:2 shortâ†sV8; 22:2 shortâ†sV9; 24:20 charâ†pString2 (only if pString2â‰ 0; else zero pad) |
| 14738 | `DEF_NOTIFY_QUESTCOMPLETED` | 0x0B68 | 8 | 6:2 shortâ†sV1 |
| 14739 | `DEF_NOTIFY_QUESTABORTED` | 0x0B67 | 8 | 6:2 shortâ†sV1 |
| 14731 | `DEF_NOTIFY_CANNOTCONSTRUCT` | 0x0BA1 | 8 | 6:2 shortâ†sV1 |
| 14732 | `DEF_NOTIFY_METEORSTRIKECOMING` | 0x0B9B | 8 | 6:2 shortâ†sV1 |
| 14733 | `DEF_NOTIFY_METEORSTRIKEHIT` | 0x0B9C | 8 | 6:2 shortâ†sV1 |
| 14734 | `DEF_NOTIFY_HELPFAILED` | 0x0B9A | 8 | 6:2 shortâ†sV1 |
| 14735 | `DEF_NOTIFY_SPECIALABILITYENABLED` | 0x0B92 | 8 | 6:2 shortâ†sV1 |
| 14736 | `DEF_NOTIFY_FORCEDISCONN` | 0x0B75 | 8 | 6:2 shortâ†sV1 |
| 14737 | `DEF_NOTIFY_OBSERVERMODE` | 0x0B72 | 8 | 6:2 shortâ†sV1 |

### 1.7 crusade / map / strategic-point notifies

| line | name | id | total | body layout |
|---|---|---|---|---|
| 14604 | `DEF_NOTIFY_TCLOC` | 0x0BA0 | 34 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:10 charâ†pString; 20:2 WORDâ†sV4; 22:2 WORDâ†sV5; 24:10 charâ†pString2 |
| 14631 | `DEF_NOTIFY_GRANDMAGICRESULT` | 0x0B9D | (sV9*2)+26 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2; 10:2 WORDâ†sV3; 12:10 charâ†pString; 22:2 WORDâ†sV4; 24:(if sV9>0) (sV9*2)+2 charâ†pString2, else 2:short=0 |
| 14675 | `DEF_NOTIFY_LOCKEDMAP` | 0x0B95 | 18 | 6:2 shortâ†sV1; 8:10 charâ†pString |
| 14925 | `DEF_NOTIFY_CRUSADE` | 0x0B94 | 22 | 6:4 intâ†sV1; 10:4 intâ†sV2; 14:4 intâ†sV3; 18:4 intâ†sV4 |
| 14945 | `DEF_NOTIFY_CONSTRUCTIONPOINT` | 0x0B9F | 12 | 6:2 shortâ†sV1; 8:2 shortâ†sV2; 10:2 shortâ†sV3 |
| 14946 | `DEF_NOTIFY_SPECIALABILITYSTATUS` | 0x0B93 | 12 | (identical to CONSTRUCTIONPOINT) |
| 14947 | `DEF_NOTIFY_DAMAGEMOVE` | 0x0B74 | 12 | (identical to CONSTRUCTIONPOINT) |
| 14901 | `DEF_NOTIFY_NOTFLAGSPOT` | 0x0B5D | 6 | header only |
| 14917 | `DEF_NOTIFY_ENEMYKILLS` | 0x0B5A | 10 | 6:4 intâ†sV1 |
| 14945 | `DEF_NOTIFY_FIGHTZONERESERVE` | 0x0B76 | 10 (line 14745 ref) | see below |

(FIGHTZONERESERVE is at `Game.cpp:14745`, listed in 1.10.)

### 1.8 admin / npc / status-query notifies

| line | name | id | total | body layout |
|---|---|---|---|---|
| 14972 | `DEF_NOTIFY_ADMINIFO` | 0x0B58 | 38 (when sV1==1) | inner `switch(sV1)`; **only case 1 implemented**: NPC handle = sV2. 6:4 intâ†m_pNpcList[sV2]->m_iHP; 10:4 intâ†m_iDefenseRatio; 14:4 intâ†m_bIsSummoned; 18:4 intâ†m_cActionLimit; 22:4 intâ†m_iHitDice; 26:4 DWORDâ†m_dwDeadTime; 30:4 DWORDâ†m_dwRegenTime; 34:4 intâ†m_bIsKilled. (total = `26+12` = 38). Other sV1 values send nothing. |
| 15013 | `DEF_NOTIFY_HELDENIANSTART` | 0x0BEA | 64 | 6:2 shortâ†sV1; 8:2 shortâ†sV2; 10:2 shortâ†sV3; 12:2 shortâ†sV4; 14:2 shortâ†sV5; 16:2 shortâ†sV6; 18:2 shortâ†sV7; 20:2 shortâ†sV8; 22:2 shortâ†sV9; 24:20 charâ†pString (ifâ‰ 0, else zero); 44:20 charâ†pString2 (ifâ‰ 0, else zero) |
| 15014 | `DEF_NOTIFY_NPCTALK` | 0x0B57 | 64 | (identical layout to HELDENIANSTART) |
| 14963 | `DEF_NOTIFY_DOWNSKILLINDEXSET` | 0x0B59 | 8 | 6:2 shortâ†sV1 |
| 14964 | `DEF_NOTIFY_RESPONSE_CREATENEWPARTY` | 0x0B80 | 8 | 6:2 shortâ†sV1 |
| 15179 | `DEF_NOTIFY_CANNOTRATING` | 0x0B44 | 8 | 6:2 WORDâ†sV1 |
| 15187 | `DEF_NOTIFY_RATINGPLAYER` | 0x0B45 | 22 | 6:1 charâ†sV1; 7:10 charâ†pString; 17:4 intâ†m_pClientList[**iToH**]->m_iRating |
| 15201 | `DEF_NOTIFY_ADMINUSERLEVELLOW` | 0x0B43 | 6 | header only |
| 15205 | `DEF_NOTIFY_PLAYERSHUTUP` | 0x0B42 | 19 | 6:2 WORDâ†sV1; 8:10 charâ†pString (off 18 == end; 8-17=pString, byte 18 not sent since total 19 â†’ 8-17 plus 1 byte: total 19 means bytes 6-18, i.e. WORD + 10 char + 1 zero pad) |

### 1.9 player-state notifies (sourced from recipient `m_pClientList[iToH]`)

| line | name | id | total | body layout (all from `m_pClientList[iToH]` unless noted) |
|---|---|---|---|---|
| 15077 | `DEF_NOTIFY_SUPERATTACKLEFT` | 0x0B52 | 8 | 6:2 shortâ†m_iSuperAttackLeft |
| 15085 | `DEF_NOTIFY_SAFEATTACKMODE` | 0x0B51 | 7 | 6:1 charâ†m_bIsSafeAttackMode |
| 15100 | `DEF_NOTIFY_REWARDGOLD` | 0x0B4F | 10 | 6:4 DWORDâ†m_iRewardGold |
| 15108 | `DEF_NOTIFY_SERVERSHUTDOWN` | 0x0B4E | 7 | 6:1 charâ†sV1 |
| 15115 | `DEF_NOTIFY_GLOBALATTACKMODE` | 0x0B73 | 7 | 6:1 charâ†sV1 |
| 15116 | `DEF_NOTIFY_WHETHERCHANGE` | 0x0B4D | 7 | 6:1 charâ†sV1 |
| 15133 | `DEF_NOTIFY_DEBUGMSG` | 0x0B49 | 8 | 6:2 WORDâ†sV1 |
| 15216 | `DEF_NOTIFY_TIMECHANGE` | 0x0B41 | 7 | 6:1 charâ†sV1 |
| 15223 | `DEF_NOTIFY_TOBERECALLED` | 0x0B40 | 6 | header only |
| 15227 | `DEF_NOTIFY_HUNGER` | 0x0B39 | 7 | 6:1 charâ†sV1 |
| 15250 | `DEF_NOTIFY_WHISPERMODEON` | 0x0B35 | 27 | 6:10 charâ†pString; 16:10 charâ†"          " (10 spaces); bytes 26 = zero pad (total 27) |
| 15251 | `DEF_NOTIFY_WHISPERMODEOFF` | 0x0B36 | 27 | (identical to WHISPERMODEON) |
| 15252 | `DEF_NOTIFY_PLAYERNOTONGAME` | 0x0B34 | 27 | (identical to WHISPERMODEON) |
| 15263 | `DEF_NOTIFY_PLAYERONGAME` | 0x0B33 | 31 | 6:10 charâ†pString; 16:14 charâ†pString2 (**only if pString[0]â‰ 0**; else only 10 bytes written but total still 31 â†’ trailing zero pad) |
| 15347 | `DEF_NOTIFY_TOTALUSERS` | 0x0B29 | 8 | 6:2 WORDâ†m_iTotalGameServerClients |
| 15355 | `DEF_NOTIFY_MAGICEFFECTOFF` | 0x0B28 | 16 | 6:2 WORDâ†sV1; 8:4 DWORDâ†sV2; 12:4 DWORDâ†sV3 |
| 15356 | `DEF_NOTIFY_MAGICEFFECTON` | 0x0B27 | 16 | (identical to MAGICEFFECTOFF) |
| 15372 | `DEF_NOTIFY_CANNOTITEMTOBANK` | 0x0B26 | 6 | header only |
| 15376 | `DEF_NOTIFY_SERVERCHANGE` | 0x0B24 | 35 | 6:10 charâ†m_pClientList[iToH]->m_cMapName; 16:15 charâ†m_cLogServerAddr; 31:4 intâ†m_iLogServerPort. (total = `16+19` = 35) |
| 15392 | `DEF_NOTIFY_SKILL` | 0x0B23 | 10 | 6:2 WORDâ†sV1; 8:2 WORDâ†sV2 |
| 15327 | `DEF_NOTIFY_SHOWMAP` | 0x0B2B | 10 | 6:2 WORDâ†sV1 (map kind); 8:2 WORDâ†sV2 (map number) |
| 15339 | `DEF_NOTIFY_SKILLUSINGEND` | 0x0B2A | 8 | 6:2 WORDâ†sV1 |
| 15486 | `DEF_NOTIFY_ENEMYKILLREWARD` | 0x0B1C | 48 | 6:4 DWORDâ†m_pClientList[iToH]->m_iExp; 10:4 DWORDâ†m_iEnemyKillCount; 14:10 charâ†m_pClientList[**sV1**]->m_cCharName; 24:20 charâ†m_pClientList[**sV1**]->m_cGuildName; 44:2 shortâ†m_pClientList[**sV1**]->m_iGuildRank; 46:2 shortâ†m_pClientList[iToH]->m_iWarContribution |
| 15507 | `DEF_NOTIFY_PKCAPTURED` | 0x0B1B | 28 | 6:2 WORDâ†sV1 (PK count); 8:2 WORDâ†sV2; 10:10 charâ†pString; 20:4 DWORDâ†m_pClientList[iToH]->m_iRewardGold; 24:4 DWORDâ†m_iExp |
| 15528 | `DEF_NOTIFY_PKPENALTY` | 0x0B1A | 38 | 6:4 DWORDâ†m_iExp; 10:4â†m_iStr; 14:4â†m_iVit; 18:4â†m_iDex; 22:4â†m_iInt; 26:4â†m_iMag; 30:4â†m_iCharisma; 34:4â†m_iPKCount (all from iToH) |
| 15558 | `DEF_NOTIFY_TRAVELERLIMITEDLEVEL` | 0x0B38 | 10 | 6:4 DWORDâ†m_pClientList[iToH]->m_iExp |
| 15559 | `DEF_NOTIFY_LIMITEDLEVEL` | 0x0B18 | 10 | (identical to TRAVELERLIMITEDLEVEL) |
| 15580 | `DEF_NOTIFY_KILLED` | 0x0B09 | 26 | 6:20 charâ†pString (killer name, 20 wide) |
| 15588 | `DEF_NOTIFY_EXP` | 0x0B0A | 14 | 6:4 DWORDâ†m_iExp; 10:4 intâ†m_iRating (from iToH) |
| 15600 | `DEF_NOTIFY_HP` | 0x0B07 | 14 | 6:4 DWORDâ†m_iHP; 10:4 DWORDâ†m_iHungerStatus (HP followed by hunger; from iToH) |
| 15611 | `DEF_NOTIFY_MP` | 0x0B14 | 10 | 6:4 DWORDâ†m_iMP |
| 15619 | `DEF_NOTIFY_SP` | 0x0B15 | 10 | 6:4 DWORDâ†m_iSP |
| 15627 | `DEF_NOTIFY_CHARISMA` | 0x0B32 | 10 | 6:4 DWORDâ†m_iCharisma |
| 15636 | `DEF_NOTIFY_STATECHANGE_FAILED` | 0x0BB6 | 6 | header only |
| 15637 | `DEF_NOTIFY_SETTING_FAILED` | 0x0BB4 | 6 | header only |
| 15641 | `DEF_NOTIFY_STATECHANGE_SUCCESS` | 0x0BB5 | 6+DEF_MAXMAGICTYPE+DEF_MAXSKILLTYPE = 166 | 6:100 charâ†m_cMagicMastery[0..99] (DEF_MAXMAGICTYPE=100); 106:60 charâ†m_cSkillMastery[0..59] (DEF_MAXSKILLTYPE=60), 1 byte each |
| 15659 | `DEF_NOTIFY_SETTING_SUCCESS` | 0x0BB3 | 34 | 6:4 intâ†m_iLevel; 10:4â†m_iStr; 14:4â†m_iVit; 18:4â†m_iDex; 22:4â†m_iInt; 26:4â†m_iMag; 30:4â†m_iCharisma (all from iToH) |
| 15660 | `DEF_NOTIFY_LEVELUP` | 0x0B16 | 34 | (identical to SETTING_SUCCESS) |
| 14905 | `DEF_NOTIFY_ITEMPOSLIST` | 0x0B5B | 6+DEF_MAXITEMS*4 = 206 | loop i=0..DEF_MAXITEMS-1 (DEF_MAXITEMS=50): per i â†’ 2 shortâ†m_ItemPosList[i].x, 2 shortâ†m_ItemPosList[i].y (4 bytes/item, 200 bytes total) |

### 1.10 guild notifies (some are `DEF_COMMONTYPE_*` reused as notify wMsgType)

| line | name | id | total | body layout |
|---|---|---|---|---|
| 15692 | `DEF_NOTIFY_QUERY_DISMISSGUILDREQPERMISSION` | 0x0B03 | 16 | 6:10 charâ†m_pClientList[**iFromH**]->m_cCharName |
| 15693 | `DEF_NOTIFY_QUERY_JOINGUILDREQPERMISSION` | 0x0B02 | 16 | (identical) |
| 15694 | `DEF_NOTIFY_CANNOTJOINMOREGUILDSMAN` | 0x0B0D | 16 | (identical) |
| 15702 | `DEF_COMMONTYPE_JOINGUILDAPPROVE` | 0x0A06 | 28 | 6:20 charâ†m_pClientList[**iFromH**]->m_cGuildName (or "?" if iFromH==0); 26:2 shortâ†DEF_GUILDSTARTRANK (=12) |
| 15715 | `DEF_COMMONTYPE_JOINGUILDREJECT` | 0x0A07 | 38 | 6:20 charâ†m_pClientList[**iFromH**]->m_cGuildName (or "?"); 26:2 shortâ†DEF_GUILDSTARTRANK; 28:10 charâ†m_pClientList[**iToH**]->m_cLocation |
| 15716 | `DEF_COMMONTYPE_DISMISSGUILDAPPROVE` | 0x0A08 | 38 | (identical to JOINGUILDREJECT) |
| 15717 | `DEF_COMMONTYPE_DISMISSGUILDREJECT` | 0x0A09 | 38 | (identical to JOINGUILDREJECT) |
| 15733 | `DEF_NOTIFY_GUILDDISBANDED` | 0x0B0B | 36 | 6:20 charâ†pString (guild name); 26:10 charâ†m_pClientList[**iToH**]->m_cLocation |
| 15745 | `DEF_NOTIFY_FIGHTZONERESERVE` | 0x0B76 | 10 | 6:4 intâ†sV1 |
| 15754 | `DEF_NOTIFY_NOGUILDMASTERLEVEL` | 0x0B77 | 6 | header only |
| 15759 | `DEF_NOTIFY_CANNOTBANGUILDMAN` | 0x0B79 | 6 | header only |

### 1.11 misc

| line | name | id | total | body layout |
|---|---|---|---|---|
| 14597 | `DEF_NOTIFY_CHANGEPLAYMODE` | 0x0BA9 | 16 | 6:10 charâ†pString (play-mode string) |

---

## 2. trailing error handling

After the switch (`Game.cpp:15764-15773`), `iRet` is inspected:

```c
switch (iRet) {
case DEF_XSOCKEVENT_QUENEFULL:
case DEF_XSOCKEVENT_SOCKETERROR:
case DEF_XSOCKEVENT_CRITICALERROR:
case DEF_XSOCKEVENT_SOCKETCLOSED:
    return;   // DeleteClient is commented out â€” client is left for timeout reaping
}
```

So a failed send is **not** a disconnect here; the client is reaped by the idle-timeout path
instead (the original comment says so). The remake should preserve "send failure â‰  immediate
disconnect" for the notify channel, or at minimum not regress timing-visible behavior.

---

## 3. quirks & wire-compat hazards (load-bearing for the remake)

1. **Keyless (plaintext) channel.** Every `iSendMsg` in `SendNotifyMsg` is the 2-arg form, so
   `cKey = 0` â€” notify packets are **never XOR-encrypted**, unlike the near-client event
   broadcasts. Reproduce this: the client's notify reader does not expect cipher on this MSGID.

2. **Zeroed scratch buffer leaks structure.** Because `cData` is fully zeroed and many cases
   send more bytes than they write (HELDENIANCOUNT, QUESTCOUNTER, PLAYERSHUTUP, WHISPERMODE*,
   PLAYERONGAME, QUESTCONTENTS/HELDENIANSTART/NPCTALK string tails), the trailing bytes are
   deterministic zeros, not garbage. The remake must emit the same zero padding to keep totals
   byte-identical.

3. **SPAWNEVENT stray-cast bug (`:14356`).** Writes `sp=(short*)cp; *cp=sV1;` â€” the `short`
   cast is dead, the store is a single byte, then `cp+=2`. On wire: off6=sV3(1B), off7=sV1
   low byte, off8=0, off9=sV2 low byte, off10=0; total 11. Both sV1 and sV2 are effectively
   1-byte values with a zero pad after each.

4. **HELDENIANCOUNT dead tail (`:14326`).** Writes 4 WORDs (8 bytes) then `cp+=14`, but
   `iSendMsg(cData,14)` sends only 14 bytes total (header 6 + 8). The `+14` advance is
   irrelevant; the extra 14 bytes are never transmitted.

5. **PLAYERPROFILE length/copy mismatch (`:15234`).** Copy is capped at 100 bytes but the
   `iSendMsg` length is `7 + strlen(pString)` (uncapped). If `strlen > 100`, the packet
   declares more bytes than were written into `cData` â€” the surplus comes from the zeroed
   buffer (or stale bytes beyond the zeroed region near the 1000-byte cap). Pick a single
   capped length in the remake.

6. **Width truncation from DWORD params.** `sV1..sV9` are `DWORD`; many cases narrow to
   `(short)`/`(WORD)`/`(char)`. The remake's typed writer must replicate the exact narrowing
   per field (e.g. SETITEMCOUNT writes sV1 as 2 bytes, sV2 as 4 bytes, sV3 as 1 byte).

7. **`*sp = sV1;` 2-byte stores.** A few cases (ITEMATTRIBUTECHANGE `:14542`, GIZONITEMCANGE
   `:14562`) assign a `DWORD` into `*sp` (a `short*`) without an explicit cast â€” still a
   **2-byte** store (sign/zero of low word). Treat as 2-byte.

8. **`iFromH` vs `iToH` vs `sV1` as a client index.** Source of name/guild/stat fields varies:
   ABADDONKILLED/SETEXCHANGEITEM/OPENEXCHANGEWINDOW/JOINGUILD*/QUERY_*GUILD* read from
   **iFromH**; ENEMYKILLREWARD reads the *other* player from **sV1**; most stat notifies read
   **iToH**. Mis-sourcing these silently corrupts the body. (`iFromH`/`sV1` are assumed
   valid â€” no null guard inside those cases except JOINGUILDAPPROVE's `"?"` fallback.)

9. **Variable-length bodies** (MAPSTATUSNEXT/LAST=6+sV1, PARTY case5=12+sV3*11,
   GRANDMAGICRESULT=(sV9*2)+26, QUERY_JOINPARTY/IPACCOUNTINFO/NOTICEMSG/PLAYERPROFILE =
   string-length-derived). The client reader must trust the 3-byte frame length, not a fixed
   struct size, for these.

10. **`DEF_COMMONTYPE_*` ids reused on the NOTIFY MSGID.** JOINGUILDAPPROVE (0x0A06),
    JOINGUILDREJECT (0x0A07), DISMISSGUILDAPPROVE (0x0A08), DISMISSGUILDREJECT (0x0A09) and
    `msg_shard`/`msg_fragment` (0x0A71/0x0A72) appear as `wMsgType` under `MSGID_NOTIFY` even
    though they collide numerically with request-channel common-types. Context (MSGID) â€” not
    the value â€” disambiguates, exactly as the protocol doc notes for the login overloads.

---

## 4. constants used (verbatim)

| constant | value | source |
|---|---|---|
| `MSGID_NOTIFY` | 0x0FA314D0 | `NetMessages.h:111` |
| `DEF_INDEX4_MSGID` | 0 | `MessageIndex.h:2` |
| `DEF_INDEX2_MSGTYPE` | 4 | `MessageIndex.h:3` |
| `DEF_MAXITEMS` | 50 | `Client.h:31` |
| `DEF_MAXMAGICTYPE` | 100 | `Client.h:35` |
| `DEF_MAXSKILLTYPE` | 60 | `Client.h:36` |
| `DEF_GUILDSTARTRANK` | 12 | `Game.h:84` |
| `DEF_SEND_NPCHP` | 0x1F13 | `NetMessages.h:17` |
| `msg_shard` / `msg_fragment` | 0x0A71 / 0x0A72 | `NetMessages.h:23-24` |

(All `DEF_NOTIFY_*` ids are cited inline in the tables above; values from
`reference/original/HGServer/NetMessages.h` lines 4-284, 113-282, plus 505 for CHANGEPLAYMODE.)
