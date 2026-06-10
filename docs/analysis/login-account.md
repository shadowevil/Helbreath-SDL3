# login & account system (original Helbreath, HGServer 2.24b port)

Scope: the account/login flow end to end — login server, account storage on disk,
character create/delete/select, world-server list, login→game handoff, password
handling, account-level limits. Persistence formats are documented field-exact (text
files) and byte-exact (wire packets).

Everything cited as `relative/path:line` against
`C:\Users\ShadowEvil\source\repos4\Helbreath\original\`.

> **Provenance warning.** Unlike the rest of the 1999 codebase, the login server in
> this tree is a *modern re-implementation* (`HGServer/LoginServer.cpp`,
> `LoginServer.h`) using `std::string`/`std::vector`/`<fstream>` and the templated
> `Push`/`Pop` helpers from `Game.h`. The genuine 1999 architecture used a **separate**
> Log Server process talking to the game server over sockets; here the "login server"
> is a class (`g_login`) compiled directly into `HGServer.exe` and reached over a second
> listen socket on the same process. Several of the original cross-server messages
> (`MSGID_REQUEST_PLAYERDATA`, `MSGID_RESPONSE_REGISTERGAMESERVER`, etc.) survive only as
> commented-out code (`HGServer/Game.cpp:11696`–`11868`). Treat byte layouts below as the
> behavior of *this* build (the correctness oracle for the remake), not necessarily of
> stock 2.24b.

---

## 1. Process & socket topology

The game server process opens **two** TCP listen sockets, both bound to
`game-server-address` from `Files/GServer.cfg` (`HGServer/Wmain.cpp:556`–`560`):

| socket | global | port source | accept handler | purpose |
|---|---|---|---|---|
| game listen | `G_pListenSock` | `m_iGameServerPort` (`game-server-port`, default 9907) | `WM_USER_ACCEPT` → `OnAccept` → `CGame::bAccept` (`Game.cpp:353`) | in-game play connections |
| login listen | `G_pLoginSock` | `m_iLogServerPort` (`internal-log-server-port`, default 2500) | `WM_USER_ACCEPT_LOGIN` → `OnAcceptLogin` → `CGame::bAcceptLogin` (`Game.cpp:322`) | account/char-list/create/delete/password/enter-game |

`Files/GServer.cfg` (parsed in `Game.cpp:5008`–`5182`, keyword→`cReadMode` table at
`5174`–`5182`):

```
game-server-name = Apocalypse
game-server-address = 127.0.0.1
game-server-port = 9907
log-server-address = 127.0.0.1
internal-log-server-port = 2500          ; -> m_iLogServerPort (login listen port)
gate-server-address = 127.0.0.1
gate-server-port = 6502
game-server-mode = LAN
```

Note the **`m_iLogServerPort` is the login listen port**, not a remote log server — the
remote/gate/sub-log socket machinery is all commented out. `m_cGameServerAddr` (key
`game-server-address`, `cReadMode==10`, `Game.cpp:5112`) is the bind address for both
listens.

### login client slots

Accepted login connections live in `LoginClient* _lclients[DEF_MAXCLIENTLOGINSOCK]`
where `DEF_MAXCLIENTLOGINSOCK = 2000` (`Game.h:62`, array at `Game.h:303`). Each
`LoginClient` (`Game.h:277`–`291`) holds an `XSocket*` and a `char _ip[21]`.
`bAcceptLogin` (`Game.cpp:322`) linear-scans for a free slot, `new LoginClient`, accepts
with window message `WM_USER_BOT_ACCEPT + i + 1` (`WM_USER_BOT_ACCEPT = WM_USER+300`,
`UserMessages.h:6`). Socket events dispatch through `OnSubLogSocketEvent`
(`Game.cpp:39943`) → `OnClientLoginRead` (`Game.cpp:40020`) → `bPutMsgQuene(DEF_MSGFROM_LOGSERVER, …)`.

A login connection is **single-shot**: after one message is dispatched in `MsgProcess`,
`DeleteLoginClient(iClientH)` is called unconditionally (`Game.cpp:11892`). The slot is
nulled and the socket pushed onto `_lclients_disconn` with a timeout timestamp
(`Game.cpp:40034`–`40043`) for deferred deletion. So every account operation = one TCP
connect, one request, one reply, disconnect. The client mirrors this: it `new`s an
`m_pLSock`, connects, sends one request, and deletes the socket in the response handler
(`Client/Game.cpp:14233`–`14234`).

Login message IDs are read as the DWORD at offset 0 (`DEF_INDEX4_MSGID = 0`) and
dispatched in `MsgProcess`'s `DEF_MSGFROM_LOGSERVER` case (`Game.cpp:11691`–`11891`):

| MSGID (NetMessages.h) | value | handler |
|---|---|---|
| `MSGID_REQUEST_CREATENEWACCOUNT` | `0x0FC94202` | `g_login->CreateNewAccount` |
| `MSGID_REQUEST_LOGIN` | `0x0FC94201` | `g_login->RequestLogin` |
| `MSGID_REQUEST_CREATENEWCHARACTER` | `0x0FC94204` | `g_login->ResponseCharacter` |
| `MSGID_REQUEST_DELETECHARACTER` | `0x0FC94207` | `g_login->DeleteCharacter` |
| `MSGID_REQUEST_CHANGEPASSWORD` | `0x0FC94210` | `g_login->ChangePassword` |
| `MSGID_REQUEST_ENTERGAME` | `0x0FC94205` | `g_login->RequestEnterGame` |

**Modern mapping:** put the login server in its own `loginserver/` app (decisions.md
already mandates `loginserver/` separate from `client/`/`server/`). Use `shared/net` for
both listens. Replace the `_lclients[2000]` flat array + Win32 `WM_USER_*` message pump
with an async acceptor and a per-connection state object. Keep the single-request /
disconnect semantics behind a request/response API.

---

## 2. Wire framing & "encryption"

All `XSocket` messages use a 3-byte prefix: `[0]=cKey (1 byte)`, `[1..2]=WORD total
size = payload+3`. Payload starts at offset 3. After the framing prefix the application
buffer is laid out as `[0..3] DWORD msgID`, `[4..5] WORD msgType`, `[6..] body`
(`MessageIndex.h:2`–`3`: `DEF_INDEX4_MSGID=0`, `DEF_INDEX2_MSGTYPE=4`).

`cKey = (rand()%255)+1` per send (`Client/Game.cpp:1128`). When `cKey != 0` the payload
is obfuscated byte-by-byte (`XSocket.cpp:440`–`445`):

```
send:  b[i] = (b[i] + (i ^ cKey)) ^ (cKey ^ (size - i))
recv:  b[i] = (b[i] ^ (cKey ^ (size - i))) - (i ^ cKey)     // XSocket.cpp:564-568
```

This is the only transform on the wire. The *application-level* `CMisc::bEncode` /
`CMisc::bDecode` are **dead no-ops** — both `return true;` before doing anything
(`Misc.cpp:232`–`261`). So although `RequestInitPlayerHandler` calls
`m_Misc.bDecode(cKey, …)` on the char name / account / password (`Game.cpp:1550`,
`1562`, `1571`), it does nothing; names and passwords arrive in **plaintext** after the
framing layer reverses the obfuscation.

**Modern mapping:** the framing key transform is trivially reversible obfuscation, not
security. `shared/net` should keep wire-compatible framing for the oracle but treat it
as encoding, not crypto. Add real transport security (TLS) out-of-band if account
security matters; never store plaintext passwords (see §9).

---

## 3. On-disk account file format

Path (created lazily): `Accounts\\AscII<code>\\<accountname>.txt` where `<code>` =
**decimal value of the account name's first byte** (`acc[0]`), e.g. account `apoc` →
`Accounts\AscII97\apoc.txt`. Built by repeated `strcat` of `"\\"` twice, so the literal
path contains doubled separators `Accounts\\AscII97\\apoc.txt` (Windows collapses them).
Construction: `AccountLogIn` (`LoginServer.cpp:255`–`265`), `CreateNewAccount`
(`LoginServer.cpp:1001`–`1025`), `SaveAccountInfo` (`LoginServer.cpp:1117`–`1127`).

`CreateNewAccount` writes (`LoginServer.cpp:1035`–`1086`), line-exact:

```
Account-generated: Time(<Y>:<Mo>/<D>/<H>/<Mi>) IP(<ip>)
[Account Info]
account-name = <name>            ; first 10 bytes of name (memcpy cName,10)
account-password = <password>    ; first 10 bytes (PLAINTEXT)
account-Email = <email>
account-Quiz = <quiz>
account-Answer = <answer>
account-change-password = <Y> <Mo> <D>

