# client-core â€” application skeleton, game modes, timing, input, audio

Verified/refined analysis of the original client's application core. Sources (byte-frozen
`reference/original/` tree, all citations are `relative/path:line`):

- `reference/original/Client/Wmain.cpp` (371 lines) â€” `WinMain`, window proc, message pump, blend-table build.
- `reference/original/Client/Game.cpp` (~44.5k lines, class `CGame`) â€” modes, per-mode update funcs, timing,
  input, audio, settings.
- `reference/original/Client/MapData.cpp` â€” `CMapData::iObjectFrameCounter` (the frame/animation/footstep clock).
- `reference/original/Client/YWSound.cpp`, `SoundBuffer.cpp` (+ `.h`) â€” the DirectSound stack.
- `reference/original/Client/DXC_dinput.cpp` â€” DirectInput mouse.
- `reference/original/Client/GlobalDef.h`, `Game.h`, `SoundBuffer.h` â€” constants.

**Provenance (per `reference/analysis/readme.md` and `design/decisions.md`):** this is the community
"3.51 / 3.82" client by Diuuude & Snoopy81 based on Cleroth's work (GlobalDef.h:1-10), **not**
vanilla 1999 Siementech source. Everything below is from this tree; fork-specific extras are tagged
and segregated into the later sections per the scope directive.

**Scope tagging legend** (`design/decisions.md` Â§scope):
- `core-logic` â€” 1999-standard logic; bug-for-bug fidelity applies.
- `fork-addition (cut candidate)` â€” non-standard fork extras; tagged, not decided.
- `replace-with-modern` â€” rebuilt from scratch; preserve the *logic*, not byte formats.

This doc leads with the **core game loop / state / input / timing logic** (Â§1â€“Â§7). Audio (Â§8) is
core-logic behavior on top of a replace-with-modern device layer. Fork-additions and
replace-with-modern infrastructure (anti-cheat, screenshots, registry persistence, dead channels)
are isolated in Â§9â€“Â§12.

---

## 1. the game-mode state machine  `[core-logic]`

`m_cGameMode` (a `char`) + `ChangeGameMode(cMode)` (Game.cpp:14283-14296) are the whole driver:

```c
void CGame::ChangeGameMode(char cMode) {
    m_cGameMode = cMode; m_cGameModeCount = 0; m_dwTime = G_dwGlobalTime;
#ifndef DEF_SELECTSERVER                          // active in this build (define is off)
    if (cMode == DEF_GAMEMODE_ONSELECTSERVER) {   // server select is auto-skipped:
        strcpy(m_cWorldServerName, NAME_WORLDNAME1);   // "WS1"
        m_cGameMode = DEF_GAMEMODE_ONLOGIN;
    }
#endif
}
```

Three pieces of state are the entire mechanism:
- `m_cGameMode` â€” current mode (constants Game.h:107-129, verified).
- `m_cGameModeCount` â€” frames spent in the mode; `0` triggers one-time entry init inside every
  `UpdateScreen_On*`; then incremented and clamped (20 in game, 100/120 elsewhere â€” e.g.
  ONCONNECTING clamps at 100, Game.cpp:23328) and doubles as the fade-in timer (`DrawShadowBox` over
  the screen for the first 2/6 frames â€” Game.cpp:30879-30880).
- `m_dwTime` â€” set on mode change **and on every received packet** (Game.cpp:1009, 13682), i.e.
  "time of last progress"; all connect timeouts measure against it.

`UpdateScreen()` (Game.cpp:848-957) stamps `G_dwGlobalTime = timeGetTime()` once per call and
dispatches on `m_cGameMode` via a `switch` (Game.cpp:850-932). The `DEF_USING_WIN_IME` tail
(GetAsyncKeyState edge detection, Game.cpp:934-956) is compiled out in this build.

### 1.1 mode table (Game.h:107-129, verified value-for-value)

| # | constant | update function (Game.cpp) | notes |
|---|---|---|---|
| âˆ’2 | `DEF_GAMEMODE_NULL` | none â€” `UpdateScreen` falls through | used right before `WM_DESTROY` |
| âˆ’1 | `ONQUIT` | `UpdateScreen_OnQuit` :25524 | credits/quit screen; auto-destroys window at `m_cGameModeCount==100`; ESC/Enter/click quit immediately |
| 0 | `ONMAINMENU` | `UpdateScreen_OnMainMenu` :3200 | 3 buttons: login / new account / quit |
| 1 | `ONCONNECTING` | `UpdateScreen_OnConnecting` :23314 | spins while `XSocket` connects; ESC honored only after 1000 ms (Game.cpp:23332) |
| 2 | `ONLOADING` | `UpdateScreen_OnLoading` :3390 | asset loading state machine (Â§3.3); initial mode |
| 3 | `ONWAITINGINITDATA` | `UpdateScreen_OnWaitInitData` :23412 | between INITPLAYER confirm and INITDATA; ESC after 7000 ms |
| 4 | `ONMAINGAME` | `UpdateScreen_OnGame` :30448 | the game (Â§2) |
| 5 | `ONCONNECTIONLOST` | `UpdateScreen_OnConnectionLost` :23458 | stops BGM/rain; after 5000 ms â†’ main menu (or ONQUIT when launched with cmdline token) |
| 6 | `ONMSG` | `UpdateScreen_OnMsg` :14242 | shows `m_cMsg` text 1500 ms then main menu |
| 7 | `ONCREATENEWACCOUNT` | `UpdateScreen_OnCreateNewAccount` :24229 | `DEF_MAKE_ACCOUNT` only |
| 8 | `ONLOGIN` | `UpdateScreen_OnLogin` :24648 | account/password entry |
| 9 | `ONQUERYFORCELOGIN` | `UpdateScreen_OnQueryForceLogin` :25591 | "Character on Use" â†’ force-disconnect or back |
| 10 | `ONSELECTCHARACTER` | `UpdateScreen_OnSelectCharacter` :19963 | 4 slots; enter-game/new/delete/password/back |
| 11 | `ONCREATENEWCHARACTER` | `UpdateScreen_OnCreateNewCharacter` :23601 | stat allocation, gender/skin/hair |
| 12 | `ONWAITINGRESPONSE` | `UpdateScreen_OnWaitingResponse` :25882 | generic waiting screen after a request was sent |
| 13 | `ONQUERYDELETECHARACTER` | `UpdateScreen_OnQueryDeleteCharacter` :25970 | confirm delete; `m_wEnterGameType` holds the slot number (1-4) |
| 14 | `ONLOGRESMSG` | `UpdateScreen_OnLogResMsg` :27882 | login-result message screen; `m_cMsg` holds a 2-char message code |
| 15 | `ONCHANGEPASSWORD` | `UpdateScreen_OnChangePassword` :28743 | password change form |
| 17 | `ONVERSIONNOTMATCH` | `UpdateScreen_OnVersionNotMatch` :29360 | dispatch wired (Game.cpp:861-863) but **unreachable** â€” no `ChangeGameMode(17)` exists in this build |
| 18 | `ONINTRODUCTION` | none | **dead** â€” constant defined, never used |
| 19 | `ONAGREEMENT` | `UpdateScreen_OnAgreement` :24118 | **dead** â€” dispatch commented (Game.cpp:852-854); the only two transitions commented (Game.cpp:3293, 3323) |
| 20 | `ONSELECTSERVER` | `UpdateScreen_OnSelectServer` :24813 | bypassed by `ChangeGameMode` (above); code remains (2 world buttons) |
| 21 | `ONINPUTKEYCODE` | none | **dead**; only the log-response handler for keycode results exists (Game.cpp:14200-14210) |

There is no mode 16 (gap in the enum is real). Modes 17/18/19/21 confirmed unreachable: a grep for
`ChangeGameMode(DEF_GAMEMODE_ONVERSIONNOTMATCH|...ONINPUTKEYCODE|...ONINTRODUCTION|...ONAGREEMENT)`
across `reference/original/Client` returns only the two commented `//ChangeGameMode(DEF_GAMEMODE_ONAGREEMENT)`
lines (Game.cpp:3293, 3323).

`m_cMsg[0]` doubles as a sub-mode selector inside `ONCONNECTING` (which background to draw:
`'0'`=new-account, `'1'`=login, `'2'`=new-char, `'3'`/`'4'`=select-char, `'5'`=blank â€”
Game.cpp:23365-23392); on `ONLOGRESMSG` the 2-character code (`"11"`, `"33"`, `"3J"`, ...) selects
the localized message text (the `LogResponseHandler` writes these codes, e.g. Game.cpp:14140-14230).

### 1.2 connection flow (happy path)  `[core-logic; wire layouts â†’ networking-protocol.md]`

```
ONMAINMENU â†’ [click Login] â†’ ONSELECTSERVER (auto-skipped) â†’ ONLOGIN
  â†’ enter name/password â†’ new XSocket(m_hWnd, 300); bConnect(addr, port, WM_USER_LOGSOCKETEVENT);
     bInitBufferSize(30000); m_dwConnectMode = MSGID_REQUEST_LOGIN â†’ ONCONNECTING   (Game.cpp:24721-24729)
  â†’ FD_CONNECT â‡’ ConnectionEstablishHandler(DEF_SERVERTYPE_LOG) â‡’ sends the request selected by
     m_dwConnectMode, after first switching to ONWAITINGRESPONSE                     (Game.cpp:3146-3181)
  â†’ LOGRESMSGTYPE_CONFIRM â‡’ parse character list â‡’ ONSELECTCHARACTER                (Game.cpp:13810-13935)
  â†’ pick char â‡’ reconnect login socket with m_dwConnectMode=MSGID_REQUEST_ENTERGAME,
     m_wEnterGameType=DEF_ENTERGAMEMSGTYPE_NEW                                       (Game.cpp:20040-20051)
  â†’ ENTERGAMERESTYPE_CONFIRM â‡’ server sends game-server addr+port+name, but the client connects to
     m_cLogServerAddr : m_iGameServerPort (cfg values) instead â€” received addr/port ignored
     (Game.cpp:14154-14171, see Â§11.1 quirk)  â‡’ game socket created (WM_USER_GAMESOCKETEVENT)
  â†’ FD_CONNECT â‡’ ConnectionEstablishHandler(DEF_SERVERTYPE_GAME) â‡’ MSGID_REQUEST_INITPLAYER,
     ONWAITINGRESPONSE â†’ confirm â‡’ MSGID_REQUEST_INITDATA, ONWAITINGINITDATA         (Game.cpp:3183-3197)
  â†’ MSGID_RESPONSE_INITDATA â‡’ InitDataResponseHandler: resets per-session state, parses player
     object id/appearance/status/map name, opens "mapdata\<map>.amd", places player at
     (pivotX+19, pivotY+17), view at ((pivotX+7)*32-16, (pivotY+8)*32-16), starts weather,
     ChangeGameMode(ONMAINGAME)                                                      (Game.cpp:40062-40295)
```

Rules confirmed on the way:
- Every login-server exchange is **one-shot**: `LogResponseHandler` unconditionally
  `delete m_pLSock; m_pLSock = 0;` after handling any response (Game.cpp:14233-14234).
