# networking & wire protocol

System owner: networking-protocol. Scope: the full TCP wire protocol on **both** sides of the
1999 Helbreath 2.24b code â€” client (`reference/original/Client/`) and the combined game+login server
(`reference/original/HGServer/`). This document is the byte-precision oracle for the remake's
wire-compatibility mandate (`design/decisions.md` "fidelity strategy": *Wire-protocol byte
compatibility: YES. The 1999 binaries are the correctness oracle.*).

Everything here is cited as `relative/path:line`. Where a constant carries meaning it is named
and explained. Hex message IDs are reproduced verbatim from the twin `NetMessages.h` files.

> Terminology note (aligns with `design/decisions.md`): the remake puts all packet definitions and
> serialization in `shared/net`; the loginserver is a **separate** application
> (`loginserver/`). In the *original* 2.24b tree there is **no** separate login/gate binary â€” the
> login server is compiled into `HGServer` (`reference/original/HGServer/LoginServer.cpp`) and the gate/log
> server links are stubbed out (commented). This doc documents the original as-is and flags where
> the remake's three-process split must reproduce the same bytes.

---

## 1. transport & framing (XSocket)

Both sides share a near-identical async WinSock-1/2 wrapper class `XSocket`
(`reference/original/Client/XSocket.cpp`, `reference/original/HGServer/XSocket.cpp`; headers
`reference/original/Client/XSocket.h`, `reference/original/HGServer/XSocket.h`). It is an `WSAAsyncSelect`-based,
message-pumped, non-blocking TCP socket with a **3-byte length-prefixed frame** and an optional
per-message XOR cipher.

### 1.1 the 3-byte frame header

Every message on the wire is:

```
offset  size  field        meaning
0       1     cKey         encryption key byte (0 = plaintext)
1       2     wMsgSize     total frame size = payload + 3   (little-endian WORD)
3       N     payload      N = wMsgSize - 3
```

- Send side builds this in `XSocket::iSendMsg` (`reference/original/Client/XSocket.cpp:417`):
  `m_pSndBuffer[0] = cKey;` then `*(WORD*)(m_pSndBuffer+1) = (WORD)(dwSize + 3);` then the
  payload is `memcpy`'d to `m_pSndBuffer+3`.
- Receive side is a 2-state reader in `XSocket::_iOnRead` (`reference/original/Client/XSocket.cpp:205`):
  - State `DEF_XSOCKSTATUS_READINGHEADER` (=11): reads exactly **3** bytes
    (`m_dwReadSize` initialized to 3 in the constructor, `XSocket.cpp:22`). Once it has them it
    reads `wp = (WORD*)(m_pRcvBuffer+1)` and sets the body length to `*wp - 3`
    (`XSocket.cpp:233-234`).
  - State `DEF_XSOCKSTATUS_READINGBODY` (=12): reads the remaining `*wp - 3` bytes.
  - A zero-length body (`*wp == 3`) completes immediately and returns
    `DEF_XSOCKEVENT_READCOMPLETE` (`XSocket.cpp:236-241`).
  - A body larger than the allocated receive buffer returns
    `DEF_XSOCKEVENT_MSGSIZETOOLARGE` and resets (`XSocket.cpp:243-248`).

Because `wMsgSize` is a 16-bit unsigned, **the maximum frame is 65535 bytes** (payload â‰¤ 65532),
but the actual ceiling is the buffer size passed to `bInitBufferSize` (see Â§1.6).

**Modern mapping:** `shared/net` keeps the exact same `[u8 key][u16 size][payload]` framing so
existing servers/clients stay byte-compatible. Use `std::byte` spans + an explicit
little-endian read (`std::endian`/manual shifts), not raw `WORD*` casts (which assume LE host).
The decisions doc already mandates framing+version; the version field is an **addition layered
above** this frame, never a change to it, to preserve byte-compat in legacy mode.

### 1.2 the per-message XOR cipher (the "encryption")

When `cKey != 0`, the payload (only the `dwSize` payload bytes, **not** the 3-byte header) is
obfuscated. From `XSocket::iSendMsg` (`reference/original/Client/XSocket.cpp:433-438`):

```c
if (cKey != 0) {
    for (i = 0; i < (int)(dwSize); i++) {
        m_pSndBuffer[3+i] += (i ^ cKey);
        m_pSndBuffer[3+i]  = (char)( m_pSndBuffer[3+i] ^ (cKey ^ (dwSize - i)) );
    }
}
```

Decryption in `XSocket::pGetRcvDataPointer` (`reference/original/Client/XSocket.cpp:544-549`) applies the
inverse in reverse order:

```c
if (cKey != 0) {
    for (i = 0; i < (int)(dwSize); i++) {
        m_pRcvBuffer[3+i] = (char)( m_pRcvBuffer[3+i] ^ (cKey ^ (dwSize - i)) );
        m_pRcvBuffer[3+i] -= (i ^ cKey);
    }
}
```

So per byte `i` of a payload of length `L=dwSize` with key `k`:
- encrypt: `c = ((p + (i^k)) ^ (k ^ (L - i)))`
- decrypt: `p = ((c ^ (k ^ (L - i))) - (i^k))`

All arithmetic is on `char` (8-bit, wrap-around). `(L - i)` is computed in `int` then effectively
truncated to 8 bits by the `char` store. The key is chosen randomly **per send**:
`cKey = (char)(rand() % 255) + 1;` (client `Game.cpp:1128`, server `SendEventToNearClient_TypeA`
`Game.cpp:2996`) â€” so `cKey` is in `1..255`, never 0.

**Who uses a key vs plaintext:** the sender decides per call. In client `bSendCommand`, login and
account packets pass `cKey` (e.g. `MSGID_REQUEST_LOGIN` at `Game.cpp:1346`), while gameplay motion
commands pass **no key** â†’ 0 (e.g. `iSendMsg(cMsg, 11)` for `MSGID_REQUEST_SETITEMPOS`,
`Game.cpp:1494`; the motion default case `iSendMsg(cMsg, 17+4)` `Game.cpp:1893`). The server
encrypts the broadcast event/notify packets (passes `cKey` in `SendEventToNearClient_TypeA`,
`Game.cpp:3205` etc.) but sends the big init/data dumps in plaintext (`iSendMsg(pBuffer, 124)`,
`Game.cpp:1791`).

**Important subtlety for the remake:** the cipher is keyed only by the 1-byte `cKey` and the
payload length. There is **no secret** â€” it's pure obfuscation, trivially reversible, and provides
zero security. It also doubles as a weak integrity check (a corrupted/short frame decrypts to
garbage). The server additionally runs name/account fields through `CMisc::bDecode` after XOR
decryption â€” but **`bEncode`/`bDecode` are no-ops**: both `return true;` immediately before doing
anything (`reference/original/HGServer/Misc.cpp:237`, `:253`; client `Misc.cpp:217`,`:227`). So that second
layer is dead.

**Modern mapping:** reproduce the XOR transform **exactly** in `shared/net` (it is part of the
byte stream the legacy oracle expects). Wrap it behind a `cipher(key, span)` free function with
the encrypt/decrypt pair above. Do not "improve" it in legacy-compat mode. Real transport security
(if ever added) is a separate, negotiated layer gated by the protocol version field.

### 1.3 message-index constants (header layout within payload)

The payload's first 6 bytes are a fixed sub-header on essentially every message:

```
payload off  size  field        constant                  value
0            4     dwMsgID      DEF_INDEX4_MSGID           0   (Game.h:73 / MessageIndex.h:2)
4            2     wMsgType     DEF_INDEX2_MSGTYPE         4   (Game.h:74 / MessageIndex.h:3)
6            ...   body
```

`dwMsgID` is the 32-bit message id (the `MSGID_*` constants). `wMsgType` is a 16-bit
sub-type/discriminator (the `DEF_MSGTYPE_*`, `DEF_COMMONTYPE_*`, `DEF_NOTIFY_*`, action ids, or 0).
Body starts at payload offset 6, i.e. `pData + DEF_INDEX2_MSGTYPE + 2`. This idiom appears
literally thousands of times on both sides.

**Modern mapping:** define one `struct MsgHeader { u32 id; u16 type; }` (packed, LE) in
`shared/net`; body readers take `std::span<const std::byte>` starting after it. Replace the
`(char*)cp; cp += n` pointer-walk with a typed `ByteReader`/`ByteWriter` (the client already grew
ad-hoc `Push`/`Pop` helpers â€” `reference/original/Client/Game.h:191-235` â€” that the remake should formalize).

### 1.4 XSocket event return codes

`iOnSocketEvent` (`reference/original/Client/XSocket.cpp:68`) dispatches WinSock `FD_*` notifications and
returns negative status codes (`XSocket.h:31-46`). The host (`OnGameSocketEvent`,
`OnLogSocketEvent`, server `OnClientSocketEvent`) switches on them:

| code | value | meaning |
|---|---|---|
| `DEF_XSOCKEVENT_SOCKETMISMATCH` | -121 | wParam socket â‰  m_Sock |
| `DEF_XSOCKEVENT_CONNECTIONESTABLISH` | -122 | FD_CONNECT success |
| `DEF_XSOCKEVENT_RETRYINGCONNECTION` | -123 | FD_CONNECT failed, retrying |
| `DEF_XSOCKEVENT_ONREAD` | -124 | partial read, more to come |
| `DEF_XSOCKEVENT_READCOMPLETE` | -125 | a full frame is ready (`pGetRcvDataPointer`) |
| `DEF_XSOCKEVENT_UNKNOWN` | -126 | |
| `DEF_XSOCKEVENT_SOCKETCLOSED` | -127 | FD_CLOSE / recv==0 |
| `DEF_XSOCKEVENT_BLOCK` | -128 | WSAEWOULDBLOCK |
| `DEF_XSOCKEVENT_SOCKETERROR` | -129 | |
| `DEF_XSOCKEVENT_CRITICALERROR` | -130 | alloc failure in unsent-data queue |
| `DEF_XSOCKEVENT_NOTINITIALIZED` | -131 | |
| `DEF_XSOCKEVENT_MSGSIZETOOLARGE` | -132 | body > buffer size |
| `DEF_XSOCKEVENT_CONFIRMCODENOTMATCH` | -133 | (declared; used by server accept paths) |
| `DEF_XSOCKEVENT_QUENEFULL` | -134 | unsent-data ring full |
| `DEF_XSOCKEVENT_UNSENTDATASENDBLOCK` | -135 | FD_WRITE drained partially |
| `DEF_XSOCKEVENT_UNSENTDATASENDCOMPLETE` | -136 | FD_WRITE fully drained |

### 1.5 unsent-data queue (application-level send buffering)

Because the socket is non-blocking, `iSendMsg` may not be able to push the whole frame. The class
keeps a ring of pending buffers `m_pUnsentDataList[DEF_XSOCKBLOCKLIMIT]`
(`XSocket.h:100`, size `DEF_XSOCKBLOCKLIMIT = 300`, `XSocket.h:48`) with head/tail indices
`m_sHead`/`m_sTail`. Flow:

- `_iSend` (`XSocket.cpp:286`): if the queue head is occupied, registers the new data and returns
  `DEF_XSOCKEVENT_BLOCK`; otherwise loops `send()` until WSAEWOULDBLOCK, then registers the
  remainder.
- `_iRegisterUnsentData` (`XSocket.cpp:366`): `new char[iSize]`, copies, advances tail; wraps at
  `m_iBlockLimit` (constructor arg, not the array size constant â€” they happen to match at 300).
  Returns 0 if the slot is occupied â†’ caller maps to `DEF_XSOCKEVENT_QUENEFULL` â†’ connection drop.
- On `FD_WRITE`, `_iSendUnsentData` (`XSocket.cpp:383`) drains the ring in order; a partial drain
  reallocs the head buffer with the leftover tail bytes.

**Modern mapping:** the decisions doc already specifies "one coalesced send per tick" and a
non-blocking pump. Replace the per-message `new char[]` ring with a single growable per-connection
`std::vector<std::byte>` out-buffer (or a ring of spans into an arena). Keep the semantics: full
buffer â†’ drop the connection (back-pressure as a kill is the legacy behavior; the rate-limiting
improvement is allowed but must not change which bytes go out).

### 1.6 buffer sizes & socket options

- Client game socket buffer: `m_pGSock->bInitBufferSize(30000)` (`reference/original/Client/Game.cpp:14169`).
  `bInitBufferSize` over-allocates by 8 bytes (`new char[dwBufferSize+8]`, `XSocket.cpp:57`).
- Server per-client and login buffers: `DEF_MSGBUFFERSIZE = 30000`
  (`reference/original/HGServer/Client.h:30`; used at `Game.h:283`, `Game.cpp:845`). The server message
  pump scratch buffer is `m_pMsgBuffer[DEF_MSGBUFFERSIZE+1]` (`Game.h:902`).
- SO_RCVBUF/SO_SNDBUF set to `8192*5 = 40960` on connect/accept (`XSocket.cpp:146-148`,
  `:191-193`, `:502-504`).
- `listen()` backlog = 5 (`XSocket.cpp:469`).
- Client block limit: `DEF_SOCKETBLOCKLIMIT = 300` (`reference/original/Client/Game.h:76`).
- Server block limit: `DEF_SERVERSOCKETBLOCKLIMIT = 300` (`reference/original/HGServer/Game.h:58`);
  login-client sockets use `DEF_CLIENTSOCKETBLOCKLIMIT` (`Game.h:282`).

### 1.7 clientâ†”server differences in XSocket

`fc` diff of the two `XSocket.cpp` files (functionally near-identical; differences are cosmetic
and one allocator bug):
- Server includes `Client.h` + `winmain.h`; client does not.
- **Memory-management bug on the server:** the server's destructor and `bInitBufferSize` use
  scalar `delete`/`delete m_pRcvBuffer` on array-`new[]` buffers and on
  `m_pUnsentDataList[i]` (server `XSocket.cpp:49-53,61-62`), whereas the client correctly uses
  `delete[]` (client `XSocket.cpp:44-47,54-55`). UB on the server; works in practice on MSVC.
- Server `iSendMsg` writes `*wp = dwSize + 3;` without the client's `(WORD)` cast
  (server `:437` vs client `:430`) â€” same bytes.
- Server `XSocket(HWND, int)` sets `m_bIsWriteEnabled = false` redundantly at the end of the
  ctor (server `:42`).
- Korean comments throughout the server copy (translated inline where load-bearing; they only
  narrate, e.g. "read the socket buffer empty and close" before `_CloseConn`).

**Modern mapping:** one `shared/net` socket class for both apps; the array/scalar `delete`
mismatch simply disappears with `std::vector`.

---

## 2. connection topology & message pump

### 2.1 client side

- Two sockets: `m_pLSock` (to login server) and `m_pGSock` (to game server). Both `class XSocket`.
- Default endpoints (`reference/original/Client/GlobalDef.h:24-26`):
  `DEF_SERVER_IP = "127.0.0.1"`, `DEF_SERVER_PORT = 2848` (login), `DEF_GSERVER_PORT = 9900`
  (game). Overridable via `login.cfg` parsed by `bReadLoginConfigFile`
  (`reference/original/Client/Game.cpp:14306`): keys `log-server-address`, `log-server-port`,
  `game-server-port`. `bReadIp` (`Game.cpp:14298`) sets the compiled defaults.
- WinSock notification messages: `WM_USER_GAMESOCKETEVENT = WM_USER+2000`,
  `WM_USER_LOGSOCKETEVENT = WM_USER+2001` (`reference/original/Client/Game.h:104-105`). Routed by `WndProc`
  to `OnGameSocketEvent` (`Game.cpp:993`) / `OnLogSocketEvent` (`Game.cpp:13667`).
- On `READCOMPLETE`: `pData = m_pXSock->pGetRcvDataPointer(&dwMsgSize)` (decrypts in place) then
  `GameRecvMsgHandler(dwMsgSize, pData)` (`Game.cpp:3049`) or `LogRecvMsgHandler(pData)`
  (`Game.cpp:14237` â†’ `LogResponseHandler`).
- `GameRecvMsgHandler` switches on `*(DWORD*)(pData + DEF_INDEX4_MSGID)` (the 32-bit MSGID) and
  fans out to ~25 handlers (table in Â§5).

### 2.2 server side