[CHARACTERS]
```

Characters are appended one per line below `[CHARACTERS]` as
`\naccount-character = <charname>` by `SaveAccountInfo` mode 1 (`LoginServer.cpp:1136`–
`1146`), called from character creation (`LoginServer.cpp:697`).

`AccountLogIn` (`LoginServer.cpp:237`) tokenizes on `"= \t\n"` (class `CStrTok`) and
walks a `cReadModeA` state machine:

| keyword token | cReadModeA | action |
|---|---|---|
| `account-name` (12) | 1 | next token must `==` requested account, else `NoAcc` (`:324`) |
| `account-password` (16) | 2 | next token must `==` requested password, else `NoPass` (`:344`) |
| `account-character` (17) | 3 | push char name into `chars` vector; **hard cap >4 → `NoAcc`** (`:362`) |

Return values are `enum class LogIn { Ok, NoAcc, NoPass }` (`LoginServer.h:9`–`14`).
Empty account → `NoAcc`; empty password → `NoPass` (`:249`–`253`). Missing file / size 0 →
`NoAcc` (`:270`–`286`).

**Email / Quiz / Answer are write-only.** Nothing ever reads them back — there is no
password-recovery / secret-question path. They are stored verbatim and ignored.

**Modern mapping:** replace the sharded flat-file store with a single account table
(SQLite or a structured store behind a `shared` repository interface). Keep the field
set for migration but salt+hash the password (decisions.md hard rule: no magic, and
plaintext creds are unacceptable). The `AscII<firstbyte>` sharding was a FAT
directory-fanout hack; drop it.

---

## 4. On-disk character file format

Path: `Characters\\AscII<code>\\<charname>.txt`, `<code>` = decimal of char name's first
byte (`m_cCharName[0]`). Created by character creation (`LoginServer.cpp:444`–`456`),
loaded by the game server on enter-game (`Game.cpp:4816`–`4826`), and re-saved by
`LocalSavePlayerData` (`LoginServer.cpp:1355`) which calls
`CGame::_iComposePlayerDataFileContents` (`Game.cpp:7596`).

### 4.1 authoritative save format (`_iComposePlayerDataFileContents`, Game.cpp:7596–7138)

Tokenized on `"= \t\n"`. The full, ordered, line-exact layout the *game server* writes
(this is the canonical format the loader expects):

```
[FILE-DATE]