- All connect sites append `+ (rand() % 1)` to the login port â€” `rand()%1` is always 0; a vestige of
  a multi-port login cluster (Game.cpp:20041, 24722, 24786, 25668...).
- Socket events arrive as window messages: `XSocket` uses `WSAAsyncSelect(sock, hwnd, uiMsg,
  FD_CONNECT|FD_READ|FD_WRITE|FD_CLOSE)` (XSocket.cpp:181); `WM_USER_GAMESOCKETEVENT = WM_USER+2000`,
  `WM_USER_LOGSOCKETEVENT = WM_USER+2001` (Game.h:104-105) â†’ `OnGameSocketEvent` /
  `OnLogSocketEvent` (Game.cpp:993-1033, 13667-13702) which translate `DEF_XSOCKEVENT_*`
  (XSocket.h:31-46) into mode changes:
  - `READCOMPLETE` â†’ `GameRecvMsgHandler(size, pGetRcvDataPointer())` (a **23-case** `MSGID_*` switch,
    Game.cpp:3049-3143) and `m_dwTime = G_dwGlobalTime`;
  - `SOCKETCLOSED`/`SOCKETERROR` â†’ `ONCONNECTIONLOST` (Game.cpp:1012-1022);
  - `CRITICALERROR` â†’ silent socket teardown (Game.cpp:1024-1031); the in-game send path routes a
    game-socket critical error to a direct `WM_DESTROY` (Game.cpp:1907-1915).
- `ConnectionEstablishHandler` (Game.cpp:3146-3181) first sets `ONWAITINGRESPONSE`, then dispatches:
  for `DEF_SERVERTYPE_GAME` it sends `MSGID_REQUEST_INITPLAYER`; for `DEF_SERVERTYPE_LOG` it sends the
  request matching `m_dwConnectMode` (LOGIN / CREATENEWACCOUNT / CREATENEWCHARACTER / ENTERGAME /
  DELETECHARACTER / CHANGEPASSWORD / INPUTKEYCODE).

**Modern mapping** (`replace-with-modern` transport, `core-logic` sequencing): modes map 1:1 onto a
`GameScreen` interface (enter/update/draw/exit) driven by a screen-stack or small enum FSM; dead
modes 17/18/19/21 are dropped; one-shot login connections are preserved at the wire level (byte
compatibility per decisions.md Â§fidelity) but expressed as request/response futures in `shared/net`.

---

## 2. in-game frame loop, timing and FPS regulation  `[core-logic â€” bug-for-bug]`

### 2.1 `UpdateScreen_OnGame` (Game.cpp:30448-30945) â€” control flow per call

1. First frame in mode: clear backbuffer, reset `m_dwFPStime/m_dwCheckConnTime/m_dwCheckSprTime/
   m_dwCheckChatTime`, `m_sFrameCount = 0`, `StartBGM()` (Game.cpp:30460-30466).
2. Poll mouse (`m_DInput.UpdateMouseState`), stamp `m_dwCurTime = timeGetTime()` (Game.cpp:30473).
3. Enter handling: chat input start/finish, guild-name and drop-amount input dialogs
   (Game.cpp:30475-30677). Sending chat is rate-limited to one message per **700 ms**
   (`if ((m_dwCurTime - dwPrevChatTime) < 700) {}`, Game.cpp:30668); the send also runs the curse
   filter (`m_curse.ConvertString`) and an IME-validity check for `!`/`~`-prefixed messages
   (Game.cpp:30671-30676).
4. Camera shake: while `m_iCameraShakingDegree > 0` **and** `iUpdateRet != 0` (rendered frames only),
   the view point gets `+= degree âˆ’ (rand()%degree)*2` on both axes, and the degree decrements once
   per rendered frame (Game.cpp:30682-30687). **Precedence note:** the source is
   `m_iCameraShakingDegree - (rand() % m_iCameraShakingDegree*2)`; `%` and `*` are equal precedence,
   left-associative, so it evaluates as `degree - (rand()%degree)*2` (range `[-degree+2, +degree]`),
   **not** `degree - rand()%(degree*2)`.
5. World rendering â€” all gated by `if (iUpdateRet != 0)`: `DrawBackground`, `DrawEffectLights`,
   `DrawObjects`, `DrawEffects`, `DrawWhetherEffects`, `DrawChatMsgs`, dialog boxes, event list,
   dragged item + tooltip, top message, FPS overlay, then `iFlip()` (`RestoreSprites()` on
   `DDERR_SURFACELOST`) (Game.cpp:30696-30907). Hard-coded map-effect overlays for map indices
   25/26/27 (druncncity bubbles, infernia fires) and the apocalypse gate run *outside* the
   `iUpdateRet` gate (Game.cpp:30711-30727, 30810-30814).
6. Logout/restart countdowns (Â§2.4).
7. **The frame gate:** `iUpdateRet = m_pMapData->iObjectFrameCounter(m_cPlayerName, m_sViewPointX,
   m_sViewPointY)` (Â§2.2, Game.cpp:30910), then `bEffectFrameCounter()` (effect animation; if it
   advanced anything while `iUpdateRet == 0`, the ret is forced to âˆ’1 â€” Game.cpp:30912).
8. `iUpdateRet == 2` (own action animation completed) â†’ `m_bCommandAvailable = true;
   m_dwCommandTime = 0;` (Game.cpp:30913-30916).
9. `CommandProcessor(...)` â€” input â†’ commands (Â§3.3). Mouse tile index passed as
   `((sDivX+sPivotX)*32 + sModX + msX âˆ’ 17)/32 + 1` per axis (Game.cpp:30917).
10. View point restore + `CalcViewPoint()` easing (Â§2.3); observer-mode camera repeats the easing
    every 25 ms (Game.cpp:30924-30929); `m_iDrawFlag` ping-pongs 0â†”25 once per player frame
    (crusade flag animation, Game.cpp:30931-30943).

### 2.2 frame gating â€” `CMapData::iObjectFrameCounter` (MapData.cpp:1621-3649)

Return value contract (consumed in Â§2.1):

| ret | meaning |
|---|---|
| 0 | nothing animated â†’ **frame is skipped entirely** (no draw, no flip) |
| âˆ’1 | some visible object/effect advanced a frame â†’ redraw |
| 1 | the local player advanced an animation frame |
| 2 | the local player's current action finished â†’ command pipeline unlocked |

Timing rules inside (verified):
- Forced redraw floor: a function-static `S_dwUpdateTime`; `bAutoUpdate = (now âˆ’ S_dwUpdateTime) > 40`
  (MapData.cpp:1647) forces ret âˆ’1 even if nothing moved (MapData.cpp:3642-3646) â†’ **min ~25 Hz redraw**.
- Dynamic objects (firewalls, poison clouds, fish...) tick on a separate 100 ms clock
  (`dynObjsNeedUpdate = (now âˆ’ m_dwDOframeTime) > 100`, MapData.cpp:1646).
- Corpse fade frames tick every 150 ms (MapData.cpp:1788).
- Per-object animation period = `m_stFrame[ownerType][action].m_sFrameTime + iDelay` where (verified
  MapData.cpp:1804-1823): `iDelay = (status & 0x000F) * 12` for ATTACK/ATTACKMOVE (encumbrance
  nibble), `âˆ’17` for MAGIC at skill mastery 100 (`m_cSkillMastery[4] == 100`), `+frameTime>>2` when
  frozen (`status & 0x40`), `âˆ’runFrameTime/2.3` when hasted (`status & 0x40000`).
- Player types 1â€“6 advance their frame only every **second** elapsed period except in STOP
  (`m_bSpriteOmit` toggle, MapData.cpp:1827-1836) â€” effective player animation period is 2Ã— the table
  value for non-idle actions.
- Frame tables (`CMapData` ctor, MapData.cpp:19-44 for players; values are `m_sMaxFrame` =
  last-frame-index, so frame *count* = max+1): players (types 1-6):
  STOP 15 frames @32 ms; MOVE 8 @`38/1.1`â†’34 ms; RUN 8 @`21/1.1`â†’19 ms; ATTACK 8 @`41/1.1`â†’37 ms;
  ATTACKMOVE 13 @38 ms; MAGIC 16 @40 ms; GETITEM 4 @50 ms; DAMAGE 8 @32 ms; DAMAGEMOVE 4 @24 ms;
  DYING 13 @40 ms. (The `/1.1` divisions truncate into a `short`.) Monster types 10+ each have their
  own table entries (MapData.cpp:46 onward; e.g. type 10 STOP @240 ms, MapData.cpp:48).
- When the local player's frame advances, the overshoot beyond the nominal period is stored in
  `m_dwFrameAdjustTime` (MapData.cpp:1845-1847) and **added to the effect clock**
  (`bEffectFrameCounter`, Game.cpp:14617-14618) so effects keep pace when rendering stutters.
- The same loop is the **footstep/monster-sound scheduler**: e.g. players moving play `'C'` 8 at
  frames 1 and 5 (only on the `bSpriteOmit` tick), each monster type plays its move sound at frame 1,
  attack sounds per type. Pan is positional: `lPan = âˆ’(sCenterX âˆ’ dX) * 800` and distance
  `sDist = (|cxâˆ’dX| + |cyâˆ’dY|)/2`, with view-center `sCenterX = sVal/32 + 12`, `sCenterY = sVal/32 +
  10` (MapData.cpp:1640-1642, 1651-1652, 1944-2019, 3631-3634).

`bEffectFrameCounter` (Game.cpp:14610+) iterates `m_pEffectList[300]`; each `CEffect` has its own
`m_dwFrameTime` period and advances when `m_dwCurTime + m_dwFrameAdjustTime` passes it.

### 2.3 camera easing â€” `CalcViewPoint` (Game.cpp:960-991)

Per rendered frame and axis: let `d = viewPoint âˆ’ viewDst`, `v = m_sViewDX` (persistent velocity).
If `|d| < |v|` snap to destination and zero `v`; else `v` steps Â±1 toward the destination
(`d>0 â†’ v--`, `d<0 â†’ v++`, `d==0 â†’ v=0`), clamped to Â±2 once `|d| < 40`, then `viewPoint += v`
(verified Game.cpp:962-990). The destination `m_sViewDst*` follows the player tile
(`(x+7)*32âˆ’16` / `(y+8)*32âˆ’16` anchors set in `InitDataResponseHandler`/motion handlers).

### 2.4 in-game countdowns

- **Logout:** `m_cLogOutCount` (âˆ’1 idle). Set to 11 (release) / 1 (debug) by `WM_CLOSE` while
  in-game unless `m_bForceDisconn` (Wmain.cpp:63-73); set to 1 via Shift+ESC in observer mode; set
  to 10/11 by the sys-menu logout button. Decrements once per second
  (`m_dwLogOutCountTime`, Game.cpp:30836-30842); at 0: delete socket, stop rain loop (E38) + BGM, go
  to `ONQUIT` (cmdline-token launch â€” `strlen(G_cCmdLineTokenA) != 0`) or `ONMAINMENU`
  (Game.cpp:30844-30859). ESC cancels (`m_cLogOutCount = âˆ’1`) unless the server forced the
  disconnect (Game.cpp:25391-25396).
