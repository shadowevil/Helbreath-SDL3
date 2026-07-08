# client-core â€” application skeleton, game modes, timing, input, audio

Analysis of the original client's application core: `reference/original/Client/Wmain.cpp` (371 lines, WinMain +
message pump), the mode/state machinery and per-mode update functions inside
`reference/original/Client/Game.cpp` (~44.5k lines, class `CGame`), frame timing, input capture, the
DirectSound audio stack (`YWSound.cpp`, `SoundBuffer.cpp`), window/focus handling, and client-side
configuration.

Build variant note: this source is **not** the 1999 Siementech tree but the community
"3.51 / 3.82" client by Diuuude & Snoopy81 based on Cleroth's work
(reference/original/Client/GlobalDef.h:1-10). All findings below are from this tree.

---

## 1. compile-time configuration (GlobalDef.h)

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
| `DEF_SELECTSERVER` | **off** | server-select screen (mode 20) is bypassed, see Â§5 |
| `DEF_USE_LOGIN` | on | read `contents\login.cfg`; otherwise compiled-in IPs via `bReadIp()` |
| `DEF_COMMA_GOLD` | on | gold rendered with thousands separators |
| `DEF_USING_WIN_IME` | **off** | RichEdit-based IME input path (Korean); off â†’ raw `WM_CHAR` path |
| `DEF_WINDOWED_MODE` | **off** (force-undefined outside `_DEBUG`, GlobalDef.h:48-50) | windowed DirectDraw mode |

Other core limits from `reference/original/Client/Game.h`: `DEF_MAXSPRITES 25000`, `DEF_MAXTILES 1000`,
`DEF_MAXEFFECTSPR 300`, `DEF_MAXSOUNDEFFECTS 200`, `DEF_MAXEFFECTS 300`, `DEF_MAXCHATMSGS 500`,
`DEF_MAXITEMS 50` (inventory), `DEF_MAXBANKITEMS 121`, `DEF_SOCKETBLOCKLIMIT 300`,
`DEF_DOUBLECLICKTIME 300` (ms), 61 dialog-box slots (Game.h:752-754).

**Modern mapping:** all of these become named constants in `shared/game` (limits shared with the
server where they describe wire content) or entries in a client `settings.json`. `SCREENX/SCREENY`
die entirely per design/decisions.md (new client is native 640Ã—480, coordinates normalized).

---

## 2. process startup and shutdown (Wmain.cpp)

### 2.1 WinMain sequence (Wmain.cpp:151-215)

1. `srand(time(0))`; allocate `pJammer = new char[(rand()%100)+1]` â€” a 1â€“100 byte heap allocation
   that is never used and freed at exit (Wmain.cpp:158, 207). Pure anti-RE noise.
2. Construct the global `CGame` (`G_pGame = new CGame`, Wmain.cpp:159).
3. Anti-hack DLL check: the string `"rd`qbg-ckk"` is decoded by adding **+1 to every byte** â†’
   `"search.dll"` (Wmain.cpp:154-163). `LoadLibrary("search.dll")`, resolve export
   `__FindHackingDll__`, call it with `"CRCCHECK"`; anything but return value `1` exits
   (Wmain.cpp:165-185). The DLL ships next to the exe (`reference/original/Helbreath/search.dll`).
4. Window class name is instance-derived: `sprintf(szAppClass, "Client-I%d", hInstance)`
   (Wmain.cpp:186).
5. `InitApplication` registers the class with `CS_HREDRAW|CS_VREDRAW|CS_OWNDC|CS_DBLCLKS` and
   `cbWndExtra = sizeof(int)` (Wmain.cpp:217-230).
6. `InitInstance` creates a **borderless `WS_POPUP` 800Ã—600 window** centered on
   `GetSystemMetrics(SM_CXFULLSCREEN)/2` with a `-40`px vertical fudge when `cy > 340`
   (Wmain.cpp:232-243). Title: `"Helbreath"`.
7. `Initialize(lpCmdLine)` (Wmain.cpp:292-326):
   - `WSAStartup` requesting WinSock **2.2** (error text says "Winsock-V1.1", Wmain.cpp:300);
   - `G_pGame->bInit(...)` (Â§3) â€” failure posts `WM_QUIT`;
   - `G_mmTimer = _StartTimer(1000)` â€” a **1000 ms periodic multimedia timer** (`timeSetEvent`,
     `timeBeginPeriod(caps.wPeriodMin)`, Wmain.cpp:273-278) whose callback only does
     `PostMessage(G_hWnd, WM_USER_TIMERSIGNAL, wID, 0)` (Wmain.cpp:268-270); the window proc routes
     that to `CGame::OnTimer()` (Â§7.2);
   - builds four global blend lookup tables (Â§2.3).
8. Single-instance guard (**release builds only**): named mutex `"0543kjg3j31%"`; if
   `OpenMutex` succeeds another client is running â†’ message box and exit (Wmain.cpp:192-198).
   Note this happens *after* `bInit` already created DirectX objects.
9. `EventLoop()` (Â§4). On return: release mutex, `delete[] pJammer`, `delete G_pGame`.

### 2.2 shutdown

`WM_DESTROY` â†’ `OnDestroy()` (Wmain.cpp:260-266): clears `m_bIsProgramActive`, stops the MM timer
(`timeKillEvent` + `timeEndPeriod`, Wmain.cpp:281-289), calls `CGame::Quit()` (writes registry
settings, frees every sprite/sound/list member and sockets â€” Game.cpp:759-845), `WSACleanup()`,
`PostQuitMessage(0)`.

There are three distinct quit paths into `WM_DESTROY`: the quit screen (Â§5, mode âˆ’1), ESC/Enter on
that screen, and `DEF_XSOCKEVENT_CRITICALERROR` on the game socket which sends `WM_DESTROY`
directly (Game.cpp:1907-1915).

### 2.3 global blend tables built at startup (Wmain.cpp:29-36, 309-325)

```c
for (iX = 0; iX < 64; iX++)
for (iY = 0; iY < 510; iY++) {
    iSum = iX + (iY - 255);
    if (iSum <= 0)  iSum = 1;          // note: floor is 1, not 0
    if (iSum >= 31) iSum = 31;
    G_iAddTable31[iX][iY] = iSum;      // 5-bit channel saturating add
    ... same with 63 â†’ G_iAddTable63   // 6-bit channel
    // transposed "max" variants:
    if      ((iY-255) < iX)  G_iAddTransTable31[iY][iX] = iX;
    else if ((iY-255) > 31)  G_iAddTransTable31[iY][iX] = 31;
    else                     G_iAddTransTable31[iY][iX] = iY-255;
    ... same with 63 â†’ G_iAddTransTable63
}
```

`G_iAddTable31/63[src][dst+255]` = `clamp(src + dst, 1, 31|63)` (used for RGB565/555 additive
sprite tinting); `G_iAddTransTable31/63[v+255][x]` = `clamp(max(x, v), x, 31|63)`. The `long
G_lTransG100/70/50/25/2` and `G_lTransRB*` tables declared at Wmain.cpp:32-36 are filled by
`DXC_ddraw` (`_CalcMaxValue`/`_CalcMinValue` â€” covered by the client-rendering-io doc). The
lower clamp of **1 instead of 0** means additive results can never be channel-black.

**Modern mapping:** all lookup tables disappear â€” SDL3 GPU blend modes
(`SDL_BLENDMODE_ADD` + alpha-mod) replace the CPU per-pixel math (already settled in
design/decisions.md Â§engine transparency).

---

## 3. CGame::bInit â€” startup order and config loading (Game.cpp:562-757)

Order matters; any failure shows a MessageBox and aborts:

1. Command-line parsing: tokenized on `"&= ,\t\n"` into `G_cCmdLineTokenA..E` (Game.cpp:571-596);
   token A lowercased; if A begins `/egparam` it is replaced with literal `"dataq"`
   (Game.cpp:602-605). Token A non-empty changes logout/disconnect to fully quit instead of
   returning to the main menu (Game.cpp:30855-30857, 23482-23486) â€” i.e. "launched from a
   launcher" mode. The special value `"wisetop"` suppresses the (dead, Â§13) CalcSocket heartbeat
   (Game.cpp:4175). Tokens Bâ€“E are parsed but **never read anywhere** (vestigial).
2. `m_bSoundFlag = m_DSound.Create(m_hWnd)` â€” DirectSound init (Â§9.1); failure is non-fatal,
   it just disables all audio. `m_bMusicStat = m_bSoundStat = m_bSoundFlag` (Game.cpp:610-611).
3. `bCheckImportantFile()` (Game.cpp:8201-8221): existence check of `CONTENTS\badword.txt`
   (release only) and `SPRITES\TREES1.PAK`. A former size check (`!= 2945524`) is commented out.
   This is also re-run on **every window activation** (Wmain.cpp:117-121).