file-saved-date: <Y> <Mo> <D> <H> <Mi>

[NAME-ACCOUNT]

character-name     = <name>
account-name       = <account>

[STATUS]

character-profile 	=<profile or "__________">
character-location   = <location string>
character-guild-name = <guild or NONE>
character-guild-GUID = <int or -1>
character-guild-rank = <int>          ; -1 = none
character-loc-map = <mapname>
character-loc-x   = <int>             ; -1 = "use map initial point"
character-loc-y   = <int>

character-HP       = <int>            ; clamped to 30 if <=0 on save
character-MP       = <int>
character-SP       = <int>            ; clamped to 0 if <0
character-LEVEL    = <int>
character-RATING   = <int>
character-STR      = <int>
character-INT      = <int>
character-VIT      = <int>
character-DEX      = <int>
character-MAG      = <int>
character-CHARISMA = <int>
character-LUCK     = <int>
character-EXP      = <int>
character-LU_Pool  = <int>            ; unspent level-up points
character-EK-Count = <int>            ; enemy (EK) kills
character-PK-Count = <int>
character-reward-gold = <int>
character-downskillindex = <int>
character-IDnum1 = <short>            ; per-char anti-dupe id triplet
character-IDnum2 = <short>
character-IDnum3 = <short>
sex-status       = <0/1/2>
skin-status      = <int>
hairstyle-status = <int>
haircolor-status = <int>
underwear-status = <int>
hunger-status    = <int>
timeleft-shutup  = <int>
timeleft-rating  = <int>
timeleft-force-recall  = <int>
timeleft-firm-staminar = <int>
admin-user-level = <int>
penalty-block-date = <Y> <Mo> <D>
character-quest-number = <int>
character-quest-ID     = <int>
current-quest-count    = <int>
quest-reward-type      = <int>
quest-reward-amount    = <int>
character-contribution = <int>
character-war-contribution = <int>
character-quest-completed = <0/1>
special-event-id = <int>
super-attack-left = <int>
reserved-fightzone-id = <num> <reservetime> <ticketnum>
special-ability-time = <int>
locked-map-name = <name>
locked-map-time = <int>
crusade-job = <int>
crusade-GUID = <int>
construct-point = <int>
dead-penalty-time = <int>
party-id = <int>
gizon-item-upgade-left = <int>       ; (sic: "upgade")


appr1 = <int>
appr2 = <int>
appr3 = <int>
appr4 = <int>
appr-color = <int>                   ; itoa(int) — see bug in §10

[ITEMLIST]

character-item = <name padded to 20> <count> <touchType> <touchV1> <touchV2> <touchV3> <color> <specV1> <specV2> <specV3> <curLifeSpan> <attribute>
... (up to DEF_MAXITEMS=50)


character-bank-item = <same 12 fields>   (up to DEF_MAXBANKITEMS=200)


[MAGIC-SKILL-MASTERY]

//------------------012345678901234567890123456789012345678901234567890
magic-mastery     = <DEF_MAXMAGICTYPE=100 concatenated digits, no spaces>
skill-mastery     = <60 space-separated ints>     ; DEF_MAXSKILLTYPE=60
skill-SSN     = <60 space-separated ints>
[ITEM-EQUIP-STATUS]

item-equip-status = <50-char bitmap, '1' = equipped at that item slot>
item-position-x = <50 space-separated ints>       ; inventory icon x per slot
item-position-y = <50 space-separated ints>

