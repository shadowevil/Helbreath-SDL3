# login & account system (original Helbreath, HGServer 2.24b port)

Scope: the account/login flow end to end â€” login server, account storage on disk,
character create/delete/select, world-server list, loginâ†’game handoff, password handling,
account-level limits.

Everything cited as `relative/path:line` against
`C:\Users\ShadowEvil\source\repos4\Helbreath\original\`.

## scope classification (per decisions.md "scope" directive)

This whole system is, by the user directive, **mostly replace-with-modern**: decisions.md
names "account/character save formats (persistence)" and login/account infrastructure as
systems the remake rebuilds from scratch. What must survive is the *logic* (what fields a
character has, the derived-stat formulas, the validation rules, the handshake state machine),
not the byte formats of the flat files. Two parts pull the other way:

- **core-logic:** the derived starting-stat formulas (HP/MP/SP), the level-up point accounting
  (`level*3 - (sumStats-70)`), stat/level validation bounds, the starting-kit composition, and
  the character-data field set â€” these are 1999-standard rules the remake must reproduce.
- **wire-protocol byte-compatibility (constrained):** decisions.md mandates wire byte
  compatibility against the 1999 binaries. BUT (see Â§11 open questions) this login server is a
  *modern re-implementation* whose wire layout is internally inconsistent with the client it
  ships with (the 46-vs-42 char-list bug, the create-account field misalignment). So the wire
  layout here is the behavior of *this* build, not a stable oracle; the remake should define one
  clean shared DTO per message (Â§Modernization).
- **replace-with-modern:** the on-disk flat-file formats, the `AscII<firstbyte>` sharding, the
  plaintext password storage, the `SaveAccountInfo` memcpy surgery, and the whole single-shot
  TCP-per-operation socket model.

> **Provenance warning.** Unlike most of the 1999 codebase, the login server in this tree is a
> *modern re-implementation* (`HGServer/LoginServer.cpp`, `LoginServer.h`) using
> `std::string`/`std::vector`/`<fstream>` and the templated `Push`/`Pop` helpers from `Game.h`.
> The genuine 1999 architecture used a **separate** Log Server process talking to the game server
> over sockets; here the "login server" is a class (`g_login`) compiled directly into
> `HGServer.exe` and reached over a second listen socket on the same process. Several original
> cross-server messages (`MSGID_REQUEST_PLAYERDATA`, `MSGID_RESPONSE_REGISTERGAMESERVER`, â€¦)
> survive only as commented-out code (`HGServer/Game.cpp:11696`â€“`11868`). Treat byte layouts
> below as the behavior of *this* build, not necessarily of stock 2.24b.

---

# PART A â€” core logic & handshake (port the behavior)

## 1. Process & socket topology

The game server process opens **two** TCP listen sockets, both bound to `game-server-address`
from `Files/GServer.cfg` (`HGServer/Wmain.cpp:556`â€“`560`):

| socket | global | port source | accept handler | purpose |
|---|---|---|---|---|
| game listen | `G_pListenSock` | `m_iGameServerPort` (`game-server-port`, default 9907) | `WM_USER_ACCEPT` â†’ `OnAccept` (`Wmain.cpp:660`) â†’ `CGame::bAccept` (`Game.cpp:353`) | in-game play connections |
| login listen | `G_pLoginSock` | `m_iLogServerPort` (`internal-log-server-port`, default 2500) | `WM_USER_ACCEPT_LOGIN` â†’ `OnAcceptLogin` (`Wmain.cpp:591`) â†’ `CGame::bAcceptLogin` (`Game.cpp:322`) | account/char-list/create/delete/password/enter-game |

`WM_USER_ACCEPT = WM_USER+100`, `WM_USER_ACCEPT_LOGIN = WM_USER+101` (`UserMessages.h:4`â€“`5`).

`Files/GServer.cfg` (parsed in `Game.cpp:5008`â€“`5182`; keywordâ†’`cReadMode` table at
`5174`â€“`5182`: `game-server-port`â†’2, `internal-log-server-port`â†’4, `game-server-address`â†’10):

```
game-server-name = Apocalypse
game-server-address = 127.0.0.1            ; -> m_cGameServerAddr, the bind addr for BOTH listens
game-server-port = 9907                    ; -> m_iGameServerPort (game listen)
internal-log-server-port = 2500            ; -> m_iLogServerPort  (login listen)
gate-server-address = 127.0.0.1            ; (gate machinery commented out)
gate-server-port = 6502
game-server-mode = LAN
```

`m_iLogServerPort` is the **login listen port**, not a remote log server â€” the remote/gate/
sub-log socket machinery is all commented out. `m_cGameServerAddr` (`cReadMode==10`, stored
`Game.cpp:5112`) is the bind address for both listens (`Wmain.cpp:557`,`560`).

### login client slots

Accepted login connections live in `LoginClient* _lclients[DEF_MAXCLIENTLOGINSOCK]` where
`DEF_MAXCLIENTLOGINSOCK = 2000` (`Game.h:62`; array at `Game.h:303`). Each `LoginClient`
(`Game.h:277`â€“`291`) holds an `XSocket* _sock`, a `char _ip[21]`, and a `u32 _timeout_tm`.
`bAcceptLogin` (`Game.cpp:322`) linear-scans for a free slot, `new LoginClient`, accepts with
window message `WM_USER_BOT_ACCEPT + i + 1` (`WM_USER_BOT_ACCEPT = WM_USER+300`,
`UserMessages.h:6`; accept at `Game.cpp:336`). Socket events dispatch through
`OnSubLogSocketEvent` (`Game.cpp:39943`) â†’ `OnClientLoginRead` (`Game.cpp:40020`) â†’
`bPutMsgQuene(DEF_MSGFROM_LOGSERVER, â€¦)` (`DEF_MSGFROM_LOGSERVER = 2`, `Msg.h:15`).

A login connection is **single-shot**: after one message is dispatched in `MsgProcess`,
`DeleteLoginClient(iClientH)` is called unconditionally (`Game.cpp:11892`). The slot is nulled
and the socket pushed onto `_lclients_disconn` with a timeout timestamp (`Game.cpp:40034`â€“
`40043`) for deferred deletion. So every account operation = one TCP connect, one request, one
reply, disconnect. The client mirrors this: it `new`s an `m_pLSock`, connects, sends one
request, and `delete`s the socket in the response handler (`Client/Game.cpp:14233`â€“`14234`).

Login message IDs are read as the DWORD at offset 0 (`DEF_INDEX4_MSGID = 0`,
`MessageIndex.h:2`) and dispatched in `MsgProcess`'s `DEF_MSGFROM_LOGSERVER` case
(`Game.cpp:11691`â€“`11893`, dispatch switch at `11869`â€“`11891`):

| MSGID (NetMessages.h) | value | handler |
|---|---|---|
| `MSGID_REQUEST_LOGIN` (`:312`) | `0x0FC94201` | `g_login->RequestLogin` |
| `MSGID_REQUEST_CREATENEWACCOUNT` (`:313`) | `0x0FC94202` | `g_login->CreateNewAccount` |
| `MSGID_REQUEST_CREATENEWCHARACTER` (`:315`) | `0x0FC94204` | `g_login->ResponseCharacter` |
| `MSGID_REQUEST_ENTERGAME` (`:316`) | `0x0FC94205` | `g_login->RequestEnterGame` |
| `MSGID_REQUEST_DELETECHARACTER` (`:318`) | `0x0FC94207` | `g_login->DeleteCharacter` |
| `MSGID_REQUEST_CHANGEPASSWORD` (`:331`) | `0x0FC94210` | `g_login->ChangePassword` |

## 2. Wire framing & "encryption"

All `XSocket` messages use a 3-byte prefix: `[0]=cKey (1 byte)`, `[1..2]=WORD total size =
payload+3` (`XSocket.cpp:427`,`430`). Payload starts at offset 3. After the framing prefix the
application buffer is `[0..3] DWORD msgID`, `[4..5] WORD msgType`, `[6..] body`
(`MessageIndex.h:2`â€“`3`: `DEF_INDEX4_MSGID=0`, `DEF_INDEX2_MSGTYPE=4`).

`cKey = (char)(rand()%255)+1` per send (`Client/Game.cpp:1128`). When `cKey != 0` the payload is
obfuscated byte-by-byte (send loop `XSocket.cpp:433`â€“`438`; recv loop in `pGetRcvDataPointer`
`XSocket.cpp:544`â€“`547`):

```
send:  b[3+i] += (i ^ cKey);   b[3+i] ^= (cKey ^ (size - i))         // XSocket.cpp:435-436
recv:  b[3+i] ^= (cKey ^ (size - i));   b[3+i] -= (i ^ cKey)         // XSocket.cpp:546-547
```

(where `size` = `dwSize`, the application payload length). This is the only transform on the
wire. The *application-level* `CMisc::bEncode` / `CMisc::bDecode` are **dead no-ops** â€” both
`return true;` before doing anything (`Misc.cpp:232`â€“`261`). So although
`RequestInitPlayerHandler` calls `m_Misc.bDecode(cKey, â€¦)` on the char name / account / password
(`Game.cpp:1550`, `1562`, `1571`), it does nothing; names and passwords arrive in **plaintext**
after the framing layer reverses the obfuscation.

## 3. Character data â€” the field set and derived rules (core-logic)

The character record (what every player has) is the durable core. The on-disk *encoding* is a
flat text file (replace-with-modern, Â§A.7), but the *fields* and the rules that derive/validate
them are 1999-standard logic to preserve.

### 3.1 the canonical field list (`_iComposePlayerDataFileContents`, Game.cpp:7596â€“8138)

The game server is the authority on the character record; the login server's creation handler
must produce a file this composer's loader will accept. Ordered field set the composer emits
(line-exact format in Â§A.7):

```
file-saved-date: Y Mo D H Mi
character-name, account-name
character-profile (or "__________"), character-location
character-guild-name (or NONE), character-guild-GUID (int or -1), character-guild-rank (-1=none)
character-loc-map, character-loc-x (-1 = "use map initial point"), character-loc-y
character-HP   (clamped to 30 if <=0 on save, Game.cpp:7668)
character-MP
character-SP   (clamped to 0 if <0,    Game.cpp:7679)
character-LEVEL, character-RATING
character-STR, -INT, -VIT, -DEX, -MAG, -CHARISMA, -LUCK
character-EXP, character-LU_Pool (unspent level-up points)
character-EK-Count (enemy kills), character-PK-Count, character-reward-gold
character-downskillindex
character-IDnum1/2/3 (short â€” per-char anti-dupe id triplet)
sex-status, skin-status, hairstyle-status, haircolor-status, underwear-status
hunger-status, timeleft-shutup, timeleft-rating, timeleft-force-recall, timeleft-firm-staminar
admin-user-level, penalty-block-date (Y Mo D)
character-quest-number, -quest-ID, current-quest-count, quest-reward-type, quest-reward-amount
character-contribution, character-war-contribution, character-quest-completed (0/1)
special-event-id, super-attack-left
reserved-fightzone-id (num reservetime ticketnum)
special-ability-time, locked-map-name, locked-map-time
crusade-job, crusade-GUID, construct-point, dead-penalty-time, party-id
gizon-item-upgade-left (sic: "upgade")
appr1..4, appr-color
[ITEMLIST]   character-item Ã— up to DEF_MAXITEMS=50
             character-bank-item Ã— up to DEF_MAXBANKITEMS=200