4. `_bDecodeBuildItemContents()` â€” crafting recipes (`contents` text, outside core scope).
5. `bReadLoginConfigFile("contents\\login.cfg")` (Â§3.1) â€” only because `DEF_USE_LOGIN` is set;
   `#else` branch calls `bReadIP()` which copies the compiled-in defaults (Game.cpp:14298-14304).
6. `bReadItemNameConfigFile()` (ItemName.cfg), `bInitMagicCfgList()` (MAGICCFG.TXT),
   `bInitSkillCfgList()` (Skillcfg.txt; note the path is built as `"contents\\\\Skillcfg.txt"` â€”
   a double backslash, harmless on Windows â€” Game.cpp:8239-8243).
7. `m_DDraw.bInit(hWnd)` â€” DirectDraw exclusive fullscreen **800Ã—600Ã—16**
   (DXC_ddraw.cpp:57-80, `SetDisplayMode(res_x=800, res_y=600, 16, 0, 0)`), or windowed when
   `DEF_WINDOWED_MODE` (debug only). Failure text: "This program requires DirectX7.0a!".
8. `m_DInput.bInit(hWnd, hInst)` â€” DirectInput mouse (Â§8.2).
9. Pre-load of UI paks needed before the loading screen itself: `New-Dialog.pak` sprite 0
   (loading screen), `interface2.pak` sprites 0-3 (incl. both sprite fonts), `sprfonts.pak`
   (Game.cpp:658-680).
10. `m_pMapData = new CMapData(this)` â€” allocates the 700+ MB-of-code-sized tile state and the
    animation frame tables (Â§6.2).
11. Color tables for item/name tinting via `ColorTransfer` into `m_wR/G/B[16]` and weapon-glow
    `m_wWR/WG/WB[16]` (exact RGB triplets at Game.cpp:702-729).
12. Release builds only: `CGameMonitor` + `badword.txt`/`Curse.txt` lists. Both files are
    **XOR-35 obfuscated** on disk: `_iConvertFileXor(src, tmp, 35)` decodes to a temp file which
    is parsed then deleted (Game.cpp:733-751).
13. `_LoadGameMsgTextContents()` â€” `contents\GameMsgList.txt` (all in-game event strings).

The constructor `CGame::CGame()` (Game.cpp:148-557) seeds `rand`, calls `ReadSettings()` (Â§12.1),
zeroes every pointer array, sets `m_cGameMode = DEF_GAMEMODE_ONLOADING`, `m_cMusicVolume =
m_cSoundVolume = 100` is set later in bInit (Game.cpp:699-700), and hard-codes the position/size of
all 61 dialog boxes (Game.cpp:245-543). Most dialog rects add `SCREENX/SCREENY`, but several are
stored in raw 800Ã—600 screen space: guide map `[9]` at `(799-128, 0)` (Game.cpp:293-296), gauge
panel `[29]` at `(0, 434)` (Game.cpp:414-417), icon panel `[30]` at `(0, 548)` size 799Ã—52
(Game.cpp:420-423), upgrade window `[44]` at `(380,180)`, upgrade-all `[49]` at `(185,100)`,
enchant dialogs `[54]`/`[58]` at `(140,110)` (Game.cpp:498-543). The coordinate-normalization pass
mandated by design/decisions.md must treat these two families differently.

`CGame` also overloads `operator new/delete` to use `HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY)`
/ `HeapFree(..., HEAP_NO_SERIALIZE)` (Game.h:301-309) â€” i.e. the whole object is zero-initialized
by allocation, which the code silently relies on for any member not explicitly initialized.

### 3.1 contents\login.cfg (client network config)

Parser: `bReadLoginConfigFile` (Game.cpp:14306-14377). Token-split on `"= ,\t\n"`; recognized keys
(`memcmp`-prefix matched):

| key | effect | constraint |
|---|---|---|
| `log-server-address` | `m_cLogServerAddr` | length â‰¤ 15 else fall back to defaults |
| `log-server-port` | `m_iLogServerPort` | `atoi` â‰  0 else defaults |
| `game-server-port` | `m_iGameServerPort` | none (`atoi`, 0 accepted!) |
| `game-server-mode` | **commented out** (Game.cpp:14363) | `m_iGameServerMode` stays 2 = INTERNET |

Any parse failure silently falls back to `DEF_SERVER_IP`/`DEF_SERVER_PORT`/`DEF_GSERVER_PORT`
(label `DEFAULT_IP`, Game.cpp:14371-14376). A missing file is **not an error** â€” defaults are used
and `bInit` continues. Sample files: `reference/original/CONTENTS/LOGIN.CFG` (127.0.0.1 / 2500 / 9907) and a
stale variant in `reference/original/Client/LOGIN.CFG` still documenting the dead `game-server-mode` key.

**Modern mapping:** one `settings.json` (nlohmann/json) under `bin/client/`, schema-validated, no
silent fallback â€” log an explicit "using defaults" line. The address/port pair feeds `shared/net`.

---

## 4. event loop and frame pacing (Wmain.cpp:246-258)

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
- **Active:** `UpdateScreen()` is called as fast as possible â€” there is no sleep. Pacing comes from
  two places only: (a) `DXC_ddraw::iFlip()` (DirectDraw `Flip`, blocks on vblank in exclusive
  fullscreen), and (b) in-game frame skipping (Â§6) where nothing is drawn and no flip happens â†’
  the loop **busy-spins at 100 % CPU** between animation ticks.
- **Inactive:** `WaitMessage()` blocks (0 % CPU) â€” except while in mode `ONLOADING`, where asset
  loading continues headless via `UpdateScreen_OnLoading(false)` (no progress bar drawn).
- `UpdateScreen()` (Game.cpp:848-957) stamps `G_dwGlobalTime = timeGetTime()` once per call and
  dispatches on `m_cGameMode` (Â§5). An `#ifdef DEF_USING_WIN_IME` tail polls
  `GetAsyncKeyState(VK_RETURN/VK_TAB/VK_LEFT)` for edge detection (disabled in this build).

**Modern mapping:** per design/decisions.md the remake uses a fixed-timestep accumulator with a
non-blocking network pump every frame and present as the only blocking point. The original's
"render only when an animation frame advanced" optimization (Â§6) becomes unnecessary â€”
simulation ticks at fixed Hz, rendering interpolates, and the GPU redraws every frame.

---

## 5. the game-mode state machine

`m_cGameMode` (a `char`) + `ChangeGameMode(cMode)` (Game.cpp:14283-14296):

```c
m_cGameMode = cMode; m_cGameModeCount = 0; m_dwTime = G_dwGlobalTime;
#ifndef DEF_SELECTSERVER     // active in this build
if (cMode == DEF_GAMEMODE_ONSELECTSERVER) {   // server select is skipped:
    strcpy(m_cWorldServerName, NAME_WORLDNAME1);   // "WS1"
    m_cGameMode = DEF_GAMEMODE_ONLOGIN;
}
#endif
```

Three pieces of state are the whole mechanism:
- `m_cGameMode` â€” current mode;
- `m_cGameModeCount` â€” frames spent in the mode; `0` triggers one-time entry initialization in
  every `UpdateScreen_On*`; it is then incremented and clamped (20 in game, 100 or 120 elsewhere)
  and doubles as the fade-in timer (e.g. `DrawShadowBox` over the whole screen for the first
  2/6 frames â€” Game.cpp:30879-30880);
- `m_dwTime` â€” set on mode change **and on every received packet**
  (Game.cpp:1009, 13682), so it means "time of last progress"; all connect timeouts measure
  against it.

### 5.1 mode table (Game.h:107-129)