[EOF]



```

The item line packs the name into exactly 20 bytes (space-padded, `Game.cpp:7973`–
`7977`). The 12 numeric fields map to `CItem` members in this order: `m_dwCount`,
`m_sTouchEffectType`, `m_sTouchEffectValue1/2/3`, `m_cItemColor`,
`m_sItemSpecEffectValue1/2/3`, `m_wCurLifeSpan`, `m_dwAttribute`.

### 4.2 loader (`_bDecodePlayerDatafileContents`, Game.cpp:5621–7594)

Reads the file into a fixed `char cData[30000]` (`Game.cpp:5650`), tokenizes on
`"= \t\n"`, and runs a `cReadModeA`/`cReadModeB` state machine. Keyword→mode table at
`Game.cpp:7279`–`7404`. Notable points:

- `character-item` (mode 5) and `character-bank-item` (mode 28) consume 12 tokens via a
  nested `cReadModeB` 1..12 sub-machine; each allocates a `new CItem`.
- `item-equip-status` (mode 11) iterates the 50-char bitmap; `'1'` + item is
  `DEF_ITEMTYPE_EQUIP` → calls `bEquipItemHandler`.
- `magic-mastery` (mode 26): each char `token[i]-48` (ASCII digit → value) for 100
  entries.
- `skill-mastery` (mode 27) / `skill-SSN` (mode 41): 60 space-separated ints into
  `m_cSkillMastery[]` / `m_iSkillSSN[]`.
- `character-location` (mode 29): if `location[3..8] == "hunter"` → `m_bIsPlayerCivil=true`.
- `[EOF]` token → `goto DPDC_STOP_DECODING`. If the file ends with a non-zero
  `cReadModeA`/`cReadModeB`, load **fails** (`Game.cpp:7415`).

Post-load validation (`Game.cpp:7430`–`7496`):
- map name must resolve to a hosted map index, else fail.
- `(x,y)` must be a valid loc unless both are `-1`.
- `m_iLU_Pool` in `[0, DEF_CHARPOINTLIMIT]` (`DEF_CHARPOINTLIMIT=1000`, `Game.h:92`).
- each of STR/DEX/VIT/INT/MAG/CHARISMA in `[10, 1000]`.
- char name & account name pass `CMisc::bCheckValidName`.
- penalty-block-date in the future → fail (account is time-banned).
- `m_iLU_Pool` is **recomputed** in `RequestInitDataHandler` as
  `level*3 - (sumStats - 70)` (`Game.cpp:1712`), encoding the rule "70 base stat points
  at level 1, +3 per level."

The loader has **no `account-name` / `character-name` keyword** in its table — so the
game server never validates that the logged-in account owns the character file it loads
(see §9 exploit).

**Modern mapping:** these flat text files are a serialization of the full player record.
Port them to a versioned binary/JSON blob behind `shared/game` save schema, but keep an
import path from the legacy format for migration. The fixed `char cData[30000]` read
buffer is an overflow waiting to happen (see §10); use sized I/O.

---

## 5. Account creation (`CreateNewAccount`, LoginServer.cpp:964)

Client packet `MSGID_REQUEST_CREATENEWACCOUNT` composed at `Client/Game.cpp:1272`–`1326`,
**214+50 = 264 bytes** of body. Client field offsets (after the 6-byte header):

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

The server `Pop`s **only**: name(10), password(10), email(50), quiz(45), answer(25)
(`LoginServer.cpp:984`–`988`). Because the server reads sequentially from offset 0, its
"quiz" actually reads bytes 70..114 (gender+age+spaces+country) and its "answer" reads
115..139 (the SSN region). The quiz/answer stored in the account file are therefore
**not** what the user typed — but since those fields are never read back, this is inert
(documented in §10).

Validation: `IsValidName(cName) && IsValidName(cPassword)` (`:998`); all five fields must
be non-empty (`:990`–`992`). `IsValidName` (`LoginServer.cpp:26`) rejects a large set of
punctuation (`, = space \n \t . \ / : * ? < > | " ` ; @ [ ] ^ _ '`). If the account file
already exists → `DEF_LOGRESMSGTYPE_NEWACCOUNTFAILED (0x0F19)`. Success →
`DEF_LOGRESMSGTYPE_NEWACCOUNTCREATED (0x0F18)`.

Name/password buffers are `char[12]` but only 10 bytes are copied; effective max length =
**10 chars** for both.

**Modern mapping:** define one explicit account-create DTO in `shared/net` so client and
server agree on field order/length (the current 264-vs-140 mismatch is exactly the class
of bug `shared/net` exists to prevent). Drop SSN/country entirely; they are Korea-era
residue.

---

## 6. Login & character list (`RequestLogin` → `AccountLogIn` → `GetCharList`)