[MAGIC-SKILL-MASTERY]  magic-mastery (100 digits), skill-mastery (60 ints), skill-SSN (60 ints)
[ITEM-EQUIP-STATUS]    item-equip-status (50-char bitmap), item-position-x/y (50 ints each)
[EOF]
```

`DEF_MAXITEMS=50`, `DEF_MAXBANKITEMS=200` (`Client.h:31`â€“`32`), `DEF_MAXMAGICTYPE=100`
(`Client.h:35`), `DEF_MAXSKILLTYPE=60` (`Client.h:36`).

The item line packs the name into exactly 20 bytes (space-padded; `memset cTmp ' '`, `strcpy`
name, overwrite the terminator with a space, `cTmp[20]=0`, `Game.cpp:7972`â€“`7977`). The 12
numeric fields map to `CItem` members in order: `m_dwCount`, `m_sTouchEffectType`,
`m_sTouchEffectValue1/2/3`, `m_cItemColor`, `m_sItemSpecEffectValue1/2/3`, `m_wCurLifeSpan`,
`m_dwAttribute`.

### 3.2 loader & validation (`_bDecodePlayerDatafileContents`, Game.cpp:5621â€“7594)

Reads the file into `char cData[30000]` (`Game.cpp:5650`), tokenizes on `"= \t\n"`, runs a
`cReadModeA`/`cReadModeB` state machine. Keywordâ†’mode table at `Game.cpp:7279`â€“`7404`. Notable:

- `character-item` (mode 5) / `character-bank-item` (mode 28): each consumes 12 tokens via a
  nested `cReadModeB` 1..12 sub-machine; each allocates a `new CItem`.
- `character-loc-map` (mode 1): scans `m_pMapList[]` for a map whose name matches; if none,
  `m_cMapIndex` stays -1 and the loader **returns false** ("tries to enter unknown map",
  `Game.cpp:5687`â€“`5693`).
- `item-equip-status` (mode 11): iterates the 50-char bitmap; `'1'` + item is
  `DEF_ITEMTYPE_EQUIP` â†’ calls `bEquipItemHandler`.
- `magic-mastery` (mode 26): each char `token[i]-48` (ASCII digit â†’ value) for 100 entries.
- `skill-mastery` (mode 27) / `skill-SSN` (mode 41): 60 space-separated ints.
- `character-location` (mode 29): if `location[3..8] == "hunter"`
  (`memcmp(m_cLocation+3,"hunter",6)`, `Game.cpp:6524`â€“`6525`) â†’ `m_bIsPlayerCivil=true`.
- `[EOF]` token â†’ `goto DPDC_STOP_DECODING`. If the file ends with a non-zero
  `cReadModeA`/`cReadModeB`, load **fails** (`Game.cpp:7415`).

Post-load validation (`Game.cpp:7430`â€“`7496`):
- map name must resolve to a hosted map index (else already failed at mode 1, above).
- `(x,y)` must be a `bIsValidLoc` unless both are `-1` (`Game.cpp:7430`â€“`7437`).
- `m_iLU_Pool` in `[0, DEF_CHARPOINTLIMIT]` (`DEF_CHARPOINTLIMIT=1000`, `Game.h:92`;
  check `Game.cpp:7459`).
- each of STR/DEX/VIT/INT/MAG/CHARISMA in `[10, 1000]` (`Game.cpp:7462`â€“`7478`).
- char name & account name pass `CMisc::bCheckValidName` (`Game.cpp:7488`).
- penalty-block-date `>=` today â†’ fail (account is time-banned; `Game.cpp:7491`â€“`7496`).
- **`m_iLU_Pool` is recomputed** in `RequestInitDataHandler` as `level*3 - (sumStats - 70)`
  (`Game.cpp:1712`), encoding the rule "70 base stat points at level 1, +3 per level"
  (`DEF_TOTALLEVELUPPOINT = 3`, `Game.h:81`). This recompute is authoritative; the stored
  `character-LU_Pool` is overwritten on enter-game.

The loader has **no `account-name` / `character-name` keyword** in its table â€” so the game
server never validates that the logged-in account owns the character file it loads
(see Â§A.10 exploit). The `account-name` field in the char file is write-only.

## 4. Login & character list (`RequestLogin` â†’ `AccountLogIn` â†’ `GetCharList`)

Client `MSGID_REQUEST_LOGIN` body: name(10), password(10), world name(30); `iSendMsg(..., 56)` =
6-byte header + 50 body (`Client/Game.cpp:1329`â€“`1347`).

Server `RequestLogin` (`LoginServer.cpp:49`):
1. `world_name` must equal `WORLDNAMELS = "WS1"` (`LoginServer.cpp:13`, check `:63`) else silent
   return.
2. `IsValidName` on all three (`:66`).
3. `AccountLogIn(name, pass, chars)`.
4. Branch on `LogIn`:
   - `Ok` â†’ `Push(int chars.size())` then `GetCharList(...)`; reply
     `DEF_LOGRESMSGTYPE_CONFIRM (0x0F14)` (`:82`).
   - `NoAcc` â†’ `DEF_LOGRESMSGTYPE_NOTEXISTINGACCOUNT (0x0F17)`.
   - `NoPass` â†’ `DEF_LOGRESMSGTYPE_PASSWORDMISMATCH (0x0F16)`.

`AccountLogIn` (`LoginServer.cpp:237`) opens `Accounts\\AscII<acc[0]>\\<acc>.txt`, tokenizes on
`"= \t\n"`, walks a `cReadModeA` state machine:

| keyword token (memcmp len) | cReadModeA | action |
|---|---|---|
| `account-name` (12) | 1 | next token must `==` requested account, else `NoAcc` (`:324`) |
| `account-password` (16) | 2 | next token must `==` requested password, else `NoPass` (`:344`) |
| `account-character` (17) | 3 | push char name into `chars`; **`chars.size()>4` â†’ `NoAcc`** (`:362`) |

Return values: `enum class LogIn { Ok, NoAcc, NoPass }` (`LoginServer.h:9`â€“`14`). Empty account â†’
`NoAcc`; empty password â†’ `NoPass` (`:249`â€“`253`). Missing file / size 0 â†’ `NoAcc`
(`:270`â€“`286`). The function ends with `return Ok` (`:396`) â€” so it only enforces the password
if it *sees* an `account-password` token (latent bypass, Â§A.10).

`GetCharList` (`LoginServer.cpp:99`) opens each char file and reads a subset of fields via its
own `cReadModeA` table (`LoginServer.cpp:203`â€“`212`): appr1..4 (modes 1â€“4), sex-status (5),
skin-status (6), character-LEVEL (7), character-EXP (14), **`appr-color-new`** (mode 15), and
`character-loc-map` (mode 17). It then `Push`es per character:

| field | Push type | bytes |
|---|---|---|
| char name | char[10] | 10 |
| appr1..4 | short Ã—4 | 8 |
| sex (`cSex`) | WORD | 2 |
| skin (`cSkin`) | WORD | 2 |
| level (`iLevel`) | WORD | 2 |
| exp (`iExp`) | DWORD | 4 |
| appr color (`iApprColor`) | **u64** | **8** |
| map name | char[10] | 10 |

= **46 bytes/record** (`Push` advances by `sizeof(T)`, `Game.h:231`â€“`234`; `iApprColor` is
`u64` at `LoginServer.cpp:139`, pushed `:232`).

The client parser (`Client/Game.cpp:13853`â€“`13925`, `DEF_LOGRESMSGTYPE_CONFIRM`) reads name(10),
7Ã—WORD (appr1..4/sex/skin/level = 14), exp DWORD(4), `Pop(cp, m_iApprColor)` where
`m_iApprColor` is **`int` (4 bytes)** (`CharInfo.h:26`; `Pop` advances `sizeof(T)`,
`Client/Game.h:199`), then map name(10) = **42 bytes/record**. The 4-byte-per-record mismatch is
a real wire bug (Â§A.10). Account holds **max 4 characters** (`m_pCharList[4]`,
`Client/Game.h:859`; server cap in `AccountLogIn` `:362`).

On `CONFIRM` the client â†’ `DEF_GAMEMODE_ONSELECTCHARACTER` (`Client/Game.cpp:13933`).

## 5. Derived starting values & starting kit (core-logic)

Client `MSGID_REQUEST_CREATENEWCHARACTER` body: char name(10), account(10), password(10),
world(30), then 11 single bytes (gender, skin, hairstyle, haircolor, underwear, str, vit, dex,
int, mag, chr); `iSendMsg(..., 77)` = 6 header + 71 body (`Client/Game.cpp:1350`â€“`1404`).

Creation rules enforced **client-side** (`Client/Game.cpp:23659`â€“`23830`): each of the 6 stats
starts at 10, max 14, total budget 70 (10 points to distribute). Gender 1 or 2.

Server `ResponseCharacter` (`LoginServer.cpp:399`):
1. world must equal `"WS1"` (`:426`).
2. `AccountLogIn(account,password)` must be `Ok` (`:433`).
3. `chars.size() < 4` (else silent return â€” char limit; `:437`).
4. `IsValidName` on account/password/charname (`:440`).
5. If `Characters\AscII<c>\<name>.txt` already exists â†’ `DEF_LOGRESMSGTYPE_NEWCHARACTERFAILED
   (0x0F1D)` (`:465`).
6. Otherwise create dirs, write the new character file, append `account-character = <name>` to
   the account file via `SaveAccountInfo` mode 1 (`:697`), then reply
   `DEF_LOGRESMSGTYPE_NEWCHARACTERCREATED (0x0F1C)` with name(10) + updated char list (`:705`).

Derived starting values written (`LoginServer.cpp:531`â€“`633`) â€” **these formulas are core-logic
to preserve**:
- `HP = vit*3 + 1*2 + str/2`  (`:531`)
- `MP = mag*2 + 1*2 + int/2`  (`:536`)
- `SP = 1*2 + str*2`          (`:541`)
- DefenseRatio 14 (`:548`), LEVEL 1, LUCK 10, EXP 0, EK/PK 0, guild NONE, guild-rank -1,
  loc-map `default`, loc-x/y -1, appr1 1187, appr2/3/4 0.

Starting inventory (random, `LoginServer.cpp:637`â€“`667`): Dagger, RecallScroll, BigRedPotion,
BigGreenPotion, BigBluePotion, Map; plus `rand()%16` â†’ WoodShield for `{1,2,3,4,7,8,15}`,
otherwise gender-appropriate clothing (`KneeTrousers(M)` / `Chemise(W)`) with color `iRand`.
Starting skills `skill-mastery = 0 0 0 3 20 24 0 24 0 â€¦` (`:673`) â€” 3 in slot 3, 20 in slot 4,
24 in slots 5 and 7. Equip bitmap `00000110000000â€¦` (slots 5,6 equipped, `:688`).

> **CRITICAL BUG (port regression):** every inventory/skill/equip/`[EOF]` line from `:637`
> onward is appended to **`pData`** (the *inbound network buffer*), not to `cFile`. Only `cFile`
> (which ends at `\n\n[ITEMLIST]\n\n`) is written to disk (`fwrite(cFile,â€¦)` at `:694`). So
> freshly created characters get **no starting items, no skills, no magic mastery, no equip
> status, and no `[EOF]` marker** on disk. See Â§A.10. The remake must persist the kit.

> **DEAD-ON-ARRIVAL CREATION (confirmed this pass):** creation writes
> `character-loc-map = default` (`:522`) with loc-x/y = -1. `default` is not a real map, so the
> game-server loader rejects it at `Game.cpp:5687` ("unknown map") *before* the loc-x/y=-1
> "use map initial point" path (`Game.cpp:4839`â€“`4840`) is ever reached â€” that path only runs
> after the loader returns true. **A freshly created character cannot enter game in this build**
> until the loc-map is patched to a real starting map. (Closes a prior open question.)

## 6. Login â†’ game handoff (`RequestEnterGame`, LoginServer.cpp:1287)

Client `MSGID_REQUEST_ENTERGAME` body: charname(10), mapname(10), account(10), password(10),
level(int 4), world(30), `G_cCmdLineTokenA`(120); `iSendMsg(..., 200)` = 6 header + 194 body
(`Client/Game.cpp:1407`â€“`1446`). `wMsgType = m_wEnterGameType` (1-based char index, or
`DEF_ENTERGAMEMSGTYPE_*`).

Server flow:
1. world must equal `"WS1"` (`:1310`).
2. `AccountLogIn(account,password)==Ok` (`:1320`).
3. Kick any in-game client with the same account name (`DeleteClient`, `:1324`â€“`1334`).
4. Reply `DEF_ENTERGAMERESTYPE_CONFIRM (0x0F22)` with a **38-byte body**:
   `m_cGameServerAddr`(16) + `(WORD)m_iLogServerPort`(2) + `"WS2"` (`WORLDNAMELS2`, 20)
   (`:1338`â€“`1351`).

> Note the server stuffs the **login port** (`m_iLogServerPort`, 2500) into the port slot, and
> the client ignores it anyway (next).

Client `DEF_ENTERGAMERESTYPE_CONFIRM` handler (`Client/Game.cpp:14154`â€“`14171`) reads the
address/port/name into **locals** (`cGameServerAddr`, `iGameServerPort`, `m_cGameServerName`),
then connects to `m_cLogServerAddr : m_iGameServerPort` (both from `login.cfg`), *discarding* the
server-supplied address and port (`:14168`). So the server-side address/port in CONFIRM are
vestigial in this build. The client then opens `m_pGSock` and proceeds with
`MSGID_REQUEST_INITPLAYER` / `MSGID_REQUEST_INITDATA` to the game listen socket.

On the game socket, `RequestInitPlayerHandler` (`Game.cpp:1525`) copies charname/account/
password from the packet (`bDecode` is a no-op, `:1550`/`1562`/`1571`), runs duplicate-login
checks (`:1578`+: same account+password â†’ save+kick; same charname different password â†’ kick
self), then `InitPlayerData` (`Game.cpp:4788`) loads `Characters\AscII<c>\<charname>.txt`
directly by **character name** (`:4816`â€“`4826`) with **no account-ownership check** (the loader
has no account-name field, Â§3.2). If loc-x/y are both -1, `GetMapInitialPoint` resolves the
spawn (`:4839`â€“`4840`).

### client login config (`login.cfg`)

Client reads `contents\login.cfg` (`Client/Game.cpp:625`; parser `bReadLoginConfigFile` `:14306`).
Keys: `log-server-address` (cReadMode 1), `log-server-port` (2), `game-server-port` (4);
`game-server-mode` is parsed-but-commented-out of the keyword table (`:14363`). Shipped
`reference/original/CONTENTS/LOGIN.CFG`:

```
[CONFIG]
log-server-address  = 127.0.0.1
log-server-port     = 2500
game-server-port    = 9907
```

Defaults if the file is missing/invalid (`GlobalDef.h:24`â€“`26`): `DEF_SERVER_IP "127.0.0.1"`,
`DEF_SERVER_PORT 2848` (login), `DEF_GSERVER_PORT 9900` (game). The default ports differ from the
shipped configs (2500/9907), so a missing `login.cfg` fails to connect against a stock server
(Â§A.10).

World-server names: `NAME_WORLDNAME1 = "WS1"` (`GlobalDef.h:19`); the client offers WS1 (case 1)
and WS2 (case 2) in the server-select screen (`Client/Game.cpp:24862`â€“`24876`) and maps
WS1..WS14+ to display labels at `25844`+. The login server only accepts `"WS1"` (`WORLDNAMELS`).

---

# PART B â€” replace-with-modern (rebuild; the byte formats are NOT a contract)

## A.7. On-disk account file format (replace-with-modern)

Path (created lazily): `Accounts\\AscII<code>\\<accountname>.txt` where `<code>` = **decimal of
`acc[0]`** (the account name's first byte), e.g. `apoc` â†’ `Accounts\AscII97\apoc.txt`. Built by
repeated `strcat` of `"\\"` twice, so the literal path contains doubled separators (Windows
collapses them). Construction: `AccountLogIn` (`LoginServer.cpp:255`â€“`265`), `CreateNewAccount`
(`LoginServer.cpp:1001`â€“`1025`), `SaveAccountInfo` (`LoginServer.cpp:1117`â€“`1127`).

`CreateNewAccount` writes (`LoginServer.cpp:1035`â€“`1086`), line-exact:

```
Account-generated: Time(<Y>:<Mo>/<D>/<H>/<Mi>) IP(<ip>)
[Account Info]
account-name = <name>            ; first 10 bytes (memcpy cName,10)
account-password = <password>    ; first 10 bytes (PLAINTEXT)
account-Email = <email>
account-Quiz = <quiz>
account-Answer = <answer>
account-change-password = <Y> <Mo> <D>

