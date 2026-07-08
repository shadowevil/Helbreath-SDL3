# networking & wire protocol (refined)

System owner: networking-protocol. Scope: the full TCP wire protocol on **both** sides of the
1999-lineage Helbreath 2.24b code â€” client (`reference/original/Client/`) and the combined game+login
server (`reference/original/HGServer/`). This document is the byte-precision oracle for the remake's
wire-compatibility mandate (`design/decisions.md` "fidelity strategy": *Wire-protocol byte
compatibility: YES. The 1999 binaries are the correctness oracle.*).

Everything is cited as `relative/path:line` against the byte-frozen `reference/original/` tree. Where a
constant carries meaning it is named and explained. Hex message IDs are reproduced verbatim from
the twin `NetMessages.h` files.

**Scope tags** (per `design/decisions.md` scope directive). The wire protocol straddles all three:
- **core-logic** â€” the in-game gameplay channels (motion, common, chat, object events, map-data
  strips, status encoding). These carry 1999-standard game logic; bug-for-bug fidelity applies to
  the *meaning* of the fields. The byte layout is mandated-compatible by the fidelity strategy.
- **replace-with-modern** â€” the login/account/enter-game handshake and the serverâ†”server
  (gate/log/world) envelopes. These are persistence + infrastructure; the remake rebuilds them
  (separate `loginserver/`, three-process split). What must survive is the *logic* (request â†’
  response â†’ state transition), not the flat-file byte formats. Detailed below in Â§6â€“Â§7.
- **fork-addition (cut candidate)** â€” channels that exist only to serve fork systems (enchanting,
  angels, Heldenian extras, slate, Gizon item upgrade, NPC HP bars). Flagged inline and collected
  in Â§8. Tag only; the decision to cut is the user's.

> Terminology note: the remake puts all packet definitions and serialization in `shared/net`; the
> loginserver is a **separate** application (`loginserver/`). In the *original* 2.24b tree there is
> **no** separate login/gate binary â€” the login server is compiled into `HGServer`
> (`reference/original/HGServer/LoginServer.cpp`) and the gate/log server links are stubbed out (commented).
> This doc documents the original as-is and flags where the remake's three-process split must
> reproduce the same bytes.

---

## 1. transport & framing (XSocket) â€” core wire mechanics

Both sides share a near-identical async WinSock-1/2 wrapper class `XSocket`
(`reference/original/Client/XSocket.cpp`, `reference/original/HGServer/XSocket.cpp`; headers `â€¦/XSocket.h`). It is a
`WSAAsyncSelect`-based, message-pumped, non-blocking TCP socket with a **3-byte length-prefixed
frame** and an optional per-message XOR cipher. The framing + cipher are the byte-compat foundation
every other section builds on.

### 1.1 the 3-byte frame header

Every message on the wire is:

```
offset  size  field        meaning
0       1     cKey         encryption key byte (0 = plaintext)
1       2     wMsgSize     total frame size = payload + 3   (little-endian WORD)
3       N     payload      N = wMsgSize - 3
```

- Send side builds this in `XSocket::iSendMsg` (`reference/original/Client/XSocket.cpp:417`):
  `m_pSndBuffer[0] = cKey;` then `*(WORD*)(m_pSndBuffer+1) = (WORD)(dwSize + 3);`
  (`:427-430`), then the payload is `memcpy`'d to `m_pSndBuffer+3` (`:432`).
- Receive side is a 2-state reader in `XSocket::_iOnRead` (`reference/original/Client/XSocket.cpp:205`):
  - State `DEF_XSOCKSTATUS_READINGHEADER` (=11): reads exactly **3** bytes (`m_dwReadSize`
    initialized to 3 in the constructor, `XSocket.cpp:22`). Once it has them it reads
    `wp = (WORD*)(m_pRcvBuffer+1)` and sets the body length to `*wp - 3` (`XSocket.cpp:233-234`).
  - State `DEF_XSOCKSTATUS_READINGBODY` (=12): reads the remaining `*wp - 3` bytes.
  - A zero-length body (`*wp == 3`) completes immediately and returns
    `DEF_XSOCKEVENT_READCOMPLETE` (`XSocket.cpp:236-241`).
  - A body larger than the allocated receive buffer returns `DEF_XSOCKEVENT_MSGSIZETOOLARGE` and
    resets (`XSocket.cpp:243-248`).

Because `wMsgSize` is a 16-bit unsigned, **the maximum frame is 65535 bytes** (payload â‰¤ 65532),
but the actual ceiling is the buffer size passed to `bInitBufferSize` (see Â§1.6).

> **Verified:** the `*wp - 3` underflow guard. A crafted frame with `wMsgSize < 3` makes
> `m_dwReadSize = (int)(*wp - 3)` a huge value; the very next check
> `m_dwReadSize > m_dwBufferSize` catches it (`XSocket.cpp:243`) and resets the reader, so no
> overflow occurs. The remake should still reject `size < 6` explicitly (6 = the minimum
> MSGID+type sub-header, Â§1.3).

**Modern mapping:** `shared/net` keeps the exact `[u8 key][u16 size][payload]` framing so legacy
servers/clients stay byte-compatible. Use `std::byte` spans + an explicit little-endian read
(`std::endian`/manual shifts), not raw `WORD*` casts (which assume an LE host). The version field
the decisions doc mandates is an **addition layered above** this frame, never a change to it.

### 1.2 the per-message XOR cipher (the "encryption")

When `cKey != 0`, only the `dwSize` payload bytes (**not** the 3-byte header) are obfuscated.
From `XSocket::iSendMsg` (`reference/original/Client/XSocket.cpp:433-438`):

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

Per byte `i` of a payload of length `L=dwSize` with key `k`:
- encrypt: `c = ((p + (i^k)) ^ (k ^ (L - i)))`
- decrypt: `p = ((c ^ (k ^ (L - i))) - (i^k))`

All arithmetic is on `char` (8-bit, wrap-around). `(L - i)` is computed in `int` then effectively
truncated to 8 bits by the `char` store. The key is chosen randomly **per send**:
`cKey = (char)(rand() % 255) + 1;` (client `Game.cpp:1128`; server
`SendEventToNearClient_TypeA` `Game.cpp:2996`) â€” so `cKey âˆˆ 1..255`, never 0.

**Who keys vs plaintext:** the sender decides per call. Login/account packets pass `cKey`
(e.g. `MSGID_REQUEST_LOGIN` `Game.cpp:1346`, `CHECKCONNECTION` `:1506`), while most motion/common
gameplay commands pass no key â†’ 0 (`MSGID_REQUEST_SETITEMPOS` `iSendMsg(cMsg, 11)` `Game.cpp:1494`;
the motion default `iSendMsg(cMsg, 17+4)` `Game.cpp:1893`). The server encrypts broadcast
event/notify packets (`SendEventToNearClient_TypeA` `Game.cpp:3205` etc.) but sends the big
init/data dumps in plaintext (`iSendMsg(pBuffer, 124)` `Game.cpp:1791`).

**Important for the remake:** the cipher is keyed only by the 1-byte `cKey` and the payload length.
There is **no secret** â€” pure obfuscation, trivially reversible, zero security. It doubles as a weak
integrity check (a short/corrupted frame decrypts to garbage). A *second* obfuscation layer
(`CMisc::bDecode` on name/account fields after XOR decrypt) is **dead**: `bEncode`/`bDecode` both
`return true;` immediately (`reference/original/HGServer/Misc.cpp:237,253`; client `Misc.cpp:217,227`).

**Modern mapping:** reproduce the XOR transform **exactly** in `shared/net` (part of the byte
stream the legacy oracle expects). Wrap it behind a `cipher(key, span)` free function with the
encrypt/decrypt pair above. Do not "improve" it in legacy-compat mode; drop the dead `bDecode`
layer. Real transport security is a separate, version-gated layer.

### 1.3 message-index sub-header (header layout within payload)

The payload's first 6 bytes are a fixed sub-header on essentially every message:

```
payload off  size  field        constant                  value
0            4     dwMsgID      DEF_INDEX4_MSGID           0   (Game.h:73 / MessageIndex.h:2)
4            2     wMsgType     DEF_INDEX2_MSGTYPE         4   (Game.h:74 / MessageIndex.h:3)
6            ...   body
```

`dwMsgID` is the 32-bit message id (`MSGID_*`). `wMsgType` is a 16-bit sub-type/discriminator
(`DEF_MSGTYPE_*`, `DEF_COMMONTYPE_*`, `DEF_NOTIFY_*`, action ids, or 0). Body starts at payload
offset 6, i.e. `pData + DEF_INDEX2_MSGTYPE + 2`. This idiom appears literally thousands of times on
both sides.

**Modern mapping:** define one `struct MsgHeader { u32 id; u16 type; }` (packed, LE) in
`shared/net`; body readers take `std::span<const std::byte>` starting after it. Replace the
`(char*)cp; cp += n` pointer-walk with a typed `ByteReader`/`ByteWriter` (the originals already grew
ad-hoc `Push`/`Pop` helpers â€” templated `sizeof(T)` copies, `reference/original/Client/Game.h:191-235`,
`reference/original/HGServer/Game.h:231-275` â€” which the remake should formalize).

### 1.4 XSocket event return codes

`iOnSocketEvent` (`reference/original/Client/XSocket.cpp:68`) dispatches WinSock `FD_*` notifications and
returns negative status codes (`XSocket.h:31-46`). Hosts (`OnGameSocketEvent`, `OnLogSocketEvent`,
server `OnClientSocketEvent`) switch on them:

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
| `DEF_XSOCKEVENT_CONFIRMCODENOTMATCH` | -133 | declared; used by server accept paths |
| `DEF_XSOCKEVENT_QUENEFULL` | -134 | unsent-data ring full |
| `DEF_XSOCKEVENT_UNSENTDATASENDBLOCK` | -135 | FD_WRITE drained partially |
| `DEF_XSOCKEVENT_UNSENTDATASENDCOMPLETE` | -136 | FD_WRITE fully drained |

### 1.5 unsent-data queue (application-level send buffering)

Because the socket is non-blocking, `iSendMsg` may not push the whole frame at once. The class keeps
a ring of pending buffers `m_pUnsentDataList[DEF_XSOCKBLOCKLIMIT]` (`XSocket.h:100`, size
`DEF_XSOCKBLOCKLIMIT = 300`, `XSocket.h:48`) with head/tail indices `m_sHead`/`m_sTail`:

- `_iSend` (`XSocket.cpp:286`): if the queue head slot is occupied, registers the new data and
  returns `DEF_XSOCKEVENT_BLOCK`; otherwise loops `send()` until WSAEWOULDBLOCK, then registers the
  remainder.