Client `MSGID_REQUEST_LOGIN` body (56 bytes, `Client/Game.cpp:1329`–`1347`):
name(10), password(10), world name(30).

Server `RequestLogin` (`LoginServer.cpp:49`):
1. `world_name` must equal `WORLDNAMELS = "WS1"` (`LoginServer.cpp:13`, `:63`) else silent
   return.
2. `IsValidName` on all three.
3. `AccountLogIn(name, pass, chars)`.
4. Branch on `LogIn`:
   - `Ok` → build payload: `Push(int chars.size())` then `GetCharList(...)`; reply
     `DEF_LOGRESMSGTYPE_CONFIRM (0x0F14)`.
   - `NoAcc` → `DEF_LOGRESMSGTYPE_NOTEXISTINGACCOUNT (0x0F17)`.
   - `NoPass` → `DEF_LOGRESMSGTYPE_PASSWORDMISMATCH (0x0F16)`.

`GetCharList` (`LoginServer.cpp:99`) opens each char file and reads a *subset* of fields
via its own `cReadModeA` table (`LoginServer.cpp:203`–`212`): appr1..4, sex-status,
skin-status, character-LEVEL, character-EXP, **`appr-color-new`** (mode 15), and
`character-loc-map` (mode 17). It then `Push`es per character:

| field | Push type | bytes |
|---|---|---|
| char name | char[10] | 10 |
| appr1 | short | 2 |
| appr2 | short | 2 |
| appr3 | short | 2 |
| appr4 | short | 2 |
| sex (`cSex`) | WORD | 2 |
| skin (`cSkin`) | WORD | 2 |
| level (`iLevel`) | WORD | 2 |
| exp (`iExp`) | DWORD | 4 |
| appr color (`iApprColor`) | **u64** | **8** |
| map name | char[10] | 10 |

= **46 bytes/record**. The client parser (`Client/Game.cpp:13853`–`13925`,
`DEF_LOGRESMSGTYPE_CONFIRM`) reads name(10), 7×WORD (14), exp DWORD(4),
`Pop(cp, m_iApprColor)` where `m_iApprColor` is **`int` (4 bytes)** (`CharInfo.h:26`),
then map name(10) = **42 bytes/record**. The 4-byte-per-record mismatch is a real wire
bug (see §10). Account can hold **max 4 characters** (`m_pCharList[4]`,
`Client/Game.h:859`; server cap in `AccountLogIn` `:362`).

On `CONFIRM` the client → `DEF_GAMEMODE_ONSELECTCHARACTER` (`Client/Game.cpp:13933`).

**Modern mapping:** one shared `CharSummary` struct serialized identically on both ends;
pick a fixed width for appr-color (it is conceptually a packed RGB, fits in 32 bits).

---

## 7. Character creation (`ResponseCharacter`, LoginServer.cpp:399)

Client `MSGID_REQUEST_CREATENEWCHARACTER` body (77 bytes, `Client/Game.cpp:1350`–`1404`):
char name(10), account(10), password(10), world(30), then 11 single bytes:
gender, skin, hairstyle, haircolor, underwear, str, vit, dex, int, mag, chr.

Creation rules enforced **client-side** (`Client/Game.cpp:23659`–`23830`): each of the 6
stats starts at 10, max 14, total budget 70 (so 10 points to distribute). Gender 1 or 2.

Server `ResponseCharacter`:
1. world must equal `"WS1"`.
2. `AccountLogIn(account,password)` must be `Ok`.
3. `chars.size() < 4` (else silent return — char limit).
4. `IsValidName` on account/password/charname.
5. If `Characters\AscII<c>\<name>.txt` already exists → `DEF_LOGRESMSGTYPE_NEWCHARACTERFAILED
   (0x0F1D)`.
6. Otherwise create dirs, write the new character file, append
   `account-character = <name>` to the account file via `SaveAccountInfo` mode 1, then
   reply `DEF_LOGRESMSGTYPE_NEWCHARACTERCREATED (0x0F1C)` with name(10) + updated char
   list.

Derived starting values written (`LoginServer.cpp:531`–`633`):
- `HP = vit*3 + 2 + str/2` (the literal `1*2` = 2)  → `:531`
- `MP = mag*2 + 2 + int/2` → `:536`
- `SP = 2 + str*2` → `:541`
- DefenseRatio 14, LEVEL 1, LUCK 10, EXP 0, EK/PK 0, guild NONE, guild-rank -1,
  loc-map `default`, loc-x/y -1, appr1 1187, appr2/3/4 0.

Starting inventory (random, `LoginServer.cpp:637`–`667`): Dagger, RecallScroll,
BigRedPotion, BigGreenPotion, BigBluePotion, Map; plus `rand()%16` → WoodShield for
{1,2,3,4,7,8,15}, otherwise gender-appropriate clothing
(`KneeTrousers(M)`/`Chemise(W)`) with color `iRand`. Starting skills
`skill-mastery = 0 0 0 3 20 24 0 24 0 …` (`:673`) — i.e. 3 in slot 3, 20 in slot 4
(Magic?), 24 in slots 5 and 7. Equip bitmap `00000110000000…` (slots 5,6 equipped).