[CHARACTERS]
```

Characters are appended one per line below `[CHARACTERS]` as `\naccount-character = <charname>`
by `SaveAccountInfo` mode 1 (`LoginServer.cpp:1143`â€“`1145`), called from creation (`:697`).
**Email / Quiz / Answer are write-only** â€” nothing reads them back; there is no
password-recovery path.

## A.8. On-disk character file format (replace-with-modern)

Path: `Characters\\AscII<code>\\<charname>.txt`, `<code>` = decimal of `m_cCharName[0]`. Created
by `ResponseCharacter` (`LoginServer.cpp:444`â€“`456`), loaded on enter-game (`Game.cpp:4816`â€“
`4826`), re-saved by `LocalSavePlayerData` (`LoginServer.cpp:1355`) which calls
`_iComposePlayerDataFileContents` (`Game.cpp:7596`).

The line-exact format and loader are documented in Â§3.1/Â§3.2 (those are the *logic*; the text
encoding itself is the part being replaced). Modern target: a versioned binary/JSON player blob
behind a `shared/game` save schema, with a one-time import path from the legacy flat files.

## A.9. Account create / delete / password â€” flows (replace-with-modern infrastructure)

### CreateNewAccount (`LoginServer.cpp:964`)

Client packet (`Client/Game.cpp:1272`â€“`1326`): **258-byte body + 6-byte header = 264-byte
packet** (`iSendMsg(cMsg, 214+50, â€¦)` at `:1325`, where 214+50 counts the 6-byte header).
Client field offsets (after the 6-byte header):

| off | size | field |
|---|---|---|
| 0 | 10 | account name |
| 10 | 10 | password |
| 20 | 50 | email |
| 70 | 10 | gender (sent as `" "`) |
| 80 | 10 | age (`m_cAccountAge`) |
| 90 | 4 | `" "` |
| 94 | 2 | `" "` |
| 96 | 2 | `" "` |
| 98 | 17 | country |
| 115 | 28 | SSN |
| 143 | 45 | quiz |
| 188 | 20 | answer |
| 208 | 50 | `G_cCmdLineTokenA_Lowercase` |

(Body total = 10+10+50+10+10+4+2+2+17+28+45+20+50 = 258.) The server `Pop`s **only**: name(10),
password(10), email(50), quiz(45), answer(25) (`LoginServer.cpp:984`â€“`988`). Because the server
reads sequentially from offset 0, its "quiz" actually reads bytes 70..114 (gender+age+spaces+
country) and its "answer" reads 115..139 (the SSN region). The quiz/answer stored are **not**
what the user typed â€” inert because never read back (Â§A.10).

Validation: `IsValidName(cName) && IsValidName(cPassword)` (`:998`); all five `Pop`ped fields
non-empty (`:990`â€“`992`). `IsValidName` (`LoginServer.cpp:26`) rejects punctuation
(`, = space \n \t . \ / : * ? < > | " ` ; @ [ ] ^ _ '`). Existing account file â†’
`DEF_LOGRESMSGTYPE_NEWACCOUNTFAILED (0x0F19)`. Success â†’ `â€¦NEWACCOUNTCREATED (0x0F18)`.
Name/password buffers are `char[12]` but only 10 bytes are copied â†’ effective max length 10.