| # | constant | update function (Game.cpp) | notes |
|---|---|---|---|
| âˆ’2 | `DEF_GAMEMODE_NULL` | none â€” `UpdateScreen` falls through | used right before `WM_DESTROY` |
| âˆ’1 | `ONQUIT` | `UpdateScreen_OnQuit` :25524 | credits/quit screen; auto-destroys window at `m_cGameModeCount==100`; ESC/Enter/click quit immediately |
| 0 | `ONMAINMENU` | `UpdateScreen_OnMainMenu` :3200 | 3 buttons: login / new account / quit |
| 1 | `ONCONNECTING` | `UpdateScreen_OnConnecting` :23314 | spins while `XSocket` connects; ESC honored only after 1000 ms (line 23332) |
| 2 | `ONLOADING` | `UpdateScreen_OnLoading` :3390 | asset loading state machine (Â§5.3); initial mode |
| 3 | `ONWAITINGINITDATA` | `UpdateScreen_OnWaitInitData` :23412 | between INITPLAYER confirm and INITDATA; ESC after 7000 ms |
| 4 | `ONMAINGAME` | `UpdateScreen_OnGame` :30448 | the game (Â§6) |
| 5 | `ONCONNECTIONLOST` | `UpdateScreen_OnConnectionLost` :23458 | stops BGM/rain; after 5000 ms â†’ main menu (or ONQUIT when launched with cmdline token) |
| 6 | `ONMSG` | `UpdateScreen_OnMsg` :14242 | shows `m_cMsg` text 1500 ms then main menu |
| 7 | `ONCREATENEWACCOUNT` | `UpdateScreen_OnCreateNewAccount` :24229 | `DEF_MAKE_ACCOUNT` only |
| 8 | `ONLOGIN` | `UpdateScreen_OnLogin` :24648 | account/password entry (Â§5.2) |
| 9 | `ONQUERYFORCELOGIN` | `UpdateScreen_OnQueryForceLogin` :25591 | "Character on Use" â†’ force-disconnect or back |
| 10 | `ONSELECTCHARACTER` | `UpdateScreen_OnSelectCharacter` :19963 | 4 slots; enter-game/new/delete/password/back |
| 11 | `ONCREATENEWCHARACTER` | `UpdateScreen_OnCreateNewCharacter` :23601 | stat allocation, gender/skin/hair |
| 12 | `ONWAITINGRESPONSE` | `UpdateScreen_OnWaitingResponse` :25882 | generic waiting screen after a request was sent |
| 13 | `ONQUERYDELETECHARACTER` | `UpdateScreen_OnQueryDeleteCharacter` :25970 | confirm delete; `m_wEnterGameType` holds the slot number (1-4) |
| 14 | `ONLOGRESMSG` | `UpdateScreen_OnLogResMsg` :27882 | login-result message screen; `m_cMsg` holds a 2-char message code |
| 15 | `ONCHANGEPASSWORD` | `UpdateScreen_OnChangePassword` :28743 | password change form |
| 17 | `ONVERSIONNOTMATCH` | `UpdateScreen_OnVersionNotMatch` :29360 | **unreachable** â€” no `ChangeGameMode(17)` exists in this build |
| 18 | `ONINTRODUCTION` | none | **dead** â€” constant defined, never used |
| 19 | `ONAGREEMENT` | `UpdateScreen_OnAgreement` :24118 | **dead** â€” dispatch commented out (Game.cpp:852-854) and the only transition commented (Game.cpp:3293) |
| 20 | `ONSELECTSERVER` | `UpdateScreen_OnSelectServer` :24813 | bypassed by `ChangeGameMode` (above); code remains (2 world buttons) |
| 21 | `ONINPUTKEYCODE` | none | **dead**; only the log-response handler for keycode results exists (Game.cpp:14200-14210) |

`m_cMsg[0]` doubles as a sub-mode selector inside `ONCONNECTING` (which background to draw:
`'0'`=new-account form, `'1'`=login form, `'2'`=new-char form, `'3'`/`'4'`=select-char, `'5'`=blank
â€” Game.cpp:23365-23392), and on `ONLOGRESMSG` the 2-character code (`"11"`, `"33"`, `"7L"`, ...)
selects the localized message text.

### 5.2 connection flow (happy path)

```
ONMAINMENU â†’ [click Login] â†’ ONSELECTSERVER (auto-skipped) â†’ ONLOGIN
  â†’ enter name/password â†’ new XSocket(m_hWnd, 300); bConnect(addr, port, WM_USER_LOGSOCKETEVENT);
     bInitBufferSize(30000); m_dwConnectMode = MSGID_REQUEST_LOGIN â†’ ONCONNECTING   (Game.cpp:24721-24729)
  â†’ FD_CONNECT â‡’ ConnectionEstablishHandler(DEF_SERVERTYPE_LOG) â‡’ sends the request selected by
     m_dwConnectMode and switches to ONWAITINGRESPONSE                              (Game.cpp:3146-3181)
  â†’ LOGRESMSGTYPE_CONFIRM â‡’ parse character list â‡’ ONSELECTCHARACTER               (Game.cpp:13810-13935)
  â†’ pick char â‡’ reconnect login socket with m_dwConnectMode=MSGID_REQUEST_ENTERGAME,
     m_wEnterGameType=DEF_ENTERGAMEMSGTYPE_NEW                                      (Game.cpp:20040-20051)
  â†’ ENTERGAMERESTYPE_CONFIRM â‡’ server sends game-server addr+port+name, but the client connects to
     m_cLogServerAddr : m_iGameServerPort (cfg values) instead â€” received addr/port ignored
     (Game.cpp:14154-14170) â‡’ game socket created with WM_USER_GAMESOCKETEVENT
  â†’ FD_CONNECT â‡’ ConnectionEstablishHandler(DEF_SERVERTYPE_GAME) â‡’ MSGID_REQUEST_INITPLAYER,
     ONWAITINGRESPONSE â†’ confirm â‡’ MSGID_REQUEST_INITDATA, ONWAITINGINITDATA       (Game.cpp:3183-3197)
  â†’ MSGID_RESPONSE_INITDATA â‡’ InitDataResponseHandler: resets per-session state, parses player
     object id/appearance/status/map name, opens "mapdata\<map>.amd", places player at
     (pivotX+19, pivotY+17), view at ((pivotX+7)*32-16, (pivotY+8)*32-16), starts weather,
     ChangeGameMode(ONMAINGAME)                                                     (Game.cpp:40062-40295)
```

Misc rules discovered on the way:
- Every login-server exchange is **one-shot**: `LogResponseHandler` unconditionally
  `delete m_pLSock; m_pLSock = 0;` after handling any response (Game.cpp:14233-14234).
- All connect sites use `m_iLogServerPort + (rand() % 1)` â€” `rand()%1` is always 0; a vestige of a
  multi-port login cluster (Game.cpp:20041, 24722, 24786, 25668, ...).
- Socket events arrive as window messages: `XSocket` uses `WSAAsyncSelect(sock, hwnd, uiMsg,
  FD_CONNECT|FD_READ|FD_WRITE|FD_CLOSE)` (XSocket.cpp:181); `WM_USER_GAMESOCKETEVENT = WM_USER+2000`,
  `WM_USER_LOGSOCKETEVENT = WM_USER+2001` (Game.h:104-105) â†’ `OnGameSocketEvent` /
  `OnLogSocketEvent` (Game.cpp:993-1033, 13667-13702) which translate
  `DEF_XSOCKEVENT_*` (XSocket.h:31-46) into mode changes:
  `READCOMPLETE` â†’ `GameRecvMsgHandler(size, ptr)` (a 25-case `MSGID_*` switch, Game.cpp:3049-3143)
  and `m_dwTime = G_dwGlobalTime`; `SOCKETCLOSED`/`SOCKETERROR` â†’ `ONCONNECTIONLOST`;
  `CRITICALERROR` â†’ silent socket teardown (and for the game socket inside the in-game send path,
  a direct `WM_DESTROY` â€” Game.cpp:1907-1915).

### 5.3 loading state machine (mode 2)

`UpdateScreen_OnLoading(bActive)` (Game.cpp:3390-4110) is a 26-step `switch (m_cLoading)` with
case labels 0,4,8,...,100; each call performs one step (a batch of `MakeSprite`/`MakeTileSpr`/
`MakeEffectSpr` pak loads, Game.cpp:3345-3388) and sets `m_cLoading` to the next label. When
`bActive`, `UpdateScreen_OnLoading_Progress()` (Game.cpp:4115-4124) first draws the loading dialog
and a progress bar whose **pixel width equals `m_cLoading`** (0â€“100 px,
`PutSpriteFastWidth(472+SCREENX, 442+SCREENY, 1, iBarWidth, ...)`).
Step 100 loads effect sprites plus all sounds (Â§9.3) and ends with
`ChangeGameMode(DEF_GAMEMODE_ONMAINMENU)` (Game.cpp:4106).
Sprite objects are created lazily â€” `CSprite` construction stores pak offsets; pixel surfaces load
on first draw and are evicted again by `ReleaseUnusedSprites` (Â§7.2).

**Modern mapping:** modes map 1:1 onto a `GameScreen` interface (enter/update/draw/exit) driven by
a screen-stack or a small enum FSM; dead modes 17/18/19/21 are dropped; the loading chain becomes
an asset-manifest-driven async loader with a real progress fraction; one-shot login connections
are preserved at the wire level (byte compatibility) but expressed as request/response futures in
`shared/net`.

---

## 6. in-game frame loop, timing and FPS regulation

### 6.1 UpdateScreen_OnGame (Game.cpp:30448-30945) â€” control flow per call

1. First frame in mode: clear backbuffer, reset `m_dwFPStime/m_dwCheckConnTime/m_dwCheckSprTime/
   m_dwCheckChatTime`, `m_sFrameCount = 0`, `StartBGM()` (Game.cpp:30460-30466).