> **CRITICAL BUG:** every inventory/skill/equip/`[EOF]` line from `:637` onward is
> appended to **`pData`** (the *inbound network buffer*), not to `cFile`. Only `cFile`
> (which ends at `\n\n[ITEMLIST]\n\n`) is written to disk (`fwrite(cFile,…)` at `:694`).
> So freshly created characters get **no starting items, no skills, no magic mastery, no
> equip status, and no `[EOF]` marker** on disk. See §10.

**Modern mapping:** the starting-kit and stat formulas belong in `shared/game` as data
(a `starting_template` in `assets/`), not hardcoded in the login handler. Fix the
`pData`/`cFile` target so the kit actually persists.

---

## 8. Character delete & password change

### DeleteCharacter (`LoginServer.cpp:709`)
Body: charname(10), account(10), password(10), world(30). After `AccountLogIn==Ok` and
`chars.size()>0`:
1. `DeleteFile("Characters\AscII<c>\<charname>.txt")` — path derived **purely from the
   packet's charname** (`:735`–`749`).
2. Rewrite the account file via `<fstream>`, stripping the line
   `account-character = <charname>` (`:762`–`802`).
3. On success reply `DEF_LOGRESMSGTYPE_CHARACTERDELETED (0x0F1F)` + updated char list.

No check that `charname ∈ chars` — see §9 exploit. The commented-out `SaveAccountInfo`
mode 3 (`:822`–`827`) was the intended path; the inline fstream rewrite replaced it.

### ChangePassword (`LoginServer.cpp:830`)
Body: account(10), oldpw(10), newpw(10), newpwconfirm(10) (46-byte client packet,
`Client/Game.cpp:1241`–`1269`). After `AccountLogIn==Ok`:
- `newpw == newpwconfirm` else `DEF_LOGRESMSGTYPE_PASSWORDCHANGEFAIL (0x0A01)`.
- Rewrite account file replacing `account-password = <oldpw>` with
  `account-password = <newpw>` via `<fstream>` (`:887`–`920`).
- Success → `DEF_LOGRESMSGTYPE_PASSWORDCHANGESUCCESS (0x0A00)`.

`SaveAccountInfo` modes 2 (password) and 3 (delete char) still exist
(`LoginServer.cpp:1148`–`1224`) using raw `memcpy` buffer surgery, but the live paths use
the fstream rewrites above; the `SaveAccountInfo` 2/3 branches are effectively dead for
the login flow.

**Modern mapping:** these become simple UPDATE/DELETE against the account store, scoped to
the authenticated account. Verify char ownership server-side.

---

## 9. Login → game handoff (`RequestEnterGame`, LoginServer.cpp:1287)

Client `MSGID_REQUEST_ENTERGAME` body (200 bytes, `Client/Game.cpp:1407`–`1446`):
charname(10), mapname(10), account(10), password(10), level(int 4), world(30),
`G_cCmdLineTokenA`(120). `wMsgType = m_wEnterGameType` (1-based char index, or
`DEF_ENTERGAMEMSGTYPE_*`).

Server flow:
1. world must equal `"WS1"`.
2. `AccountLogIn(account,password)==Ok`.
3. Kick any in-game client with the same account name (`DeleteClient`, `:1324`–`1334`).
4. Reply `DEF_ENTERGAMERESTYPE_CONFIRM (0x0F22)` with body (38 bytes):
   `m_cGameServerAddr`(16) + `(WORD)m_iLogServerPort`(2) + `"WS2"` (`WORLDNAMELS2`, 20).

> Note the server stuffs the **login port** (`m_iLogServerPort`, 2500) into the port
> slot, and the client ignores it anyway.

Client `DEF_ENTERGAMERESTYPE_CONFIRM` handler (`Client/Game.cpp:14154`–`14171`) reads the
address/port/name into **locals**, then connects to
`m_cLogServerAddr : m_iGameServerPort` (both from `login.cfg`), *discarding* the
server-supplied address and port. So the server-side address/port in CONFIRM are vestigial
in this build. The client then opens `m_pGSock` and proceeds with
`MSGID_REQUEST_INITPLAYER` / `MSGID_REQUEST_INITDATA` to the game listen socket.

On the game socket, `RequestInitPlayerHandler` (`Game.cpp:1525`) copies
charname/account/password from the packet (`bDecode` is a no-op), runs duplicate-login
checks (same account → save+kick; same charname different password → kick self), then
`InitPlayerData` (`Game.cpp:4788`) loads `Characters\AscII<c>\<charname>.txt` directly by
**character name** with **no account-ownership check** (the loader has no account-name
field, §4.2).