- `_iRegisterUnsentData` (`XSocket.cpp:366`): `new char[iSize]`, copies, advances tail; wraps at
  `m_iBlockLimit` (constructor arg, not the array-size constant â€” they happen to match at 300,
  `:376`). Returns 0 if the slot is occupied â†’ caller maps to `DEF_XSOCKEVENT_QUENEFULL` â†’
  connection drop.
- On `FD_WRITE`, `_iSendUnsentData` (`XSocket.cpp:383`) drains the ring in order; a partial drain
  reallocs the head buffer with the leftover tail bytes (`:403-407`).

**Modern mapping:** decisions.md already specifies "one coalesced send per tick" + a non-blocking
pump. Replace the per-message `new char[]` ring with a single growable per-connection
`std::vector<std::byte>` out-buffer. Keep the semantics: full buffer â†’ drop the connection
(back-pressure as a kill is the legacy behavior; rate-limiting is allowed but must not change which
bytes go out).

### 1.6 buffer sizes & socket options

- Client game socket buffer: `m_pGSock->bInitBufferSize(30000)` (`reference/original/Client/Game.cpp:14169`).
  `bInitBufferSize` over-allocates by 8 bytes (`new char[dwBufferSize+8]`, `XSocket.cpp:57,60`).
- Server per-client and login buffers: `DEF_MSGBUFFERSIZE = 30000` (`reference/original/HGServer/Client.h:30`).
  The server message-pump scratch buffer is `m_pMsgBuffer[DEF_MSGBUFFERSIZE+1]` (`Game.h:902`).
- SO_RCVBUF/SO_SNDBUF set to `8192*5 = 40960` on connect/accept (`XSocket.cpp:146-148`, also
  `:191-193`, `:502-504`).
- `listen()` backlog = 5 (`XSocket.cpp:469`).
- Client block limit: `DEF_SOCKETBLOCKLIMIT = 300` (`reference/original/Client/Game.h:76`).
- Server block limit: `DEF_SERVERSOCKETBLOCKLIMIT = 300` (`reference/original/HGServer/Game.h:58`);
  login-client sockets use `DEF_CLIENTSOCKETBLOCKLIMIT` (`Game.h:282`).

### 1.7 clientâ†”server differences in XSocket

Functionally near-identical; differences are cosmetic plus one allocator bug:
- Server includes `Client.h` + `winmain.h`; client does not.
- **Memory-management bug on the server:** the server's destructor and `bInitBufferSize` use scalar
  `delete`/`delete m_pRcvBuffer` on array-`new[]` buffers and on `m_pUnsentDataList[i]` (server
  `XSocket.cpp:49-53,61-62`), whereas the client correctly uses `delete[]` (client
  `XSocket.cpp:44-47,54-55`). UB on the server; works in practice on MSVC.
- Server `iSendMsg` writes `*wp = dwSize + 3;` without the client's `(WORD)` cast (server `:437` vs
  client `:430`) â€” same bytes.
- Korean comments throughout the server copy (narrative only).

**Modern mapping:** one `shared/net` socket class for both apps; the array/scalar `delete` mismatch
disappears with `std::vector`.

---

## 2. connection topology & message pump

### 2.1 client side

- Two sockets: `m_pLSock` (login server) and `m_pGSock` (game server). Both `class XSocket`.
- Default endpoints (`reference/original/Client/GlobalDef.h:24-26`): `DEF_SERVER_IP = "127.0.0.1"`,
  `DEF_SERVER_PORT = 2848` (login), `DEF_GSERVER_PORT = 9900` (game). Overridable via `login.cfg`
  parsed by `bReadLoginConfigFile` (`reference/original/Client/Game.cpp:14306`): keys `log-server-address`,
  `log-server-port`, `game-server-port`. `bReadIp` (`Game.cpp:14298`) sets the compiled defaults.
- WinSock notification messages: `WM_USER_GAMESOCKETEVENT = WM_USER+2000`,
  `WM_USER_LOGSOCKETEVENT = WM_USER+2001` (`reference/original/Client/Game.h:104-105`). Routed by `WndProc`
  to `OnGameSocketEvent` (`Game.cpp:993`) / `OnLogSocketEvent` (`Game.cpp:13667`).
- On `READCOMPLETE`: `pData = m_pXSock->pGetRcvDataPointer(&dwMsgSize)` (decrypts in place) then
  `GameRecvMsgHandler(dwMsgSize, pData)` (`Game.cpp:3049`) or `LogRecvMsgHandler(pData)`
  (`Game.cpp:14237` â†’ `LogResponseHandler`).
- `GameRecvMsgHandler` switches on `*(DWORD*)(pData + DEF_INDEX4_MSGID)` and fans to ~25 handlers
  (table Â§5.3).

### 2.2 server side