2. Poll mouse (`m_DInput.UpdateMouseState`), stamp `m_dwCurTime = timeGetTime()`.
3. Enter handling: chat input start/finish, guild-name and drop-amount input dialogs
   (Game.cpp:30475-30677). Sending chat is rate-limited to one message per **700 ms**
   (`dwPrevChatTime`, Game.cpp:30668).
4. Camera shake: while `m_iCameraShakingDegree > 0`, view point gets
   `Â± (degree âˆ’ rand()%(degree*2))` on both axes and the degree decrements once per rendered
   frame (Game.cpp:30682-30687).
5. World rendering â€” all gated by `if (iUpdateRet != 0)`: `DrawBackground`, `DrawEffectLights`,
   `DrawObjects`, `DrawEffects`, `DrawWhetherEffects`, `DrawChatMsgs`, dialog boxes, event list,
   dragged item + tooltip, top message, FPS overlay, then `iFlip()` (`RestoreSprites()` on
   `DDERR_SURFACELOST`) (Game.cpp:30696-30907). Hard-coded map-effect overlays for map indices
   25/26/27 (druncncity bubbles, infernia fires) and the apocalypse gate run *outside* the
   `iUpdateRet` gate (Game.cpp:30711-30727, 30810-30814).
6. Logout/restart countdowns (Â§6.4).
7. **The frame gate:** `iUpdateRet = m_pMapData->iObjectFrameCounter(...)` (Â§6.2), then
   `bEffectFrameCounter()` (effect animation; if it advanced anything while `iUpdateRet == 0`, the
   ret is forced to âˆ’1 â€” Game.cpp:30910-30912).
8. `iUpdateRet == 2` (own action animation completed) â†’ `m_bCommandAvailable = true;
   m_dwCommandTime = 0;` (Game.cpp:30913-30916).
9. `CommandProcessor(...)` â€” input â†’ commands (Â§8.3). Mouse tile index passed as
   `((sDivX+sPivotX)*32 + sModX + msX âˆ’ 17)/32 + 1` per axis (Game.cpp:30917).
10. View point restore + `CalcViewPoint()` easing (Â§6.3); observer-mode camera repeats the easing
    every 25 ms (Game.cpp:30924-30929); `m_iDrawFlag` ping-pongs 0â†”25 once per player frame
    (crusade flag animation, Game.cpp:30931-30943).

### 6.2 frame gating â€” CMapData::iObjectFrameCounter (MapData.cpp:1621-3649)

Return value contract (consumed in Â§6.1):

| ret | meaning |
|---|---|
| 0 | nothing animated â†’ **frame is skipped entirely** (no draw, no flip) |
| âˆ’1 | some visible object/effect advanced a frame â†’ redraw |
| 1 | the local player advanced an animation frame |
| 2 | the local player's current action finished â†’ command pipeline unlocked |

Timing rules inside:
- Forced redraw floor: a function-static `S_dwUpdateTime`; `bAutoUpdate = (now âˆ’ S_dwUpdateTime) > 40`
  forces ret âˆ’1 even if nothing moved (MapData.cpp:1647, 3642-3646) â†’ **minimum ~25 Hz redraw**.
- Dynamic objects (firewalls, poison clouds, fish...) tick on a separate 100 ms clock
  (`dynObjsNeedUpdate = (now âˆ’ m_dwDOframeTime) > 100`, MapData.cpp:1646, 3647).
- Corpse fade frames tick every 150 ms (MapData.cpp:1788).
- Per-object animation period = `m_stFrame[ownerType][action].m_sFrameTime + iDelay` where
  `iDelay = (status & 0x000F) * 12` for ATTACK/ATTACKMOVE (encumbrance nibble),
  `âˆ’17` for MAGIC at skill mastery 100, `+frameTime>>2` when frozen (`status & 0x40`),
  `âˆ’runFrameTime/2.3` when hasted (`status & 0x40000`) (MapData.cpp:1804-1823).
- Player types 1â€“6 advance their frame only every **second** elapsed period except in STOP
  (`m_bSpriteOmit` toggle, MapData.cpp:1827-1836) â€” i.e. effective player animation period is 2Ã—
  the table value for non-idle actions.
- Frame tables (`CMapData` ctor, MapData.cpp:19-44 for players): players (types 1-6):
  STOP 15 frames @32 ms; MOVE 8 @`38/1.1`â†’34 ms; RUN 8 @`21/1.1`â†’19 ms; ATTACK 8 @`41/1.1`â†’37 ms;
  ATTACKMOVE 13 @38 ms; MAGIC 16 @40 ms; GETITEM 4 @50 ms; DAMAGE 8 @32 ms; DAMAGEMOVE 4 @24 ms;
  DYING 13 @40 ms. (The `/1.1` divisions truncate into a `short`.) Monster types 10+ each have
  their own table entries (MapData.cpp:48 onward).
- When the local player's frame advances, the overshoot beyond the nominal period is stored in
  `m_dwFrameAdjustTime` (MapData.cpp:1845-1847) and **added to the effect clock**
  (`bEffectFrameCounter`, Game.cpp:14617-14618) so effects keep pace when rendering stutters.
- The same loop is also the **footstep/monster-sound scheduler**: e.g. players moving play
  `'C'` 8 at frames 1 and 5 (only on the `bSpriteOmit` tick), each monster type plays its move
  sound at frame 1, attack sounds per type, etc. Pan is positional: `lPan = âˆ’(sCenterX âˆ’ dX) * 800`
  and distance `sDist = (|cxâˆ’dX| + |cyâˆ’dY|)/2` (MapData.cpp:1651-1652, 1944-2019, 3631-3634).

`bEffectFrameCounter` (Game.cpp:14610+) iterates `m_pEffectList[300]`; each `CEffect` has its own
`m_dwFrameTime` period and advances when `m_dwCurTime + m_dwFrameAdjustTime` passes it.

### 6.3 camera easing â€” CalcViewPoint (Game.cpp:960-991)

Per rendered frame and axis: let `d = viewPoint âˆ’ viewDst`, `v = m_sViewDX` (persistent velocity).
If `|d| < |v|` snap to destination and zero `v`; else `v` steps Â±1 toward the destination sign
(zeroed when `d == 0`), clamped to Â±2 once `|d| < 40`, then `viewPoint += v`. The destination
`m_sViewDst*` follows the player tile (`(x+7)*32âˆ’16` style anchors set in
`InitDataResponseHandler`/motion handlers).

### 6.4 in-game countdowns

- **Logout:** `m_cLogOutCount` (âˆ’1 idle). Set to 11 (release) / 1 (debug) by `WM_CLOSE` while
  in-game unless `m_bForceDisconn` (Wmain.cpp:63-73); set to 1 via Shift+ESC in observer mode; set
  to 10/11 by the sys-menu logout button. Decrements once per second
  (`m_dwLogOutCountTime`, Game.cpp:30836-30842); at 0: delete socket, stop rain loop + BGM, go to
  `ONQUIT` (cmdline-token launch) or `ONMAINMENU` (Game.cpp:30844-30859). ESC cancels
  (`m_cLogOutCount = âˆ’1`) unless the server forced the disconnect (Game.cpp:25391-25396).
- **Restart (after death):** `m_cRestartCount` 5â†’0 once per second, then sends
  `MSGID_REQUEST_RESTART` (Game.cpp:30862-30874).
- **Server force-disconnect:** `NotifyMsg_ForceDisconn` sets `m_bForceDisconn = true` and a 5 s
  countdown if the window is active, otherwise disconnects instantly (Game.cpp:38300-38321).

### 6.5 FPS counter (display only)

`m_sFrameCount += 256` per **rendered** frame, `+= 1` per skipped iteration; once per second
`m_sFPS = m_sFrameCount >> 7` (so rendered frames count double and 128 skipped iterations count
as 1 "fps"), and then `if (m_sFPS < 10) m_sFPS += 6` (Game.cpp:30891-30899). Toggled by the
`/fps`-style local chat command setting `m_bShowFPS`. The number shown is therefore roughly
2Ã— the real rendered-frame rate, with a +6 floor fudge â€” not a real measurement.

**Modern mapping:** fixed-timestep sim (e.g. the original's effective cadences â€” 40 ms world
floor, per-action animation periods â€” become data); rendering decoupled and interpolated; a real
frame counter. The `m_dwFrameAdjustTime` catch-up hack disappears under an accumulator. The
animation period tables must be ported **verbatim** (they are gameplay-visible: attack/move pacing
is animation-gated, Â§8.3).

---

## 7. timers

### 7.1 clock sources

Everything uses `timeGetTime()` (`winmm`, ms since boot, wraps after 49.7 days â€” never handled).
Named snapshots:

| variable | written | meaning |
|---|---|---|
| `G_dwGlobalTime` | top of `UpdateScreen` (Game.cpp:849) | frame timestamp for draws/blinks |
| `m_dwCurTime` | inside `UpdateScreen_OnGame` (Game.cpp:30473) | game-logic timestamp (chat, effects) |
| `m_dwTime` | `ChangeGameMode` + every received packet | "last progress" for timeouts |
| `m_dwCommandTime` | every sent motion command (Â§8.3) | anti-speedhack reference |
| `m_dwCheckSprTime/-ConnTime/-ChatTime` | OnTimer cadences (Â§7.2) | |

### 7.2 OnTimer â€” the 1 Hz housekeeping tick (Game.cpp:4126-4188)

Driven by the multimedia timer message (Â§2.1). Skipped entirely when `m_cGameMode < 0`.

- Every **8000 ms** (`m_dwCheckSprTime`), except while loading: `ReleaseUnusedSprites()` (only if
  active) and, if the game socket is up, send `MSGID_COMMAND_CHECKCONNECTION` (keep-alive)
  (Game.cpp:4131-4137). `ReleaseUnusedSprites` (Game.cpp:14379-14408) frees the DirectDraw surface
  of any sprite/tile/effect sprite not referenced for **60000 ms** and releases sound buffers idle
  for **30000 ms** (looping ones exempt).