### DeleteCharacter (`LoginServer.cpp:709`)

Body: charname(10), account(10), password(10), world(30). After `AccountLogIn==Ok` and
`chars.size()>0`:
1. `DeleteFile("Characters\AscII<c>\<charname>.txt")` â€” path derived **purely from the packet's
   charname** (`:735`â€“`749`).
2. Rewrite the account file via `<fstream>`, stripping the line `account-character = <charname>`
   (`:762`â€“`802`).
3. On success reply `DEF_LOGRESMSGTYPE_CHARACTERDELETED (0x0F1F)` + updated char list (`:820`).

No check that `charname âˆˆ chars` â€” see Â§A.10 exploit. The commented-out `SaveAccountInfo` mode 3
(`:822`â€“`827`) was the intended path; the inline fstream rewrite replaced it.

### ChangePassword (`LoginServer.cpp:830`)

Body: account(10), oldpw(10), newpw(10), newpwconfirm(10); 46-byte client packet
(`Client/Game.cpp:1241`â€“`1269`). After `AccountLogIn==Ok`:
- `newpw == newpwconfirm` else `DEF_LOGRESMSGTYPE_PASSWORDCHANGEFAIL (0x0A01)` (`:851`).
- Rewrite account file replacing `account-password = <oldpw>` with `â€¦= <newpw>` via `<fstream>`
  (`:887`â€“`920`).