### client login config (`login.cfg`)
Client reads `contents\login.cfg` (`Client/Game.cpp:625`, parser `bReadLoginConfigFile`
`:14306`). Keys: `log-server-address`, `log-server-port`, `game-server-port`
(`game-server-mode` is parsed but commented out of the keyword table, `:14363`). Sample
`original/CONTENTS/LOGIN.CFG`:

```
[CONFIG]
log-server-address  = 127.0.0.1
log-server-port     = 2500
game-server-port    = 9907
```

Defaults if the file is missing/invalid (`GlobalDef.h:24`–`26`): `DEF_SERVER_IP
"127.0.0.1"`, `DEF_SERVER_PORT 2848` (login), `DEF_GSERVER_PORT 9900` (game). The default
ports differ from the shipped configs (2500/9907), so a missing `login.cfg` will fail to
connect against a stock server.

World-server names: `NAME_WORLDNAME1 = "WS1"` (`GlobalDef.h:19`); the client offers WS1
and WS2 in the server-select screen (`Client/Game.cpp:24862`–`24876`) and maps WS1..WS14+
to display labels at `25844`+. The login server only accepts `"WS1"` (`WORLDNAMELS`).

**Modern mapping:** make the CONFIRM handoff actually authoritative — the login server
should hand the client a real `{address, port, session-token}` and the client should use
it (enabling true multi-world / load-balanced game servers). Issue a short-lived signed
session token at login and require it on the game socket so the game server can validate
account↔character ownership without trusting the client's self-asserted name.

---

## 10. quirks and bugs

- **Created characters lose their entire starting kit (and are malformed).**
  `ResponseCharacter` appends all `[ITEMLIST]`/`[MAGIC-SKILL-MASTERY]`/
  `[ITEM-EQUIP-STATUS]`/`[EOF]` content to `pData` (the inbound network buffer) instead of
  `cFile`, then writes only `cFile` (`LoginServer.cpp:637`–`694`, `fwrite(cFile…)` at
  `:694`). On disk the new char file ends at `\n\n[ITEMLIST]\n\n` with no items, no
  skills, no equip line, and no `[EOF]`. The loader tolerates the missing `[EOF]` (ends
  with `cReadModeA==0`), so the char loads — but with all-zero skills, the default
  `skill-mastery = 0 0 0 3 20 24…` never applied, and empty inventory. Almost certainly a
  port regression.