- Two listen sockets, created in `Wmain.cpp`:
  - `G_pListenSock->bListen(m_cGameServerAddr, m_iGameServerPort, WM_USER_ACCEPT)`
    (`reference/original/HGServer/Wmain.cpp:557`) â€” the **game** port.
  - `G_pLoginSock->bListen(m_cGameServerAddr, m_iLogServerPort, WM_USER_ACCEPT_LOGIN)`
    (`Wmain.cpp:560`) â€” the **login** port.
  Both bind to `m_cGameServerAddr` (the game server's own address); the login service is just a
  second port on the same process.
- WinSock user messages (`reference/original/HGServer/UserMessages.h`): `WM_USER_ACCEPT = WM_USER+100`,
  `WM_USER_ACCEPT_LOGIN = WM_USER+101`, `WM_USER_BOT_ACCEPT = WM_USER+300`,
  `WM_ONLOGSOCKETEVENT = WM_USER+200`, `WM_ONCLIENTSOCKETEVENT = WM_USER+1100`.
- Accept paths:
  - Game: `WM_USER_ACCEPT` â†’ `OnAccept()` â†’ `CGame::bAccept` (`Game.cpp:353`). Finds a free
    `m_pClientList[i]` (i âˆˆ `1..DEF_MAXCLIENTS-1`, `DEF_MAXCLIENTS = 2000`, `Game.h:61`), creates
    `CClient`, accepts with notify msg `WM_ONCLIENTSOCKETEVENT + i`. Includes IP ban check
    (`GameConfigs\BannedList.cfg`) and an **anti-downer** rule: >9 concurrent connections from one
    IP auto-bans that IP (`Game.cpp:393-412`) â€” see Â§8 (replace-with-modern: rate-limit, not ban).
  - Login: `WM_USER_ACCEPT_LOGIN` â†’ `OnAcceptLogin()` â†’ `CGame::bAcceptLogin` (`Game.cpp:322`).
    Finds a free `_lclients[i]` (i âˆˆ `0..DEF_MAXCLIENTLOGINSOCK-1`, =2000, `Game.h:62`), creates
    `LoginClient` (`Game.h:277`), accepts with notify msg `WM_USER_BOT_ACCEPT + i + 1`.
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
  (`reference/original/HGServer/Msg.h:14-16`). The stored `cKey` is vestigial: `pGetRcvDataPointer` already
  decrypted in place before queueing, so `cKey` is carried only for the dead `CMisc::bDecode` pass.
- `CGame::MsgProcess` (`Game.cpp:11384`) drains the queue each pump (`bGetMsgQuene` + `switch
  (cFrom)`):
  - `DEF_MSGFROM_CLIENT` (`Game.cpp:11517`): switch on `*dwpMsgID` â†’ gameplay handlers
    (motion/common/chat/guild/teleport/...). Table Â§5.2.
  - `DEF_MSGFROM_LOGSERVER` (`Game.cpp:11691`): switch on `*dwpMsgID` â†’ integrated login handlers
    `g_login->RequestLogin/CreateNewAccount/ResponseCharacter/DeleteCharacter/ChangePassword/
    RequestEnterGame`, then unconditionally `DeleteLoginClient(iClientH)` (`Game.cpp:11892`). I.e.
    **login is one request â†’ one response â†’ disconnect** per socket.
  - `DEF_MSGFROM_GATESERVER` (`Game.cpp:11424`): entirely commented out in 2.24b.

**Modern mapping:** the single global ring + WM_USER fan-in is Win32-specific. `shared/net` exposes
a poll/select (or IOCP/epoll) reactor; per-connection inbound frames push to an SPSC queue drained
once per simulation tick. Keep `MsgFrom` as an enum tag on dequeued messages.

---

## 3. in-game gameplay protocol â€” CORE-LOGIC

This is the wire surface the remake reproduces bit-for-bit for gameplay correctness.

### 3.1 MSGID_COMMAND_MOTION (0x0FA314D5) â€” movement / attack / magic / getitem

Sent through the **default case** of `bSendCommand` (`reference/original/Client/Game.cpp:1848-1896`) with
`dwMsgID = MSGID_COMMAND_MOTION`. `wMsgType` carries the action id (`DEF_OBJECT*`,
`reference/original/Client/ActionID.h`):

| action | value | action | value |
|---|---|---|---|
| `DEF_OBJECTSTOP` | 0 | `DEF_OBJECTDAMAGE` | 6 |
| `DEF_OBJECTMOVE` | 1 | `DEF_OBJECTDAMAGEMOVE` | 7 |
| `DEF_OBJECTRUN` | 2 | `DEF_OBJECTATTACKMOVE` | 8 |
| `DEF_OBJECTATTACK` | 3 | `DEF_OBJECTDYING` | 10 |
| `DEF_OBJECTMAGIC` | 4 | `DEF_OBJECTNULLACTION` | 100 |
| `DEF_OBJECTGETITEM` | 5 | | |

Body layout (default case, `Game.cpp:1856-1893`):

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
19   4     dwTime (DWORD, timeGetTime)   -> total payload 23
-- else:
17   4     dwTime (DWORD)                -> total payload 21
```

(Lengths confirmed by `iSendMsg(cMsg, 19+4)` / `iSendMsg(cMsg, 17+4)`, `Game.cpp:1887/1893`; this
case sends **no cipher key**.) Server parse `ClientMotionHandler`
(`reference/original/HGServer/Game.cpp:1059`) reads exactly this: sX,sY(6,8), cDir(10), dX(11), dY(13),
wType(15), and â€” only for ATTACK/ATTACKMOVE â€” wTargetObjectID(17), then dwClientTime(DWORD)
(`Game.cpp:1083-1115`). Dispatches to
`iClientMotion_Stop/Move/Attack/GetItem/Magic_Handler` (`:1117-...`). `dwClientTime` feeds the
speed-hack frequency checks (`bCheckClientMoveFrequency`, `:1133/1143`).

### 3.2 MSGID_RESPONSE_MOTION (0x0FA314D6) â€” serverâ†’client motion reply

`wMsgType` is a motion result (`reference/original/Client/ActionID.h:20-24`): `DEF_OBJECTMOVE_CONFIRM=1001`,
`DEF_OBJECTMOVE_REJECT=1010`, `DEF_OBJECTMOTION_CONFIRM=1020`, `DEF_OBJECTMOTION_ATTACK_CONFIRM=1030`,
`DEF_OBJECTMOTION_REJECT=1040`. Parsed by `MotionResponseHandler` (`reference/original/Client/Game.cpp:30988`).

`DEF_OBJECTMOVE_CONFIRM` body (server writer `iClientMotion_Move_Handler`
`reference/original/HGServer/Game.cpp:1374-1416`, client reader `Game.cpp:31039-31077`):

```
off  size  field
0    4     MSGID (0x0FA314D6)
4    2     wMsgType = 1001 (DEF_OBJECTMOVE_CONFIRM)
6    2     new pivot X = dX-12 (short)
8    2     new pivot Y = dY-9  (short)
10   1     cDir
11   1     SP delta (0 or 1; client does m_iSP -= this)   [only set for RUN: cMoveType==1]
12   1     tile occupy status (pTile->m_iOccupyStatus)
13   4     HP (int)
17   ...   move-map-data delta strip (iComposeMoveMapData, Â§3.7)
total = iSize + 12 + 1 + 4   (iSendMsg(cData, iSize + 12 + 1 + 4), :1416)
```

`DEF_OBJECTMOVE_REJECT` body (server `Game.cpp:1442-1507`, sent as **42 bytes**, `:1507`): MSGID,
type=1010, objectID(2), X(2), Y(2), type(2), dir(1), name(10), appr1-4(2Ã—4), apprColor(4 int),
status(4 int, relationship in top nibble â€” Â§3.6). The written content runs to offset 41; the
`iSendMsg(cData, 42)` ships one trailing zero pad byte (the `cData` buffer is zero-init).

### 3.3 MSGID_COMMAND_COMMON (0x0FA314DC) â€” the catch-all action channel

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
-- "no string" form, total payload 27:
11   4     iV1 (int)
15   4     iV2 (int)
19   4     iV3 (int)
23   4     dwTime (DWORD)
-- "string" form, total payload 57:
11   4     iV1
15   4     iV2
19   4     iV3
23   30    pString (char[30])
53   4     iV4 (int)
```

> **Quirk (preserve for compat, fix-by-sizing in remake):** the server *always* reads the
> **57-byte** layout â€” sX(6),sY(8),cDir(10),iV1(11),iV2(15),iV3(19),pString(23, 30B),iV4(53)
> (`reference/original/HGServer/Game.cpp:11966-11996`). When the client sends the 27-byte form the server
> over-reads `pString`(30)+iV4(4) into the zeroed `m_pMsgBuffer` scratch
> (`ZeroMemory(m_pMsgBuffer,...)` `Game.cpp:11413`). Harmless only because those handlers ignore the
> over-read fields. The remake should size each common-type's body explicitly.

Special sub-bodies (handled inline in `bSendCommand`, not the generic layout). **NOTE:** several of
these serve fork systems â€” tagged in Â§8:
- `DEF_COMMONTYPE_BUILDITEM` (0x0A23): after dir, 20-byte name + 6 bytes from dialog box 26; total
  37 (`Game.cpp:1631-1647`). *core-logic (manufacturing).*
- `DEF_COMMONTYPE_REQ_CREATEPORTION` (0x0A19): 6 dialog bytes, total 18 (`:1649-1663`).
  *core-logic (alchemy).*
- `DEF_COMMONTYPE_CRAFTITEM` (0x0A28): 20 spaces + 6 dialog bytes, total 37 (`:1666-1682`).
  *core-logic (crafting).*
- `DEF_COMMONTYPE_REQ_CREATESLATE` (0x0A61): 6 bytes from dialog 40, total 18 (`:1685-1699`).
  *fork-addition â€” slate system, Â§8.*

The full `DEF_COMMONTYPE_*` id table (`reference/original/Client/NetMessages.h`):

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
| REQ_GETOCCUPYFLAG | 0x0A1C | ENCHANTITEM *(fork Â§8)* | 0x0A73 |
| REQ_GETHEROMANTLE | 0x0A1D | UPGRADEENCHANT *(fork Â§8)* | 0x0A74 |
| msg_shard / msg_fragment | 0x0A71 / 0x0A72 | DISENCHANTITEM *(fork Â§8)* | 0x0A75 |
| REQ_REPAIRALL *(fork Â§8)* | 0x0F10 | REQ_REPAIRALLDELETE *(fork Â§8)* | 0x0F12 |
| REQ_REPAIRALLCONFIRM *(fork Â§8)* | 0x0F13 | REQ_GETNPCHP *(fork Â§8: HP bars)* | 0x1F12 |

### 3.4 MSGID_COMMAND_CHATMSG (0x03203204) â€” chat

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
total payload = 22 + strlen(pString)
```

Server validates `dwMsgSize > 83+30` â†’ reject (`Game.cpp:9066`), enforces shut-up timer (`:9069`),
checks the name field at offset 10 equals the connected char's name (anti-spoof, `:9071`), then
reads text at offset 21 (`cp = pData + 21`, `:9088`) and handles `@`/local commands. Serverâ†’client
chat echo reuses the **same MSGID 0x03203204** dispatched to the client `ChatMsgHandler`
(`reference/original/Client/Game.cpp:14423`).

### 3.5 object-event broadcast channels â€” EVENT_MOTION / EVENT_LOG / EVENT_COMMON

Server-broadcast object events from `SendEventToNearClient_TypeA` (`reference/original/HGServer/Game.cpp:2980`)
to all in-range clients. **Range:** the outer cull is `Â±(12+sRange)` X / `Â±(10+sRange)` Y where
`sRange=1` for move/run/attackmove/damagemove/dying/EVENT_LOG and `0` otherwise
(`Game.cpp:3018-3021,3149-3153`); an inner test `Â±11` X / `Â±9` Y gates the full-form send
(`:3195-3198`). Three pre-built buffers per call:

- `cData_All` ("full" form, **43 bytes** for players, 27 for NPCs) â€” used for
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
37   4     status (int, relationship in top nibble â€” Â§3.6)
41   1     extra (killed flag for NULLACTION)
total 43 (offset 42 is a trailing zero pad; iSendMsg(cData_All, 43, cKey), :3205/3208)
NPC variant: id+10000, name 5 bytes, only appr2 emitted; total 27
```

- `cData_Srt` ("short" form): id+30000 (player) / +40000 (NPC), dir, 2 value bytes, then X/Y or
  dying coords. Sizes per action: ATTACK/ATTACKMOVE use `cData_Srt_Av` (13), MAGIC/DAMAGE/
  DAMAGEMOVE use `cData_Srt` (11), DYING uses 15, default 9 (`Game.cpp:3200-3296`).

Client readers: `MotionEventHandler` (`reference/original/Client/Game.cpp:40318`) and `LogEventHandler`
(`Game.cpp:13587`). The client distinguishes player vs NPC vs short-form by **object-id banding**:
`<10000` player, `<30000` NPC (name 5 bytes), `>=30000` short-form (id-30000). This banding **is the
only discriminator** â€” the body has no type/length field beyond the frame size; an id in the wrong
band silently mis-parses the rest of the frame (`Game.cpp:40335`, `:13611`). Preserve as a protocol
invariant.

`MSGID_EVENT_LOG` (0x0FA314D8 â€” login/logout of nearby objects): `wMsgType = DEF_MSGTYPE_CONFIRM`
(appear) or `DEF_MSGTYPE_REJECT` (disappear), parsed by `LogEventHandler`; body is the `cData_All`
form.

`MSGID_EVENT_COMMON` (0x0FA314DB): `CommonEventHandler` (`reference/original/Client/Game.cpp:4670`). Body:
X(6),Y(8),sV1(10),sV2(12),sV3(14), then per `wMsgType`: ITEMDROP/SETITEM read a DWORD (item id) at
16; MAGIC reads a short sV4 at 16.

### 3.6 status-word relationship encoding (per-recipient)

In every full object record the 32-bit `status`/`m_iStatus` int reserves the **top 4 bits** for a
per-viewer relationship/ABS value: `sTemp = 0x0FFFFFFF & status; sTemp |= (relationship << 28);`
(`iComposeInitMapData` `Game.cpp:2510-2514`, `SendEventToNearClient_TypeA` `:3190-3193`, move-reject
`:1500-1504`). The status field is therefore **recomputed per recipient** â€” the same object yields
different status bytes to different clients (relationship = `iGetPlayerABSStatus` /
`iGetNpcRelationship`). The remake must compute this per-recipient, not cache one status blob.

### 3.7 init / move map-data strips

`iComposeInitMapData` (`reference/original/HGServer/Game.cpp:2382`) serializes a **25Ã—19 tile window**
(`for iy 0..18 { for ix 0..24 }`, `:2401-2402`). Format:

```
2     tile-with-content count (short pTotal, back-patched)
repeat per non-empty tile (m_sOwner | m_sDeadOwner | m_pItem[0] | m_sDynamicObjectType):
  2   ix
  2   iy
  1   ucHeader bitmask: 0x01 owner, 0x02 dead owner, 0x04 item, 0x08 dynamic object
  if 0x01: player{ id(2),type(2),dir(1),appr1-4(2Ã—4),apprColor(4),status(4),name(10) } = 27
           or  npc{ id+10000(2),type(2),dir(1),appr2(2),status(4),name(5) }              = 16
  if 0x02: dead owner â€” byte-identical to the 0x01 forms (verified: player 27, npc 16)
  if 0x04: item{ idnum(2),itemColor(1),attribute(4 DWORD) } = 7
  if 0x08: dynobj{ id(2 WORD),type(2) } = 4
```

`iComposeMoveMapData` (`reference/original/HGServer/Game.cpp:3464`) is the incremental version sent inside
every MOVE_CONFIRM (Â§3.2). It uses the **same per-tile encoding** but visits only the newly-revealed
**edge strip** for direction `cDir`, driven by the static tables `_tmp_iMoveLocX[9][46]` /
`_tmp_iMoveLocY[9][46]` (`Game.cpp:27-139`), terminated by a -1 sentinel. The base `(sX,sY)` passed
in is the new pivot `(dX-12, dY-9)`. Decoded per direction (ixâˆˆ0..25, iyâˆˆ0..19 over the post-move
window; the strip is the one row/column the move newly exposes):

| cDir | meaning | tiles emitted (ix, iy) | count |
|---|---|---|---|
| 1 | N | ix 0..25 @ iy 0 | 26 |
| 2 | NE | (ix 0..25 @ iy 0) then (ix 25 @ iy 1..19) | 45 |
| 3 | E | ix 25 @ iy 0..19 | 20 |
| 4 | SE | (ix 25 @ iy 0..19) then (ix 24..0 @ iy 19) | 45 |
| 5 | S | ix 0..25 @ iy 19 | 26 |
| 6 | SW | (ix 0 @ iy 0..19) then (ix 1..25 @ iy 19) | 45 |
| 7 | W | ix 0 @ iy 0..19 | 20 |
| 8 | NW | (ix 0..25 @ iy 0) then (ix 0 @ iy 1..19) | 45 |

(Direction 0 is an all-zero/no-op row.) The client mirrors this: `m_pMapData->ShiftMapData(cDir)`
then `_ReadMapData(sX,sY,cp)` (`reference/original/Client/Game.cpp:31073-31074`). Diagonal moves ship an L of
45 tiles (one full edge row + one full edge column); cardinal moves ship a single 20- or 26-tile
line.

### 3.8 INITPLAYER / INITDATA â€” entering the world

`MSGID_REQUEST_INITPLAYER` (0x05040205), clientâ†’game, `bSendCommand` `Game.cpp:1510-1542`,
**58-byte payload** (`iSendMsg(cMsg, 37+21, cKey)`, `:1542`): name10 + account10 + password10 +
observerFlag(1) + gameServerName(20). (Content fills offsets 6..56; offset 57 is a trailing pad â€”
the size arg is 58.) Sent **with cKey**. The three name/account/password fields are
XOR-then-`bDecode` decoded server-side (`RequestInitPlayerHandler` calls `m_Misc.bDecode`, a no-op).
On game-socket connect, `ConnectionEstablishHandler(DEF_SERVERTYPE_GAME)`
(`reference/original/Client/Game.cpp:3146`) auto-sends this. Server replies `MSGID_RESPONSE_INITPLAYER`
(0x05040206) with `wMsgType` CONFIRM(0x0F14)/REJECT(0x0F15); `InitPlayerResponseHandler`
(`Game.cpp:3183`) on CONFIRM sends `MSGID_REQUEST_INITDATA`, on REJECT shows message "3J".

`MSGID_REQUEST_INITDATA` (0x05080404) reuses the same client body case (`Game.cpp:1510`). Server
`RequestInitDataHandler` sends **three** messages in sequence:

1. `MSGID_PLAYERCHARACTERCONTENTS` (0x0FA40000), **124 bytes** (`iSendMsg(pBuffer,124)`,
   plaintext, `Game.cpp:1791`): HP/MP/SP/DefenseRatio/HitRatio/Level/Str/Int/Vit/Dex/Mag/Charisma
   (12 ints), LU_Pool(2), 5 status bytes, Exp(4 DWORD), EnemyKillCount(4), PKCount(4),
   RewardGold(4 DWORD), location(10), guildName(20), guildRank(4 int), superAttackLeft(1),
   fightzoneNumber(4 int), charStatLimit(2), playerMaxLevel(4 int). Read by
   `InitPlayerCharacteristics` (`reference/original/Client/Game.cpp:5219`).
2. `MSGID_PLAYERITEMLISTCONTENTS` (0x0FA314DD): `[u8 itemCountA][A Ã— 44-byte item][u8 itemCountB]
   [B Ã— 43-byte bank item][DEF_MAXMAGICTYPE bytes mastery][DEF_MAXSKILLTYPE bytes mastery]`. Total
   `6 + 1 + A*44 + B*43 + DEF_MAXMAGICTYPE + DEF_MAXSKILLTYPE`. Each inventory item (44B): name(20),
   count(4 DWORD), itemType(1), equipPos(1), isEquipped(1), levelLimit(2), genderLimit(1),
   curLifeSpan(2 WORD), weight(2 WORD), sprite(2), spriteFrame(2), itemColor(1),
   specEffectValue2(1), attribute(4 DWORD). Bank item is the same minus the isEquipped byte (43B).
   Read by `InitItemList` (`reference/original/Client/Game.cpp:16292`).
3. `MSGID_RESPONSE_INITDATA` (0x05080405): the world-entry blob â€” objectID(2), X(2,=m_sX-14-5),
   Y(2,=m_sY-12-5), type(2), appr1-4(2Ã—4), apprColor(4 int), status(4 int), mapName(10),
   locationName(10), dayOrNight(1), weatherStatus(1), contribution(4 int), observerMode(1),
   rating(4 int), HP(4 int), unknown(1), then the **init map-data strip** (Â§3.7). Read by
   `InitDataResponseHandler` (`reference/original/Client/Game.cpp:40062`); the client recovers its spawn tile
   as `m_sPlayerX = sX + 14 + 5`, `m_sPlayerY = sY + 12 + 5` (`Game.cpp:40246-40247`) and the view
   pivot from sX/sY.

---

## 4. notify channel (MSGID_NOTIFY 0x0FA314D0) â€” mixed core-logic + fork

Server `SendNotifyMsg` (`reference/original/HGServer/Game.cpp:14268`, ~1500 lines), client `NotifyMsgHandler`
(`reference/original/Client/Game.cpp:26072`) + ~50 `NotifyMsg_*` parsers. One MSGID; `wMsgType` selects a
`DEF_NOTIFY_*` payload. Signature:
`SendNotifyMsg(iFromH, iToH, wMsgType, sV1..sV9 (DWORD), pString, pString2)` â€” the per-case body is
assembled from those args. The full id list is `reference/original/Client/NetMessages.h:113-309` (â‰ˆ170 ids,
0x0B01..0x0BF6).

Representative sub-bodies, byte-verified against `SendNotifyMsg`:

| DEF_NOTIFY_* | value | body | total | line | tag |
|---|---|---|---|---|---|
| HP | 0x0B07 | **HP(4 int) + HungerStatus(4 int)** | **14** | 15600 | core |
| MP | 0x0B14 | MP(4 int) | 10 | 15611 | core |
| SP | 0x0B15 | SP(4 int) | 10 | 15619 | core |
| CHARISMA | (0x0B..) | charisma(4 int) | 10 | 15627 | core |
| msg_shard / msg_fragment | 0x0A71/0x0A72 | 3Ã—WORD + name20 + name10 | 42 | 14290 | fork(slate) |
| CURLIFESPAN / SEND_NPCHP | 0x0BF3/0x1F13 | 2Ã—int | 14 | 14313 | core / fork(HP bar) |
| HELDENIANCOUNT | 0x0BEC | 4Ã—WORD (then cp+=14 unused) | 14 | 14326 | fork(Heldenian) |
| SPAWNEVENT | 0x0BAA | byte(sV3)+2Ã—short | 11 | 14356 | core |
| QUESTCOUNTER | 0x0B.. | int(sV1) (buffer padded) | 24 | 14371 | core(quest) |
| APOCGATEOPEN/CLOSE | 0x0B.. | 2Ã—int + name10 | 24 | 14379 | fork(apocalypse) |
| FORCERECALLTIME | 0x0B.. | WORD(sV1) | 8 | 14409 | core |
| MONSTERCOUNT / SLATE_STATUS | 0x0B.. | WORD(sV1) | 8 | 14419 | core / fork(slate) |
| SLATE_CREATESUCCESS | 0x0B.. | DWORD(sV1) | 10 | 14443 | fork(slate) |
| PARTY | 0x0BA2 | sub-op sV1: {4,6}=22, 5=12+sV3*11, default=14 | var | 14453 | core(party) |
| REQGUILDNAMEANSWER | 0x0B.. | 2Ã—WORD + name20 | 30 | 14514 | core(guild) |
| ITEMUPGRADEFAIL | 0x0B.. | short(sV1) | 8 | 14531 | core(upgrade) |
| ITEMATTRIBUTECHANGE / GIZONITEMUPGRADELEFT | 0x0B.. | short + 3Ã—DWORD | 20 | 14539 | core / fork(Gizon) |
| GIZONITEMCANGE | 0x0B.. | short+byte+3Ã—short+2Ã—byte+DWORD+name20 | 41 | 14560 | fork(Gizon) |
| CHANGEPLAYMODE | 0x0B.. | name10 | 16 | 14597 | core |
| TCLOC | 0x0B.. | 2Ã—WORD+name10+2Ã—WORD+name10 | 34 | 14604 | core(guild TP) |
| GRANDMAGICRESULT | 0x0B.. | 3Ã—WORD+name10+WORD+(sV9*2+2 var) | sV9*2+26 | 14631 | core(grand magic) |
| MAPSTATUSNEXT / MAPSTATUSLAST | 0x0B.. | pString(sV1 bytes) | 6+sV1 | 14663 | core |
| LOCKEDMAP | 0x0B.. | short+name10 | 18 | 14675 | core |
| Many zero-body notifies (just MSGID+type) | â€” | â€” | 6 | 14349/14405/14436 | mixed |

The server `NetMessages.h` **omits** some ids the client added later â€” e.g.
`DEF_NOTIFY_HELDENIANVICTORY` (0x0BEB), `DEF_NOTIFY_LOTERY_LOST` (0x0BEE),
`DEF_NOTIFY_ANGELIC_STATS` (0x0BF2) exist in `reference/original/Client/NetMessages.h:293,298,304` but not in
the server copy, whose header opens with `// missing messages 0x0BE5,0x0BE6,0x0BE7,0x0BE8,0x0BEA`
(`reference/original/HGServer/NetMessages.h:1-2`). **The remake should use the client list as the superset.**

The remaining ~150 notify sub-bodies are not yet byte-tabulated (see open questions); the table above
plus the verified `Push`/inline-write idiom is enough to serialize the high-traffic ones.

---

## 5. master message dispatch tables

### 5.1 client â†’ server senders (`bSendCommand`, `reference/original/Client/Game.cpp:1118`)

`bSendCommand` opens with `cKey = (char)(rand()%255)+1` (`:1128`) and a 300-byte stack buffer. The
`dwMsgID` switch arms and their target socket (`m_pLSock`=login, `m_pGSock`=game):

| MSGID | hex | socket | line | key? | tag |
|---|---|---|---|---|---|
| DEF_REQUEST_ANGEL | 0x0FC9421E | game | 1132 | yes | fork(angels) |
| DEF_REQUEST_RESURRECTPLAYER_YES/NO | 0x0FC94214/15 | game | 1146 | yes | core |
| MSGID_REQUEST_HELDENIAN_SCROLL | 0x3D001244 | game | 1155 | yes | fork(Heldenian) |
| MSGID_REQUEST_TELEPORT_LIST | 0x0EA03202 | game | 1169 | â€” | core |
| MSGID_REQUEST_HELDENIAN_TP_LIST | 0x0EA03206 | game | 1180 | â€” | fork(Heldenian) |
| MSGID_REQUEST_HELDENIAN_TP / CHARGED_TELEPORT | 0x0EA03208/04 | game | 1191 | â€” | fork / core |
| MSGID_REQUEST_SELLITEMLIST | 0x2900AD30 | game | 1202 | yes | core |
| MSGID_REQUEST_RESTART | 0x28010EEE | game | 1219 | yes | core |
| MSGID_REQUEST_PANNING | 0x27B314D0 | game | 1228 | yes | core(observer) |
| MSGID_REQUEST_CHANGEPASSWORD | 0x0FC94210 | login | 1241 | yes | replace |
| MSGID_REQUEST_CREATENEWACCOUNT | 0x0FC94202 | login | 1272 | yes | replace |
| MSGID_GETMINIMUMLOADGATEWAY / REQUEST_LOGIN | 0x3B1890EA / 0x0FC94201 | login | 1328 | yes | replace |
| MSGID_REQUEST_CREATENEWCHARACTER | 0x0FC94204 | login | 1350 | yes | replace |
| MSGID_REQUEST_ENTERGAME | 0x0FC94205 | login | 1407 | yes | replace |
| MSGID_REQUEST_DELETECHARACTER | 0x0FC94207 | login | 1449 | yes | replace |
| MSGID_REQUEST_SETITEMPOS | 0x180ACE0A | game | 1473 | â€” | core |
| MSGID_COMMAND_CHECKCONNECTION | 0x03203203 | game | 1497 | yes | core |
| MSGID_REQUEST_INITDATA / INITPLAYER | 0x05080404 / 0x05040205 | game | 1510 | yes | core |
| MSGID_LEVELUPSETTINGS | 0x11A01000 | game | 1546 | â€” | core |
| MSGID_COMMAND_CHATMSG | 0x03203204 | game | 1584 | â€” | core |
| MSGID_COMMAND_COMMON | 0x0FA314DC | game | 1615 | â€” | core |
| MSGID_REQUEST_CREATENEWGUILD / DISBANDGUILD | 0x0FC94208/0A | game | 1738 | yes | core(guild) |
| MSGID_REQUEST_TELEPORT | 0x0EA03201 | game | 1772 | â€” | core |
| MSGID_REQUEST_CIVILRIGHT | 0x0FC9420E | game | 1783 | â€” | core |
| MSGID_REQUEST_RETRIEVEITEM | 0x0DF30751 | game | 1792 | â€” | core(bank) |
| MSGID_REQUEST_NOTICEMENT | 0x220B2F00 | game | 1804 | yes | replace(GM) |
| MSGID_REQUEST_FIGHTZONE_RESERVE | 0x12A01007 | game | 1818 | â€” | core |
| MSGID_STATECHANGEPOINT | 0x11A01001 | game | 1832 | â€” | core |
| *(default)* MSGID_COMMAND_MOTION | 0x0FA314D5 | game | 1848 | â€” | core |

Misc per-message sizes (from `bSendCommand`): SETITEMPOS=11, CHECKCONNECTION=10, CREATENEWGUILD/
DISBANDGUILD=56 (name10+acc10+pw10+guild20), TELEPORT=6, CIVILRIGHT=6, RETRIEVEITEM=7 (iV1 byte),
NOTICEMENT=10 (int filesize), FIGHTZONE_RESERVE=10 (int zone), STATECHANGEPOINT=12 (3 stat bytes),
LEVELUPSETTINGS=18 (6 shorts str/vit/dex/int/mag/chr), PANNING=7 (dir byte), RESTART=6,
SELLITEMLIST=70 (DEF_MAXSELLLIST Ã— idx1+amt4), TELEPORT_LIST=26 (name "William"),
CHARGED_TELEPORT=10 (int), HELDENIAN_TP_LIST=26 (name "Gail"), HELDENIAN_TP=10,
HELDENIAN_SCROLL=28 (name20+item WORD), DEF_REQUEST_ANGEL=30 (name20+angel id int),
RESURRECTPLAYER_YES/NO=6.

### 5.2 server: client-message handlers (`MsgProcess` DEF_MSGFROM_CLIENT, `Game.cpp:11517`)

| MSGID | hex | handler | line |
|---|---|---|---|
| DEF_REQUEST_ANGEL | 0x0FC9421E | GetAngelHandler | 11529 |
| DEF_REQUEST_RESURRECTPLAYER_YES/NO | 0x0FC94214/15 | RequestResurrectPlayer | 11533 |
| MSGID_REQUEST_SELLITEMLIST | 0x2900AD30 | RequestSellItemListHandler | 11541 |
| MSGID_REQUEST_RESTART | 0x28010EEE | RequestRestartHandler | 11545 |
| MSGID_REQUEST_PANNING | 0x27B314D0 | iRequestPanningMapDataRequest | 11549 |
| MSGID_REQUEST_NOTICEMENT | 0x220B2F00 | *(call commented out)* | 11553 |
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

The anti-bump guard at INITDATA (`Game.cpp:11593-11619`) is the reconnect/double-login defense: a
second INITDATA while `m_bIsClientConnected` saves the player and (after 3 s) drops the duplicate.

### 5.3 server â†’ client: game responses (`GameRecvMsgHandler`, `reference/original/Client/Game.cpp:3049`)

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

---

## 6. login / character / enter-game handshake â€” REPLACE-WITH-MODERN

> **Scope:** the login server, account/character flat files, and the enter-game handoff are
> infrastructure the remake rebuilds (separate `loginserver/`, modern persistence). What must
> survive is the **logic** (request â†’ validate â†’ response â†’ state transition) and any wire bytes a
> 1999 client/tool might still send. The flat-file token formats and the latent field-offset
> disagreements below are **not** contracts to preserve â€” they are documented so the rebuilt login
> server reproduces the *behavior* and we know which legacy quirks to drop.

The login server lives in `HGServer` (`reference/original/HGServer/LoginServer.cpp`) and uses flat-file
account/character storage. The whole flow is one-request-per-connection: connect, send, receive one
response, server disconnects (`MsgProcess` `Game.cpp:11892`; the server `delete`s `m_pLSock`
client-side after a response, `Game.cpp:14233`).

### 6.1 sequence

```
client                     login service (HGServer port 2848)        game service (port 9900)
  |  connect LSock ----------->|
  |  MSGID_REQUEST_LOGIN ----->| AccountLogIn() reads Accounts\AscII<c>\<acc>.txt
  |  <-- RESPONSE_LOG(CONFIRM + charlist) ----|  (then DeleteLoginClient -> socket closed)
  |  (optional) CREATENEWACCOUNT / CREATENEWCHARACTER / DELETECHARACTER / CHANGEPASSWORD
  |             -- each its own connect, one response, disconnect
  |  connect LSock again
  |  MSGID_REQUEST_ENTERGAME ->| RequestEnterGame() -> game endpoint
  |  <-- RESPONSE_LOG(ENTERGAMERESTYPE_CONFIRM: addr16 + port2 + name20) ----|
  |  connect GSock --------------------------------------------------------->|
  |  MSGID_REQUEST_INITPLAYER (auto on connect) ----------------------------->| RequestInitPlayerHandler
  |  <-- RESPONSE_INITPLAYER(CONFIRM/REJECT) -------------------------------- |  (then Â§3.8 INITDATA)
```

On login-socket connect, `ConnectionEstablishHandler(DEF_SERVERTYPE_LOG)` resends whatever
`m_dwConnectMode` was set to (LOGIN / CREATENEWACCOUNT / CREATENEWCHARACTER / ENTERGAME /
DELETECHARACTER / CHANGEPASSWORD / INPUTKEYCODE), `Game.cpp:3155-3178`.

### 6.2 MSGID_REQUEST_LOGIN (0x0FC94201), clientâ†’login

`bSendCommand` `Game.cpp:1329-1347`, parsed in `LoginServer::RequestLogin`
(`reference/original/HGServer/LoginServer.cpp:49`). **Sent with cKey.** Payload = 56 bytes:

```
off   size  field
0     4     MSGID (0x0FC94201)
4     2     wMsgType (0)
6     10    account name   (NUL-padded to 10)
16    10    account password
26    30    world server name (server checks == "WS1" = WORLDNAMELS)
total 56
```

Server: `AccountLogIn(cName, cPassword, chars)` reads `Accounts\AscII<firstchar>\<acc>.txt`,
matches `account-name`/`account-password`, collects up to 4 `account-character` entries; returns
`LogIn::Ok / NoAcc / NoPass` (`LoginServer.cpp:237`). On Ok it replies `DEF_LOGRESMSGTYPE_CONFIRM`
with `[int charCount][per-char blockâ€¦]` (Â§6.4); NoAcc â†’ `NOTEXISTINGACCOUNT`, NoPass â†’
`PASSWORDMISMATCH` (`LoginServer.cpp:76-95`).

### 6.3 RESPONSE_LOG (0x0FC94203) â€” login server â†’ client

One MSGID, many sub-types selected by `wMsgType`. Parsed by `LogResponseHandler`
(`reference/original/Client/Game.cpp:13704`). Sub-type values (`DEF_LOGRESMSGTYPE_*`,
`reference/original/Client/NetMessages.h:392-414`; enter-game set `:417-424`):

| wMsgType | value | meaning | client `m_cMsg` |
|---|---|---|---|
| `DEF_LOGRESMSGTYPE_CONFIRM` | 0x0F14 | login ok, char list follows | select-character screen |
| `DEF_LOGRESMSGTYPE_REJECT` | 0x0F15 | account blocked (+ 3Ã—int block date) | "7H" |
| `PASSWORDMISMATCH` | 0x0F16 | | "11" |
| `NOTEXISTINGACCOUNT` | 0x0F17 | | "12" |
| `NEWACCOUNTCREATED` | 0x0F18 | | "54" |
| `NEWACCOUNTFAILED` | 0x0F19 | | "05" |
| `ALREADYEXISTINGACCOUNT` | 0x0F1A | | "06" |
| `NOTEXISTINGCHARACTER` | 0x0F1B | | "Not existing character!" |
| `NEWCHARACTERCREATED` | 0x0F1C | name10 + charlist | "47" |
| `NEWCHARACTERFAILED` | 0x0F1D | | "28" |
| `ALREADYEXISTINGCHARACTER` | 0x0F1E | | "29" |
| `CHARACTERDELETED` | 0x0F1F | charlist | "3A" |
| `NOTENOUGHPOINT` | 0x0F30 | | "7I" |
| `ACCOUNTLOCKED` | 0x0F31 | | "7K" |
| `SERVICENOTAVAILABLE` | 0x0F32 | | "7L" |
| `PASSWORDCHANGESUCCESS` | 0x0A00 | | "6B" |
| `PASSWORDCHANGEFAIL` | 0x0A01 | | "6C" |
| `NOTEXISTINGWORLDSERVER` | 0x0A02 | | "1Y" |
| `INPUTKEYCODE` | 0x0A03 | 1-byte sub-result | "8U/82/81/8V/8W" |
| `FORCECHANGEPASSWORD` | 0x0A05 | | "6M" |
| `INVALIDKOREANSSN` | 0x0A06 | | "1a" |
| `LESSTHENFIFTEEN` | 0x0A07 | | "1b" |
| `DEF_ENTERGAMERESTYPE_PLAYING` | 0x0F20 | already playing | query-force-login screen |
| `DEF_ENTERGAMERESTYPE_REJECT` | 0x0F21 | 1-byte reason 1..7 | "3E/3F/33/3D/3G/3Z/3J" |
| `DEF_ENTERGAMERESTYPE_CONFIRM` | 0x0F22 | game endpoint (38 B, Â§6.7) | connect GSock |
| `DEF_ENTERGAMERESTYPE_FORCEDISCONN` | 0x0F23 | | "3X" |

Note `0x0F14`/`0x0F15` are shared by `DEF_MSGTYPE_CONFIRM/REJECT` and `DEF_LOGRESMSGTYPE_CONFIRM/
REJECT`; the carrying MSGID disambiguates.

### 6.4 character-list block (inside CONFIRM / CHARACTERDELETED / NEWCHARACTERCREATED)

Server writer `LoginServer::GetCharList` (`reference/original/HGServer/LoginServer.cpp:99-235`); the body
begins with `int charCount` (`Push(cp2,(int)chars.size())`, e.g. `RequestLogin` `:80`), then per
character (Push order, `LoginServer.cpp:223-233`):

```
size  field            note
10    name             char[10]
2     appr1            WORD  (sAppr1)
2     appr2            WORD
2     appr3            WORD
2     appr4            WORD
2     sex (sex-status) WORD
2     skin (skin-status) WORD
2     level            WORD  (character-LEVEL)
4     exp              DWORD (character-EXP)
8(!)  appr-color       u64  (read from token "appr-color-new")  -- SEE WIDTH BUG
10    map name         char[10] (character-loc-map)
```

Client reader: `LogResponseHandler` â€” the CONFIRM case at `reference/original/Client/Game.cpp:13810-13909`
(structurally identical CHARACTERDELETED case at `:13718-13804`). It reads name(10), appr1-4(2Ã—4),
sex(2), skin(2), level(2), exp(4), then `Pop(cp, m_iApprColor)` (4 bytes, `int`), then mapName(10).

> **APPR-COLOR WIDTH MISMATCH (real, load-bearing â€” a *latent* bug, not a contract).** The server
> writes appr-color with `Push(cp2, iApprColor)` where `iApprColor` is `u64`
> (`LoginServer.cpp:139`, value from `std::stoull`); since `Push` is a `sizeof(T)` template
> (`HGServer/Game.h:231`) it emits **8 bytes** (`:232`). The client reads it back with
> `Pop(cp, m_iApprColor)` where `m_iApprColor` is `int` (`reference/original/Client/CharInfo.h:26`), so `Pop`
> consumes **4 bytes** (`Client/Game.h:198`). `cp` walks continuously with no per-record re-anchor,
> so every character after the first is mis-aligned by 4 bytes Ã— (prior char count). The original
> "works" in practice only because appr-color and the trailing map-name are usually zero/ignorable
> and the select-character UI tolerates garbage. **The remake fixes both ends to one width
> (recommend 8-byte appr-color) and re-anchors per record.**

### 6.5 MSGID_REQUEST_CREATENEWACCOUNT (0x0FC94202), clientâ†’login

`bSendCommand` `Game.cpp:1272-1325`, parsed in `LoginServer::CreateNewAccount`
(`LoginServer.cpp:964`). **Sent with cKey.** Payload = `214 + 50 = 264` bytes:

```
off   size  field
0     4     MSGID            16    10    account password   96    4     spaces (filler)
4     2     wMsgType (0)     26    50    email              100   2     spaces
6     10    account name     76    10    gender (a space)   102   2     spaces
                             86    10    age                104   17    country
121   28    SSN              149   45    quiz               194   20    answer
214   50    G_cCmdLineTokenA_Lowercase
total 264
```

> **Field-offset disagreement (latent; fork-merge artifact â€” drop in remake).** The server only
> `Pop`s name(10)/password(10)/email(50)/quiz(45)/answer(25) and reads **quiz at offset 76** and
> **answer at offset 121** (`LoginServer.cpp:983-988`) â€” i.e. where the client wrote gender/age and
> country, **not** where the client wrote quiz (149) / answer (194). Account creation therefore
> stores wrong quiz/answer text. Cosmetic (quiz/answer are unused for login) but a real wire
> disagreement; only name+password land where the server expects. Account file:
> `Accounts\AscII<firstchar>\<acc>.txt`.

### 6.6 MSGID_REQUEST_CREATENEWCHARACTER (0x0FC94204), clientâ†’login

`bSendCommand` `Game.cpp:1350-1404`, parsed by `LoginServer::ResponseCharacter`
(`LoginServer.cpp:399`). Payload = 77 bytes:

```
off  size  field                         off  size  field
0    4     MSGID                         70   1     underwear (m_cUnderCol)
4    2     wMsgType (0)                  71   1     STR (m_ccStr)
6    10    player(char) name             72   1     VIT
16   10    account name                  73   1     DEX
26   10    account password              74   1     INT
36   30    world server name (=="WS1")   75   1     MAG
66   1     gender (m_cGender)            76   1     CHR
67   1     skin (m_cSkinCol)
68   1     hairstyle (m_cHairStyle)
69   1     haircolor (m_cHairCol)        total 77
```

Server writes a new `Characters\AscII<c>\<name>.txt` with **starting HP/MP/SP derived from stats**
(core-logic â€” preserve the formulas):
`hp = vit*3 + 2 + str/2`, `mp = mag*2 + 2 + int/2`, `sp = 2 + str*2` (`LoginServer.cpp:531-543`,
written literally as `vit*3 + 1*2 + str/2` etc.), default skill string, default
`character-loc-x/y = -1`, DefenseRatio 14, and a randomized starter outfit (`LoginServer.cpp:644+`).
Replies `NEWCHARACTERCREATED` (name10 + charlist).

### 6.7 MSGID_REQUEST_ENTERGAME (0x0FC94205), clientâ†’login

`bSendCommand` `Game.cpp:1407-1446`, parsed by `LoginServer::RequestEnterGame`
(`LoginServer.cpp:1287`). `wMsgType = m_wEnterGameType` (1-based index of chosen char). **Sent with
cKey.** Payload = 200 bytes:

```
off  size  field
0    4     MSGID                       46   4     int level (m_iLevel)
4    2     wMsgType (char slot)        50   30    world server name (=="WS1")
6    10    player name                 80   120   G_cCmdLineTokenA (cd-key area)
16   10    map name (m_cMapName)
26   10    account name                total 200
36   10    account password
```

> **Server-side Pop width mismatch (latent, drop in remake).** `RequestEnterGame` Pops name(10),
> mapname(10), acc(10), pass(10), level(int 4), then `ws_name` as **10 bytes** and `cmd_line` as
> **120 bytes** (`LoginServer.cpp:1300-1306`). But the client wrote the world-server name as **30
> bytes** at offset 50 and the token at offset 80. So the server reads only the first 10 bytes of
> the 30-byte name (enough â€” it just compares `== "WS1"`) and then reads `cmd_line` starting at
> offset 60 instead of 80 (garbage). `cmd_line` is unused, so this is harmless but is a real
> client/server layout disagreement on this packet, distinct from the Â§6.5 one.

Server replies `DEF_ENTERGAMERESTYPE_CONFIRM` with the game endpoint (**38-byte body**,
`LoginServer.cpp:1336-1351`):

```
off  size  field                         source
6    16    game server address (ASCII)   m_cGameServerAddr (:1338)
22   2     game server port (WORD)        m_iLogServerPort  (reuses LOG port, :1342)
24   20    server display name            "WS2" (WORLDNAMELS2, :1346)
body = 38   (SendLoginMsg(..., cData, 38, h), :1351)
```

Client handler (`reference/original/Client/Game.cpp:14154-14170`): reads addr(16), port(2 WORD), name(20)
into `m_cGameServerName`, then `m_pGSock->bConnect(m_cLogServerAddr, m_iGameServerPort, â€¦)`.

> **Server-handoff collapse (deliberate, preserve framing only).** The client **ignores the
> server-sent game address+port** â€” it parses them into locals (`cGameServerAddr`,
> `iGameServerPort`) and discards them, reconnecting to `m_cLogServerAddr` (the same host it logged
> in to) on the locally-configured `m_iGameServerPort` (9900). The server also reuses the **log**
> port for the "game port" field (`*wp = m_iLogServerPort`, `:1342`). This collapses the original
> multi-server world model into single-host. The read still consumes the 38 bytes so framing stays
> aligned. The remake's separate `loginserver/` must emit the same 38-byte CONFIRM body even though
> the client honors only the locally-configured game port.

### 6.8 other login-socket requests

- `MSGID_REQUEST_DELETECHARACTER` (0x0FC94207): payload 66 bytes â€” name10 + account10 + password10 +
  worldname30 (`Game.cpp:1449-1470`; server `LoginServer::DeleteCharacter` `:709`). Deletes the
  char `.txt`, strips the `account-character = <name>` line; replies `CHARACTERDELETED` + charlist.
- `MSGID_REQUEST_CHANGEPASSWORD` (0x0FC94210): payload 46 bytes â€” account10 + password10 + newpass10
  + newpassconfirm10, **sent with cKey** (`Game.cpp:1241-1269`; server `:830`). Rewrites the
  `account-password =` line.
- `MSGID_GETMINIMUMLOADGATEWAY` (0x3B1890EA): shares the LOGIN packet body (same `bSendCommand`
  case, `:1328`).

`IsValidName` (`LoginServer.cpp:26-42`) rejects names containing any of
`, = space \n \t . \ / : * ? < > | " ` ; @ [ ] ^ _ '` â€” account/char/world names are a restricted
charset (verified char-by-char).

---

## 7. serverâ†”server protocol (gate / log / world server) â€” REPLACE-WITH-MODERN

In the original 2.24b the game server **once** federated with a Log server and a Gate server via
outbound `XSocket`s, but in this build those are **disabled/stubbed**:
- `bStockMsgToGateServer` / `SendStockMsgToGateServer` / `ServerStockMsgHandler` are entirely
  commented out and return `true` immediately (`reference/original/HGServer/Game.cpp:43649,43668,43697`).
- `bSendMsgToLS` (`Game.cpp:4198`) and the log-socket reconnect logic are commented; the only live
  log socket `_lsock` connects to `m_cGameServerAddr` on `m_iLogServerPort` (`Game.cpp:843-845`) and
  does nothing functional in MsgProcess (the `DEF_MSGFROM_LOGSERVER` arm routes only to the
  integrated `g_login` handlers).
- Player save is now **local file IO** (`g_login->LocalSavePlayerData`, `LoginServer.cpp:1355`), not
  an MSGID_REQUEST_SAVEPLAYERDATA round-trip to a DB server.

The **protocol constants still exist** for reference (the remake's three-process split will revive
some). Gate-server sub-message ids (`GSM_*`, one-byte tags inside a `MSGID_SERVERSTOCKMSG` envelope,
`reference/original/HGServer/NetMessages.h:477-502`):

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

World/DB/inter-server MSGIDs (mostly `// unused by client`, kept in both `NetMessages.h`):
`MSGID_REQUEST_REGISTERGAMESERVER` 0x0512A3F4, `MSGID_REGISTER_WORLDSERVER` 0x23AA210E,
`MSGID_REQUEST_PLAYERDATA` 0x0C152210, `MSGID_REQUEST_SAVEPLAYERDATA` 0x0DF3076F,
`MSGID_OCCUPYFLAGDATA` 0x167C0A30, `MSGID_PARTYOPERATION` 0x3C00123A, `MSGID_METEORSTRIKE`
0x3AE90001, `MSGID_COLLECTEDMANA` 0x3AE90000, etc. (`reference/original/HGServer/NetMessages.h:286-475`). The
party-operation envelope (`MSGID_PARTYOPERATION`) is now handled **in-process** via
`PartyOperation(cData)` with the leading 4-byte MSGID stripped (writes start at offset 0 with the
MSGID `dwp` commented out, e.g. `DeleteClient` `Game.cpp:2864-2879`).

**Modern mapping:** `loginserver/` is a real separate process. Re-introduce a clean serverâ†”server
channel; reuse the same `[u8 key][u16 size][u32 id][u16 type][body]` envelope so one `shared/net`
codec serves all links, carrying `GSM_*` ops as `type` discriminators under a dedicated `MSGID`.
Keep legacy values only where a 1999 client/tool might interoperate; for purely internal
serverâ†”server traffic the values can be re-assigned (no external oracle).

---

## 8. fork-addition channels (cut candidates â€” tag, do not decide)

Channels/sub-bodies that exist only to serve non-standard fork systems. The transport (Â§1â€“Â§2) and
the host channels (motion/common/notify) are core; these *payloads* are the fork content. Decision
to cut is the user's; the bytes are documented so a cut is clean.

| feature | wire surface | tag |
|---|---|---|
| **Enchanting system** (already cut by decisions.md) | COMMONTYPE ENCHANTITEM 0x0A73, UPGRADEENCHANT 0x0A74, DISENCHANTITEM 0x0A75; msg_shard/msg_fragment 0x0A71/0x0A72 + their notify 42-byte body | fork (cut) |
| **NPC health bars** (already cut) | COMMONTYPE REQ_GETNPCHP 0x1F12; notify DEF_SEND_NPCHP 0x1F13 (2 ints) | fork (cut) |
| **Repair-all** | COMMONTYPE REQ_REPAIRALL 0x0F10 / CONFIRM 0x0F13 / DELETE 0x0F12 | fork (candidate) |
| **Angels** (Snoopy) | DEF_REQUEST_ANGEL 0x0FC9421E (name20 + angel id int, 30 B); notify DEF_NOTIFY_ANGELIC_STATS 0x0BF2 (client-only) | fork (candidate) |
| **Heldenian additions** | REQUEST_HELDENIAN_SCROLL 0x3D001244, HELDENIAN_TP_LIST 0x0EA03206, HELDENIAN_TP 0x0EA03208; notify HELDENIANCOUNT 0x0BEC, HELDENIANVICTORY 0x0BEB (client-only), HELDENIANTELEPORT/HELDENIANEND | fork (candidate) |
| **Slate system** | COMMONTYPE REQ_CREATESLATE 0x0A61; notify SLATE_STATUS / SLATE_EXP / SLATE_MANA / SLATE_INVINCIBLE / SLATE_CREATESUCCESS / SLATE_CREATEFAIL | fork (candidate) |
| **Gizon item upgrade** (majestic/Gizon mod) | notify GIZONITEMUPGRADELEFT, GIZONITEMCANGE (41 B) | fork (candidate) |
| **Apocalypse extras** | notify APOCGATEOPEN/CLOSE, APOCFORCERECALLPLAYERS, APOCGATESTARTMSG/ENDMSG; GSM_BEGINAPOCALYPSE/ENDAPOCALYPSE | fork (candidate) |
| **Lottery** | notify DEF_NOTIFY_LOTERY_LOST 0x0BEE (client-only) | fork (candidate) |
| **Anti-downer IP auto-ban** | accept-path rule: >9 conns/IP appends `banned-ip` to BannedList.cfg (`Game.cpp:393-412`) | replace-with-modern (rate-limit, don't ban) |

Note `DEF_NOTIFY_REPAIRALL*` and the slate/Gizon notifies share the generic `SendNotifyMsg`
dispatcher, so cutting them is a matter of removing the `wMsgType` cases â€” no transport change.

---

## 9. constants quick-reference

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
| MSGID_COMMAND_MOTION | 0x0FA314D5 | NetMessages.h:34 |
| MSGID_RESPONSE_MOTION | 0x0FA314D6 | NetMessages.h:35 |
| MSGID_EVENT_MOTION / LOG / COMMON | 0x0FA314D7 / D8 / DB | NetMessages.h:36/37/39 |
| MSGID_COMMAND_COMMON | 0x0FA314DC | NetMessages.h:40 |
| MSGID_NOTIFY | 0x0FA314D0 | NetMessages.h:112 |
| MSGID_COMMAND_CHATMSG | 0x03203204 | NetMessages.h:323 |
| MSGID_REQUEST_LOGIN / RESPONSE_LOG / ENTERGAME | 0x0FC94201 / 03 / 05 | NetMessages.h:365/367/369 |
| DEF_MSGTYPE_CONFIRM / REJECT | 0x0F14 / 0x0F15 | NetMessages.h:4 |
| WORLDNAMELS / WORLDNAMELS2 | "WS1" / "WS2" | LoginServer.cpp:13 |

---

## quirks and bugs

(Feeds the `bugs-and-quirks.md` ledger; final preserve/fix lands in decisions.md per system.)

- **appr-color width mismatch in the char list.** Server emits 8 bytes (`u64 iApprColor`,
  `LoginServer.cpp:139,232`); client consumes 4 (`int m_iApprColor`, `CharInfo.h:26`,
  `Game.cpp:13800`/`:13909`). `cp` walks continuously with no per-record re-anchor â†’ every char
  after the first is mis-aligned by 4Ã—(prior count). Original tolerates it only because the trailing
  fields are usually zero. **Fix both ends to one width (8) and re-anchor per record.**
- **CREATENEWACCOUNT field-offset disagreement.** Server `Pop`s quiz at offset 76 and answer at 121
  (`LoginServer.cpp:983-988`), not where the client placed them (149/194). Wrong quiz/answer stored;
  cosmetic (unused for login). Fork-merge artifact â€” drop.
- **ENTERGAME server Pop width disagreement.** Server reads world-name as 10 bytes and `cmd_line`
  starting at offset 60 (`LoginServer.cpp:1305-1306`); client wrote a 30-byte name + token at 80.
  `cmd_line` unused â†’ harmless, but a real layout disagreement distinct from the account-create one.
- **Enter-game handoff ignores server-sent address/port.** Client discards the parsed addr/port and
  reconnects to `m_cLogServerAddr:m_iGameServerPort`; server reuses the **log** port for the game
  field (`LoginServer.cpp:1342`). Multi-server routing is dead; single-host. Remake's separate login
  server must still send the 38-byte body for framing.
- **27-byte vs 57-byte MSGID_COMMAND_COMMON.** Client sends a 27-byte (no-string) form for some
  common-types; server always reads 57 (`Game.cpp:11966-11996`), over-reading pString(30)+iV4(4)
  into the zeroed `m_pMsgBuffer`. Works only because that scratch is zero-init and the handlers
  ignore the over-read fields. Size each common-type explicitly in the remake.
- **`CMisc::bEncode`/`bDecode` are dead no-ops.** Both `return true;` before any XOR
  (`HGServer/Misc.cpp:237,253`; client `Misc.cpp:217,227`). The "two-layer encryption" is really one
  layer (the XSocket XOR). Drop the dead layer.
- **Server XSocket scalar `delete` on array buffers.** `HGServer/XSocket.cpp:49-53,61-62` uses
  `delete` where the buffers were `new[]`; client uses correct `delete[]`. UB; disappears with
  `std::vector`.
- **Anti-downer auto-ban from the accept path.** >9 concurrent connections from one IP appends
  `banned-ip` and bans it (`Game.cpp:393-412`). A LAN-cafe/NAT of legit players self-bans.
  Rate-limit, don't permanently ban (replace-with-modern).
- **Object-id banding is the only event discriminator.** Player/NPC/short-form decided purely from
  id ranges (`<10000`, `<30000`, `>=30000`; `Game.cpp:40335`, `:13611`). Wrong band silently
  mis-parses the frame. Preserve as a protocol invariant; document the bands.
- **`*wp - 3` underflow is caught.** A frame with `wMsgSize < 3` makes the body length huge but the
  next `> m_dwBufferSize` check resets the reader (`XSocket.cpp:243`) â€” no overflow. Still add an
  explicit `size < 6` reject in the remake.
- **`cKey` range is 1..255, never 0.** `rand()%255 + 1` excludes 0 (good â€” 0 means plaintext) but
  yields only 255 distinct keys. Keep identical for compat.
- **MSGID_REQUEST_CITYHALLTELEPORT (0x0EA03202) == client MSGID_REQUEST_TELEPORT_LIST (0x0EA03202).**
  Same value, different intent: server treats it as cityhall TP (`Game.cpp:11662`,
  `HGServer/NetMessages.h:381`), client sends it as a teleport-list request (`Game.cpp:1169`,
  `Client/NetMessages.h:328`). Reconcile in the remake.

---

## verification log

**Method:** every byte-layout table and wire format in the prior doc re-checked field-by-field
against `reference/original/` source; 30+ additional factual claims (constants, formulas, file:line citations,
dispatch arms, control flow) spot-checked. Each item below records what was checked and the outcome.

**Verified correct (no change needed):**
- 3-byte frame header + 2-state reader (`XSocket.cpp:22,205,233-248,417-447`). âœ“
- XOR cipher encrypt/decrypt pair and per-byte formula (`XSocket.cpp:433-438,544-549`). âœ“
- `cKey = (char)(rand()%255)+1` at `Game.cpp:1128` (client) / `:2996` (server). âœ“
- DEF_INDEX4_MSGID=0, DEF_INDEX2_MSGTYPE=4 (`Game.h:73-74`). âœ“
- Buffer/option constants: `bInitBufferSize` +8 over-alloc (`:57`), SO_RCVBUF/SNDBUF=40960
  (`:146-148`), backlog=5 (`:469`), block limits 300, DEF_MSGBUFFERSIZE/QUENESIZE/MAXCLIENTS. âœ“
- `bEncode`/`bDecode` no-ops (`Misc.cpp:237,253`). âœ“
- Topology/listen setup (`Wmain.cpp:557,560`), default ports (`GlobalDef.h:24-26`). âœ“
- LOGIN(56) / CREATENEWACCOUNT(264) / CREATENEWCHARACTER(77) / ENTERGAME(200) client layouts and
  sizes (`Game.cpp:1272-1446`). âœ“
- ENTERGAME CONFIRM 38-byte body and port-reuse quirk (`LoginServer.cpp:1336-1351`); client
  handoff-ignore (`Game.cpp:14154-14170`). âœ“
- char-list block field order/sizes (`LoginServer.cpp:223-233`; client `Game.cpp:13810-13909`). âœ“
- appr-color width bug: `u64` Push (8) vs `int` Pop (4) confirmed via Push/Pop `sizeof(T)` templates
  (`Game.h:191-203`, `LoginServer.h`). âœ“
- Starter-stat formulas hp/mp/sp (`LoginServer.cpp:531-543`). âœ“
- IsValidName reject charset (`LoginServer.cpp:26-42`). âœ“
- MOTION client send + server `ClientMotionHandler` parse, sizes 21/23 (`Game.cpp:1848-1896`,
  `HGServer/Game.cpp:1059-1115`). âœ“
- MOVE_CONFIRM / MOVE_REJECT writer (`HGServer/Game.cpp:1374-1507`), reject sent as 42. âœ“
- COMMON generic 27/57 layout, server reads 57 (`HGServer/Game.cpp:11952-11996`). âœ“
- COMMON special sub-bodies BUILDITEM/CREATEPORTION/CRAFTITEM/CREATESLATE sizes (`Game.cpp:1631-
  1699`). âœ“
- CHAT layout + server validation `>83+30`, name@10, text@21 (`Game.cpp:1584-1612`,
  `HGServer/Game.cpp:9056-9088`). âœ“
- EVENT player full form (43) + NPC (27), id banding, ranges Â±12/Â±10 outer / Â±11/Â±9 inner
  (`HGServer/Game.cpp:2980-3208`). âœ“
- status relationship `0x0FFFFFFF` mask + `<<28` in all three composers
  (`HGServer/Game.cpp:1500-1504,2510-2514,3190-3193`). âœ“
- init map-data 25Ã—19 window + per-tile player(27)/npc(16)/item(7)/dynobj(4) encodings
  (`HGServer/Game.cpp:2382-2679`). âœ“
- INITPLAYER/INITDATA client body 58 (37+21) (`Game.cpp:1510-1542`). âœ“
- notify framing + msg_shard(42)/CURLIFESPAN(14)/HELDENIANCOUNT(14)/PARTY sub-op sizes
  (`HGServer/Game.cpp:14268-14512`). âœ“
- server-omitted notify ids 0x0BEB/0x0BEE/0x0BF2 present in client `NetMessages.h:293,298,304`,
  absent server-side; "missing messages" comment (`HGServer/NetMessages.h:1-2`). âœ“
- all three dispatch tables, line-by-line: client senders (`Game.cpp:1118+`), server client-handlers
  (`HGServer/Game.cpp:11517+`), client game-responses (`Game.cpp:3049+`). âœ“
- MSGID/GSM hex constants spot-checked against both `NetMessages.h` copies. âœ“
- CITYHALLTELEPORT/TELEPORT_LIST value collision (`HGServer/NetMessages.h:381`,
  `Client/NetMessages.h:328`). âœ“

**Errors found and fixed in this refinement:**
1. **Â§4.9 `DEF_NOTIFY_HP` body wrong.** Prior doc: "int HP." Actual: `DEF_NOTIFY_HP` (0x0B07) sends
   **HP(4) + HungerStatus(4) = 14 bytes** (`HGServer/Game.cpp:15600-15609`). MP/SP are single
   DWORD/10 bytes. Corrected in the Â§4 notify table.
2. **Â§3.4 char-list reader citation wrong.** Prior doc cited `Game.cpp:13731-13804` "for CONFIRM
   path"; that range is the **CHARACTERDELETED** case (`case DEF_LOGRESMSGTYPE_CHARACTERDELETED` at
   `:13718`). The actual CONFIRM case is `:13810-13909`. Corrected (now Â§6.4) with both line ranges.
3. **Â§3.4 self-contradictory prose.** Prior text said the block "is re-anchoredâ€¦ it is not
   re-anchored." Rewritten to state plainly: `cp` walks continuously, no re-anchor â€” which is *why*
   the appr-color width bug propagates.
4. **MOVE_REJECT / EVENT-full trailing pad clarified.** Prior tables ended the player record at the
   last named field; the `iSendMsg` sizes (42 and 43) include one trailing zero pad byte beyond the
   written content. Noted explicitly (Â§3.2, Â§3.5).
5. **INITPLAYER payload content vs size clarified.** 37+21=58 is the `iSendMsg` arg; the written
   fields fill 6..56 (51 body bytes), offset 57 is pad. Noted (Â§3.8).
6. **ENTERGAME server-side Pop width disagreement newly documented.** The server reads world-name as
   10 bytes and `cmd_line` from offset 60 (`LoginServer.cpp:1300-1306`) â€” a distinct latent mismatch
   the prior doc did not flag (it only covered the account-create one). Added to Â§6.7 and quirks.
7. **CHECKCONNECTION sends with cKey.** Prior Â§4.10 listed it without flagging the key; it passes
   `cKey` (`Game.cpp:1506`). Reflected in the Â§5.1 key column.

**Gaps closed (were open questions, now answered):**
- **`iComposeMoveMapData` per-direction edge-strip dimensions.** Fully tabulated from the static
  `_tmp_iMoveLocX/Y[9][46]` tables (`HGServer/Game.cpp:27-139`): cardinal moves ship a single 20- or
  26-tile line, diagonals ship a 45-tile L (full edge row + full edge column). Table in Â§3.7.
- **Dead-owner (0x02) NPC sub-record field widths.** Byte-diffed: the 0x02 NPC record
  (`HGServer/Game.cpp:2624-2659`) is **byte-identical** to the 0x01 NPC record (id+10000(2),
  type(2), dir(1), appr2(2), status(4), name(5) = 16). Confirmed in Â§3.7.
- **Notify sub-body byte layouts (partial).** ~25 high-traffic `DEF_NOTIFY_*` bodies now byte-verified
  and tabulated (Â§4), up from "a representative dozen." Includes the HP correction above.
- **`cKey` double-application audit (partial).** Confirmed `pGetRcvDataPointer` decrypts once in
  place and the queued `cKey` only feeds the dead `bDecode`; the notify/event writers each call
  `iSendMsg(..., cKey)` exactly once on freshly-built plaintext buffers. No double-apply found in the
  audited paths (still not an exhaustive sweep of every `iSendMsg`).

**Not verified (carried forward / out of scope):**
- The remaining ~145 `DEF_NOTIFY_*` sub-bodies past the ~25 tabulated.
- The full `cData_Srt`/`cData_Srt_Av` short-form per-action byte layouts (sizes confirmed from the
  `iSendMsg` args; field-by-field not re-walked).
- Gate/log/world server *body* formats â€” stubbed in 2.24b; values catalogued, bodies not
  reconstructable from this tree.
- Anything requiring the prebuilt `Files/HGserver.exe` (build flags, wire-compat of the shipped
  binary vs rebuilt source) â€” PE inspection out of scope per the task directive.

## open questions

- **Complete per-notify byte table (~145 remaining `DEF_NOTIFY_*`).** Â§4 now covers framing +
  ~25 sub-bodies; a full pass over the 1500-line `SendNotifyMsg` (`HGServer/Game.cpp:14268`) and the
  ~50 client `NotifyMsg_*` parsers is still needed before the remake serializes every notify. The
  per-case `sV1..sV9 + pString + pString2` width mapping is the bulk of the remaining work.
- **`cData_Srt` short-form field layouts.** Sizes (13/11/15/9 per action) are confirmed; the exact
  per-field byte order inside each short form was not re-walked field-by-field.
- **Whether any `cKey != 0` path double-applies the cipher.** Audited the common notify/event writers
  (single `iSendMsg(..., cKey)` each); not an exhaustive sweep of every server `iSendMsg` call.
- **Gate/log/world-server live wire bodies.** All stubbed in 2.24b. `MSGID_PARTYOPERATION`,
  `MSGID_REQUEST_PLAYERDATA`, the `GSM_*` envelopes etc. are only partially reconstructable from
  commented-out code + the in-process `PartyOperation` callers. A faithful three-process remake will
  need either the original *separate* LoginServer/GateServer binaries (not in this tree) or
  fresh internal formats.
- **`m_wEnterGameType` / char-slot authority.** Client uses `m_pCharList[m_wEnterGameType - 1]` for
  delete (`Game.cpp:1458`) and sends `wMsgType = m_wEnterGameType`; `RequestEnterGame` re-derives the
  character from the account file rather than the slot index (`LoginServer.cpp:1320-1334`). Whether
  the slot index is ever authoritative on the wire remains unclear (it appears advisory only).
- **`MSGID_PLAYERITEMLISTCONTENTS` mastery-array widths.** `DEF_MAXMAGICTYPE` / `DEF_MAXSKILLTYPE`
  byte counts are referenced but the numeric values were not pinned here (belongs to the
  items/persistence analysis).