- **Restart (after death):** `m_cRestartCount` 5â†’0 once per second, then sends
  `MSGID_REQUEST_RESTART` (Game.cpp:30862-30874).
- **Server force-disconnect:** `NotifyMsg_ForceDisconn` sets `m_bForceDisconn = true` and a 5 s
  countdown if the window is active, otherwise disconnects instantly (Game.cpp:38300-38321).

### 2.5 FPS counter (display only â€” fictional)

`m_sFrameCount += 256` per **rendered** frame, `+= 1` per skipped iteration; once per second
`m_sFPS = m_sFrameCount >> 7` (so rendered frames count double and 128 skipped iterations count as 1
"fps"), then `if (m_sFPS < 10) m_sFPS += 6` (Game.cpp:30891-30899). Toggled by a local chat command
setting `m_bShowFPS`. The number shown is ~2Ã— the real rendered rate with a +6 floor â€” not a real
measurement.

### event loop and frame pacing (Wmain.cpp:246-258)

```c
while (true) {
    if (PeekMessage(&msg, 0, 0, 0, PM_NOREMOVE)) {
        if (!GetMessage(&msg, 0, 0, 0)) return;
        TranslateMessage(&msg); DispatchMessage(&msg);
    }
    else if (G_pGame->m_bIsProgramActive) G_pGame->UpdateScreen();
    else if (G_pGame->m_cGameMode == DEF_GAMEMODE_ONLOADING) G_pGame->UpdateScreen_OnLoading(false);
    else WaitMessage();
}
```

- Messages always drain first; rendering happens only on idle ticks.
- **Active:** `UpdateScreen()` runs as fast as possible â€” no sleep. Pacing comes only from
  (a) `DXC_ddraw::iFlip()` (DirectDraw `Flip`, blocks on vblank in exclusive fullscreen) and
  (b) the in-game frame gate (Â§2.2): when `iUpdateRet == 0`, nothing is drawn and no flip happens â†’
  the loop **busy-spins at 100 % CPU** between animation ticks.
- **Inactive:** `WaitMessage()` blocks (0 % CPU) â€” except in mode `ONLOADING`, where headless
  asset loading continues via `UpdateScreen_OnLoading(false)` (no progress bar drawn).

**Modern mapping** (`core-logic` cadences preserved): per decisions.md the remake uses a
fixed-timestep accumulator, non-blocking network pump every frame, present as the only blocking
point. The animation period tables (Â§2.2) port **verbatim** â€” they are gameplay-visible (attack/move
pacing is animation-gated, Â§3.3). The `m_dwFrameAdjustTime` catch-up hack disappears under an
accumulator. A real frame counter replaces Â§2.5. The "render only when a frame advanced" busy-wait
is unnecessary once sim ticks at fixed Hz and the GPU redraws every frame.

---

## 3. input capture and routing  `[core-logic: command/movement; UI-layer details â†’ client-ui.md]`

### 3.1 keyboard

Path: `WndProc` (Wmain.cpp:87-103) forwards `WM_KEYDOWN/WM_KEYUP/WM_SYSKEYDOWN/WM_SYSKEYUP` to
`OnKeyDown/OnKeyUp/OnSysKeyDown/OnSysKeyUp` and *also* calls `DefWindowProc` afterwards. Before the
switch, **every** message first passes through `CGame::GetText` (Wmain.cpp:56) which consumes
`WM_CHAR`/`WM_IME_COMPOSITION` while a text field is active (Â§3.4).

Design rule: `OnKeyDown` (Game.cpp:25459-25522) handles only modifiers, Ctrl+digit (opens magic
dialog page: Ctrl+1..0 â†’ `m_stDialogBoxInfo[3].sView = 0..9`, with Ctrl+0 â†’ 9; Game.cpp:25505-25514)
and "any other printable key starts chat input" when not already typing and ALT is up
(`(m_bInputStatus == false) && (GetAsyncKeyState(VK_MENU)>>15 == false)` â†’ `StartInputString(10, 532,
sizeof(m_cChatMsg), m_cChatMsg)`, Game.cpp:25516-25518). **All actions fire on key release** in
`OnKeyUp` (Game.cpp:24990-25457):

| key | action (in-game unless noted) |
|---|---|
| Shift / Ctrl | modifier flags (`m_bShiftPressed`, `m_bCtrlPressed`); also via SysKey handlers (Game.cpp:24951-24988) |
| Ctrl+A | toggle force-attack (`m_bForceAttack`) |
| Ctrl+D | cycle detail level 0/1/2 (`m_cDetailLevel`) |
| Ctrl+E | toggle enchant dialogs (58/54) â€” `fork-addition`, see Â§9 |
| Ctrl+H | help dialog (35) â€” mimics F1 |
| Ctrl+M | guide map (9) |
| Ctrl+Q | `_DEBUG` only: prefill `/enableadmincommand 147258 ` |
| Ctrl+R | toggle running mode |
| Ctrl+S | cycle: music off â†’ sound off â†’ both on (Â§8.4, Game.cpp:25100-25129) |
| Ctrl+T | whisper helper: `/to <name from chat history or hovered object>` |
| Ctrl+W | toggle dialog transparency â€” mimics F11 legacy |
| Ctrl+X | sys menu (19) â€” mimics F12 |
| Numpad + / âˆ’ (107/109) | guide-map zoom `m_bZoomMap` on/off |
| F1, F2, F3 | `UseShortCut(1/2/3)` (Â§3.5) |
| F4 | `UseMagic(m_sMagicShortCut)` |
| F5/F6/F7/F8/F9 | toggle dialogs: character(1)/inventory(2)/magic(3)/skill(15)/chat history(10) |
| F11 | mob-kill counter dialog (48) |
| F12 | sys menu (19) |
| Tab | focus cycle (login screens); in-game sends `DEF_COMMONTYPE_TOGGLECOMBATMODE`; Shift+Tab reverses focus |
| Home | `DEF_COMMONTYPE_TOGGLESAFEATTACKMODE` |
| Insert / Delete | drink red (HP) / blue (MP) potion: scans inventory for sprite 6 frame 1â†’2 / 3â†’4 (Game.cpp:25177-25233) |
| End | recall last chat line into the input box |
| PageUp (VK 33) | activate special ability / report remaining cooldown (Game.cpp:25405-25455) |
| Up/Down | whisper-target history cycling (`m_pWhisperMsg[5]`), else focus moves via `m_cArrowPressed` |
| Enter | `m_bEnterPressed = true` (consumed by mode update functions) |
| ESC | `m_bEscPressed`; in-game: cancel logout, cancel pointing mode, close F1 help |
| PrintScreen (VK_SNAPSHOT) | `CreateScreenShot()` (Â§10) |
| Alt+Enter (SysKeyUp) | toggle windowed/fullscreen â€” only when `m_bToggleScreen`, which is true **only in `_DEBUG`** (Game.cpp:153-157, 24977-24983) |

`WM_ACTIVATEAPP` deactivate clears only `m_bCtrlPressed` on reactivation, not Shift
(Wmain.cpp:105-125; quirk Â§11.14).

### 3.2 mouse â€” `DXC_dinput` (DXC_dinput.cpp:33-94)

- `DirectInputCreate` â†’ `GUID_SysMouse` device, `c_dfDIMouse` format, cooperative level
  `DISCL_EXCLUSIVE | DISCL_FOREGROUND` (DXC_dinput.cpp:49) â€” the OS cursor never shows (additionally
  `WM_SETCURSOR` â†’ `SetCursor(0)`, Wmain.cpp:128-130); the game draws its own cursor sprite every frame.
- `UpdateMouseState(&x,&y,&z,&LB,&RB)` (DXC_dinput.cpp:75-94): polls `GetDeviceState`
  (re-`Acquire()` on failure â€” that frame returns early/stale, line 77-81), **accumulates relative
  deltas** into `m_sX/m_sY`, clamps to `0..799 Ã— 0..599`, wheel: `m_sZ` is *overwritten* by the last
  nonzero `lZ` (it persists until the next wheel motion; consumers like `_bCheckDlgBoxClick` zero it
  via `m_DInput.m_sZ = 0` â€” Game.cpp:4194).
- Focus handling: `WM_ACTIVATEAPP` â†’ `SetAcquire(true/false)` (DXC_dinput.cpp:63-73). Reactivation
  also calls `m_DDraw.ChangeDisplayMode(G_hWnd)` (full surface rebuild) and re-runs the file checksum
  + `search.dll` checks (Wmain.cpp:110-125).
- Mouse sensitivity = raw 1:1 deltas; no Windows pointer ballistics.

### 3.3 mouse â†’ game commands â€” `CommandProcessor` (Game.cpp:31146-32515)

Called once per `UpdateScreen_OnGame` iteration with mouse position, derived tile index, and button
states. Structure:

1. Observer mode: screen-edge hits (xâˆˆ{0,799}, yâˆˆ{0,599}) send `MSGID_REQUEST_PANNING` with a
   direction 1-8; one command per confirm (`m_bIsObserverCommanded`) (Game.cpp:31163-31188).
2. `m_bSuperAttackMode = (GetAsyncKeyState(VK_MENU) >> 15)` â€” ALT held = critical attack intent
   (Game.cpp:31190-31192).
3. Cursor state machine `m_stMCursor.cPrevStatus` âˆˆ {NULL, PRESSED, SELECTED, DRAGGING} (constants
   Game.h:134-137 = 0/1/2/3): press over a dialog â†’ SELECTED (dialog gets focus/topmost via
   `_iCheckDlgBoxFocus`); release within `DEF_DOUBLECLICKTIME` 300 ms **and at the exact same pixel**
   â†’ double click, else click (`_bCheckDlgBoxClick`, dispatch over the topmost dialog under the cursor
   scanning `m_cDialogBoxOrder[60-i]` â€” Game.cpp:4191-4345); movement while held â†’ DRAGGING (dialog
   moves, or item drag via `DEF_SELECTEDOBJTYPE_ITEM`). Guide-map drag release snaps it to the nearest
   screen corner, clamping y to **547** (the HUD top edge) (Game.cpp:31350-31371).
4. `CP_SKIPMOUSEBUTTONSTATUS:` â€” the command gate (Game.cpp:31396-31413):
   - `if (m_bCommandAvailable == false) return;`
   - **anti-speedhack tripwire:** `if ((now âˆ’ m_dwCommandTime) < 300) { delete socket; â†’ main
     menu/quit }` (Game.cpp:31398-31412). In normal flow this never fires because `m_dwCommandTime`
     is zeroed when the animation completes (Â§2.1 step 8); it only fires if `m_bCommandAvailable` was
     forced true by memory patching while a command was in flight. See Â§11.6 / Â§12 anti-cheat.
   - dead players can't issue commands (`m_iHP <= 0`, Game.cpp:31413).