- **Cross-account character deletion.** `DeleteCharacter` (`LoginServer.cpp:735`–`749`)
  builds the file path from the packet's `charname` and `DeleteFile`s it without checking
  `charname ∈ chars` (the account's own list). Any client with one valid account+password
  can delete *any* character file by name. The account-line strip (`:779`–`802`) only
  touches the attacker's own account file, so the victim's account still references a now
  deleted char, but the char data is gone.

- **No account↔character ownership validation at enter-game.** Neither `RequestEnterGame`
  (`LoginServer.cpp:1287`) nor `RequestInitPlayerHandler` (`Game.cpp:1525`) nor the char
  loader (`_bDecodePlayerDatafileContents`, no `account-name` keyword, `Game.cpp:7279`–
  `7404`) checks that the logged-in account owns the requested character. Knowing a target
  character's name + holding *any* valid account = log in as that character with their
  stats/items. The `account-name` field in the char file is write-only.

- **Char-list record size mismatch (46 vs 42 bytes).** Server `GetCharList` Pushes
  appr-color as `u64` (8 bytes, `iApprColor` declared `u64` at `LoginServer.cpp:139`,
  pushed `:232`); client `Pop`s into `int m_iApprColor` (4 bytes, `CharInfo.h:26`,
  `Client/Game.cpp:13922`). Each record desyncs by 4 bytes, corrupting the map-name read
  and every subsequent record in a multi-char list. Mostly masked because appr-color is
  always 0 here (next bullet) so the stray 4 bytes are zeros.

- **appr-color is never populated in the char list.** `GetCharList` looks for token
  `appr-color-new` (`LoginServer.cpp:211`), but the game server saves `appr-color`
  (`Game.cpp:7952`) and creation writes no appr-color line at all. So `iApprColor` stays
  0 — the char-select preview never gets the saved appearance color.

- **CreateNewAccount field misalignment (quiz/answer).** Client packs email at 20, then
  gender/age/spaces/country/ssn before quiz(143)/answer(188) (`Client/Game.cpp:1291`–
  `1321`); server `Pop`s quiz/answer immediately after email at offsets 70/115
  (`LoginServer.cpp:986`–`988`). Stored quiz/answer are garbage. Inert because those
  fields are never read back.

- **Passwords stored and compared in plaintext.** Account files hold
  `account-password = <pw>` verbatim (`LoginServer.cpp:1051`–`1055`); `AccountLogIn`
  string-compares plaintext (`:344`). The framing key transform (`XSocket.cpp:440`) is
  reversible obfuscation, and `CMisc::bEncode/bDecode` are no-ops (`Misc.cpp:232`–`261`).

- **Auth bypass if the password line is absent.** `AccountLogIn` only returns `NoPass` if
  it *encounters* an `account-password` token that mismatches (`:344`). If a malformed
  account file lacks the password line, the function falls through to `return Ok`
  (`:396`) with no password check. Normal files always have the line, so this is
  latent.

- **Fixed 30000-byte load buffer.** `_bDecodePlayerDatafileContents` reads the char file
  into `char cData[30000]` then memcpy's `dwFileSize` bytes with no bound check
  (`Game.cpp:5650`–`5667`). A char file >30000 bytes (huge bank, 200 items) overflows the
  stack buffer. `DEF_MSGBUFFERSIZE` is 30000 (`Client.h:30`); the save buffer in
  `LocalSavePlayerData` is `new char[30000]` (`LoginServer.cpp:1365`), so save is bounded
  but load trusts file size.

- **`GetCharList` leaks the file on missing handle.** On
  `hFile == INVALID_HANDLE_VALUE` it `CloseHandle(hFile)` on the invalid handle then
  `return`s out of the whole loop (`LoginServer.cpp:121`–`125`), abandoning remaining
  characters and the partially-built payload.

- **`SaveAccountInfo` mode 2/3 are buggy & dead.** They `fread(cData,…)` twice
  (`LoginServer.cpp:1158`–`1159`, `1196`–`1197`, second read uses `dwFileSize==0`) and do
  fragile `memcpy` surgery; the live delete/password paths use `<fstream>` rewrites
  instead. Mode 3 `memcpy(cTxt2, cData, iTest-1)` can underflow if `iTest==0`.

- **First-byte directory sharding sign issue.** `AscII%d` uses `acc[0]`/`m_cCharName[0]`
  as a *signed* char in most call sites (`LoginServer.cpp:260`, `4821`), but
  `LocalSavePlayerData` casts to `(unsigned char)` (`:1379`). Names beginning with a
  high-bit byte (Korean) would shard into `AscII-NN` vs `AscII<200+>`, splitting
  save vs load directories.

- **Login default ports differ from shipped config.** Client falls back to 2848/9900
  (`GlobalDef.h:25`–`26`) but server/config use 2500/9907. A missing `login.cfg` silently
  points the client at the wrong ports.

- **CONFIRM handoff data ignored.** Client reads server address/port from
  `DEF_ENTERGAMERESTYPE_CONFIRM` into locals and discards them, reconnecting to the
  config-file game port on the log-server address (`Client/Game.cpp:14154`–`14168`).
  Multi-world routing via the handoff is therefore non-functional in this build.

---

## 11. open questions

- **Stock-2.24b vs this port.** This login server is a modern reimplementation; I could
  not cross-check it against an authentic 1999 Log Server (none is present in the tree).
  Which byte layouts are wire-compatible with the prebuilt `Files/HGserver.exe` vs only
  with rebuilt source is undetermined — the create-account 264-byte client packet vs the
  server's partial read suggests the client predates this login server.
- **`appr-color` width of record.** Whether any shipped client build `Pop`s appr-color as
  8 bytes (making `GetCharList`'s `u64` correct) — I only see the `int` client field
  here. Needs confirmation against the actual client binary.
- **`G_cCmdLineTokenA` / cmdline (120 bytes in ENTERGAME, 50 in CREATENEWACCOUNT).** Its
  meaning (gateway routing token? referral?) is not used by any login handler I read;
  `RequestEnterGame` pops `cmd_line[120]` and ignores it (`LoginServer.cpp:1306`).
- **Account-level limits beyond char count.** Only the 4-character cap is enforced here.
  Whether IP-based concurrent-account limits, the `BannedList.cfg` IP ban
  (`Game.cpp:380`–`399`, anti-downer at >9 conns/IP), or `penalty-block-date` time-bans
  were originally driven by the login server is unclear — in this build they live in the
  game-socket accept path / char loader, not the login server.
- **`reserved-fightzone-id` / `m_iReserveTime` date math** (`Game.cpp:7499`–`7508`) uses
  `month*10000 + day*100 + hour`; I did not trace where it is set, so the exact
  reservation-expiry semantics are out of scope here.
- **`character-loc-map = default` on creation** (`LoginServer.cpp:522`): the map name
  `default` is not a real map; the loader would reject it (`Game.cpp:5687`). Combined with
  the §10 "lost kit" bug, fresh characters may be unable to enter game at all until
  patched — I could not run the server to confirm whether `loc-x/y = -1` + `default`
  short-circuits to a map initial point or hard-fails.