- Two listen sockets, created in `Wmain.cpp`:
  - `G_pListenSock->bListen(m_cGameServerAddr, m_iGameServerPort, WM_USER_ACCEPT)`
    (`reference/original/HGServer/Wmain.cpp:557`) â€” the **game** port.
  - `G_pLoginSock->bListen(m_cGameServerAddr, m_iLogServerPort, WM_USER_ACCEPT_LOGIN)`
    (`Wmain.cpp:560`) â€” the **login** port.
  Note both listen on `m_cGameServerAddr` (the game server's own bind address); the login service
  is just a second port on the same process.
- WinSock user messages (`reference/original/HGServer/UserMessages.h`): `WM_USER_ACCEPT = WM_USER+100`,
  `WM_USER_ACCEPT_LOGIN = WM_USER+101`, `WM_USER_BOT_ACCEPT = WM_USER+300`,
  `WM_ONLOGSOCKETEVENT = WM_USER+200`, `WM_ONCLIENTSOCKETEVENT = WM_USER+1100`.
- Accept paths:
  - Game: `WM_USER_ACCEPT` â†’ `OnAccept()` â†’ `CGame::bAccept` (`Game.cpp:353`). Finds a free
    `m_pClientList[i]` (i in `1..DEF_MAXCLIENTS-1`, `DEF_MAXCLIENTS = 2000`, `Game.h:61`), creates
    `CClient`, accepts into `m_pClientList[i]->m_pXSock` with notify msg
    `WM_ONCLIENTSOCKETEVENT + i`. Includes IP ban check (`GameConfigs\BannedList.cfg`,
    `DEF_MAXBANNED`) and an **anti-downer** rule: >9 concurrent connections from one IP auto-bans
    that IP (`Game.cpp:393-412`).
  - Login: `WM_USER_ACCEPT_LOGIN` â†’ `OnAcceptLogin()` â†’ `CGame::bAcceptLogin` (`Game.cpp:322`).
    Finds a free `_lclients[i]` (i in `0..DEF_MAXCLIENTLOGINSOCK-1`, `DEF_MAXCLIENTLOGINSOCK =
    2000`, `Game.h:62`), creates `LoginClient` (`Game.h:277`), accepts with notify msg
    `WM_USER_BOT_ACCEPT + i + 1`.
- Per-socket events:
  - Client: `OnClientSocketEvent` (`Game.cpp:446`) recovers `iClientH = message -
    WM_ONCLIENTSOCKETEVENT`. On `READCOMPLETE` â†’ `OnClientRead` (`Game.cpp:925`):
    `pGetRcvDataPointer(&dwMsgSize, &cKey)` then `bPutMsgQuene(DEF_MSGFROM_CLIENT, ...)`.
  - Login: routed via the `default:` arm of `WndProc` (`Wmain.cpp:154`): messages in
    `(WM_USER_BOT_ACCEPT+1 .. +DEF_MAXCLIENTLOGINSOCK)` â†’ `OnSubLogSocketEvent` (`Game.cpp:39943`),
    which recovers `iLogSockH = message - WM_USER_BOT_ACCEPT - 1` and on `READCOMPLETE` calls
    `OnClientLoginRead` (`Game.cpp:40020`) â†’ `bPutMsgQuene(DEF_MSGFROM_LOGSERVER, ...)`.

### 2.3 the message queue and pump

- `bPutMsgQuene(cFrom, pData, dwMsgSize, iIndex, cKey)` (`Game.cpp:11900`) appends a `CMsg` to the
  ring `m_pMsgQuene[DEF_MSGQUENESIZE]` (`DEF_MSGQUENESIZE = 100000`, `Game.h:77`). `cFrom` is one
  of `DEF_MSGFROM_CLIENT=1`, `DEF_MSGFROM_LOGSERVER=2`, `DEF_MSGFROM_GATESERVER=3`
  (`reference/original/HGServer/Msg.h:14-16`). The per-message `cKey` is stored so the body can be decoded
  later â€” actually `pGetRcvDataPointer` already decrypted in place before queueing, so `cKey` is
  carried for the `CMisc::bDecode` (no-op) second pass.
- `CGame::MsgProcess` (`Game.cpp:11384`) drains the queue each pump: `bGetMsgQuene` then a big
  `switch (cFrom)`:
  - `DEF_MSGFROM_CLIENT` (`Game.cpp:11517`): switch on `*dwpMsgID` â†’ the gameplay handlers
    (motion, common, chat, guild, teleport, etc.).
  - `DEF_MSGFROM_LOGSERVER` (`Game.cpp:11691`): switch on `*dwpMsgID` â†’ the integrated login
    handlers `g_login->RequestLogin/CreateNewAccount/ResponseCharacter/DeleteCharacter/
    ChangePassword/RequestEnterGame`, then unconditionally `DeleteLoginClient(iClientH)`
    (`Game.cpp:11892`). I.e. **login is one request â†’ one response â†’ disconnect** per socket.
  - `DEF_MSGFROM_GATESERVER` (`Game.cpp:11424`): entirely commented out in 2.24b.

**Modern mapping:** the single global ring + WM_USER fan-in is Win32-specific. `shared/net` exposes
a poll/select (or IOCP/epoll) reactor; per-connection inbound frames are pushed to a lock-free
SPSC queue drained once per simulation tick (decisions doc: "non-blocking network pump every
frame"). Keep `MsgFrom` as an enum tag on dequeued messages.

---

## 3. login / character / enter-game handshake

This is the clientâ†’loginâ†’game sequence. The login server lives in `HGServer`
(`reference/original/HGServer/LoginServer.cpp`) and uses **flat-file** account/character storage.

### 3.1 sequence overview

```
client                     login service (HGServer port 2848)        game service (port 9900)
  |  connect LSock ----------->|
  |  MSGID_REQUEST_LOGIN ----->| AccountLogIn() reads Accounts\AscII<c>\<acc>.txt
  |  <-- RESPONSE_LOG(CONFIRM + charlist) ----|  (then HGServer DeleteLoginClient -> socket closed)
  |
  | (optional) MSGID_REQUEST_CREATENEWACCOUNT / CREATENEWCHARACTER / DELETECHARACTER /
  |            CHANGEPASSWORD  -- each its own connect, one response, disconnect
  |
  |  connect LSock again
  |  MSGID_REQUEST_ENTERGAME ->| RequestEnterGame() -> picks game server addr/port
  |  <-- RESPONSE_LOG(ENTERGAMERESTYPE_CONFIRM: addr16 + port2 + name20) ----|
  |
  |  connect GSock (addr/port from above) ---------------------------------->|
  |  MSGID_REQUEST_INITPLAYER (auto on connect, ConnectionEstablishHandler) ->| RequestInitPlayerHandler
  |  <-- RESPONSE_INITPLAYER(CONFIRM/REJECT) -------------------------------- |
  |  MSGID_REQUEST_INITDATA -------------------------------------------------> | RequestInitDataHandler
  |  <-- PLAYERCHARACTERCONTENTS, PLAYERITEMLISTCONTENTS, RESPONSE_INITDATA -- |
  |  ...in-game...
```

- On game-socket connect, `ConnectionEstablishHandler(DEF_SERVERTYPE_GAME)`
  (`reference/original/Client/Game.cpp:3146`) auto-sends `MSGID_REQUEST_INITPLAYER`.
- On login-socket connect, `ConnectionEstablishHandler(DEF_SERVERTYPE_LOG)` resends whatever
  `m_dwConnectMode` was set to (LOGIN / CREATENEWACCOUNT / CREATENEWCHARACTER / ENTERGAME /
  DELETECHARACTER / CHANGEPASSWORD / INPUTKEYCODE), `Game.cpp:3155-3178`.
- `InitPlayerResponseHandler` (`Game.cpp:3183`): on `DEF_MSGTYPE_CONFIRM` (=0x0F14) it sends
  `MSGID_REQUEST_INITDATA` and goes to `DEF_GAMEMODE_ONWAITINGINITDATA`; on `DEF_MSGTYPE_REJECT`
  (=0x0F15) it shows message "3J".

### 3.2 packet: MSGID_REQUEST_LOGIN (0x0FC94201), clientâ†’login

Built in `bSendCommand` (`reference/original/Client/Game.cpp:1329-1347`), parsed in
`LoginServer::RequestLogin` (`reference/original/HGServer/LoginServer.cpp:49`). **Sent with cKey** (encrypted
payload). Total frame payload = 56 bytes:

```
payload off  size  field
0            4     MSGID (0x0FC94201)
4            2     wMsgType (0)
6            10    account name   (m_cAccountName, NUL-padded to 10)
16           10    account password
26           30    world server name (m_cWorldServerName; server checks == "WS1")
total 56
```

Server: `AccountLogIn(cName, cPassword, chars)` reads `Accounts\\AscII<firstchar>\\<acc>.txt`,
matches `account-name`/`account-password` tokens, collects up to 4 `account-character` entries.
Returns `LogIn::Ok / NoAcc / NoPass` (`LoginServer.cpp:237`). On Ok it replies
`DEF_LOGRESMSGTYPE_CONFIRM` with `[int charCount][per-char block...]` (see Â§3.4).

### 3.3 packet: RESPONSE_LOG (0x0FC94203) â€” login server â†’ client

One MSGID, many sub-types selected by `wMsgType`. Parsed by `LogResponseHandler`
(`reference/original/Client/Game.cpp:13704`). Sub-type values (`DEF_LOGRESMSGTYPE_*`,
`reference/original/Client/NetMessages.h:392-414`, and the enter-game set `:417-424`):

| wMsgType | value | meaning | client action (`m_cMsg` code) |
|---|---|---|---|
| `DEF_LOGRESMSGTYPE_CONFIRM` | 0x0F14 | login ok, char list follows | select-character screen |
| `DEF_LOGRESMSGTYPE_REJECT` | 0x0F15 | account blocked (+ 3Ã—int block date) | "7H" |
| `DEF_LOGRESMSGTYPE_PASSWORDMISMATCH` | 0x0F16 | | "11" |
| `DEF_LOGRESMSGTYPE_NOTEXISTINGACCOUNT` | 0x0F17 | | "12" |
| `DEF_LOGRESMSGTYPE_NEWACCOUNTCREATED` | 0x0F18 | | "54" |
| `DEF_LOGRESMSGTYPE_NEWACCOUNTFAILED` | 0x0F19 | | "05" |
| `DEF_LOGRESMSGTYPE_ALREADYEXISTINGACCOUNT` | 0x0F1A | | "06" |
| `DEF_LOGRESMSGTYPE_NOTEXISTINGCHARACTER` | 0x0F1B | | "Not existing character!" |
| `DEF_LOGRESMSGTYPE_NEWCHARACTERCREATED` | 0x0F1C | name10 + charlist | "47" |
| `DEF_LOGRESMSGTYPE_NEWCHARACTERFAILED` | 0x0F1D | | "28" |
| `DEF_LOGRESMSGTYPE_ALREADYEXISTINGCHARACTER` | 0x0F1E | | "29" |
| `DEF_LOGRESMSGTYPE_CHARACTERDELETED` | 0x0F1F | charlist | "3A" |
| `DEF_LOGRESMSGTYPE_NOTENOUGHPOINT` | 0x0F30 | | "7I" |
| `DEF_LOGRESMSGTYPE_ACCOUNTLOCKED` | 0x0F31 | | "7K" |
| `DEF_LOGRESMSGTYPE_SERVICENOTAVAILABLE` | 0x0F32 | | "7L" |
| `DEF_LOGRESMSGTYPE_PASSWORDCHANGESUCCESS` | 0x0A00 | | "6B" |
| `DEF_LOGRESMSGTYPE_PASSWORDCHANGEFAIL` | 0x0A01 | | "6C" |
| `DEF_LOGRESMSGTYPE_NOTEXISTINGWORLDSERVER` | 0x0A02 | | "1Y" |
| `DEF_LOGRESMSGTYPE_INPUTKEYCODE` | 0x0A03 | 1-byte sub-result | "8U/82/81/8V/8W" |
| `DEF_LOGRESMSGTYPE_FORCECHANGEPASSWORD` | 0x0A05 | | "6M" |
| `DEF_LOGRESMSGTYPE_INVALIDKOREANSSN` | 0x0A06 | | "1a" |
| `DEF_LOGRESMSGTYPE_LESSTHENFIFTEEN` | 0x0A07 | | "1b" |
| `DEF_ENTERGAMERESTYPE_PLAYING` | 0x0F20 | already playing | query-force-login screen |
| `DEF_ENTERGAMERESTYPE_REJECT` | 0x0F21 | 1-byte reason 1..7 | "3E/3F/33/3D/3G/3Z/3J" |
| `DEF_ENTERGAMERESTYPE_CONFIRM` | 0x0F22 | game server endpoint | connect GSock |
| `DEF_ENTERGAMERESTYPE_FORCEDISCONN` | 0x0F23 | | "3X" |

Note: `0x0F14`/`0x0F15` overload `DEF_MSGTYPE_CONFIRM`/`REJECT` and `DEF_LOGRESMSGTYPE_CONFIRM`/
`REJECT` to the same values â€” context (which MSGID) disambiguates. The server unconditionally
`delete m_pLSock` after a response (`Game.cpp:14233`), matching the server's one-shot login socket.

### 3.4 character-list block (inside CONFIRM / CHARACTERDELETED / NEWCHARACTERCREATED)

Server writer `LoginServer::GetCharList` (`reference/original/HGServer/LoginServer.cpp:99-235`), client
reader inside `LogResponseHandler` (`reference/original/Client/Game.cpp:13731-13804` for CONFIRM path). The
body begins with `int m_iTotalChar` (via `Push(cp2,(int)chars.size())`, read by
`Pop(cp, m_iTotalChar)`), then per character (read into `CCharInfo`):

```
size  field            note
10    name             char[10]
2     appr1            WORD  (sAppr1)
2     appr2            WORD
2     appr3            WORD
2     appr4            WORD
2     sex (sex-status) WORD
2     skin (skin-status) WORD
2     level            WORD
4     exp              DWORD
4(*)  appr-color       see WIDTH BUG below
10    map name         char[10] (character-loc-map)
```

`per-char = 10+2*7+4 + apprColorWidth + 10`.

> **APPR-COLOR WIDTH MISMATCH (real, load-bearing).** The server writes appr-color with
> `Push(cp2, iApprColor)` where `iApprColor` is declared `u64 iApprColor`
> (`LoginServer.cpp:139`, value from `std::stoull`), so `Push` emits **8 bytes**
> (`Push` is `sizeof(T)`, `LoginServer.h`/template). The client reads it back with
> `Pop(cp, m_pCharList[i]->m_iApprColor)` where `m_iApprColor` is `int`
> (`reference/original/Client/CharInfo.h:26`), so `Pop` consumes **4 bytes**. The two sides therefore
> disagree on per-char stride by 4 bytes. The client's char-list parse only stays in sync because
> each character's block is re-anchored... it is **not** re-anchored â€” `cp` walks continuously. See
> "quirks and bugs". For the remake, pick one width (8 bytes is the modern apprColor) and make both
> ends identical.

### 3.5 packet: MSGID_REQUEST_CREATENEWACCOUNT (0x0FC94202), clientâ†’login

`bSendCommand` (`reference/original/Client/Game.cpp:1272-1325`), parsed in `LoginServer::CreateNewAccount`
(`LoginServer.cpp:964`). **Sent with cKey.** Frame payload = `214 + 50 = 264` bytes:

```
off   size  field
0     4     MSGID
4     2     wMsgType (0)
6     10    account name
16    10    account password
26    50    email
76    10    gender (client writes a single space)
86    10    age (m_cAccountAge)
96    4     spaces (filler)
100   2     spaces
102   2     spaces
104   17    country (m_cAccountCountry)
121   28    SSN (m_cAccountSSN)
149   45    quiz (m_cAccountQuiz)
194   20    answer (m_cAccountAnswer)
214   50    G_cCmdLineTokenA_Lowercase (command-line token)
total 264
```

The server only reads name(10)/password(10)/email(50)/quiz(45)/answer(25) via `Pop`
(`LoginServer.cpp:983-988`) â€” note it `Pop`s **quiz at offset 76** and **answer at 121**, which
does **not** match the client's field offsets above (client puts gender/age/country between). This
is a latent layout disagreement preserved from the upstream split; only name+password are reliably
in the right place. Account file is `Accounts\\AscII<firstchar>\\<acc>.txt`.

### 3.6 packet: MSGID_REQUEST_CREATENEWCHARACTER (0x0FC94204), clientâ†’login

`bSendCommand` (`reference/original/Client/Game.cpp:1350-1404`), parsed by `LoginServer::ResponseCharacter`
(`LoginServer.cpp:399`). Frame payload = 77 bytes:

```
off  size  field
0    4     MSGID
4    2     wMsgType (0)
6    10    player(char) name
16   10    account name
26   10    account password
36   30    world server name (== "WS1")
66   1     gender   (m_cGender)
67   1     skin     (m_cSkinCol)
68   1     hairstyle(m_cHairStyle)
69   1     haircolor(m_cHairCol)
70   1     underwear(m_cUnderCol)
71   1     STR      (m_ccStr)
72   1     VIT      (m_ccVit)
73   1     DEX      (m_ccDex)
74   1     INT      (m_ccInt)
75   1     MAG      (m_ccMag)
76   1     CHR      (m_ccChr)
total 77
```

Server writes a brand-new `Characters\\AscII<c>\\<name>.txt` with starting HP/MP/SP derived from
stats (`hp = vit*3 + 2 + str/2`, `mp = mag*2 + 2 + int/2`, `sp = 2 + str*2`,
`LoginServer.cpp:531-544`), default skill string, and a randomized starter outfit
(`LoginServer.cpp:644-667`). Replies `DEF_LOGRESMSGTYPE_NEWCHARACTERCREATED` (name10 + charlist).

### 3.7 packet: MSGID_REQUEST_ENTERGAME (0x0FC94205), clientâ†’login

`bSendCommand` (`reference/original/Client/Game.cpp:1407-1446`), parsed by `LoginServer::RequestEnterGame`
(`LoginServer.cpp:1287`). `wMsgType = m_wEnterGameType` (1-based index of chosen char). Frame
payload = 200 bytes:

```
off  size  field
0    4     MSGID
4    2     wMsgType (enter-game type / char slot)
6    10    player name
16   10    map name (m_cMapName)
26   10    account name
36   10    account password
46   4     int level (m_iLevel)
50   30    world server name (== "WS1")
80   120   G_cCmdLineTokenA (command-line token / cd-key area)
total 200
```

Server replies `DEF_ENTERGAMERESTYPE_CONFIRM` with the game endpoint (38-byte body):

```
off  size  field                         source
6    16    game server address (ASCII)   m_cGameServerAddr (LoginServer.cpp:1338)
22   2     game server port (WORD)        m_iLogServerPort  (NB: reuses LOG port, :1342)
24   20    server display name            "WS2" (WORLDNAMELS2, :1346)
body=38
```

Client handler (`reference/original/Client/Game.cpp:14154-14170`): reads addr(16), port(2 WORD), name(20),
then `m_pGSock->bConnect(m_cLogServerAddr, m_iGameServerPort, WM_USER_GAMESOCKETEVENT)`.

> **Server-handoff quirk:** the client **ignores the server-sent game address+port** and instead
> reconnects to `m_cLogServerAddr` (the same host it logged in to) on the locally-configured
> `m_iGameServerPort` (9900). The server's CONFIRM body addr/port are parsed into locals
> (`cGameServerAddr`, `iGameServerPort`) and discarded. This collapses the original multi-server
> world model into "everything on one host"; the read still consumes the bytes so framing stays
> aligned. The remake's separate `loginserver/` must emit the same 38-byte CONFIRM body even if the
> client only honors the locally-configured game port.

### 3.8 other login-socket requests

- `MSGID_REQUEST_DELETECHARACTER` (0x0FC94207): payload 66 bytes â€” name10 + account10 +
  password10 + worldname30 (`bSendCommand` `Game.cpp:1449-1470`; server
  `LoginServer::DeleteCharacter` `LoginServer.cpp:709`). Deletes the char `.txt` and strips the
  `account-character = <name>` line from the account file; replies `CHARACTERDELETED` + charlist.
- `MSGID_REQUEST_CHANGEPASSWORD` (0x0FC94210): payload 46 bytes â€” account10 + password10 +
  newpass10 + newpassconfirm10, **sent with cKey** (`bSendCommand` `Game.cpp:1241-1269`; server
  `LoginServer::ChangePassword` `LoginServer.cpp:830`). Rewrites the `account-password =` line.
- `MSGID_GETMINIMUMLOADGATEWAY` (0x3B1890EA): shares the LOGIN packet body (same case in
  `bSendCommand`, `Game.cpp:1328`).

`IsValidName` (`LoginServer.cpp:26`) rejects names containing any of
`, = space \n \t . \ / : * ? < > | " ` ; @ [ ] ^ _ '` â€” i.e. account/char/world names are a
restricted charset.

---

## 4. in-game gameplay protocol (clientâ†’server)

### 4.1 MSGID_COMMAND_MOTION (0x0FA314D5) â€” movement/attack/magic/getitem

Sent through the **default case** of `bSendCommand` (`reference/original/Client/Game.cpp:1848-1896`) with
`dwMsgID = MSGID_COMMAND_MOTION` and `wCommand` = an action id. Call sites at
`Game.cpp:32263/32381/32428/32456/32481/32491`. `wMsgType` carries the action id (`DEF_OBJECT*`,
`reference/original/Client/ActionID.h`):

| action | value |
|---|---|
| `DEF_OBJECTSTOP` | 0 |
| `DEF_OBJECTMOVE` | 1 |
| `DEF_OBJECTRUN` | 2 |
| `DEF_OBJECTATTACK` | 3 |
| `DEF_OBJECTMAGIC` | 4 |
| `DEF_OBJECTGETITEM` | 5 |
| `DEF_OBJECTDAMAGE` | 6 |
| `DEF_OBJECTDAMAGEMOVE` | 7 |
| `DEF_OBJECTATTACKMOVE` | 8 |
| `DEF_OBJECTDYING` | 10 |
| `DEF_OBJECTNULLACTION` | 100 |

Body layout (default case):

```
off  size  field
0    4     MSGID (0x0FA314D5)
4    2     wMsgType = action id
6    2     player X (m_sPlayerX, short)
8    2     player Y (m_sPlayerY, short)
10   1     cDir
11   2     iV1 (short)   e.g. target X
13   2     iV2 (short)   e.g. target Y
15   2     iV3 (short)   e.g. attack type wType
-- if action == ATTACK or ATTACKMOVE:
17   2     iV4 (short)   target object id (m_wCommObjectID)
19   4     dwTime (DWORD, timeGetTime)   -> total 23
-- else:
17   4     dwTime (DWORD)                -> total 21
```

(Lengths confirmed by `iSendMsg(cMsg, 19+4)` / `iSendMsg(cMsg, 17+4)`, `Game.cpp:1887/1893`.)

Server parse `ClientMotionHandler` (`reference/original/HGServer/Game.cpp:1059`) reads exactly this:
sX,sY (offset 6,8), cDir(10), dX(11), dY(13), wType(15), and â€” only for ATTACK/ATTACKMOVE â€”
wTargetObjectID(17), then dwClientTime (DWORD). Dispatches to
`iClientMotion_Stop/Move/Attack/GetItem/Magic_Handler`. `dwClientTime` feeds the speed-hack
frequency checks (`bCheckClientMoveFrequency` etc.).

### 4.2 MSGID_RESPONSE_MOTION (0x0FA314D6) â€” serverâ†’client motion reply

`wMsgType` is a motion result (`reference/original/Client/ActionID.h:20-24`):
`DEF_OBJECTMOVE_CONFIRM=1001`, `DEF_OBJECTMOVE_REJECT=1010`, `DEF_OBJECTMOTION_CONFIRM=1020`,
`DEF_OBJECTMOTION_ATTACK_CONFIRM=1030`, `DEF_OBJECTMOTION_REJECT=1040`. Parsed by
`MotionResponseHandler` (`reference/original/Client/Game.cpp:30988`).

`DEF_OBJECTMOVE_CONFIRM` body (server writer `iClientMotion_Move_Handler` `Game.cpp:1374-1416`,
client reader `Game.cpp:31039-31077`):

```
off  size  field
0    4     MSGID (0x0FA314D6)
4    2     wMsgType = 1001 (DEF_OBJECTMOVE_CONFIRM)
6    2     new pivot X = dX-12 (short)
8    2     new pivot Y = dY-9  (short)
10   1     cDir
11   1     SP delta (0 or 1; client does m_iSP -= this)
12   1     tile occupy status (pTile->m_iOccupyStatus)
13   4     HP (int)
17   ...   move-map-data delta strip (iComposeMoveMapData)
total = iSize + 12 + 1 + 4
```

`DEF_OBJECTMOVE_REJECT` body (server `Game.cpp:1442-1507`, **42 bytes**): MSGID, type=1010,
objectID(2), X(2), Y(2), type(2), dir(1), name(10), appr1-4(2Ã—4), apprColor(4 int), status(4 int
with relationship in top 4 bits â€” see Â§4.6).

### 4.3 MSGID_COMMAND_COMMON (0x0FA314DC) â€” the catch-all action channel

`bSendCommand` (`reference/original/Client/Game.cpp:1615-1736`), server `ClientCommonHandler`
(`reference/original/HGServer/Game.cpp:11952`). `wMsgType = wCommand` is a `DEF_COMMONTYPE_*`. Generic
(default) body:

```
off  size  field
0    4     MSGID (0x0FA314DC)
4    2     wMsgType = DEF_COMMONTYPE_*
6    2     player X (short)
8    2     player Y (short)
10   1     cDir
-- if pString == 0 (no string form), total 27:
11   4     iV1 (int)
15   4     iV2 (int)
19   4     iV3 (int)
23   4     dwTime (DWORD)
-- else (string form), total 57:
11   4     iV1
15   4     iV2
19   4     iV3
23   30    pString (char[30])
53   4     iV4 (int)
```

Server `ClientCommonHandler` always reads the **57-byte** layout: sX(6),sY(8),cDir(10),
iV1(11),iV2(15),iV3(19),pString(23, 30 bytes),iV4(53) â€” see `Game.cpp:11963-11996`. So the
27-byte no-string form leaves iV4/pString reading past the sent bytes into the zeroed
`m_msgBuff`/queue scratch; harmless because the relevant handlers only read the fields they need.

Special sub-bodies (not the generic layout) handled inline in `bSendCommand`:
- `DEF_COMMONTYPE_BUILDITEM` (0x0A23): after dir, 20-byte name + 6 bytes from dialog box 26;
  total 37 (`Game.cpp:1631-1647`).
- `DEF_COMMONTYPE_REQ_CREATEPORTION` (0x0A19): 6 dialog bytes, total 18 (`:1649-1663`).
- `DEF_COMMONTYPE_CRAFTITEM` (0x0A28): 20 spaces + 6 dialog bytes, total 37 (`:1666-1682`).
- `DEF_COMMONTYPE_REQ_CREATESLATE` (0x0A61): 6 bytes from dialog 40, total 18 (`:1685-1699`).

The full `DEF_COMMONTYPE_*` id table (from `reference/original/Client/NetMessages.h`):

| name | value | name | value |
|---|---|---|---|
| ITEMDROP | 0x0A01 | EXCHANGEITEMTOCHAR | 0x0A1E |
| EQUIPITEM | 0x0A02 | SETEXCHANGEITEM | 0x0A1F |
| REQ_LISTCONTENTS | 0x0A03 | CONFIRMEXCHANGEITEM | 0x0A20 |
| REQ_PURCHASEITEM | 0x0A04 | CANCELEXCHANGEITEM | 0x0A21 |
| GIVEITEMTOCHAR | 0x0A05 | QUESTACCEPTED | 0x0A22 |
| JOINGUILDAPPROVE | 0x0A06 | BUILDITEM | 0x0A23 |
| JOINGUILDREJECT | 0x0A07 | GETMAGICABILITY | 0x0A24 |
| DISMISSGUILDAPPROVE | 0x0A08 | CLEARGUILDNAME / REQ_GETOCCUPYFIGHTZONETICKET | 0x0A25 |
| DISMISSGUILDREJECT | 0x0A09 | BANGUILD | 0x0A26 |
| RELEASEITEM | 0x0A0A | CRAFTITEM | 0x0A28 |
| TOGGLECOMBATMODE | 0x0A0B | REQUEST_ACCEPTJOINPARTY | 0x0A30 |
| SETITEM | 0x0A0C | REQUEST_JOINPARTY | 0x0A31 |
| MAGIC | 0x0A0D | RESPONSE_JOINPARTY | 0x0A32 |
| REQ_STUDYMAGIC | 0x0A0E | REQUEST_ACTIVATESPECABLTY | 0x0A40 |
| REQ_TRAINSKILL | 0x0A0F | REQUEST_CANCELQUEST | 0x0A50 |
| REQ_GETREWARDMONEY | 0x0A10 | REQUEST_SELECTCRUSADEDUTY | 0x0A51 |
| REQ_USEITEM | 0x0A11 | REQUEST_MAPSTATUS | 0x0A52 |
| REQ_USESKILL | 0x0A12 | REQUEST_HELP | 0x0A53 |
| REQ_SELLITEM | 0x0A13 | SETGUILDTELEPORTLOC | 0x0A54 |
| REQ_REPAIRITEM | 0x0A14 | GUILDTELEPORT | 0x0A55 |
| REQ_SELLITEMCONFIRM | 0x0A15 | SUMMONWARUNIT | 0x0A56 |
| REQ_REPAIRITEMCONFIRM | 0x0A16 | SETGUILDCONSTRUCTLOC | 0x0A57 |
| REQ_GETFISHTHISTIME | 0x0A17 | UPGRADEITEM | 0x0A58 |
| TOGGLESAFEATTACKMODE | 0x0A18 | REQGUILDNAME | 0x0A59 |
| REQ_CREATEPORTION | 0x0A19 | REQUEST_HUNTMODE / REQ_CHANGEPLAYMODE | 0x0A60 |
| TALKTONPC | 0x0A1A | REQ_CREATESLATE | 0x0A61 |
| REQ_SETDOWNSKILLINDEX | 0x0A1B | MOBKILLS (notify) | 0x0A68 |
| REQ_GETOCCUPYFLAG | 0x0A1C | ENCHANTITEM | 0x0A73 |
| REQ_GETHEROMANTLE | 0x0A1D | UPGRADEENCHANT | 0x0A74 |
| (msg_shard 0x0A71, msg_fragment 0x0A72) | | DISENCHANTITEM | 0x0A75 |
| REQ_REPAIRALL | 0x0F10 | REQ_REPAIRALLDELETE | 0x0F12 |
| REQ_REPAIRALLCONFIRM | 0x0F13 | REQ_GETNPCHP | 0x1F12 |

### 4.4 MSGID_COMMAND_CHATMSG (0x03203204) â€” chat

`bSendCommand` (`reference/original/Client/Game.cpp:1584-1612`), server `ChatMsgHandler`
(`reference/original/HGServer/Game.cpp:9056`). Body:

```
off  size  field
0    4     MSGID (0x03203204)
4    2     wMsgType (0)
6    2     player X (short)
8    2     player Y (short)
10   10    player name
20   1     chat type (iV1)
21   var   chat text (NUL-terminated; strlen(pString)+1 bytes)
total = 22 + strlen(pString)
```

Server validates `dwMsgSize <= 83+30` (`Game.cpp:9066`), checks the name field at offset 10 equals
the connected char's name (anti-spoof, `:9071`), reads text at offset 21 (`cp = pData + 21`,
`:9088`), then handles `@`/local commands. Serverâ†’client chat echo reuses the **same MSGID
0x03203204** dispatched to `ChatMsgHandler` (`reference/original/Client/Game.cpp:14423`).

### 4.5 MSGID_EVENT_MOTION (0x0FA314D7) / MSGID_EVENT_LOG (0x0FA314D8) / MSGID_EVENT_COMMON (0x0FA314DB)

Server-broadcast object events from `SendEventToNearClient_TypeA`
(`reference/original/HGServer/Game.cpp:2980`) to all in-range clients (range Â±12/Â±10 tiles, Â±13/Â±11
extended). Three pre-built buffers per call:

- `cData_All` ("full" form, 43 bytes for players, 27 for NPCs) â€” used for
  `CONFIRM/REJECT/NULLACTION`. Player layout (`Game.cpp:3039-3097`):

```
off  size  field
0    4     MSGID
4    2     wMsgType (event/action)
6    2     object id (1..9999 player)
8    2     X (short)
10   2     Y (short)
12   2     type (short)
14   1     dir
15   10    name (char[10])
25   2     appr1
27   2     appr2
29   2     appr3
31   2     appr4
33   4     apprColor (int)
37   4     status (int, with relationship in top nibble)
41   1     extra (killed flag for NULLACTION)
total 43 (player) ; NPC variant: id+10000, name 5 bytes, only appr2, total 27
```

- `cData_Srt` ("short" form): id+30000 (player) / +40000 (NPC), dir, 2 value bytes, then X/Y or
  dying coords. Sizes per action: ATTACK/ATTACKMOVE use `cData_Srt_Av` (13), MAGIC/DAMAGE/
  DAMAGEMOVE use `cData_Srt` (11), DYING uses 15, default 9 (`Game.cpp:3200-3296`).

Client reader: `MotionEventHandler` (`reference/original/Client/Game.cpp:40318`) and `LogEventHandler`
(`Game.cpp:13587`). The client distinguishes player vs NPC vs short-form by the object-id ranges:
`<10000` player, `<30000` NPC (with name 5 bytes), `>=30000` short-form (id-30000). This object-id
banding **is the discriminator** â€” there is no length field in the body beyond the frame size.

`MSGID_EVENT_LOG` (login/logout of nearby objects): `wMsgType = DEF_MSGTYPE_CONFIRM` (appear) or
`DEF_MSGTYPE_REJECT` (disappear), parsed by `LogEventHandler`; the body is the `cData_All` form.

`MSGID_EVENT_COMMON` (0x0FA314DB): `CommonEventHandler` (`reference/original/Client/Game.cpp:4670`). Body:
X(6),Y(8),sV1(10),sV2(12),sV3(14), then per `wMsgType`: ITEMDROP/SETITEM read a DWORD (item id) at
16; MAGIC reads a short sV4 at 16.

### 4.6 status word relationship encoding

In every full object record the 32-bit `status`/`m_iStatus` int reserves the **top 4 bits** for a
per-viewer relationship/ABS value: `sTemp = 0x0FFFFFFF & status; sTemp |= (relationship << 28);`
(`iComposeInitMapData` `Game.cpp:2511-2514`, `SendEventToNearClient_TypeA` `:3190-3193`,
move-reject `:1501-1504`). So the status field is **recomputed per recipient** â€” the same object
yields different status bytes to different clients (relationship = `iGetPlayerABSStatus` /
`iGetNpcRelationship`). The remake must compute this per-recipient, not cache one status blob.

### 4.7 INITPLAYER / INITDATA bodies (entering the world)

`MSGID_REQUEST_INITPLAYER` (0x05040205), clientâ†’game, `bSendCommand` default-ish case
(`reference/original/Client/Game.cpp:1510-1542`), 58-byte payload (`37+21`): name10 + account10 +
password10 + observerFlag(1) + gameServerName(20). The three name/account/password fields are
**XOR-then-bDecode** decoded server-side (`RequestInitPlayerHandler` `Game.cpp:1525`, calls
`m_Misc.bDecode` â€” a no-op). Server replies `MSGID_RESPONSE_INITPLAYER` (0x05040206) with
`wMsgType` CONFIRM/REJECT.

`MSGID_REQUEST_INITDATA` (0x05080404) reuses the same client body case (`Game.cpp:1510`). Server
`RequestInitDataHandler` (`Game.cpp:1624`) sends **three** messages in sequence:
1. `MSGID_PLAYERCHARACTERCONTENTS` (0x0FA40000), **124 bytes** (`iSendMsg(pBuffer,124)` `:1791`):
   HP/MP/SP/DefenseRatio/HitRatio/Level/Str/Int/Vit/Dex/Mag/Charisma (12 ints), LU_Pool(2),
   5 status bytes, Exp(4 DWORD), EnemyKillCount(4), PKCount(4), RewardGold(4 DWORD), location(10),
   guildName(20), guildRank(4 int), superAttackLeft(1), fightzoneNumber(4 int), charStatLimit(2),
   playerMaxLevel(4 int). Read by `InitPlayerCharacteristics` (`reference/original/Client/Game.cpp:5219`).
2. `MSGID_PLAYERITEMLISTCONTENTS` (0x0FA314DD): `[u8 itemCountA][A Ã— 44-byte item][u8 itemCountB]
   [B Ã— 43-byte bank item][DEF_MAXMAGICTYPE bytes mastery][DEF_MAXSKILLTYPE bytes mastery]`.
   Total `6 + 1 + A*44 + B*43 + DEF_MAXMAGICTYPE + DEF_MAXSKILLTYPE` (`Game.cpp:1935`). Each
   inventory item (44B): name(20), count(4 DWORD), itemType(1), equipPos(1), isEquipped(1),
   levelLimit(2), genderLimit(1), curLifeSpan(2 WORD), weight(2 WORD), sprite(2), spriteFrame(2),
   itemColor(1), specEffectValue2(1), attribute(4 DWORD). Bank item is the same minus the
   isEquipped byte (43B). Read by `InitItemList` (`reference/original/Client/Game.cpp:16292`).
3. `MSGID_RESPONSE_INITDATA` (0x05080405): the world-entry blob â€”
   objectID(2), X(2,=m_sX-14-5), Y(2,=m_sY-12-5), type(2), appr1-4(2Ã—4), apprColor(4 int),
   status(4 int), mapName(10), locationName(10), dayOrNight(1), weatherStatus(1),
   contribution(4 int), observerMode(1), rating(4 int), HP(4 int), unknown(1), then the **init map
   data strip** from `iComposeInitMapData`. Total `46 + iSize + 4+4+1+4+4+3` (`Game.cpp:2048`).
   Read by `InitDataResponseHandler` (`reference/original/Client/Game.cpp:40062`); the client recovers its
   spawn tile as `m_sPlayerX = sX + 14 + 5`, `m_sPlayerY = sY + 12 + 5` (`Game.cpp:40246-40247`)
   and view pivot from sX/sY.

### 4.8 init/move map-data strip

`iComposeInitMapData` (`reference/original/HGServer/Game.cpp:2382`) serializes a **25Ã—19 tile window** (the
`640/480` view region; note `DrawObjects` culls ~25Ã—19). Format:

```
2     tile-with-content count (short pTotal, back-patched)
repeat per non-empty tile:
  2   ix (0..24)
  2   iy (0..18)
  1   ucHeader bitmask: 0x01 owner, 0x02 dead owner, 0x04 item, 0x08 dynamic object
  if 0x01: player{ id(2),type(2),dir(1),appr1-4(2Ã—4),apprColor(4),status(4),name(10) }=27
           or npc{ id+10000(2),type(2),dir(1),appr2(2),status(4),name(5) }=16
  if 0x02: same as 0x01 for dead owner
  if 0x04: item{ idnum(2),itemColor(1),attribute(4 DWORD) }=7
  if 0x08: dynobj{ id(2 WORD),type(2) }=4
```

`iComposeMoveMapData` (`reference/original/HGServer/Game.cpp:3464`) is the incremental version sent on each
step: it ships only the **newly-revealed edge strip** for direction `cDir` (the client does
`m_pMapData->ShiftMapData(cDir)` then `_ReadMapData(sX,sY,cp)`, `reference/original/Client/Game.cpp:31073-
31074`). Same per-tile encoding.

### 4.9 MSGID_NOTIFY (0x0FA314D0) â€” the notify channel

Server `SendNotifyMsg` (`reference/original/HGServer/Game.cpp:14268`, ~1500 lines), client
`NotifyMsgHandler` (`reference/original/Client/Game.cpp:26072`, ~1700-line switch) + ~50 `NotifyMsg_*`
parsers. One MSGID, `wMsgType` selects a `DEF_NOTIFY_*` payload. Examples (server writer line):
- `DEF_NOTIFY_HP`(0x0B07): int HP. `DEF_NOTIFY_MP`(0x0B14), `DEF_NOTIFY_SP`(0x0B15) similar.
- `msg_shard`(0x0A71)/`msg_fragment`(0x0A72): 3 WORDs + name20 + name10, 42 bytes (`:14290`).
- `DEF_NOTIFY_CURLIFESPAN`(0x0BF3) / `DEF_SEND_NPCHP`(0x1F13): 2 ints, 14 bytes (`:14313`).
- `DEF_NOTIFY_HELDENIANCOUNT`(0x0BEC): 4 WORDs + 14 pad, 14 bytes (`:14326`).
- `DEF_NOTIFY_PARTY`(0x0BA2): variable; sub-op `sV1` selects 22 / `12+sV3*11` / other (`:14453`).
- Many zero-body notifies (just MSGID+type, 6 bytes), e.g. `DEF_NOTIFY_NORECALL`(0x0BD1).

The full `DEF_NOTIFY_*` id list is in `reference/original/Client/NetMessages.h:113-309` (â‰ˆ170 ids,
0x0B01..0x0BF6). They are reproduced there verbatim; the client/server copies agree on values but
the **server copy omits** some that the client added later (e.g. `DEF_NOTIFY_HELDENIANVICTORY`
0x0BEB, `DEF_NOTIFY_LOTERY_LOST` 0x0BEE, `DEF_NOTIFY_ANGELIC_STATS` 0x0BF2 â€” server `NetMessages.h`
lacks them; the comment block at the file top lists "missing messages 0x0BE5,0x0BE6,0x0BE7,0x0BE8,
0x0BEA"). The remake should use the **client** list as the superset.

### 4.10 misc clientâ†’server requests (table)

| MSGID | value | payload size | notes (`bSendCommand` line) |
|---|---|---|---|
| MSGID_REQUEST_SETITEMPOS | 0x180ACE0A | 11 | dir(1)+x(2)+y(2), no key (`:1473`) |
| MSGID_COMMAND_CHECKCONNECTION | 0x03203203 | 10 | dwTime(4) (`:1497`); server `CheckConnectionHandler` `Game.cpp:43404` |
| MSGID_REQUEST_CREATENEWGUILD | 0x0FC94208 | 56 | name10+acc10+pw10+guild20, key (`:1738`) |
| MSGID_REQUEST_DISBANDGUILD | 0x0FC9420A | 56 | same form (`:1738`) |
| MSGID_REQUEST_TELEPORT | 0x0EA03201 | 6 | wMsgType=CONFIRM (`:1772`) |
| MSGID_REQUEST_CIVILRIGHT | 0x0FC9420E | 6 | (`:1783`) |
| MSGID_REQUEST_RETRIEVEITEM | 0x0DF30751 | 7 | iV1 byte (`:1792`) |
| MSGID_REQUEST_NOTICEMENT | 0x220B2F00 | 10 | int filesize, key (`:1804`) |
| MSGID_REQUEST_FIGHTZONE_RESERVE | 0x12A01007 | 10 | int zone (`:1818`) |
| MSGID_STATECHANGEPOINT | 0x11A01001 | 12 | 3 stat-change bytes (`:1832`) |
| MSGID_LEVELUPSETTINGS | 0x11A01000 | 18 | 6 shorts (str/vit/dex/int/mag/chr) (`:1546`) |
| MSGID_REQUEST_PANNING | 0x27B314D0 | 7 | dir byte, key (`:1228`) |
| MSGID_REQUEST_RESTART | 0x28010EEE | 6 | key (`:1219`) |
| MSGID_REQUEST_SELLITEMLIST | 0x2900AD30 | 70 | DEF_MAXSELLLIST Ã— (idx1+amt4), key (`:1202`) |
| MSGID_REQUEST_TELEPORT_LIST | 0x0EA03202 | 26 | name "William" (`:1169`) |
| MSGID_REQUEST_CHARGED_TELEPORT | 0x0EA03204 | 10 | int (`:1191`) |
| MSGID_REQUEST_HELDENIAN_TP_LIST | 0x0EA03206 | 26 | name "Gail" (`:1180`) |
| MSGID_REQUEST_HELDENIAN_TP | 0x0EA03208 | 10 | int (`:1191`) |
| MSGID_REQUEST_HELDENIAN_SCROLL | 0x3D001244 | 28 | name20 + item WORD (`:1155`) |
| DEF_REQUEST_ANGEL | 0x0FC9421E | 30 | name20 + angel id int (`:1132`) |
| DEF_REQUEST_RESURRECTPLAYER_YES/NO | 0x0FC94214/15 | 6 | (`:1146`) |

---

## 5. master message dispatch tables

### 5.1 client â†’ server senders (client `bSendCommand`, `reference/original/Client/Game.cpp:1118`)

All sends originate in `bSendCommand`. The `dwMsgID` switch arms and their target socket
(`m_pLSock` = login, `m_pGSock` = game):

| MSGID | hex | socket | bSendCommand line |
|---|---|---|---|
| DEF_REQUEST_ANGEL | 0x0FC9421E | game | 1132 |
| DEF_REQUEST_RESURRECTPLAYER_YES/NO | 0x0FC94214/15 | game | 1146 |
| MSGID_REQUEST_HELDENIAN_SCROLL | 0x3D001244 | game | 1155 |
| MSGID_REQUEST_TELEPORT_LIST | 0x0EA03202 | game | 1169 |
| MSGID_REQUEST_HELDENIAN_TP_LIST | 0x0EA03206 | game | 1180 |
| MSGID_REQUEST_HELDENIAN_TP / CHARGED_TELEPORT | 0x0EA03208/04 | game | 1191 |
| MSGID_REQUEST_SELLITEMLIST | 0x2900AD30 | game | 1202 |
| MSGID_REQUEST_RESTART | 0x28010EEE | game | 1219 |
| MSGID_REQUEST_PANNING | 0x27B314D0 | game | 1228 |
| MSGID_REQUEST_CHANGEPASSWORD | 0x0FC94210 | login | 1241 |
| MSGID_REQUEST_CREATENEWACCOUNT | 0x0FC94202 | login | 1272 |
| MSGID_GETMINIMUMLOADGATEWAY / MSGID_REQUEST_LOGIN | 0x3B1890EA/0x0FC94201 | login | 1328 |
| MSGID_REQUEST_CREATENEWCHARACTER | 0x0FC94204 | login | 1350 |
| MSGID_REQUEST_ENTERGAME | 0x0FC94205 | login | 1407 |
| MSGID_REQUEST_DELETECHARACTER | 0x0FC94207 | login | 1449 |
| MSGID_REQUEST_SETITEMPOS | 0x180ACE0A | game | 1473 |
| MSGID_COMMAND_CHECKCONNECTION | 0x03203203 | game | 1497 |
| MSGID_REQUEST_INITDATA / INITPLAYER | 0x05080404/0x05040205 | game | 1510 |
| MSGID_LEVELUPSETTINGS | 0x11A01000 | game | 1546 |
| MSGID_COMMAND_CHATMSG | 0x03203204 | game | 1584 |
| MSGID_COMMAND_COMMON | 0x0FA314DC | game | 1615 |
| MSGID_REQUEST_CREATENEWGUILD / DISBANDGUILD | 0x0FC94208/0A | game | 1738 |
| MSGID_REQUEST_TELEPORT | 0x0EA03201 | game | 1772 |
| MSGID_REQUEST_CIVILRIGHT | 0x0FC9420E | game | 1783 |
| MSGID_REQUEST_RETRIEVEITEM | 0x0DF30751 | game | 1792 |
| MSGID_REQUEST_NOTICEMENT | 0x220B2F00 | game | 1804 |
| MSGID_REQUEST_FIGHTZONE_RESERVE | 0x12A01007 | game | 1818 |
| MSGID_STATECHANGEPOINT | 0x11A01001 | game | 1832 |
| *(default)* MSGID_COMMAND_MOTION | 0x0FA314D5 | game | 1848 |

### 5.2 server â†’ client: client message handlers (server `MsgProcess`, `reference/original/HGServer/Game.cpp:11384`)

`DEF_MSGFROM_CLIENT` arm (`Game.cpp:11517`), switch on `*dwpMsgID`:

| MSGID | hex | handler | handler line |
|---|---|---|---|
| DEF_REQUEST_ANGEL | 0x0FC9421E | GetAngelHandler | 11529 |
| DEF_REQUEST_RESURRECTPLAYER_YES/NO | 0x0FC94214/15 | RequestResurrectPlayer | 11533 |
| MSGID_REQUEST_SELLITEMLIST | 0x2900AD30 | RequestSellItemListHandler | 11541 |
| MSGID_REQUEST_RESTART | 0x28010EEE | RequestRestartHandler | 11545 |
| MSGID_REQUEST_PANNING | 0x27B314D0 | iRequestPanningMapDataRequest | 11549 |
| MSGID_BWM_COMMAND_SHUTUP | 0x19CC0F84 | _BWM_Command_Shutup | 11557 |
| MSGID_BWM_INIT | 0x19CC0F82 | _BWM_Init | 11561 |
| MSGID_REQUEST_SETITEMPOS | 0x180ACE0A | _SetItemPos | 11565 |
| MSGID_ADMINUSER | 0x12A01003 | RequestAdminUserMode | 11569 |
| MSGID_REQUEST_FULLOBJECTDATA | 0x0DF40000 | RequestFullObjectData | 11573 |
| MSGID_REQUEST_RETRIEVEITEM | 0x0DF30751 | RequestRetrieveItemHandler | 11577 |
| MSGID_REQUEST_CIVILRIGHT | 0x0FC9420E | RequestCivilRightHandler | 11581 |
| MSGID_REQUEST_TELEPORT | 0x0EA03201 | RequestTeleportHandler | 11585 |
| MSGID_REQUEST_INITPLAYER | 0x05040205 | RequestInitPlayerHandler | 11589 |
| MSGID_REQUEST_INITDATA | 0x05080404 | RequestInitDataHandler (+anti-bump) | 11593 |
| MSGID_COMMAND_COMMON | 0x0FA314DC | ClientCommonHandler | 11621 |
| MSGID_COMMAND_MOTION | 0x0FA314D5 | ClientMotionHandler | 11625 |
| MSGID_COMMAND_CHECKCONNECTION | 0x03203203 | CheckConnectionHandler | 11629 |
| MSGID_COMMAND_CHATMSG | 0x03203204 | ChatMsgHandler | 11633 |
| MSGID_REQUEST_CREATENEWGUILD | 0x0FC94208 | RequestCreateNewGuildHandler | 11637 |
| MSGID_REQUEST_DISBANDGUILD | 0x0FC9420A | RequestDisbandGuildHandler | 11641 |
| MSGID_REQUEST_FIGHTZONE_RESERVE | 0x12A01007 | FightzoneReserveHandler | 11645 |
| MSGID_LEVELUPSETTINGS | 0x11A01000 | LevelUpSettingsHandler | 11649 |
| MSGID_STATECHANGEPOINT | 0x11A01001 | StateChangeHandler | 11653 |
| MSGID_REQUEST_HELDENIANTELEPORT | 0x0EA03206 | RequestHeldenianTeleport | 11657 |
| MSGID_REQUEST_CITYHALLTELEPORT | 0x0EA03202 | (inline TP) | 11662 |
| *(unknown)* | | logged, not disconnected | 11671 |

`MSGID_REQUEST_NOTICEMENT` (0x220B2F00) is present but the handler call is commented out
(`:11553`). `MSGID_REQUEST_CITYHALLTELEPORT` shares value 0x0EA03202 with the client's
`MSGID_REQUEST_TELEPORT_LIST` (collision; the server interprets it as cityhall TP).

### 5.3 server â†’ client: game responses (client `GameRecvMsgHandler`, `reference/original/Client/Game.cpp:3049`)

| MSGID | hex | client handler | line |
|---|---|---|---|
| MSGID_ITEMCONFIGURATIONCONTENTS | 0x0FA314D9 | _bDecodeItemConfigFileContents | 3053 |
| DEF_NOTIFY_MOBKILLS | 0x0A68 | NotifyMsg_MobKillCount | 3056 |
| MSGID_RESPONSE_CHARGED_TELEPORT | 0x0EA03205 | ResponseChargedTeleport | 3059 |
| MSGID_RESPONSE_TELEPORT_LIST | 0x0EA03203 | ResponseTeleportList | 3063 |
| MSGID_RESPONSE_HELDENIAN_TP_LIST | 0x0EA03207 | ResponseHeldenianTeleportList | 3067 |
| MSGID_RESPONSE_NOTICEMENT | 0x220B2F01 | NoticementHandler | 3071 |
| MSGID_DYNAMICOBJECT | 0x12A01001 | DynamicObjectHandler | 3075 |
| MSGID_RESPONSE_INITPLAYER | 0x05040206 | InitPlayerResponseHandler | 3079 |
| MSGID_RESPONSE_INITDATA | 0x05080405 | InitDataResponseHandler | 3083 |
| MSGID_RESPONSE_MOTION | 0x0FA314D6 | MotionResponseHandler | 3087 |
| MSGID_EVENT_COMMON | 0x0FA314DB | CommonEventHandler | 3091 |
| MSGID_EVENT_MOTION | 0x0FA314D7 | MotionEventHandler | 3095 |
| MSGID_EVENT_LOG | 0x0FA314D8 | LogEventHandler | 3099 |
| MSGID_COMMAND_CHATMSG | 0x03203204 | ChatMsgHandler | 3103 |
| MSGID_PLAYERITEMLISTCONTENTS | 0x0FA314DD | InitItemList | 3107 |
| MSGID_NOTIFY | 0x0FA314D0 | NotifyMsgHandler | 3111 |
| MSGID_RESPONSE_CREATENEWGUILD | 0x0FC94209 | CreateNewGuildResponseHandler | 3115 |
| MSGID_RESPONSE_DISBANDGUILD | 0x0FC9420B | DisbandGuildResponseHandler | 3119 |
| MSGID_PLAYERCHARACTERCONTENTS | 0x0FA40000 | InitPlayerCharacteristics | 3123 |
| MSGID_RESPONSE_CIVILRIGHT | 0x0FC9420F | CivilRightAdmissionHandler | 3127 |
| MSGID_RESPONSE_RETRIEVEITEM | 0x0DF30752 | RetrieveItemHandler | 3131 |
| MSGID_RESPONSE_PANNING | 0x27B314D1 | ResponsePanningHandler | 3135 |
| MSGID_RESPONSE_FIGHTZONE_RESERVE | 0x12A01008 | ReserveFightzoneResponseHandler | 3139 |

### 5.4 login responses (client `LogResponseHandler`, `reference/original/Client/Game.cpp:13704`)

Single MSGID `MSGID_RESPONSE_LOG` (0x0FC94203) is the carrier; `wMsgType` selects the sub-handler
per Â§3.3. The client `LogRecvMsgHandler` (`Game.cpp:14237`) just forwards to `LogResponseHandler`.

---

## 6. serverâ†”server protocol (gate / log / world server)

In the original 2.24b the game server **once** federated with a Log server and a Gate server via
outbound `XSocket`s, but in this build those are **disabled/stubbed**:
- `bStockMsgToGateServer` / `SendStockMsgToGateServer` / `ServerStockMsgHandler` are entirely
  commented out and return `true` immediately (`reference/original/HGServer/Game.cpp:43649`, `:43668`,
  `:43697`).
- `bSendMsgToLS` (`Game.cpp:4198`) and the log-socket reconnect logic are commented; the only live
  log socket `_lsock` connects to `m_cGameServerAddr` on `m_iLogServerPort`
  (`Game.cpp:843-845`) and is used for nothing functional in MsgProcess (the `DEF_MSGFROM_LOGSERVER`
  arm routes only to the integrated `g_login` handlers).
- Player save is now **local file IO** (`g_login->LocalSavePlayerData`, `LoginServer.cpp:1355`),
  not an MSGID_REQUEST_SAVEPLAYERDATA round-trip to a DB server.

The **protocol constants still exist** for reference (and the remake's 3-process split will revive
some). Gate-server sub-message ids (`GSM_*`, one-byte tags inside a `MSGID_SERVERSTOCKMSG`
envelope, `reference/original/HGServer/NetMessages.h:477-502`):

| GSM tag | value | meaning |
|---|---|---|
| GSM_REQUEST_FINDCHARACTER / RESPONSE | 0x01 / 0x02 | locate a player across servers |
| GSM_GRANDMAGICRESULT / LAUNCH | 0x03 / 0x04 | grand magic (meteor) coordination |
| GSM_COLLECTEDMANA | 0x05 | mana accumulation |
| GSM_BEGINCRUSADE / ENDCRUSADE | 0x06 / 0x07 | war state |
| GSM_MIDDLEMAPSTATUS | 0x08 | middleland structure status |
| GSM_SETGUILDTELEPORTLOC / CONSTRUCTLOC | 0x09 / 0x0B | guild war placement |
| GSM_CONSTRUCTIONPOINT | 0x0A | |
| GSM_CHATMSG / WHISFERMSG | 0x0C / 0x0D | cross-server chat/whisper |
| GSM_DISCONNECT | 0x0E | |
| GSM_REQUEST_SUMMONPLAYER / SHUTUPPLAYER / RESPONSE_SHUTUP | 0x0F / 0x10 / 0x11 | GM ops |
| GSM_REQUEST_SETFORCERECALLTIME | 0x12 | |
| GSM_BEGINAPOCALYPSE / ENDAPOCALYPSE | 0x13 / 0x14 | (server copy only) |
| GSM_REQUEST_SUMMONGUILD / SUMMONALL | 0x15 / 0x16 | (server copy only) |
| GSM_ENDHELDENIAN / STARTHELDENIAN | 0x17 / 0x19 | (server copy only) |
| GSM_UPDATECONFIGS | 0x18 | (server copy only) |

World-server / DB-server / inter-server MSGIDs (mostly `// unused by client`, kept in both
`NetMessages.h`): `MSGID_REQUEST_REGISTERGAMESERVER` 0x0512A3F4, `MSGID_REGISTER_WORLDSERVER`
0x23AA210E, `MSGID_REQUEST_PLAYERDATA` 0x0C152210, `MSGID_REQUEST_SAVEPLAYERDATA` 0x0DF3076F,
`MSGID_OCCUPYFLAGDATA` 0x167C0A30, `MSGID_PARTYOPERATION` 0x3C00123A, `MSGID_METEORSTRIKE`
0x3AE90001, `MSGID_COLLECTEDMANA` 0x3AE90000, etc. (`reference/original/HGServer/NetMessages.h:286-475`).
The party-operation envelope (`MSGID_PARTYOPERATION`) is now handled **in-process** via
`PartyOperation(cData)` with the leading 4-byte MSGID stripped (the writes show `wp=(WORD*)cp`
starting at offset 0 with the MSGID `dwp` commented out, e.g. `DeleteClient` `Game.cpp:2864-2879`).

**Modern mapping (decisions doc three-process split):** `loginserver/` is a real separate process.
The remake re-introduces a clean serverâ†”server channel. Recommended: reuse the same `[u8 key][u16
size][u32 id][u16 type][body]` envelope for serverâ†”server so one `shared/net` codec serves all
links; carry the `GSM_*` ops as `type` discriminators under a dedicated `MSGID`. Keep the legacy
`GSM_*`/`MSGID_*` numeric values where a 1999 client/tool might still interoperate; for purely
internal serverâ†”server traffic the values can be re-assigned (no external oracle).

---

## 7. constants quick-reference

| constant | value | file |
|---|---|---|
| DEF_INDEX4_MSGID | 0 | Game.h:73 / MessageIndex.h:2 |
| DEF_INDEX2_MSGTYPE | 4 | Game.h:74 / MessageIndex.h:3 |
| frame header size | 3 | XSocket.cpp:22 |
| DEF_XSOCKBLOCKLIMIT | 300 | XSocket.h:48 |
| DEF_SOCKETBLOCKLIMIT (client) | 300 | Client/Game.h:76 |
| DEF_SERVERSOCKETBLOCKLIMIT | 300 | HGServer/Game.h:58 |
| DEF_MSGBUFFERSIZE | 30000 | HGServer/Client.h:30 |
| client GSock buffer | 30000 | Client/Game.cpp:14169 |
| DEF_MSGQUENESIZE | 100000 | HGServer/Game.h:77 |
| DEF_MAXCLIENTS | 2000 | HGServer/Game.h:61 |
| DEF_MAXCLIENTLOGINSOCK | 2000 | HGServer/Game.h:62 |
| DEF_CLIENTTIMEOUT | 10000 ms | HGServer/Game.h:65 |
| SO_RCVBUF / SO_SNDBUF | 40960 | XSocket.cpp:146 |
| listen backlog | 5 | XSocket.cpp:469 |
| default login IP / port | 127.0.0.1 / 2848 | Client/GlobalDef.h:24 |
| default game port | 9900 | Client/GlobalDef.h:26 |
| DEF_MSGTYPE_CONFIRM / REJECT | 0x0F14 / 0x0F15 | NetMessages.h:4 |
| WORLDNAMELS / WORLDNAMELS2 | "WS1" / "WS2" | LoginServer.cpp:13 |

---

## quirks and bugs

- **appr-color width mismatch in the character list (login).** Server emits 8 bytes
  (`u64 iApprColor`, `Push(cp2,iApprColor)`, `reference/original/HGServer/LoginServer.cpp:139,232`); client
  consumes 4 bytes (`int m_iApprColor`, `Pop(cp, m_pCharList[i]->m_iApprColor)`,
  `reference/original/Client/CharInfo.h:26`, `reference/original/Client/Game.cpp:13800`). Each character's block is
  read with a continuously-walking `cp`, so every char after the first is mis-aligned by 4 bytes Ã—
  prior count. In practice the original "works" only because appr-color and the trailing 10-byte
  map name are usually zero/ignorable and the select-character UI tolerates garbage. The remake
  **must** fix both ends to the same width (recommend 8-byte appr-color) and re-anchor per record.

- **MSGID_REQUEST_CREATENEWACCOUNT field-offset disagreement.** Client writes gender(10)/age(10)/
  country(17)/SSN(28)/quiz(45)/answer(20) at the offsets in Â§3.5; the server `Pop`s only
  name/password/email then quiz at offset 76 and answer at 121 (`LoginServer.cpp:983-988`), which
  is **not** where the client placed quiz/answer. Account creation stores wrong quiz/answer text.
  Latent from the HBx code merge; cosmetic (quiz/answer are unused for login) but a real wire
  disagreement.

- **Enter-game handoff ignores server-sent address/port.** Client parses the 16-byte address +
  2-byte port from `DEF_ENTERGAMERESTYPE_CONFIRM` into locals and discards them, then reconnects
  to `m_cLogServerAddr:m_iGameServerPort` (`reference/original/Client/Game.cpp:14154-14168`). The server also
  reuses the **log** port value for the "game port" field (`*wp = m_iLogServerPort`,
  `LoginServer.cpp:1342`). Multi-server world routing is effectively dead; everything is
  single-host. Document as a deliberate collapse, but the remake's separate login server still must
  send the 38-byte body so framing matches.

- **27-byte vs 57-byte MSGID_COMMAND_COMMON.** Client sends a 27-byte (no-string) form for some
  common-types but the server always reads the 57-byte layout (`ClientCommonHandler`
  `reference/original/HGServer/Game.cpp:11963-11996`), reading `pString`(30)+iV4(4) past the sent bytes into
  the zeroed `m_pMsgBuffer`. Works only because the queue scratch is zero-initialized
  (`ZeroMemory(m_pMsgBuffer,...)` `Game.cpp:11413`) and those handlers don't use the over-read
  fields. Fragile; the remake should size each common-type's body explicitly.

- **`CMisc::bEncode`/`bDecode` are dead no-ops.** Both `return true;` before doing any XOR
  (`reference/original/HGServer/Misc.cpp:237,253`; client `Misc.cpp:217,227`). The server still calls
  `bDecode` on name/account/password after the XSocket XOR-decrypt (`RequestInitPlayerHandler`
  `Game.cpp:1550` etc.) â€” it does nothing. So the "two-layer encryption" is really one layer
  (the XSocket XOR). Remake: drop the dead layer.

- **Server XSocket scalar `delete` on array buffers.** `reference/original/HGServer/XSocket.cpp:49-53,61-62`
  uses `delete m_pRcvBuffer` (and on `m_pUnsentDataList[i]`) where the buffers were `new char[...]`.
  UB; only the client copy uses correct `delete[]` (`reference/original/Client/XSocket.cpp:44-47,54-55`).
  Disappears with `std::vector` in `shared/net`.

- **Anti-downer auto-ban writes to BannedList.cfg from the accept path.** >9 concurrent
  connections from one IP appends `banned-ip = <ip>` and bans it (`reference/original/HGServer/Game.cpp:393-
  412`). A NAT/proxy of legitimate players (LAN cafe) self-bans. The remake should rate-limit, not
  permanently ban, shared IPs.

- **Object-id banding as the only type discriminator.** Event bodies have no type/length field
  beyond the frame size; the client decides player/npc/short-form purely from id ranges
  (`<10000`, `<30000`, `>=30000`; `reference/original/Client/Game.cpp:40335`, `13611`). Sending an id in the
  wrong band silently mis-parses the rest of the frame. Brittle but must be preserved for
  byte-compat; document the bands as protocol invariants.

- **Frame size is unsigned 16-bit but body length is computed as `*wp - 3` into a `DWORD`/`int`.**
  A crafted frame with `wMsgSize < 3` underflows `m_dwReadSize` to a huge value; the very next
  check `m_dwReadSize > m_dwBufferSize` catches it (`reference/original/Client/XSocket.cpp:243`) and resets,
  so no overflow â€” but worth a guard in the remake (reject `size < 6`, since 6 is the minimum
  header).

- **`cKey` range is 1..255, never 0, but 0 means "plaintext".** `rand()%255 + 1` can never produce
  0 (good) but also never produces 256 distinct keys (255 only). Minor; keep identical for
  compat.

- **`MSGID_REQUEST_CITYHALLTELEPORT` (0x0EA03202) collides with client `MSGID_REQUEST_TELEPORT_LIST`
  (0x0EA03202).** The server's client-message switch treats 0x0EA03202 as cityhall TP
  (`Game.cpp:11662`), while the client *sends* 0x0EA03202 as a teleport-list request (`bSendCommand`
  `:1169`). Same value, different intent across the two `NetMessages.h` copies. The server copy
  defines `MSGID_REQUEST_CITYHALLTELEPORT 0x0EA03202` (`HGServer/NetMessages.h:381`); the client
  copy defines `MSGID_REQUEST_TELEPORT_LIST 0x0EA03202` (`Client/NetMessages.h:328`). Reconcile in
  the remake.

---

## open questions

- **Exact byte layout of every `DEF_NOTIFY_*` payload (~170 ids).** I documented the framing,
  channel (MSGID_NOTIFY/0x0FA314D0), and a representative dozen sub-bodies from `SendNotifyMsg`
  (`reference/original/HGServer/Game.cpp:14268`+) and the `NotifyMsg_*` parsers. A complete per-notify byte
  table needs a full pass over the 1500-line `SendNotifyMsg` and the ~50 client `NotifyMsg_*`
  functions â€” out of scope for this pass but required before the remake serializes notifies.

- **Full `SendNotifyMsg` argument-to-wire mapping.** The function takes up to
  `sV1..sV9 + pString + pString2`; which DWORD/WORD/byte width each notify uses is per-case and not
  fully enumerated here.

- **`iComposeMoveMapData` edge-strip exact dimensions per direction.** I confirmed the shared
  per-tile encoding and that it ships only newly-revealed tiles for `cDir`, but did not tabulate
  the exact ix/iy ranges emitted for each of the 8 directions (`reference/original/HGServer/Game.cpp:3464`).

- **NPC vs player record field widths in the dead-owner (0x02) branch for NPCs.** Confirmed for the
  live-owner branch; the dead-owner NPC sub-record (`Game.cpp:2624-2659`) appears identical
  (id+10000, type, dir, appr2, status, name5) but not byte-diffed against the client reader.

- **Whether any `cKey != 0` path double-applies the cipher.** The server queue carries `cKey` and
  some handlers re-read fields; I verified `pGetRcvDataPointer` decrypts once in place and
  `bDecode` is a no-op, but did not exhaustively check every server send path for an accidental
  second `iSendMsg(..., cKey)` on already-encrypted data.

- **Gate/log/world-server live wire formats.** All stubbed in 2.24b; the `GSM_*`/`MSGID_*` values
  are catalogued but the *bodies* (e.g. `MSGID_PARTYOPERATION`, `MSGID_REQUEST_PLAYERDATA`) are
  only partially reconstructable from the commented-out code and the in-process `PartyOperation`
  callers. A faithful three-process remake will need to reverse the original *separate* LoginServer/
  GateServer binaries (not present in this tree) or define fresh internal formats.

- **`m_wEnterGameType` / char-slot indexing off-by-one.** Client uses `m_pCharList[m_wEnterGameType
  - 1]` for delete (`Game.cpp:1458`) and sends `wMsgType = m_wEnterGameType`; the server
  `RequestEnterGame` does not appear to use the slot index (re-derives from account file). Whether
  the slot is ever authoritative is unclear.