5. Click semantics (left): pointing mode (spell/item targeting) â†’ `PointCommandHandler`; click on
   self â†’ `DEF_OBJECTGETITEM`; Ctrl+click â†’ attack (range/weapon rules: melee 1 tile; 2 tiles for big
   mobs type 66/73/81/91; bow any range; hand/short-sword dash-attack `DEF_OBJECTATTACKMOVE` at
   exactly 2-tile knight moves with 100-skill; long-sword "super attack" â‰¤3 tiles (â‰¤5 with
   StormBlade) when ALT held and `m_iSuperAttackLeft > 0`) (Game.cpp:31424-31519+); plain click â†’
   `DEF_OBJECTMOVE`/`DEF_OBJECTRUN` (run if Shift or running mode and `m_iSP â‰¥ 1`).
6. `MOTION_COMMAND_PROCESS:` (Game.cpp:32275-32514): requires `m_cCommandCount < 6` (warns at 5:
   "experiencing heavy lag..."); converts MOVEâ†”RUN by stamina/shift; computes next step with
   `cGetNextMoveDir` (+ mirrored variant under illusion-movement status); **client-side prediction**:
   the local player is moved in `m_pMapData` immediately (`bSetOwner(...)`) and the command is sent
   via `bSendCommand(MSGID_COMMAND_MOTION, command, dir, x, y, wType, ...)`; then
   `m_bCommandAvailable = false; m_dwCommandTime = timeGetTime();`. `DEF_OBJECTDAMAGEMOVE` (knockback)
   overrides everything and spawns the local "-NPts" damage chat balloon (font by amount: <12 â†’ type
   21, <40 â†’ 22, else/crit â†’ 23, Game.cpp:32325-32345). Action constants: `DEF_OBJECTSTOP 0, MOVE 1,
   RUN 2, ATTACK 3, MAGIC 4, GETITEM 5, DAMAGE 6, DAMAGEMOVE 7, ATTACKMOVE 8, DYING 10` (ActionID.h).
7. `GetPlayerTurn()` (Game.cpp:15984-16037) picks `m_cPlayerTurn` 0/1 (clockwise/counter-clockwise
   obstacle preference) by walking both greedy paths up to 30 steps and choosing the shorter.

The net effect of `m_bCommandAvailable` + animation gating: the player acts **once per animation
cycle** â€” movement cadence is ~8 frames Ã— 2Ã—34 ms â‰ˆ 544 ms per walked tile (â‰ˆ 2Ã—19 ms Ã— 8 â‰ˆ 304 ms
running), as derived in Â§2.2. This is the de-facto movement speed and must be byte-identical in the
remake simulation. The in-flight counter `m_cCommandCount` is incremented per sent motion and
decremented by `DEF_OBJECTMOTION_CONFIRM`/`..._ATTACK_CONFIRM` in `MotionResponseHandler`
(Game.cpp:31002-31008).

### 3.4 text input (chat, names, amounts)

`StartInputString(x, y, maxLen, buffer, bIsHide)` (Game.cpp:18106-18129) points the global input at
any caller-owned char buffer; `GetText` (non-IME variant, Game.cpp:18000-18052) appends `WM_CHAR`
bytes (rejecting Tab/CR/ESC), handles backspace DBCS-aware via `GetCharKind` (Game.cpp:18056-18069),
and `WM_IME_COMPOSITION` results; `ShowReceivedString` draws it with a blinking `_` cursor
(`(G_dwGlobalTime % 400) < 210` â€” 52.5 % duty cycle, Game.cpp:18089) in white with a 3-pass black
outline (4 `PutString` calls, 3 black-offset + 1 white, Game.cpp:18091-18094); `bIsHide` masks with
`*`. `EndInputString` just clears `m_bInputStatus`. The `DEF_USING_WIN_IME` path (RichEdit window,
Korean IME, Game.cpp:18114-18128) is compiled out in this build.

### 3.5 shortcut slots (Game.cpp:41840-41889)

`m_sShortCut[6]` + `m_sMagicShortCut`; values `< 100` = inventory item index â†’ `ItemEquipHandler`;
`>= 100` = magic id + 100 â†’ `UseMagic(idâˆ’100)` (Game.cpp:41884-41887). Ctrl+F-key assigns
`m_sRecentShortCut` (the last double-clicked item / selected magic) to the slot
(Game.cpp:41845-41876); F-key uses it. Display index oddity: `index = (num < 4) ? num : num + 7`
(Game.cpp:41842-41843), so slot 4 prints `[F11]`, slot 5 `[F12]`. Only slots 0â€“4 and the magic slot
are persisted (Â§11.x registry â†’ replace-with-modern, Â§11).

**Modern mapping** (`core-logic` semantics, `replace-with-modern` transport): SDL3 events
(`SDL_EVENT_KEY_*`, `SDL_EVENT_MOUSE_*`, `SDL_StartTextInput`) replace the WndProc/DirectInput split.
Keep "act on release" semantics where gameplay-visible (potions, attacks) in the quirks ledger.
Relative-accumulated cursor â†’ OS cursor position (or SDL relative mode). The command gate
(`m_bCommandAvailable`, â‰¤6 in flight, animation-cycle cadence) moves into the shared simulation so
client and server agree.

---

## 4. process startup and shutdown (Wmain.cpp)  `[core-logic skeleton; anti-cheat parts â†’ Â§12]`

### 4.1 WinMain sequence (Wmain.cpp:151-215)

1. `srand(time(0))`; allocate `pJammer = new char[(rand()%100)+1]` â€” a 1â€“100 byte heap allocation
   never used and freed at exit (Wmain.cpp:158, 207). Anti-RE noise (`replace-with-modern`: drop).
2. Construct the global `CGame` (`G_pGame = new CGame`, Wmain.cpp:159).
3. Anti-hack DLL check (`replace-with-modern`, see Â§12): the string `"rd`qbg-ckk"` is decoded by
   adding **+1 to every non-zero byte** â†’ `"search.dll"` (Wmain.cpp:154-163). `LoadLibrary` â†’
   resolve `__FindHackingDll__` via `GetProcAddress` â†’ call with `"CRCCHECK"`; anything but return
   `1` exits (Wmain.cpp:165-184). The DLL ships next to the exe (`reference/original/Helbreath/search.dll`).
   (A statically-linked `__declspec(dllimport) __FindHackingDll__` also exists, Wmain.cpp:22, and is
   re-invoked on every window activation, Wmain.cpp:122.)
4. Window class name is instance-derived: `sprintf(szAppClass, "Client-I%d", hInstance)`
   (Wmain.cpp:186).
5. `InitApplication` registers the class with `CS_HREDRAW|CS_VREDRAW|CS_OWNDC|CS_DBLCLKS` and
   `cbWndExtra = sizeof(int)` (Wmain.cpp:217-230).
6. `InitInstance` creates a **borderless `WS_POPUP` 800Ã—600 window** at
   `(SM_CXFULLSCREEN/2 âˆ’ 400, SM_CYFULLSCREEN/2 âˆ’ 300)` with a `âˆ’40`px vertical fudge when `cy > 340`
   (Wmain.cpp:232-243). Title: `"Helbreath"`.
7. `Initialize(lpCmdLine)` (Wmain.cpp:292-326):
   - `WSAStartup` requesting WinSock **2.2** (error text mislabels it "Winsock-V1.1", Wmain.cpp:300);
   - `G_pGame->bInit(...)` (Â§5) â€” failure posts `WM_QUIT`;
   - `G_mmTimer = _StartTimer(1000)` â€” a **1000 ms periodic multimedia timer** (`timeSetEvent`,
     `timeBeginPeriod(caps.wPeriodMin)`, Wmain.cpp:273-278) whose callback only does
     `PostMessage(G_hWnd, WM_USER_TIMERSIGNAL, wID, 0)` (Wmain.cpp:268-270); the window proc routes
     that to `CGame::OnTimer()` (Â§6.2);
   - builds four global blend lookup tables (Â§4.3).
8. Single-instance guard (**release builds only**): named mutex `"0543kjg3j31%"`; if `OpenMutex`
   succeeds another client is running â†’ message box and exit (Wmain.cpp:192-198). This happens
   *after* `Initialize`/`bInit` already created DirectX objects (verified: `Initialize` at line 190,
   mutex check at 192).
9. `EventLoop()` (Â§2). On return: release mutex, `delete[] pJammer`, `delete G_pGame`.

### 4.2 shutdown

`WM_DESTROY` â†’ `OnDestroy()` (Wmain.cpp:260-266): clears `m_bIsProgramActive`, stops the MM timer
(`_StopTimer` â†’ `timeKillEvent` + `timeEndPeriod`, Wmain.cpp:281-289), calls `CGame::Quit()` (writes
registry settings, frees every sprite/sound/list member and sockets â€” Game.cpp:759-845),
`WSACleanup()`, `PostQuitMessage(0)`.

Three quit paths into `WM_DESTROY`: the quit screen (mode âˆ’1) auto-exit, ESC/Enter/click on that
screen, and `DEF_XSOCKEVENT_CRITICALERROR` on the in-game game socket which sends `WM_DESTROY`
directly (Game.cpp:1907-1915).

### 4.3 global blend tables built at startup (Wmain.cpp:29-36, 309-325)  `[replace-with-modern]`

```c
for (iX = 0; iX < 64; iX++)
for (iY = 0; iY < 510; iY++) {
    iSum = iX + (iY - 255);
    if (iSum <= 0)  iSum = 1;          // floor is 1, not 0
    if (iSum >= 31) iSum = 31;
    G_iAddTable31[iX][iY] = iSum;      // 5-bit channel saturating add
    ... same with 63 â†’ G_iAddTable63   // 6-bit channel
    if      ((iY-255) < iX)  G_iAddTransTable31[iY][iX] = iX;
    else if ((iY-255) > 31)  G_iAddTransTable31[iY][iX] = 31;
    else                     G_iAddTransTable31[iY][iX] = iY-255;
    ... same with 63 â†’ G_iAddTransTable63
}
```

`G_iAddTable31/63[src][dst+255]` = `clamp(src + dst, 1, 31|63)` (RGB565/555 additive sprite
tinting); `G_iAddTransTable31/63[v+255][x]` = `clamp(max(x, v), x, 31|63)`. The `long G_lTransG*` /
`G_lTransRB*` tables declared at Wmain.cpp:32-36 are filled by `DXC_ddraw` (`_CalcMaxValue` /
`_CalcMinValue` â€” rendering.md). The lower clamp of **1 instead of 0** means additive results can
never be channel-black (subtle brightness floor, Â§11.22).

**Modern mapping:** all lookup tables disappear â€” SDL3 GPU blend modes (`SDL_BLENDMODE_ADD` +
alpha-mod) replace the CPU per-pixel math (settled in decisions.md Â§engine transparency).

---

## 5. `CGame::bInit` â€” startup order and config loading (Game.cpp:562-757)  `[core-logic order]`

Order matters; any failure shows a MessageBox and aborts (verified sequence):