- Success â†’ `DEF_LOGRESMSGTYPE_PASSWORDCHANGESUCCESS (0x0A00)`.

`SaveAccountInfo` modes 2 (password) and 3 (delete char) still exist (`LoginServer.cpp:1148`â€“
`1224`) using raw `memcpy` buffer surgery, but the live paths use the fstream rewrites; the
`SaveAccountInfo` 2/3 branches are effectively dead for the login flow.

**Modern target for Â§A.9:** these become scoped UPDATE/DELETE against an account store, with
real char-ownership checks (verify `charname âˆˆ account.characters` server-side) and salted +
hashed passwords. Drop SSN/country (Korea-era residue) and the `AscII<firstbyte>` FAT-fanout
sharding.

## A.10. quirks and bugs (consolidated; preserve/fix per decisions.md)

These are mostly in the replace-with-modern surface, so most are **fix on rebuild** (not
preserve), but they are recorded because the bug behaviors are observable against the shipped
binaries and a few intersect core logic.

- **Created characters lose their entire starting kit (and are malformed).** `ResponseCharacter`
  appends all `[ITEMLIST]`/`[MAGIC-SKILL-MASTERY]`/`[ITEM-EQUIP-STATUS]`/`[EOF]` content to
  `pData` (inbound buffer) instead of `cFile`, then writes only `cFile`
  (`LoginServer.cpp:637`â€“`694`, `fwrite(cFileâ€¦)` at `:694`). On disk the new file ends at
  `\n\n[ITEMLIST]\n\n` with no items/skills/equip/`[EOF]`. The loader tolerates the missing
  `[EOF]` (ends with `cReadModeA==0`), so the char *would* load â€” but it cannot, because of the
  next item. **Fix** (port regression).