- In-game only:
  - every **5000 ms**: if crusade is running and the player has no duty, pop the crusade-job
    dialog (Game.cpp:4140-4143);
  - chat/lag check: when `(now âˆ’ m_dwCheckChatTime) > 2000`, set `m_dwCheckChatTime = m_dwTime`
    (**bug â€” see quirks #2**), `ReleaseTimeoverChatMsg()`, and if `m_cCommandCount >= 6`
    increment `m_iNetLagCount`; at `m_iNetLagCount >= 7` force `ONCONNECTIONLOST`
    (Game.cpp:4145-4157). `m_cCommandCount` is the in-flight unconfirmed-motion counter
    (incremented per sent motion, decremented by `DEF_OBJECTMOTION_CONFIRM`,
    Game.cpp:31002-31004).
  - CalcSocket heartbeat (dead code, Â§13) every 5000 ms.

**Modern mapping:** replace message-pump timer with engine-tick scheduled tasks; keep-alive and
lag thresholds (6 unconfirmed commands, 7 strikes) must be replicated exactly for wire fidelity.

---

## 8. input capture and routing

### 8.1 keyboard

Path: `WndProc` (Wmain.cpp:87-103) forwards `WM_KEYDOWN/WM_KEYUP/WM_SYSKEYDOWN/WM_SYSKEYUP` to
`OnKeyDown/OnKeyUp/OnSysKeyDown/OnSysKeyUp` and *also* calls `DefWindowProc` afterwards. Before
the switch, **every** message first passes through `CGame::GetText` (Wmain.cpp:56) which consumes
`WM_CHAR`/`WM_IME_COMPOSITION` while a text field is active (Â§8.4).

Design rule: `OnKeyDown` (Game.cpp:25459-25522) handles only modifiers, Ctrl+digit (opens magic
dialog page: Ctrl+1..0 â†’ `m_stDialogBoxInfo[3].sView = 0..9`) and "any other printable key starts
chat input" (when not already typing and ALT is up). **All actions fire on key release** in
`OnKeyUp` (Game.cpp:24990-25457):

| key | action (in-game unless noted) |
|---|---|
| Shift / Ctrl | modifier flags (`m_bShiftPressed`, `m_bCtrlPressed`); also via SysKey handlers (Game.cpp:24951-24988) |
| Ctrl+A | toggle force-attack (`m_bForceAttack`) |
| Ctrl+D | cycle detail level 0/1/2 (`m_cDetailLevel`) |
| Ctrl+E | toggle enchant dialogs (58/54) |
| Ctrl+H | help dialog (35) â€” mimics F1 |
| Ctrl+M | guide map (9) |
| Ctrl+Q | `_DEBUG` only: prefill `/enableadmincommand 147258 ` |
| Ctrl+R | toggle running mode |
| Ctrl+S | cycle: music off â†’ sound off â†’ both on (Â§9.4) |
| Ctrl+T | whisper helper: `/to <name from chat history or hovered object>` |
| Ctrl+W | toggle dialog transparency â€” mimics F11 legacy |
| Ctrl+X | sys menu (19) â€” mimics F12 |
| Numpad + / âˆ’ (107/109) | guide-map zoom `m_bZoomMap` on/off |
| F1, F2, F3 | `UseShortCut(1/2/3)` (Â§8.5) |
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
| PrintScreen (VK_SNAPSHOT) | `CreateScreenShot()` (Â§11) |
| Alt+Enter (SysKeyUp) | toggle windowed/fullscreen â€” only when `m_bToggleScreen`, which is true **only in `_DEBUG`** (Game.cpp:153-157, 24977-24983) |

`WM_ACTIVATEAPP` deactivate clears only `m_bCtrlPressed` on reactivation, not Shift
(Wmain.cpp:105-125).

### 8.2 mouse â€” DXC_dinput (DXC_dinput.cpp:33-94)

- `DirectInputCreate` â†’ `GUID_SysMouse` device, `c_dfDIMouse` format,
  cooperative level `DISCL_EXCLUSIVE | DISCL_FOREGROUND` (DXC_dinput.cpp:49) â€” the OS cursor never
  shows (additionally `WM_SETCURSOR` â†’ `SetCursor(0)`, Wmain.cpp:128-130); the game draws its own
  cursor sprite every frame.
- `UpdateMouseState(&x,&y,&z,&LB,&RB)` (DXC_dinput.cpp:75-94): polls `GetDeviceState`
  (re-`Acquire()` on failure â€” that frame returns stale values), **accumulates relative deltas**
  into `m_sX/m_sY`, clamps to `0..799 Ã— 0..599`, wheel: `m_sZ` is *overwritten* by the last nonzero
  `lZ` (it persists until the next wheel motion; consumers like `_bCheckDlgBoxClick` zero it after
  use â€” Game.cpp:4194).
- Focus handling: `WM_ACTIVATEAPP` â†’ `SetAcquire(true/false)` (acquire/unacquire,
  DXC_dinput.cpp:63-73). Reactivation also calls `m_DDraw.ChangeDisplayMode(G_hWnd)` (full surface
  rebuild, DXC_ddraw.cpp:220+) and re-runs the file checksum + `search.dll` checks (Wmain.cpp:110-125).
- Mouse sensitivity = raw 1:1 deltas; no Windows pointer ballistics.

### 8.3 mouse â†’ game commands â€” CommandProcessor (Game.cpp:31146-32515)

Called once per `UpdateScreen_OnGame` iteration with mouse position, derived tile index, and
button states. Structure:

1. Observer mode: screen-edge hits (xâˆˆ{0,799}, yâˆˆ{0,599}) send `MSGID_REQUEST_PANNING` with a
   direction 1-8; one command per confirm (`m_bIsObserverCommanded`) (Game.cpp:31163-31188).
2. `m_bSuperAttackMode = (GetAsyncKeyState(VK_MENU) >> 15)` â€” ALT held = critical attack intent
   (Game.cpp:31190-31192).
3. Cursor state machine `m_stMCursor.cPrevStatus` âˆˆ {NULL, PRESSED, SELECTED, DRAGGING}
   (constants Game.h:134-137): press over a dialog â†’ SELECTED (dialog gets focus/topmost via
   `_iCheckDlgBoxFocus`); release within `DEF_DOUBLECLICKTIME` 300 ms **and at the exact same
   pixel** â†’ double click, else click (`_bCheckDlgBoxClick`, a 45-case dispatch over the topmost
   dialog under the cursor scanning `m_cDialogBoxOrder[60-i]` â€” Game.cpp:4191-4345); movement while
   held â†’ DRAGGING (dialog moves, or item drag via `DEF_SELECTEDOBJTYPE_ITEM`). Guide-map drag
   release snaps it to the nearest screen corner, clamping y to **547** (the HUD top edge)
   (Game.cpp:31350-31371).
4. `CP_SKIPMOUSEBUTTONSTATUS:` â€” the command gate:
   - `if (m_bCommandAvailable == false) return;`
   - **anti-speedhack tripwire:** `if ((now âˆ’ m_dwCommandTime) < 300) { delete socket; â†’ main
     menu/quit }` (Game.cpp:31397-31412). In normal flow this never fires because
     `m_dwCommandTime` is zeroed when the animation completes (Â§6.1 step 8); it only fires if
     `m_bCommandAvailable` was forced true by memory patching while a command was in flight.
   - dead players can't issue commands (`m_iHP <= 0`).
5. Click semantics (left): pointing mode (spell/item targeting) â†’ `PointCommandHandler`; click on
   self â†’ `DEF_OBJECTGETITEM`; Ctrl+click â†’ attack (range/weapon rules: melee 1 tile; 2 tiles for
   big mobs type 66/73/81/91; bow any range; hand/short-sword dash-attack `DEF_OBJECTATTACKMOVE`
   at exactly 2-tile knight moves with 100-skill; long-sword "super attack" â‰¤3 tiles (â‰¤5 with
   StormBlade) when ALT held and `m_iSuperAttackLeft > 0`) (Game.cpp:31424-31519+); plain click â†’
   `DEF_OBJECTMOVE`/`DEF_OBJECTRUN` (run if Shift or running mode and `m_iSP â‰¥ 1`).
6. `MOTION_COMMAND_PROCESS:` (Game.cpp:32275-32514): requires `m_cCommandCount < 6` (warns at 5:
   "experiencing heavy lag..."); converts MOVEâ†”RUN by stamina/shift; computes next step with
   `cGetNextMoveDir` (+ mirrored variant under illusion-movement status); **client-side
   prediction**: the local player is moved in `m_pMapData` immediately
   (`bSetOwner(...)`) and the command is sent via `bSendCommand(MSGID_COMMAND_MOTION, command,
   dir, x, y, wType, ...)`; then `m_bCommandAvailable = false; m_dwCommandTime = timeGetTime();`.
   `DEF_OBJECTDAMAGEMOVE` (knockback) overrides everything and also spawns the local "-NPts"
   damage chat balloon (font by amount: <12 â†’ type 21, <40 â†’ 22, else/crit â†’ 23,
   Game.cpp:32325-32345). Action constants: `DEF_OBJECTSTOP 0, MOVE 1, RUN 2, ATTACK 3, MAGIC 4,
   GETITEM 5, DAMAGE 6, DAMAGEMOVE 7, ATTACKMOVE 8, DYING 10` (ActionID.h).
7. `GetPlayerTurn()` (Game.cpp:15984-16037) picks `m_cPlayerTurn` 0/1 (clockwise/counter-clockwise
   obstacle preference) by walking both greedy paths up to 30 steps and choosing the shorter.

The net effect of `m_bCommandAvailable` + animation gating: the player can act **once per
animation cycle** â€” movement cadence is exactly 8 frames Ã— 2Ã—34 ms â‰ˆ 544 ms per walked tile
(â‰ˆ 2Ã—19 ms Ã— 8 â‰ˆ 304 ms running) as derived in Â§6.2. This is the de-facto movement speed of the
game and must be byte-identical in the remake's simulation.

### 8.4 text input (chat, names, amounts)

`StartInputString(x, y, maxLen, buffer, bIsHide)` (Game.cpp:18106-18129) points the global input
at any caller-owned char buffer; `GetText` (non-IME variant, Game.cpp:18000-18052) appends
`WM_CHAR` bytes (rejecting Tab/CR/ESC), handles backspace DBCS-aware via `GetCharKind`
(Game.cpp:18056-18069), and `WM_IME_COMPOSITION` results; `ShowReceivedString` draws it with a
blinking `_` cursor (`(G_dwGlobalTime % 400) < 210` â€” 52 % duty cycle, Game.cpp:18089) in white
with a 3-pass black outline; `bIsHide` masks with `*`. `EndInputString` just clears
`m_bInputStatus`. Chat send path also runs the curse-word filter (`m_curse.ConvertString`) and an
IME-validity check for `!`/`~` prefixed messages (Game.cpp:30671-30676).

### 8.5 shortcut slots (Game.cpp:41840-41889)

`m_sShortCut[6]` + `m_sMagicShortCut`; values `< 100` = inventory item index â†’ `ItemEquipHandler`;
`>= 100` = magic id + 100 â†’ `UseMagic(idâˆ’100)`. Ctrl+F-key assigns `m_sRecentShortCut` (the last
double-clicked item / selected magic) to the slot; F-key uses it. Display index oddity:
`index = num < 4 ? num : num + 7` (so slot 4 prints `[F11]`, slot 5 `[F12]`). Only slots 0â€“4 and
the magic slot are persisted (Â§12.1).

**Modern mapping:** SDL3 events (`SDL_EVENT_KEY_*`, `SDL_EVENT_MOUSE_*`, `SDL_StartTextInput`)
replace the WndProc/DirectInput split; the remake should keep "act on release" semantics where
gameplay-visible (potions, attacks) in the quirks ledger; relative-accumulated cursor becomes the
OS cursor position (or SDL relative mode); the cursor/dialog state machine maps to a UI layer with
capture; the command gate (`m_bCommandAvailable`, â‰¤6 in flight, animation-cycle cadence) moves
into the shared simulation so client and server agree.

---

## 9. sound and music architecture

### 9.1 device init â€” YWSound (YWSound.cpp:26-74)

`DirectSoundCreate(0, ...)` on the default device; `SetCooperativeLevel(hwnd, DSSCL_PRIORITY)`;
primary buffer format forced to **stereo, 44100 Hz, 16-bit** (`WAVE_FORMAT_PCM`,
`nBlockAlign = 16/8*2 = 4`); then cooperative level dropped back to `DSSCL_NORMAL`
(YWSound.cpp:40-71). Returns false (audio disabled, `m_bSoundFlag = false`) on any failure.
Note: `m_DSCaps` (YWSound.h:21) is passed around but **never filled** (`GetCaps` is never called).
`DXC_dsound.cpp` is an empty husk (19 lines, no code) â€” `YWSound` is the real wrapper.

### 9.2 buffers â€” CSoundBuffer (SoundBuffer.cpp)

- Each `CSoundBuffer` owns up to `DEF_MAXSOUNDBUFFERS = 2` (SoundBuffer.h:14) secondary buffers of
  the same WAV, enabling exactly **2 overlapping instances** of an effect; BGM uses
  `bIsSingleLoad = true` â†’ a single buffer that restarts on replay (SoundBuffer.cpp:217-224).
- Construction stores only the file name â€” **loading is lazy**: the first `Play` â†’
  `GetIdleBuffer` â†’ `bCreateBuffer_LoadWavFileContents` (SoundBuffer.cpp:103-138). So the first
  play of every sound hits the disk mid-game (the constructor's eager-load code is commented out,
  SoundBuffer.cpp:43-54). Lost buffers (`DSBSTATUS_BUFFERLOST`) are reloaded from file on demand.
- WAV parsing assumes the canonical 44-byte header layout (`struct Waveheader`,
  SoundBuffer.cpp:12-27): RIFF/WAVE/fmt(16)/data in fixed positions; `dwDSize` trusted as the
  buffer size; **any WAV with extra chunks (LIST/fact) or non-PCM format breaks silently**.
  After load, `SetFrequency(DSBFREQUENCY_ORIGINAL)` (SoundBuffer.cpp:168).
- `Play(bLoop, lPan, iVol)` (SoundBuffer.cpp:174-198): `SetVolume` on *all* buffers, pan clamped
  to `DSBPAN_LEFT/RIGHT` (Â±10000), `DSBPLAY_LOOPING` for loops. Round-robin: if buffer 0 is
  playing, advance to buffer 1 (stopping/rewinding it if also playing).
- `_ReleaseSoundBuffer` frees the DS buffers (sound GC, Â§7.2); `m_dwTime` stamps last play.

### 9.3 sound inventory and what plays when

Loaded at loading step 100, only if `m_bSoundFlag` (Game.cpp:4092-4105):

| array | files | count | category |
|---|---|---|---|
| `m_pCSound[1..24]` | `sounds\C%d.wav` | 24 | character foley (C8 = footstep) |
| `m_pMSound[1..156]` | `sounds\M%d.wav` | 156 | monster voices (move/attack per type) |
| `m_pESound[1..53]` | `sounds\E%d.wav` | 53 | effects/UI (E14 = click, E25 = force-login alert, E38 = rain loop) |

`PlaySound(cType, iNum, iDist, lPan)` (Game.cpp:20881-20915):

```
iDist = min(iDist, 10)
iVol  = (m_cSoundVolume âˆ’ 100) * 20 âˆ’ 200 * iDist     // DirectSound dB*100 scale
clamp(iVol, âˆ’10000, 0)
if (iVol > âˆ’2000) play category[cType][iNum]           // beyond ~dist 10 (or vol â‰¤ 80) = silent
```

So at max volume one distance unit = âˆ’2 dB and anything at `iDist == 10` (= âˆ’2000) is culled.
Callers: UI clicks use `PlaySound('E', 14, 5)` (â‰ˆ âˆ’10 dB); world sounds come from the per-tile
animation scheduler with positional pan `âˆ’(centerTileDelta)*800` (Â§6.2); spell/effect sounds fire
from `bAddNewEffect`/`NotifyMsg` handlers.

Weather: `SetWhetherStatus(true, type)` starts the **looping rain** `m_pESound[38]->Play(true)`
for types 1-3; types 4-6 (snow) instead restart BGM for the Xmas-carol check
(Game.cpp:21301-21323). Every disconnect/logout path manually stops E38 and the BGM
(8 call sites, e.g. Game.cpp:30849-30854).

### 9.4 music (BGM)

`StartBGM()` (Game.cpp:30947-30986) â€” one `CSoundBuffer` (`m_pBGM`, single-load, looping):

- Track choice by `m_cCurLocation` prefix: `aresden`â†’`music\aresden.wav`, `elvine`â†’`elvine.wav`,
  `dglv`/`middled1`/`maze`â†’`dungeon.wav`, `middleland`/`inferniaA`/`inferniaB`â†’`middleland.wav`,
  `druncncity`â†’`druncncity.wav`, `abaddon`â†’`abaddon.wav`, else `MainTm.wav`; Xmas override:
  `m_bIsXmas && m_cWhetherEffectType >= 4` â†’ `Carol.wav` (Game.cpp:30959-30973).
- If the same file is already playing, return; else stop+delete and create the new buffer.
- Volume: `iVolume = (m_cMusicVolume âˆ’ 100) * 20`, clamped [âˆ’10000, 0]; `Play(true, 0, iVolume)`.
- Called on entering the main game (mode-entry frame), on map change (via INITDATA â†’ mode
  re-entry), on weather change to snow, and from the Ctrl+S cycle: music off (stop+delete BGM) â†’
  sound off (also stops rain E38) â†’ both on (+ `StartBGM`) (Game.cpp:25100-25129).
- `m_cSoundVolume`/`m_cMusicVolume` are runtime-adjustable through the system menu dialog but are
  **not persisted** (registry stores only shortcuts, Â§12.1).

**Modern mapping:** miniaudio engine; the 2-instance-per-effect polyphony limit, the
`âˆ’200*dist` attenuation curve with the âˆ’2000 cull, the `*800` pan step, and the BGM map table are
the audible behavior to reproduce (quirks-ledger candidates for "fix": robust WAV parsing, preload
or async load of all sounds, >2 voice polyphony).

---

## 10. window and focus handling summary

- Borderless 800Ã—600 `WS_POPUP` window; DirectDraw exclusive fullscreen 800Ã—600Ã—16 on top of it
  (windowed mode is debug-only, 16 bpp desktop required via `ChangeBPP(CHANGE16BPP)`,
  DXC_ddraw.cpp:96-118).
- `WM_ACTIVATEAPP`: deactivate â†’ `m_bIsProgramActive = false`, unacquire mouse; activate â†’
  re-acquire, clear Ctrl flag, `m_bIsRedrawPDBGS = true` (force background re-render),
  `ChangeDisplayMode` (recreate front/back/flip surfaces; in fullscreen also resets the display
  mode), re-run `bCheckImportantFile()` + `__FindHackingDll__` (Wmain.cpp:105-126).
- `WM_SYSCOMMAND`: `SC_SCREENSAVE` and `SC_MONITORPOWER` are swallowed (Wmain.cpp:78-81) â€” no
  screensaver/monitor-off during play.
- `WM_CLOSE`: in-game â†’ start the 11 s logout countdown (Â§6.4) instead of closing; in
  `ONLOADING` â†’ default handling (window closes mid-load); in `ONMAINMENU` â†’ `ONQUIT` screen;
  any other mode â†’ message swallowed, `return 0` (Wmain.cpp:63-76).
- While inactive the game **does not render or simulate** (only loads assets in mode 2); incoming
  socket messages still process (they arrive via the message pump), e.g. a force-disconnect while
  minimized disconnects immediately (Game.cpp:38308-38320).

**Modern mapping:** SDL3 window events (`SDL_EVENT_WINDOW_FOCUS_LOST/GAINED`); the remake renders
regardless of focus (configurable), never blocks simulation/network on focus, and drops the
screensaver suppression (SDL handles it via `SDL_DisableScreenSaver` if desired).

---

## 11. screenshots (Game.cpp:23266-23312)

PrintScreen â†’ `CreateScreenShot()`: stamps the current backbuffer with the local time, the map
name, "Client coded by Diuuude & Snoopy81" (sprite font) and `MSG_WORLDNAME1`, then finds the
first free `Save\HelShot%04d%02d%02d_%02d%02d%02d_%s%03d.jpg` (year..second, long map name,
counter 0-999), `_mkdir("SAVE")`, dumps the backbuffer as BMP via `DXC_ddraw::Screenshot`, loads
it with CxImage and re-saves as **JPEG quality 100** under the same `.jpg` name. The timestamp
`wsprintf` has 5 format specifiers but 6 arguments (`LongMapName` is silently ignored,
Game.cpp:23278-23281).

**Modern mapping:** `SDL_RenderReadPixels` â†’ stb_image_write PNG; drop CxImage/libjpeg entirely
(they exist in this codebase *only* for screenshots).

---

## 12. persistent client-side settings

### 12.1 registry (Game.cpp:42-146)

Key `HKCU\Software\Siementech\Helbreath\Settings`, all `REG_DWORD`:

| value | range stored | meaning |
|---|---|---|
| `Magic` | 0 = unset, 1..100 â†’ `m_sMagicShortCut = vâˆ’1` | F4 spell |
| `ShortCut0`..`ShortCut4` | 0 = unset, 1..200 â†’ `m_sShortCut[i] = vâˆ’1` (`<100` item index, `â‰¥100` magic+100) | F-key slots |

`ReadSettings` early-returns on the **first missing value**, so a missing `ShortCut1` also loses
2-4 (Game.cpp:60-95). `WriteSettings` runs in `Quit()`. Slot 5 (`m_sShortCut[5]`) exists in memory
but is never persisted. Nothing else (volume, detail level, dialog positions) is saved anywhere.

### 12.2 files read at runtime (client side)

| file | reader | purpose |
|---|---|---|
| `contents\login.cfg` | Game.cpp:14306 | server address/ports (Â§3.1) |
| `contents\ItemName.cfg` | `bReadItemNameConfigFile` | item display names |
| `contents\MAGICCFG.TXT` / `Skillcfg.txt` | Game.cpp:8048 / 8223 | spell/skill display config |
| `contents\badword.txt`, `contents\Curse.txt` | XOR-35 decode â†’ temp â†’ parse â†’ delete (Game.cpp:737-749) | chat filters (release only) |
| `contents\GameMsgList.txt` | `_LoadGameMsgTextContents` | event strings |
| `contents\contents*.txt` | text dialog loader | NPC/help/quest pages (e.g. `contents1000.txt` shown on first login, Game.cpp:40304-40311) |
| `contents\BItemcfg.txt` etc. | `_bDecodeBuildItemContents` | crafting display data |
| `mapdata\<name>.amd` | `CMapData::OpenMapDataFile` (per INITDATA) | client map |
| `sprites\*.pak`, `sounds\*.wav`, `music\*.wav` | Â§5.3 / Â§9 | assets |
| `Debug.txt` | `DebugLog` appends timestamped lines (Game.cpp:43319-43332) | ad-hoc logging |

Hard-coded UI strings live in `reference/original/Client/LAN_ENG.H` (compile-time English localization
header included by Game.cpp:7).

**Modern mapping:** registry â†’ `settings.json`; the XOR-35 "encryption" is dropped (ledger note);
`lan_eng.h` strings migrate to `stage/lang.json` per the project's string rule.

---

## 13. the dead "CalcSocket" anti-cheat channel

Declared in Wmain.cpp:45-47 (`G_pCalcSocket = 0`, `G_bIsCalcSocketConnected = true`,
`G_dwCalcSocketTime = 0`); `WM_USER_CALCSOCKETEVENT = WM_USER+600` routes to
`_CalcSocketClosed()` which force-quits the game if it ever fires (Wmain.cpp:59-61,
Game.cpp:30409-30422). OnTimer contains a 5 s heartbeat sender (a 5-byte packet `[key=0][WORD 5]`,
skipped when cmdline token A is `"wisetop"`) and a watchdog that quits when
`G_bIsCalcSocketConnected == false` for 5 s (Game.cpp:4159-4187). However **nothing in this build
ever creates the socket or flips the flag** â€” `G_pCalcSocket` is only `delete`d defensively at a
dozen sites. The entire subsystem is unreachable scaffolding from the era when an external
"Calc.exe" companion process watched the client. Do not port.

---

## quirks and bugs

1. **Server-assigned game-server address ignored.** On `DEF_ENTERGAMERESTYPE_CONFIRM` the client
   parses the game server's IP, port and name from the packet, then connects to
   `m_cLogServerAddr : m_iGameServerPort` (login address + login.cfg port) instead
   (Game.cpp:14154-14170). Works only because this fork runs login+game in one process on one
   host. Byte-compatible remake must keep reading the fields; whether to honor them is a ledger
   decision.
2. **OnTimer chat-check writes the wrong clock.** `m_dwCheckChatTime = m_dwTime` (last *packet*
   time) instead of `dwTime` (Game.cpp:4146). Whenever no packet arrived in the last 2 s the
   condition stays true, so `ReleaseTimeoverChatMsg` and the lag counter run every 1 s tick
   instead of every 2 s â€” halving the lag-disconnect time to ~7 s of â‰¥6 unconfirmed commands.
3. **FPS display is fictional**: `m_sFrameCount += 256` per drawn frame / `+1` per skipped spin,
   `m_sFPS = count >> 7` (â‰ˆ 2Ã— drawn frames), then `if (m_sFPS < 10) m_sFPS += 6`
   (Game.cpp:30891-30899).
4. **Busy-wait main loop**: when nothing animates (`iUpdateRet == 0`) no flip happens, so the
   `EventLoop` spins unthrottled at 100 % CPU between 40 ms animation ticks (Wmain.cpp:246-258 +
   Game.cpp:30901-30907).
5. **`ClearInputString` zeroes 4 bytes, not the buffer**:
   `ZeroMemory(m_pInputBuffer, sizeof(m_pInputBuffer))` â€” sizeof a pointer (Game.cpp:18099). The
   input system works only because callers usually pre-zero their buffers; recalled chat text
   (End key) can survive a "clear".
6. **Anti-speedhack self-destruct**: a re-enabled command within 300 ms of the last send silently
   deletes the socket and dumps the player to the main menu with no message â€” indistinguishable
   from a disconnect (Game.cpp:31397-31412).
7. **Dead CalcSocket watchdog** (Â§13): would insta-quit the game on `WM_USER+600`, never wired up
   (Wmain.cpp:59-61, Game.cpp:4159-4187). Pure dead code.
8. **`rand() % 1`** appended to the login port at every connect site â€” always 0
   (Game.cpp:20041, 24722, 24786, 25668).
9. **Unreachable game modes**: 17 (`ONVERSIONNOTMATCH`), 18 (`ONINTRODUCTION`), 19
   (`ONAGREEMENT`, dispatch commented out Game.cpp:852-854), 21 (`ONINPUTKEYCODE`) â€” defined,
   partially implemented, never entered (no `ChangeGameMode` call sites).
10. **Screenshot `wsprintf` argument mismatch**: format `"%02d:%02d - %02d:%02d:%02d"` given six
    arguments incl. `LongMapName` (Game.cpp:23278-23281) â€” benign (cdecl), map name silently
    dropped from the on-image timestamp; also screenshots are watermarked before capture.
11. **Lazy WAV loading + naive parser**: first play of any sound loads from disk mid-frame
    (SoundBuffer.cpp:201-258); the fixed 44-byte header struct breaks on any WAV with extra
    chunks; `_LoadWavContents` returns without `Unlock` if `fread` fails mid-buffer
    (SoundBuffer.cpp:152-165), leaving the DS buffer locked.
12. **`m_DSCaps` is never initialized** â€” `DSCAPS` is copied into every `CSoundBuffer`
    (YWSound.h:21, SoundBuffer.cpp:38) but `GetCaps` is never called; all decisions based on it
    are on stack garbage (none observed, the member is unused downstream).
13. **Audio distance cull at exactly `iVol > âˆ’2000`** (Game.cpp:20896): with sound volume slider
    below 100 the cull tightens (e.g. volume 90 mutes anything at dist â‰¥ 9); a UI volume change
    alters audible *range*, not just loudness.
14. **WM_ACTIVATEAPP reactivation cost**: full DirectDraw surface rebuild + file checks + hack-DLL
    scan on every alt-tab back (Wmain.cpp:105-126); also only `m_bCtrlPressed` is reset â€” a held
    Shift across focus loss leaves `m_bShiftPressed` stale until the next key event.
15. **Action-on-key-release**: almost all keyboard actions (incl. potions, screenshots, dialogs)
    trigger in `OnKeyUp`, so keys act on release, and OS key-repeat does nothing â€” gameplay-visible
    input feel to preserve (Game.cpp:24990+).
16. **`m_wEnterGameType` type-punning**: a wire enum field reused to carry the character-slot
    number (1-4) into the delete-character flow (Game.cpp:20160).
17. **Double-click requires pixel-identical coordinates** (`msX == sClickX && msY == sClickY`)
    within 300 ms (Game.cpp:31253-31254) â€” high-DPI mice make double-clicks hard; ledger
    candidate for a small tolerance.
18. **Mixed coordinate spaces in dialog table**: most dialog rects embed `SCREENX/SCREENY`, but
    slots 9, 29, 30, 44, 49, 54, 58 are raw 800Ã—600 screen coordinates (Game.cpp:293-543) â€” the
    normalization pass must special-case them; guide-map snap clamps to y = 547 (HUD top edge,
    Game.cpp:31368).
19. **`bInitSkillCfgList` path typo**: builds `"contents\\\\Skillcfg.txt"` (double backslash,
    Game.cpp:8240-8243) â€” works on Windows, would break on a strict VFS.
20. **Settings cascade loss**: `ReadSettings` aborts on the first missing registry value, dropping
    all later shortcuts (Game.cpp:53-95); slot 5 of `m_sShortCut[6]` is never saved at all.
21. **Heap-noise allocations**: `pJammer` (Wmain.cpp:158), the +1-byte Caesar-decoded
    `search.dll` name (Wmain.cpp:154-163), and `CGame::operator new` zeroing via `HeapAlloc`
    (Game.h:301-309) â€” the last one silently guarantees zero-init that hundreds of uninitialized
    members rely on; a naive port to plain `new` would expose them.
22. **Additive blend tables floor at 1, not 0** (Wmain.cpp:312-318): `iSum <= 0 â†’ 1` â€” additive
    results can never reach pure black in the 5/6-bit channel tables (subtle brightness floor).
23. **Player animation half-rate toggle** (`m_bSpriteOmit`, MapData.cpp:1827-1836): player frame
    period is double the table value except when idle â€” easy to get wrong when porting the frame
    tables; it also gates footstep sounds (only on the omit tick, MapData.cpp:1944).
24. **`UpdateScreen_OnQuit` auto-exit**: the quit screen destroys the window automatically at
    frame counter 100 (~a few seconds) even with no input (Game.cpp:25568-25573).
25. **`Waveheader.dwDSize` trusted**: a malformed WAV size larger than the file yields a
    partially-filled locked buffer of garbage (SoundBuffer.cpp:121-165).

---

## open questions

- **`__FindHackingDll__` semantics**: `search.dll` is binary-only; what "CRCCHECK" actually
  verifies (process module scan? CRC of the exe?) is unknown â€” only its return-value contract
  (must be 1) is visible (Wmain.cpp:22, 122, 182).
- **`/egparam` â†’ `"dataq"` command line rewrite** (Game.cpp:602-605): purpose unknown; tokens Bâ€“E
  are parsed but unused in this fork â€” presumably the retail launcher passed account credentials
  here. The `"wisetop"` magic value's origin is likewise unknown.
- **Exact behavior of `m_sZ` (wheel)**: `m_sZ` keeps the last nonzero wheel delta until the next
  wheel motion; consumers reset it (`m_DInput.m_sZ = 0`) in some paths only
  (Game.cpp:4194) â€” whether stale wheel values can scroll a dialog twice was not traced through
  every `DrawDialogBox_*` consumer (UI agent scope).
- **Whether `m_cSoundVolume`/`m_cMusicVolume` are adjustable in this build's sys-menu** â€” the
  sliders exist in the dialog batch (Game.cpp:32517-37867 region, UI scope); core only shows they
  are initialized to 100 and never persisted.
- **`m_iNetLagCount`/`m_cCommandCount` thresholds vs. server**: whether the server tolerates 6
  unconfirmed motions or fewer (server-core scope) â€” needed to confirm the client constants are
  the binding ones.
- **`DEF_GAMEMODE_ONVERSIONNOTMATCH` trigger in retail**: this fork never enters mode 17; the
  original 1999 client presumably did on a version-mismatch login response. The wire message that
  triggered it should be identified by the networking-protocol agent for completeness.
- **timeGetTime wraparound (49.7 days)**: no handling anywhere; assumed irrelevant for a client
  session but unverified for long-running observer sessions.
- **`InitDataResponseHandler` position constants** `m_sPlayerX = sX + 14 + 5`,
  `m_sPlayerY = sY + 12 + 5`, view `(sX+7)*32âˆ’16` (Game.cpp:40243-40259): the 14/12 look like the
  half view size in tiles and the +5 like the pivot margin, but the exact derivation (matching
  `_ReadMapData`'s pivot math) was not fully reverse-engineered â€” verify against the server's
  RESPONSE_INITDATA composer before porting.
- **Whether `WM_CLOSE` during `ONLOADING` leaks**: `DefWindowProc` destroys the window mid-load
  while `CSprite` constructors may still hold the pak file handle; not traced.