1. Command-line parsing: tokenized on `"&= ,\t\n"` into `G_cCmdLineTokenA..E` (Game.cpp:571-596);
   token A lowercased into `G_cCmdLineTokenA_Lowercase`; if A begins `/egparam` (8-byte memcmp) it is
   replaced with literal `"dataq"` (Game.cpp:602-605). Token A non-empty changes logout/disconnect to
   fully quit instead of returning to the main menu (Game.cpp:30855-30857, 23482-23486) â€” "launched
   from a launcher" mode. The value `"wisetop"` suppresses the (dead, Â§12) CalcSocket heartbeat
   (Game.cpp:4175). Tokens Bâ€“E are parsed but **never read anywhere** (vestigial).
2. `m_bSoundFlag = m_DSound.Create(m_hWnd)` â€” DirectSound init (Â§8.1); failure non-fatal (disables
   all audio). `m_bMusicStat = m_bSoundStat = m_bSoundFlag` (Game.cpp:610-611).
3. `bCheckImportantFile()` (Game.cpp:8201-8221): existence check of `CONTENTS\badword.txt` (release
   only) and `SPRITES\TREES1.PAK`. A former size check (`!= 2945524`) is commented out
   (Game.cpp:8214). Re-run on **every window activation** (Wmain.cpp:117-121).
4. `_bDecodeBuildItemContents()` â€” crafting recipes (contents text; manufacturing â†’ game-logic).
5. `bReadLoginConfigFile("contents\\login.cfg")` (Â§5.1) because `DEF_USE_LOGIN` is set; the `#else`
   branch calls `bReadIP()` copying compiled-in defaults (Game.cpp:14298-14304).
6. `bReadItemNameConfigFile()` (ItemName.cfg), `bInitMagicCfgList()` (MAGICCFG.TXT),
   `bInitSkillCfgList()` (Skillcfg.txt; the path is built as `"contents" + "\\" + "\\" +
   "Skillcfg.txt"` â†’ a double backslash, harmless on Windows â€” Game.cpp:8239-8243).
7. `m_DDraw.bInit(hWnd)` â€” DirectDraw exclusive fullscreen **800Ã—600Ã—16** (`SetDisplayMode(800, 600,
   16, ...)`), or windowed when `DEF_WINDOWED_MODE` (debug only). Failure text: "This program
   requires DirectX7.0a!".
8. `m_DInput.bInit(hWnd, hInst)` â€” DirectInput mouse (Â§3.2).
9. Pre-load of UI paks needed before the loading screen: `New-Dialog.pak` sprite 0 (loading screen),
   `interface2.pak` sprites 0/3 (interface + crafting), then sprites 1/2 (sprite fonts), `sprfonts.pak`
   sprites 0/1 (Game.cpp:658-680).
10. `m_pMapData = new CMapData(this)` â€” allocates tile state and the animation frame tables (Â§2.2).
11. Color tables for item/name tinting via `ColorTransfer` into `m_wR/G/B[16]` and weapon-glow
    `m_wWR/WG/WB[16]` (exact RGB triplets at Game.cpp:702-729).
12. Release builds only: `CGameMonitor` + `badword.txt`/`Curse.txt` lists. Both files are **XOR-35
    obfuscated** on disk: `_iConvertFileXor(src, tmp, 35)` decodes to a temp file which is parsed then
    `DeleteFile`d (Game.cpp:733-751). `replace-with-modern` (drop the obfuscation, Â§11).
13. `_LoadGameMsgTextContents()` â€” `contents\GameMsgList.txt` (in-game event strings).

The constructor `CGame::CGame()` (Game.cpp:148-557) seeds `rand`, calls `ReadSettings()` (Â§11), sets
`m_bToggleScreen` (true only in `_DEBUG`), `m_cDetailLevel = 2`, zeroes pointer arrays, sets
`m_cGameMode = DEF_GAMEMODE_ONLOADING`, and hard-codes the position/size of all 61 dialog boxes
(Game.cpp:245-543). `m_cSoundVolume = m_cMusicVolume = 100` is set later in `bInit`
(Game.cpp:699-700). Most dialog rects add `SCREENX/SCREENY`, but several are stored in raw 800Ã—600
screen space: guide map `[9]` at `(799-128, 0)`, gauge panel `[29]` at `(0, 434)`, icon panel `[30]`
at `(0, 548)` size 799Ã—52, upgrade window `[44]` at `(380,180)`, upgrade-all `[49]` at `(185,100)`,
enchant dialogs `[54]`/`[58]` at `(140,110)` (Game.cpp:293-543). The coordinate-normalization pass
mandated by decisions.md must treat these two families differently (full per-dialog table in
client-ui.md Â§2.2; Â§11.18 here).

`CGame` overloads `operator new/delete` to use `HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY)` /
`HeapFree(..., HEAP_NO_SERIALIZE)` (Game.h:301-309) â€” the whole object is zero-initialized by
allocation, which the code silently relies on for any member not explicitly initialized (Â§11.21).

### 5.1 `contents\login.cfg` (client network config)  `[replace-with-modern]`

Parser: `bReadLoginConfigFile` (Game.cpp:14306-14377). Reads the whole file into a heap buffer, then
token-splits on `"= ,\t\n"`; recognized keys (`memcmp`-prefix matched):

| key | effect | constraint |
|---|---|---|
| `log-server-address` | `m_cLogServerAddr` (case 1) | `strlen > 15` â†’ fall back to defaults |
| `log-server-port` | `m_iLogServerPort` (case 2) | `atoi == 0` â†’ defaults |
| `game-server-mode` | **commented out** (Game.cpp:14363) | `m_iGameServerMode` stays at its default; case 3 body still maps lanâ†’1/internetâ†’2 if re-enabled |
| `game-server-port` | `m_iGameServerPort` (case 4) | none (`atoi`, 0 accepted) |

Any parse failure jumps to `DEFAULT_IP:` (Game.cpp:14371-14376) and silently uses
`DEF_SERVER_IP`/`DEF_SERVER_PORT`/`DEF_GSERVER_PORT`. A missing file is **not** an error â€” `fopen`
returns 0, `goto DEFAULT_IP`, and `bInit` continues. Sample files: `reference/original/CONTENTS/LOGIN.CFG` and
a stale `reference/original/Client/LOGIN.CFG` still documenting the dead `game-server-mode` key.

**Modern mapping:** one schema-validated `settings.json` (nlohmann/json) under `bin/client/`; no
silent fallback â€” log an explicit "using defaults" line. The address/port pair feeds `shared/net`.

---

## 6. timers  `[core-logic: keep-alive/lag thresholds]`

### 6.1 clock sources

Everything uses `timeGetTime()` (`winmm`, ms since boot, wraps after 49.7 days â€” never handled,
Â§13). Named snapshots:

| variable | written | meaning |
|---|---|---|
| `G_dwGlobalTime` | top of `UpdateScreen` (Game.cpp:849) | frame timestamp for draws/blinks |
| `m_dwCurTime` | inside `UpdateScreen_OnGame` (Game.cpp:30473) | game-logic timestamp (chat, effects) |
| `m_dwTime` | `ChangeGameMode` + every received packet | "last progress" for timeouts |
| `m_dwCommandTime` | every sent motion command (Â§3.3) | anti-speedhack reference |
| `m_dwCheckSprTime/-ConnTime/-ChatTime` | OnTimer cadences (Â§6.2) | |

### 6.2 `OnTimer` â€” the 1 Hz housekeeping tick (Game.cpp:4126-4188)

Driven by the multimedia-timer message (Â§4.1). Skipped entirely when `m_cGameMode < 0`
(Game.cpp:4128).

- Every **8000 ms** (`m_dwCheckSprTime`), except while loading: `ReleaseUnusedSprites()` (only if
  `m_bIsProgramActive`) and, if the game socket is up, send `MSGID_COMMAND_CHECKCONNECTION` keep-alive
  (Game.cpp:4131-4137). `ReleaseUnusedSprites` (Game.cpp:14379-14408) frees the DirectDraw surface of
  any sprite/tile/effect-sprite not referenced for **60000 ms** (Game.cpp:14384/14390/14395) and
  releases sound buffers idle for **30000 ms** (looping ones exempt, Game.cpp:14400-14406).
- In-game only:
  - every **5000 ms** (`m_dwCheckConnTime`): if crusade is running and the player has no duty
    (`m_bIsCrusadeMode && m_iCrusadeDuty == 0`), pop the crusade-job dialog (33) (Game.cpp:4140-4143)
    â€” `fork-addition (cut candidate)` (crusade), see Â§9;
  - chat/lag check: when `(now âˆ’ m_dwCheckChatTime) > 2000`, set `m_dwCheckChatTime = m_dwTime`
    (**bug â€” Â§11.2**), `ReleaseTimeoverChatMsg()`, and if `m_cCommandCount >= 6` increment
    `m_iNetLagCount`; at `m_iNetLagCount >= 7` force `ONCONNECTIONLOST` (Game.cpp:4145-4157).
  - CalcSocket heartbeat (dead code, Â§12) every 5000 ms (Game.cpp:4159-4187).

**Modern mapping:** replace the message-pump timer with engine-tick scheduled tasks; keep-alive and
lag thresholds (6 unconfirmed commands, 7 strikes) must be replicated exactly for wire fidelity
(pending server-side confirmation of the matching tolerance â€” Â§14).

---

## 7. compile-time configuration (GlobalDef.h)  `[mostly replace-with-modern]`

`reference/original/Client/GlobalDef.h` is the entire compile-time config (50 lines):

| define | value | meaning |
|---|---|---|
| `NAME_WORLDNAME1` | `"WS1"` | wire name of the default world server (sent in login packets) |
| `MSG_WORLDNAME1` | `"ABADDON Server"` | display name (stamped on screenshots) |
| `MSG_HOMEPAGE` | `http://www.helbreath.com/` | URL opened by `GoHomepage()` |
| `DEF_UPPERVERSION` / `DEF_LOWERVERSION` | `3` / `51` | client version sent at login |
| `DEF_SERVER_IP` | `"127.0.0.1"` | fallback login-server IP |
| `DEF_SERVER_PORT` | `2848` | fallback login-server port |
| `DEF_GSERVER_PORT` | `9900` | fallback game-server port |
| `SCREENX` / `SCREENY` | `80` / `60` | offsets centering the 640Ã—480 game view in the 800Ã—600 mode |
| `DEF_MAKE_ACCOUNT` | on | in-client account creation screens |
| `DEF_SELECTSERVER` | **off** | server-select screen (mode 20) is bypassed (Â§1) |
| `DEF_USE_LOGIN` | on | read `contents\login.cfg`; otherwise compiled-in IPs via `bReadIp()` |
| `DEF_COMMA_GOLD` | on | gold rendered with thousands separators |
| `DEF_4XXP_PER_LVL` | **off** (commented) | level-140 XP-curve variant â€” `fork-addition`, see Â§9 |
| `DEF_USING_WIN_IME` | **off** | RichEdit-based IME input path (Korean); off â†’ raw `WM_CHAR` path |
| `DEF_WINDOWED_MODE` | **off** (force-undefined outside `_DEBUG`, GlobalDef.h:48-50) | windowed DirectDraw mode |