- **Fresh characters cannot enter game (`loc-map = default`).** Creation writes
  `character-loc-map = default` (`LoginServer.cpp:522`); the game-server loader rejects unknown
  maps at `Game.cpp:5687` before any loc-x/y=-1 resolution. **Fix**: write a real starting map at
  creation (the remake's `starting_template`).

- **Cross-account character deletion.** `DeleteCharacter` (`LoginServer.cpp:735`â€“`749`) builds
  the path from the packet's `charname` and `DeleteFile`s it without checking `charname âˆˆ chars`.
  Any valid account+password can delete *any* character file by name. **Fix** (security).

- **No accountâ†”character ownership validation at enter-game.** Neither `RequestEnterGame`
  (`LoginServer.cpp:1287`) nor `RequestInitPlayerHandler` (`Game.cpp:1525`) nor the loader
  (no `account-name` keyword, `Game.cpp:7279`â€“`7404`) checks that the logged-in account owns the
  requested character. Knowing a target charname + holding *any* valid account = log in as that
  character. **Fix** (security) via a session token tied to account+character.

- **Char-list record size mismatch (46 vs 42 bytes).** Server `GetCharList` Pushes appr-color as
  `u64` (8 bytes, `LoginServer.cpp:139`,`232`); client `Pop`s into `int m_iApprColor` (4 bytes,
  `CharInfo.h:26`, `Client/Game.cpp:13922`). Each record desyncs by 4 bytes, corrupting the
  map-name read and every subsequent record in a multi-char list. Mostly masked because
  appr-color is always 0 (next bullet) so the stray 4 bytes are zeros. **Fix**: one shared
  fixed-width record.

- **appr-color is never populated in the char list.** `GetCharList` looks for token
  `appr-color-new` (`LoginServer.cpp:211`), but the game server saves `appr-color`
  (`Game.cpp:7952`) and creation writes no appr-color line at all. So `iApprColor` stays 0 â€” the
  char-select preview never gets the saved appearance color. **Fix**.

- **CreateNewAccount field misalignment (quiz/answer).** Client packs email at 20, then
  gender/age/spaces/country/ssn before quiz(143)/answer(188) (`Client/Game.cpp:1291`â€“`1321`);
  server `Pop`s quiz/answer immediately after email at offsets 70/115
  (`LoginServer.cpp:986`â€“`988`). Stored quiz/answer are garbage. Inert because never read back.

- **Passwords stored & compared in plaintext.** Account files hold `account-password = <pw>`
  verbatim (`LoginServer.cpp:1051`â€“`1055`); `AccountLogIn` string-compares plaintext (`:344`).
  Framing key transform (`XSocket.cpp:435`) is reversible obfuscation; `bEncode/bDecode` are
  no-ops (`Misc.cpp:232`â€“`261`). **Fix**: salt+hash.

- **Auth bypass if the password line is absent.** `AccountLogIn` only returns `NoPass` if it
  *encounters* an `account-password` token that mismatches (`:344`). A malformed account file
  lacking the password line falls through to `return Ok` (`:396`) with no password check. Normal
  files always have the line â†’ latent. **Fix**.

- **Fixed 30000-byte load buffer (stack overflow).** `_bDecodePlayerDatafileContents` reads the
  char file into `char cData[30000]` then memcpy's `dwFileSize` bytes with no bound check
  (`Game.cpp:5650`â€“`5667`). A char file >30000 bytes (huge bank, 200 items) overflows the stack
  buffer. `DEF_MSGBUFFERSIZE` is 30000 (`Client.h:30`); `LocalSavePlayerData`'s save buffer is
  `new char[30000]` (`LoginServer.cpp:1365`), so save is bounded but load trusts file size.
  **Fix**: sized I/O.

- **`GetCharList` leaks the file on missing handle.** On `hFile == INVALID_HANDLE_VALUE` it
  `CloseHandle(hFile)` on the invalid handle then `return`s out of the whole loop
  (`LoginServer.cpp:121`â€“`125`), abandoning remaining characters and the partially-built payload.
  **Fix**.

- **`SaveAccountInfo` mode 2/3 are buggy & dead.** They `fread(cData,â€¦)` twice
  (`LoginServer.cpp:1158`â€“`1159`, `1196`â€“`1197`, second read uses `dwFileSize==0`) and do fragile
  `memcpy` surgery; the live delete/password paths use `<fstream>` rewrites instead. Mode 3
  `memcpy(cTxt2, cData, iTest-1)` can underflow if `iTest==0`. **Drop** in rebuild.

- **First-byte directory sharding sign issue.** `AscII%d` uses `acc[0]`/`m_cCharName[0]` as a
  *signed* char in most call sites (`LoginServer.cpp:260`, `Game.cpp:4821`), but
  `LocalSavePlayerData` casts to `(unsigned char)` (`:1379`). Names beginning with a high-bit
  byte (Korean) shard into `AscII-NN` vs `AscII<200+>`, splitting save vs load directories.
  **Drop** sharding entirely in rebuild.

- **Login default ports differ from shipped config.** Client falls back to 2848/9900
  (`GlobalDef.h:25`â€“`26`) but server/config use 2500/9907. A missing `login.cfg` silently points
  the client at the wrong ports. **Fix**: single config source of truth.

- **CONFIRM handoff data ignored.** Client reads server address/port from
  `DEF_ENTERGAMERESTYPE_CONFIRM` into locals and discards them, reconnecting to the config-file
  game port on the log-server address (`Client/Game.cpp:14154`â€“`14168`). Multi-world routing via
  the handoff is non-functional in this build. **Fix**: make the handoff authoritative
  (real `{address, port, session-token}`).

## modernization (for PART B, per decisions.md)

- Put the login server in its own `loginserver/` app (decisions.md mandates `loginserver/`
  separate from `client/`/`server/`). Replace the `_lclients[2000]` flat array + Win32
  `WM_USER_*` pump with an async acceptor + per-connection state via `shared/net`.
- One explicit DTO per message in `shared/net` (account-create, login, char-summary, char-create,
  enter-game) so client and server agree on field order/width â€” this class of mismatch (264-vs-
  partial-read, 46-vs-42) is exactly what `shared/net` exists to prevent. Pick a fixed width for
  appr-color (it is a packed RGB, fits in 32 bits).
- Account store: a single account/character table (SQLite or a structured store behind a
  `shared` repository interface) with salted+hashed passwords; keep the field set for migration,
  drop the `AscII<firstbyte>` sharding and SSN/country.
- Issue a short-lived signed session token at login; require it on the game socket so the game
  server validates accountâ†”character ownership without trusting the client's self-asserted name
  (kills the cross-account-load and cross-account-delete exploits structurally).
- Starting-stat formulas, level-up accounting, validation bounds, and the starting kit move into
  `shared/game` as data (a `starting_template` in `stage/`), not hardcoded in the login handler.
  Persist the kit (fix the `pData`/`cFile` regression) and write a real starting map.

---

## verification log

Re-checked field-by-field against `reference/original/`. Source-of-truth files read in full:
`HGServer/LoginServer.cpp` (all 1404 lines), `HGServer/LoginServer.h`,
`HGServer/Game.cpp` (login dispatch, accept handlers, save composer, loader, validation,
handoff regions), `Client/Game.cpp` (packet composers, char-list parser, CONFIRM handler,
login.cfg), `Client/CharInfo.h`, `Client/XSocket.cpp`, `HGServer/Misc.cpp`, plus headers
(`NetMessages.h`, `Game.h`, `Client.h`, `MessageIndex.h`, `UserMessages.h`, `Msg.h`,
`GlobalDef.h`) and config files (`Files/GServer.cfg`, `CONTENTS/LOGIN.CFG`).

**Byte-layout / wire-format tables verified correct (field-by-field):**
- Â§1 socket topology, globals, accept-handler chain, port sources â€” `Wmain.cpp:556`â€“`560`,`591`,
  `660`; `Game.cpp:322`,`353`,`39943`,`40020`,`40034`. âœ”
- Â§1 MSGID dispatch table â€” all six values and handlers â€” `NetMessages.h:312`â€“`331`,
  `Game.cpp:11869`â€“`11891`. âœ”
- Â§2 framing prefix (cKey + WORD size+3) and XOR cipher math â€” `XSocket.cpp:427`,`430`,
  `433`â€“`438`,`544`â€“`547`. âœ”
- Â§3.1 character save field order (full) â€” `Game.cpp:7596`â€“`8138`. âœ”
- Â§3.2 loader keywordâ†’mode table and validation bounds â€” `Game.cpp:7279`â€“`7496`. âœ”
- Â§4 char-list record (46 bytes server / 42 bytes client) and `Push`/`Pop` `sizeof(T)` semantics
  â€” `LoginServer.cpp:99`â€“`234`, `Game.h:230`â€“`242`, `Client/Game.cpp:13853`â€“`13925`,
  `CharInfo.h:26`. âœ”
- Â§5 create-character body (77) and derived-stat formulas â€” `Client/Game.cpp:1350`â€“`1404`,
  `LoginServer.cpp:531`â€“`688`. âœ”
- Â§6 enter-game body (200) and CONFIRM body (38) â€” `Client/Game.cpp:1407`â€“`1446`,
  `LoginServer.cpp:1338`â€“`1351`. âœ”
- Â§A.9 change-password (46), login (56) bodies â€” `Client/Game.cpp:1241`â€“`1347`. âœ”

**Other claims spot-checked (>20): all confirmed except where noted under "errors fixed":**
constants `DEF_MAXCLIENTLOGINSOCK=2000` (Game.h:62), `DEF_CHARPOINTLIMIT=1000` (Game.h:92),
`DEF_MAXITEMS=50`/`DEF_MAXBANKITEMS=200` (Client.h:31-32), `DEF_MAXMAGICTYPE=100` (Client.h:35),
`DEF_MAXSKILLTYPE=60` (Client.h:36), `DEF_MSGBUFFERSIZE=30000` (Client.h:30),
`DEF_TOTALLEVELUPPOINT=3` (Game.h:81), `WM_USER_BOT_ACCEPT=WM_USER+300` (UserMessages.h:6),
`DEF_MSGFROM_LOGSERVER=2` (Msg.h:15); GServer.cfg ports 9907/2500 and LOGIN.CFG 9907/2500;
GlobalDef defaults 2848/9900 (GlobalDef.h:24-26); `NAME_WORLDNAME1="WS1"` (GlobalDef.h:19);
`WORLDNAMELS="WS1"`/`WORLDNAMELS2="WS2"` (LoginServer.cpp:13-14); cKey `(rand()%255)+1`
(Client/Game.cpp:1128); `bEncode`/`bDecode` no-ops (Misc.cpp:232,248); LU_Pool recompute
`level*3-(sumStats-70)` (Game.cpp:1712); civil "hunter" check `m_cLocation+3` (Game.cpp:6524);
`AccountLogIn` `chars.size()>4` cap (LoginServer.cpp:362) and `return Ok` fall-through (:396);
item name 20-byte pack (Game.cpp:7972-7977); appr1=1187/DefenseRatio=14 at creation
(LoginServer.cpp:548,620); server-select WS1/WS2 (Client/Game.cpp:24862-24876); single-shot
`delete m_pLSock` (Client/Game.cpp:14233); `DeleteLoginClient` deferred-delete (Game.cpp:40039);
`GetCharList` INVALID_HANDLE leak (LoginServer.cpp:121-125); `IsValidName` punctuation set
(LoginServer.cpp:26-42); InitPlayerData loads by charname with no ownership check
(Game.cpp:4816-4828); `appr-color-new` vs `appr-color` token mismatch (LoginServer.cpp:211 vs
Game.cpp:7952).

**Errors found in the original doc and fixed here:**
1. `_iComposePlayerDataFileContents` was cited as `Game.cpp:7596â€“7138` â€” impossible range
   (end < start). The function ends at `Game.cpp:8138` (`return strlen(pData)` at `:8137`).
   Corrected to `7596â€“8138`.
2. XSocket **send** cipher was cited at `XSocket.cpp:440â€“445`; the actual obfuscation loop is
   `433â€“438` (440â€“445 is the send-dispatch tail). Corrected; the combined math itself was right.
3. XSocket **recv** cipher was cited at `XSocket.cpp:564â€“568`; that range is
   `iSendMsgBlockingMode`. The real decode loop is in `pGetRcvDataPointer` at `544â€“547`.
   Corrected.
4. The CreateNewAccount body was summarized as "214+50 = 264 bytes of body." The **body** is
   258 bytes; `iSendMsg(cMsg, 214+50, â€¦)` counts the 6-byte header, so the **packet** is 264
   bytes (258 body + 6 header). Clarified; the offset table (cmdline at 208) was already correct.
5. Minor: the `LoginClient` struct also carries `u32 _timeout_tm` (Game.h:287); the doc listed
   only `_sock` and `_ip`. Added.
6. Minor wording: penalty-block-date fails when block date `>=` today (`Game.cpp:7491`), not
   strictly "in the future." Clarified in Â§3.2.

**Gap closed this pass:** the Â§11 open question "does `loc-map = default` + loc-x/y = -1
short-circuit to a map initial point or hard-fail?" â€” **hard-fail**. The loader rejects the
unknown map name at `Game.cpp:5687` *before* the loc-x/y=-1 `GetMapInitialPoint` resolution
(`Game.cpp:4839`â€“`4840`) is reached. Combined with the lost-kit bug, fresh characters cannot
enter game in this build until patched.

**Not verified (out of scope / needs other artifacts):** anything requiring running the server
or inspecting `Files/HGserver.exe` (build flags, whether the shipped client `Pop`s appr-color as
8 bytes); see open questions.

## open questions

- **Stock-2.24b vs this port.** This login server is a modern reimplementation; could not
  cross-check it against an authentic 1999 Log Server (none in the tree) or against
  `Files/HGserver.exe`. Which byte layouts are wire-compatible with the prebuilt binary vs only
  with rebuilt source is undetermined â€” the create-account 264-byte client packet vs the
  server's partial read suggests the client predates this login server. (Per scope, this matters
  less now: the login wire format is replace-with-modern, not a preservation contract.)
- **`appr-color` width on the wire.** Whether any shipped client build `Pop`s appr-color as 8
  bytes (making `GetCharList`'s `u64` correct) â€” only the `int` client field is visible in
  source (`CharInfo.h:26`). Needs the actual client binary.
- **`G_cCmdLineTokenA` / cmdline** (120 bytes in ENTERGAME, 50 in CREATENEWACCOUNT). Meaning
  (gateway routing token? referral?) is not used by any login handler; `RequestEnterGame` pops
  `cmd_line[120]` and ignores it (`LoginServer.cpp:1306`). Likely a cut gateway-routing field.
- **Account-level limits beyond the 4-character cap.** Only the char cap is enforced in the login
  server. Whether IP-based concurrent-account limits, `BannedList.cfg` IP bans (`Game.cpp:380`â€“
  `399`, anti-downer >9 conns/IP), or `penalty-block-date` time-bans were originally owned by the
  login server is unclear â€” in this build they live in the game-socket accept path / char loader.
- **`reserved-fightzone-id` / `m_iReserveTime` expiry math** (`Game.cpp:7499`â€“`7508`) uses
  `month*10000 + day*100 + hour`; where it is *set* was not traced, so the reservation-expiry
  semantics remain out of scope here.