Other core limits from `reference/original/Client/Game.h`: `DEF_MAXSPRITES 25000`, `DEF_MAXTILES 1000`,
`DEF_MAXEFFECTSPR 300`, `DEF_MAXSOUNDEFFECTS 200`, `DEF_MAXEFFECTS 300`, `DEF_MAXCHATMSGS 500`,
`DEF_MAXITEMS 50` (inventory), `DEF_MAXBANKITEMS 121`, `DEF_SOCKETBLOCKLIMIT 300`,
`DEF_DOUBLECLICKTIME 300` (ms), 61 dialog-box slots (Game.h:752-754).

**Modern mapping:** these become named constants in `shared/game` (limits shared with the server
where they describe wire content) or client `settings.json` entries. `SCREENX/SCREENY` die entirely
per decisions.md (new client is native 640Ã—480, coordinates normalized).

---

## 8. sound and music architecture  `[core-logic behavior; device layer replace-with-modern]`

### 8.1 device init â€” `YWSound` (YWSound.cpp:26-74)

`DirectSoundCreate(0, ...)` on the default device; `SetCooperativeLevel(hwnd, DSSCL_PRIORITY)`;
primary buffer format forced to **stereo, 44100 Hz, 16-bit** (`WAVE_FORMAT_PCM`, `nBlockAlign =
16/8*2 = 4`, Game/YWSound.cpp:54-58); then cooperative level dropped back to `DSSCL_NORMAL`
(YWSound.cpp:66). Returns false (audio disabled, `m_bSoundFlag = false`) on any failure. `m_DSCaps`
(YWSound.h:21) is passed around but **never filled** (`GetCaps` is never called, Â§11.12).
`DXC_dsound.cpp` is an empty husk â€” `YWSound` is the real wrapper.

### 8.2 buffers â€” `CSoundBuffer` (SoundBuffer.cpp)

- Each `CSoundBuffer` owns up to `DEF_MAXSOUNDBUFFERS = 2` (SoundBuffer.h:14) secondary buffers of the
  same WAV â†’ exactly **2 overlapping instances** of an effect; BGM uses `bIsSingleLoad = true` â†’ a
  single buffer that restarts on replay.
- Construction stores only the file name â€” **loading is lazy**: first `Play` â†’ `GetIdleBuffer` â†’
  `bCreateBuffer_LoadWavFileContents` (the constructor's eager-load code is commented out,
  SoundBuffer.cpp:43-54). So the first play of every sound hits the disk mid-game. Lost buffers
  (`DSBSTATUS_BUFFERLOST`) are reloaded from file on demand.
- WAV parsing assumes the canonical 44-byte header (`struct Waveheader`, SoundBuffer.cpp:12-27):
  RIFF/WAVE/fmt(16)/data in fixed positions; `dwDSize` trusted as the buffer size; **any WAV with
  extra chunks (LIST/fact) or non-PCM format breaks silently** (Â§11.11/Â§11.25). After load,
  `SetFrequency(DSBFREQUENCY_ORIGINAL)`.
- `Play(bLoop, lPan, iVol)` (SoundBuffer.cpp:174-198): `SetVolume` on *all* buffers, pan clamped to
  `DSBPAN_LEFT/RIGHT` (Â±10000), `DSBPLAY_LOOPING` for loops. Round-robin: if buffer 0 is playing,
  advance to buffer 1 (stopping/rewinding it if also playing).
- `_ReleaseSoundBuffer` frees the DS buffers (sound GC, Â§6.2); `m_dwTime` stamps last play.

### 8.3 sound inventory and what plays when (loaded at loading step 100 if `m_bSoundFlag`, Game.cpp:4092-4105)

| array | files | count | category |
|---|---|---|---|
| `m_pCSound[1..24]` | `sounds\C%d.wav` | 24 | character foley (C8 = footstep) |
| `m_pMSound[1..156]` | `sounds\M%d.wav` | 156 | monster voices (move/attack per type) |
| `m_pESound[1..53]` | `sounds\E%d.wav` | 53 | effects/UI (E14 = click, E25 = force-login alert, E38 = rain loop) |

`PlaySound(cType, iNum, iDist, lPan)` (Game.cpp:20881-20915):

```
iDist = min(iDist, 10)
iVol  = (m_cSoundVolume âˆ’ 100) * 20          // volume slider, DS dB*100 scale
iVol += -200 * iDist                          // distance attenuation
clamp(iVol, âˆ’10000, 0)
if (iVol > âˆ’2000) play category[cType][iNum]  // dist 10 (= âˆ’2000) and beyond = silent
```

At max volume one distance unit = âˆ’2 dB; `iDist == 10` yields exactly âˆ’2000, and `-2000 > -2000` is
false â†’ culled. Callers: UI clicks use `PlaySound('E', 14, 5)`; world sounds come from the per-tile
animation scheduler with positional pan `âˆ’(centerTileDelta)*800` (Â§2.2); spell/effect sounds fire
from `bAddNewEffect`/`NotifyMsg` handlers.

Weather: `SetWhetherStatus(true, type)` starts the **looping rain** `m_pESound[38]->Play(true)` for
types 1-3; types 4-6 (snow) instead restart BGM for the Xmas-carol check (Game.cpp:21301-21323).
Every disconnect/logout path manually stops E38 and the BGM (e.g. Game.cpp:30849-30854).

### 8.4 music (BGM) â€” `StartBGM()` (Game.cpp:30947-30986)

One `CSoundBuffer` (`m_pBGM`, single-load, looping):

- Track choice by `m_cCurLocation` prefix (verified Game.cpp:30961-30972): `aresden`â†’`aresden.wav`,
  `elvine`â†’`elvine.wav`, `dglv`/`middled1`/`maze`â†’`dungeon.wav`,
  `middleland`/`inferniaA`/`inferniaB`â†’`middleland.wav`, `druncncity`â†’`druncncity.wav`,
  `abaddon`â†’`abaddon.wav`, else `MainTm.wav`; Xmas override: `m_bIsXmas && m_cWhetherEffectType >= 4`
  â†’ `Carol.wav` (Game.cpp:30959).
- If the same file is already playing, return; else stop+delete and create the new buffer
  (Game.cpp:30975-30980).
- Volume: `iVolume = (m_cMusicVolume âˆ’ 100) * 20`, clamped [âˆ’10000, 0]; `Play(true, 0, iVolume)`.
- Called on entering the main game (mode-entry frame), on map change (via INITDATA â†’ mode re-entry),
  on weather change to snow, and from the Ctrl+S cycle: music off (stop+delete BGM) â†’ sound off (also
  stops rain E38) â†’ both on (+ `StartBGM`) (Game.cpp:25100-25129).
- `m_cSoundVolume`/`m_cMusicVolume` are runtime-adjustable through the system-menu dialog but are
  **not persisted** (registry stores only shortcuts, Â§11).

**Modern mapping:** miniaudio engine (decisions.md). The audible behavior to reproduce
(`core-logic`): 2-instance-per-effect polyphony, the `âˆ’200*dist` attenuation with the âˆ’2000 cull, the
`*800` pan step, the BGM map table. Quirks-ledger "fix" candidates: robust WAV parsing, preload/async
load of all sounds, >2-voice polyphony.

---

## 9. fork-additions touched by the core (cut candidates)  `[fork-addition (cut candidate)]`

These are non-standard 3.51/3.82-fork extras that surface in the application core. Tagged here, not
decided â€” flag for the cut list per decisions.md Â§scope.

- **Enchant dialogs** (Ctrl+E toggles dialogs 58/54; dialog rects at Game.cpp:498-543) â€” the
  enchanting system is already a decided cut (decisions.md). The dialog slots and the Ctrl+E binding
  (Game.cpp, OnKeyUp 'E') go with it.
- **Crusade job dialog auto-popup** (OnTimer 5 s, Game.cpp:4140-4143; `m_bIsCrusadeMode`,
  `m_iCrusadeDuty`) and the crusade-flag animation (`m_iDrawFlag` ping-pong, Game.cpp:30931-30943) â€”
  Crusade is a world-event system; the GlobalDef header credits "Apocalypse, Heldenian & Angels" to
  the fork. Likely cut candidate (decide alongside server-world crusade/heldenian).
- **Apocalypse gate + infernia/druncncity map-effect overlays** (Game.cpp:30711-30727, 30810-30814)
  and the BGM tracks for `inferniaA/B`, `druncncity`, `abaddon` (Game.cpp:30967-30971) â€” fork map
  content (Snoopy additions). Cut candidate.
- **`DEF_4XXP_PER_LVL`** (GlobalDef.h:38, commented off) â€” level-140 XP-curve variant affecting the
  status-screen XP percentage. Non-standard; cut candidate if ever enabled.
- **Crafting/Angels** (`interface2.pak` sprite 3 = `DEF_SPRID_INTERFACE_CRAFTING`, loaded in bInit,
  Game.cpp:664; `_bDecodeBuildItemContents`) â€” "V3.82 Crafting & Angels by Snoopy81" per GlobalDef
  header. The manufacturing/crafting *logic* lives in game-logic; the client-core touchpoint is just
  the pak preload. Cut/keep decided with the server crafting analysis.

The bottom-HUD panels (dialogs 29/30) and the NPC-health-bar / ground-item-name draws are UI-layer
(client-ui.md); health bars and ground item names are already decided cuts (decisions.md).

---

## 10. screenshots (Game.cpp:23266-23312)  `[replace-with-modern]`

PrintScreen â†’ `CreateScreenShot()`: stamps the current backbuffer with the local time, the map name,
"Client coded by Diuuude & Snoopy81" (sprite font) and `MSG_WORLDNAME1`, then finds the first free
`Save\HelShot%04d%02d%02d_%02d%02d%02d_%s%03d.jpg` (year..second, long map name, counter 0-999),
`_mkdir("SAVE")`, dumps the backbuffer as BMP via `DXC_ddraw::Screenshot`, loads it with CxImage and
re-saves as **JPEG quality 100** under the same `.jpg` name. The on-image timestamp `wsprintf` has 5
format specifiers but 6 arguments (`LongMapName` is silently ignored, Game.cpp:23278-23281; Â§11.10).

**Modern mapping:** `SDL_RenderReadPixels` â†’ stb_image_write PNG; drop CxImage/libjpeg entirely (they
exist in this codebase *only* for screenshots).

---

## 11. persistent client-side settings + quirks  `[registry â†’ replace-with-modern]`

### 11.1 registry (Game.cpp:42-146)

Key `HKCU\Software\Siementech\Helbreath\Settings` (`RegCreateKeyEx`), all `REG_DWORD`:

| value | range stored | meaning |
|---|---|---|
| `Magic` | 0 = unset, 1..100 â†’ `m_sMagicShortCut = vâˆ’1` (`Result > 0 && Result < 101`) | F4 spell |
| `ShortCut0`..`ShortCut4` | 0 = unset, 1..200 â†’ `m_sShortCut[i] = vâˆ’1` (`Result < 201`; `<100` item index, `â‰¥100` magic+100) | F-key slots |

`ReadSettings` early-returns on the **first missing value** (each `RegQueryValueEx` failure does
`RegCloseKey; return`), so a missing `ShortCut1` also loses 2-4 (Game.cpp:60-95). `WriteSettings`
(Game.cpp:98-146) runs in `Quit()`. Slot 5 (`m_sShortCut[5]`) exists in memory but is never persisted.
Nothing else (volume, detail level, dialog positions) is saved.

### 11.2 files read at runtime (client side)

| file | reader | purpose |
|---|---|---|
| `contents\login.cfg` | Game.cpp:14306 | server address/ports (Â§5.1) |
| `contents\ItemName.cfg` | `bReadItemNameConfigFile` | item display names |
| `contents\MAGICCFG.TXT` / `Skillcfg.txt` | Game.cpp:8048 / 8223 | spell/skill display config |
| `contents\badword.txt`, `contents\Curse.txt` | XOR-35 decode â†’ temp â†’ parse â†’ delete (Game.cpp:737-749) | chat filters (release only) |
| `contents\GameMsgList.txt` | `_LoadGameMsgTextContents` | event strings |
| `contents\contents*.txt` | text dialog loader | NPC/help/quest pages (e.g. `contents1000.txt` on first login, Game.cpp:40304-40311) |
| `contents\BItemcfg.txt` etc. | `_bDecodeBuildItemContents` | crafting display data |
| `mapdata\<name>.amd` | `CMapData::OpenMapDataFile` (per INITDATA; `mw\` subdir for `defaultmw`, Game.cpp:40234) | client map |
| `sprites\*.pak`, `sounds\*.wav`, `music\*.wav` | Â§3.3 / Â§8 | assets |
| `Debug.txt` | `DebugLog` appends timestamped lines (Game.cpp:43319-43332) | ad-hoc logging |

Hard-coded UI strings live in `reference/original/Client/LAN_ENG.H` (compile-time English localization header
included by Game.cpp:7).

**Modern mapping:** registry â†’ `settings.json`; the XOR-35 "encryption" is dropped (ledger note);
`lan_eng.h` strings migrate to `stage/lang.json` per the project string rule.

### 11.3 quirks and bugs (consolidated; feeds bugs-and-quirks.md)

1. **Server-assigned game-server address ignored.** On `DEF_ENTERGAMERESTYPE_CONFIRM` the client
   parses game-server IP/port/name from the packet but connects to `m_cLogServerAddr :
   m_iGameServerPort` (login address + login.cfg port) instead (Game.cpp:14154-14171; the parsed
   `cGameServerAddr` and local `iGameServerPort` are genuinely unused). Works only because this fork
   runs login+game in one process on one host. Byte-compatible remake must keep reading the fields;
   whether to honor them is a ledger decision. `[core-logic / wire fidelity]`
2. **OnTimer chat-check writes the wrong clock.** `m_dwCheckChatTime = m_dwTime` (last *packet* time)
   instead of `dwTime` (Game.cpp:4146). Whenever no packet arrived in the last 2 s the condition stays
   true, so `ReleaseTimeoverChatMsg` and the lag counter run every 1 s tick instead of every 2 s â€”
   halving the lag-disconnect time to ~7 s of â‰¥6 unconfirmed commands. `[preserve? â€” affects timing]`
3. **FPS display is fictional**: `+= 256`/drawn, `+= 1`/skipped, `>> 7`, then `+6` floor below 10
   (Game.cpp:30891-30899). `[fix freely â€” display only]`
4. **Busy-wait main loop**: when nothing animates (`iUpdateRet == 0`) no flip happens, so `EventLoop`
   spins at 100 % CPU between ~40 ms ticks (Wmain.cpp:246-258 + Game.cpp:30901-30907). `[fix]`
5. **`ClearInputString` zeroes a pointer's size, not the buffer**:
   `ZeroMemory(m_pInputBuffer, sizeof(m_pInputBuffer))` (Game.cpp:18099) â€” `sizeof` a pointer
   (4 bytes on the original 32-bit target; would be 8 on x64). It works only because callers usually
   pre-zero their buffers; recalled chat text (End key) can survive a "clear". `[fix]`
6. **Anti-speedhack self-destruct**: a re-enabled command within 300 ms of the last send silently
   deletes the socket and dumps the player to the main menu with no message â€” indistinguishable from a
   disconnect (Game.cpp:31398-31412). `[replace-with-modern anti-cheat]`
7. **Dead CalcSocket watchdog** (Â§12): would insta-quit on `WM_USER+600`, never wired up
   (Wmain.cpp:59-61, Game.cpp:4159-4187). Pure dead code. `[drop]`
8. **`rand() % 1`** appended to the login port at every connect site â€” always 0 (Game.cpp:20041,
   24722, 24786, 25668). `[drop]`
9. **Unreachable game modes**: 17 (`ONVERSIONNOTMATCH`; dispatch wired, no transition), 18
   (`ONINTRODUCTION`), 19 (`ONAGREEMENT`; dispatch + both transitions commented, Game.cpp:852-854,
   3293, 3323), 21 (`ONINPUTKEYCODE`). `[drop dead modes; mode 17's retail trigger â†’ networking-protocol]`
10. **Screenshot `wsprintf` argument mismatch**: format `"%02d:%02d - %02d:%02d:%02d"` given six
    arguments incl. `LongMapName` (Game.cpp:23278-23281) â€” benign (cdecl); map name dropped from the
    on-image timestamp. `[n/a â€” screenshots dropped]`
11. **Lazy WAV loading + naive parser**: first play loads from disk mid-frame; the fixed 44-byte
    header struct breaks on any WAV with extra chunks; `_LoadWavContents` can return without `Unlock`
    if `fread` fails mid-buffer (SoundBuffer.cpp:152-165), leaving the DS buffer locked. `[fix]`
12. **`m_DSCaps` never initialized** â€” copied into every `CSoundBuffer` (YWSound.h:21,
    SoundBuffer.cpp:38) but `GetCaps` is never called; the member is unused downstream so no observed
    effect. `[drop]`
13. **Audio distance cull at exactly `iVol > âˆ’2000`** (Game.cpp:20896): with the sound slider below
    100 the cull tightens (volume 90 mutes anything at dist â‰¥ 9) â€” a UI volume change alters audible
    *range*, not just loudness. `[preserve? minor]`
14. **WM_ACTIVATEAPP reactivation cost**: full DirectDraw surface rebuild + file checks + hack-DLL
    scan on every alt-tab back (Wmain.cpp:105-126); only `m_bCtrlPressed` is reset, so a held Shift
    across focus loss leaves `m_bShiftPressed` stale until the next key event. `[fix]`
15. **Action-on-key-release**: almost all keyboard actions (incl. potions, screenshots, dialogs)
    trigger in `OnKeyUp`, so keys act on release and OS key-repeat does nothing â€” gameplay-visible
    input feel to preserve (Game.cpp:24990+). `[preserve â€” core feel]`
16. **`m_wEnterGameType` type-punning**: a wire enum field reused to carry the character-slot number
    (1-4) into the delete-character flow (Game.cpp:20160). `[document, preserve for wire]`
17. **Double-click requires pixel-identical coordinates** (`msX == sClickX && msY == sClickY`) within
    300 ms (Game.cpp:31253-31254) â€” high-DPI mice make double-clicks hard; ledger candidate for a
    small tolerance. `[fix candidate]`
18. **Mixed coordinate spaces in dialog table**: most dialog rects embed `SCREENX/SCREENY`, but slots
    9, 29, 30, 44, 49, 54, 58 are raw 800Ã—600 (Game.cpp:293-543) â€” the normalization pass must
    special-case them; guide-map snap clamps to y = 547 (HUD top edge, Game.cpp:31368). `[port care]`
19. **`bInitSkillCfgList` path double-backslash**: builds `contents\\Skillcfg.txt` (Game.cpp:8239-8243)
    â€” works on Windows, would break on a strict VFS. `[fix]`
20. **Settings cascade loss**: `ReadSettings` aborts on the first missing registry value, dropping all
    later shortcuts (Game.cpp:53-95); slot 5 is never saved at all. `[replace-with-modern]`
21. **Heap-noise allocations**: `pJammer` (Wmain.cpp:158), the +1-byte Caesar-decoded `search.dll`
    name (Wmain.cpp:154-163), and `CGame::operator new` zeroing via `HeapAlloc` (Game.h:301-309) â€” the
    last silently guarantees the zero-init hundreds of uninitialized members rely on; a naive port to
    plain `new` would expose them. `[port care: explicitly initialize members]`
22. **Additive blend tables floor at 1, not 0** (Wmain.cpp:312-318): additive results can never reach
    pure black in the 5/6-bit tables. `[n/a â€” tables dropped for GPU blend]`
23. **Player animation half-rate toggle** (`m_bSpriteOmit`, MapData.cpp:1827-1836): player frame
    period is double the table value except when idle â€” easy to get wrong when porting the frame
    tables; it also gates footstep sounds (only on the omit tick, MapData.cpp:1944). `[preserve â€” core]`
24. **`UpdateScreen_OnQuit` auto-exit**: the quit screen destroys the window automatically at frame
    counter 100 (~a few seconds) even with no input (Game.cpp:25568-25573). `[document]`
25. **`Waveheader.dwDSize` trusted**: a malformed size larger than the file yields a partially-filled
    locked buffer of garbage (SoundBuffer.cpp:121-165). `[fix]`

---

## 12. the dead "CalcSocket" anti-cheat channel  `[replace-with-modern: do not port]`

Declared in Wmain.cpp:45-47 (`G_pCalcSocket = 0`, `G_bIsCalcSocketConnected = true`,
`G_dwCalcSocketTime = 0`); `WM_USER_CALCSOCKETEVENT = WM_USER+600` routes to `_CalcSocketClosed()`
which force-quits the game if it ever fires (Wmain.cpp:59-61, Game.cpp:30409-30422). `OnTimer`
contains a 5 s heartbeat sender (a 5-byte packet `[key=0][WORD 5]`, skipped when cmdline token A is
`"wisetop"`) and a watchdog that quits when `G_bIsCalcSocketConnected == false` for 5 s
(Game.cpp:4159-4187). However **nothing in this build ever creates the socket or flips the flag** â€”
`G_pCalcSocket` is only `delete`d defensively at a dozen sites. Unreachable scaffolding from when an
external "Calc.exe" companion watched the client. The `search.dll` `__FindHackingDll__` check (Â§4.1,
Â§3.2) is the live anti-cheat hook. Both are replace-with-modern: the remake rebuilds anti-cheat from
scratch (decisions.md Â§scope); the *logic to preserve* is only "fail closed on tamper", not these
byte formats.

---

## 13. window and focus handling summary  `[core-logic where it affects sim/net]`

- Borderless 800Ã—600 `WS_POPUP` window; DirectDraw exclusive fullscreen 800Ã—600Ã—16 on top of it
  (windowed mode is debug-only, 16 bpp desktop required).
- `WM_ACTIVATEAPP`: deactivate â†’ `m_bIsProgramActive = false`, unacquire mouse; activate â†’
  re-acquire, clear Ctrl flag, `m_bIsRedrawPDBGS = true`, `ChangeDisplayMode`, re-run
  `bCheckImportantFile()` + `__FindHackingDll__` (Wmain.cpp:105-126).
- `WM_SYSCOMMAND`: `SC_SCREENSAVE` and `SC_MONITORPOWER` are swallowed (Wmain.cpp:78-81).
- `WM_CLOSE`: in-game (and not `m_bForceDisconn`) â†’ start the 11 s (release) / 1 s (debug) logout
  countdown instead of closing; in `ONLOADING` â†’ `DefWindowProc` (window closes mid-load); in
  `ONMAINMENU` â†’ `ONQUIT` screen; any other mode â†’ swallowed, `return 0` (Wmain.cpp:63-76).
- While inactive the game **does not render or simulate** (only loads assets in mode 2); incoming
  socket messages still process via the message pump (a force-disconnect while minimized disconnects
  immediately, Game.cpp:38308-38320).

**Modern mapping:** SDL3 window events (`SDL_EVENT_WINDOW_FOCUS_LOST/GAINED`); the remake renders
regardless of focus (configurable), never blocks simulation/network on focus, and drops the
screensaver suppression (SDL handles it via `SDL_DisableScreenSaver` if desired).

---

## verification log

**Method:** every byte-layout/format table and wire/file format in the doc was re-checked
field-by-field against `reference/original/`; plus 30+ other factual claims spot-checked. Outcomes:

### Tables/formats verified field-by-field (all correct unless noted)
- **Game-mode constants** (Game.h:107-129): all 22 values match; no mode 16 (gap real); cursor-state
  constants 0/1/2/3 (Game.h:134-137); socket-event messages WM_USER+2000/2001 (Game.h:104-105). OK.
- **login.cfg parser** (Game.cpp:14306-14377): all four keys, prefix lengths, and constraints
  verified; `game-server-mode` commented out at 14363; missing-file â†’ `DEFAULT_IP` (not an error). OK.
  Refinement: the `game-server-mode` case-3 body still maps lanâ†’1/internetâ†’2 (would activate if the
  keyword line were uncommented) â€” clarified in Â§5.1.
- **Registry settings** (Game.cpp:42-146): `Magic` 1..100â†’vâˆ’1 (`<101`); `ShortCut0-4` 1..200â†’vâˆ’1
  (`<201`); first-missing early return; slot 5 never persisted; key path. OK.
- **PlaySound attenuation** (Game.cpp:20881-20915): formula, clamps, and `>âˆ’2000` cull verified. OK.
- **StartBGM track table** (Game.cpp:30947-30986): every prefixâ†’file mapping + Xmas override verified. OK.
- **Player frame tables** (MapData.cpp:19-44): all 10 actions' maxframe+frametime verified; doc's
  "frame count" = maxframe+1 (e.g. STOP maxframe 14 â†’ 15 frames). OK. `iDelay` rules (encumbrance/
  magic-100/frozen/haste) verified at MapData.cpp:1804-1823. OK.
- **Waveheader struct** (SoundBuffer.cpp:12-27) + `DEF_MAXSOUNDBUFFERS = 2` (SoundBuffer.h:14). OK.
- **GlobalDef.h** define table (all 14 entries) verified value-for-value; added the commented
  `DEF_4XXP_PER_LVL` fork flag that the original doc omitted.

### Errors found and fixed
- **GameRecvMsgHandler case count**: original doc said "25-case `MSGID_*` switch" â€” the switch
  (Game.cpp:3049-3143) has **23** cases. Corrected to 23 in Â§1.2.
- **Camera-shake operator precedence**: original doc wrote the offset as `rand()%(degree*2)`. The
  source is `m_iCameraShakingDegree - (rand() % m_iCameraShakingDegree*2)`, which by C precedence
  (`%` and `*` equal, left-assoc) is `degree - (rand()%degree)*2`. Corrected with an explicit note in
  Â§2.1 step 4.
- **ONAGREEMENT commented transitions**: original doc cited only Game.cpp:3293; there are **two**
  commented `//ChangeGameMode(DEF_GAMEMODE_ONAGREEMENT)` sites (3293 and 3323). Both now cited
  (Â§1.1, Â§11.3 quirk 9).
- **`__FindHackingDll__` resolution detail**: clarified that WinMain resolves it dynamically via
  `GetProcAddress` (Wmain.cpp:177) while the WM_ACTIVATEAPP path uses the statically-linked
  `dllimport` (Wmain.cpp:22, 122) â€” the original doc conflated the two call sites (Â§4.1).

### Other claims spot-checked and confirmed correct
- bInit startup order (Game.cpp:562-757), incl. the `m_cMusicVolume/m_cSoundVolume = 100` at 699-700,
  XOR-35 badword/curse decode (737-749), pak preloads (658-680).
- Wmain WinMain sequence: pJammer (158/207), search.dll +1 decode (154-163), WS_POPUP 800Ã—600 + âˆ’40
  fudge (232-243), CS flags + `cbWndExtra` (219-222), mutex-after-bInit ordering (190 vs 192-198).
- `ChangeGameMode` body + ONSELECTSERVER auto-skip (14283-14296).
- `OnTimer`: <0 early-return (4128), 8000 ms sprite-GC + keep-alive (4131-4137), 5000 ms crusade
  (4140-4143), chat/lag bug (4145-4157), CalcSocket dead block (4159-4187).
- `ReleaseUnusedSprites` 60000 ms surfaces / 30000 ms sounds (14379-14408).
- Anti-speedhack tripwire (31396-31413); `m_cCommandCount--` on motion confirm (31002-31008).
- InitDataResponseHandler position constants: `m_sPlayerX = sX+14+5`, `m_sPlayerY = sY+12+5`, view
  `(sX+7)*32âˆ’16` / `(sY+8)*32âˆ’16` (Game.cpp:40246-40259) â€” literally confirmed (see open questions).
- ENTERGAMERESTYPE_CONFIRM ignores parsed addr/port, connects to login addr + cfg port (14154-14171);
  one-shot `delete m_pLSock` (14233-14234).
- Loading progress bar `iBarWidth = m_cLoading`, `PutSpriteFastWidth(472+SCREENX, 442+SCREENY, ...)`
  (4115-4124); loading step 100 sound loops C1-24/M1-156/E1-53 + `ChangeGameMode(ONMAINMENU)` (4092-4106).
- YWSound stereo/44100/16-bit init (26-74); DInput EXCLUSIVE|FOREGROUND + delta accumulation/clamp
  (33-94).
- Potion keys Insert/Delete scan sprite 6 frames 1/2 & 3/4 (25177-25234); Ctrl+S sound cycle
  (25100-25129); Ctrl+digit magic page Ctrl+0â†’9/Ctrl+1â†’0 (25505-25514); UseShortCut index oddity
  (41842-41843) and item/magic dispatch (41884-41887).
- CalcViewPoint easing (960-991); FPS counter math (30891-30899); chat 700 ms rate-limit (30668);
  logout/restart countdowns (30836-30874); `bCheckImportantFile` size-check commented out (8214);
  `ShowReceivedString` blink `(t%400)<210` = 52.5 % + 3-pass outline (18089-18094); `ClearInputString`
  pointer-sizeof bug (18099).

### Not verified (carried forward)
- `search.dll` internals (binary-only): only the `__FindHackingDll__("CRCCHECK") == 1` contract is
  documentable â€” cannot inspect at PE level (per task constraints).
- The two Cx/jpeg screenshot libraries and the actual on-disk JPEG output were not run.
- Server-side acknowledgement of the 6-unconfirmed-command / 7-strike thresholds (cross-doc).
- The `m_DInput.m_sZ` (mouse-wheel) reset discipline across every `DrawDialogBox_*` consumer (UI scope).

---

## open questions

- **`InitDataResponseHandler` position constants** â€” now literally confirmed at Game.cpp:40246-40259:
  `m_sPlayerX = sX + 14 + 5` (= pivot+19), `m_sPlayerY = sY + 12 + 5` (= pivot+17), view
  `(sX+7)*32âˆ’16` / `(sY+8)*32âˆ’16`. Note the X/Y asymmetry (14 vs 12) mirrors the
  `iObjectFrameCounter` view-center offsets `sCenterX = .../32 + 12`, `sCenterY = .../32 + 10`
  (MapData.cpp:1640-1642) â€” both look like "half view size in tiles" with X two larger than Y. The
  exact derivation against the server's RESPONSE_INITDATA composer (does the server send pivotX/Y such
  that +19/+17 lands the player at view center?) is still owed by networking-protocol.md before porting.
- **`__FindHackingDll__` semantics**: what "CRCCHECK" verifies (process module scan? CRC of the exe?)
  is unknown â€” only the return-value contract (must be 1) is visible (Wmain.cpp:22, 122, 182).
  Replace-with-modern regardless.
- **`/egparam` â†’ `"dataq"` rewrite** (Game.cpp:602-605) and the `"wisetop"` magic token: purpose
  unknown; tokens Bâ€“E are parsed but unused â€” presumably the retail launcher passed credentials here.
- **`DEF_GAMEMODE_ONVERSIONNOTMATCH` (17) retail trigger**: this fork never enters mode 17 (dispatch
  is wired at Game.cpp:861-863 but no `ChangeGameMode(17)` exists); the wire message that triggered it
  in retail should be identified by networking-protocol.md.
- **`m_iNetLagCount`/`m_cCommandCount` thresholds vs. server**: whether the server tolerates 6
  unconfirmed motions or fewer (server-core scope) â€” needed to confirm these are the binding constants.
- **Mouse-wheel `m_sZ` persistence across consumers** (UI scope): `m_sZ` holds the last nonzero wheel
  delta until the next motion; some paths reset it (`m_DInput.m_sZ = 0`, Game.cpp:4194), others may
  not â€” whether stale values can scroll a dialog twice was not traced through every `DrawDialogBox_*`.
- **System-menu volume sliders** (UI scope): `m_cSoundVolume`/`m_cMusicVolume` are init to 100 and
  never persisted; whether the sys-menu sliders mutate them at runtime lives in the dialog batch
  (Game.cpp:32517-37867).
- **`timeGetTime()` 49.7-day wraparound**: no handling anywhere; assumed irrelevant for a session but
  unverified for long-running observer sessions.
- **`DEF_USING_WIN_IME` path** (RichEdit/Korean IME, Game.cpp:18114-18128, 934-956): compiled out in
  this build; only summarized, not traced.
- **`WM_CLOSE` during `ONLOADING`**: `DefWindowProc` destroys the window mid-load while `CSprite`
  constructors may still hold the pak file handle (Game.cpp:658-680 pattern: `CreateFile` â†’
  `new CSprite` â†’ `CloseHandle`); whether this leaks the handle was not traced.
