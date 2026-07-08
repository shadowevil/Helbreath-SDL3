# bugs and quirks â€” consolidated ledger input

Every bug, quirk, and vestigial oddity found during the original-source analysis, merged and
deduplicated from the per-system docs (`rendering.md`, `client-core.md`, `client-ui.md`,
`networking-protocol.md`, `server-game-logic.md`, `server-world.md`, `login-account.md`,
`asset-formats.md`, `dead-code.md`). All paths are relative to the repo root; line numbers refer
to the byte-frozen tree under `reference/original/`.

Per `design/decisions.md` (*fidelity strategy*): **bug-for-bug fidelity is YES, with a preserve/fix
quirks ledger** â€” every deliberate deviation gets a ledger entry with rationale. This document is
the *input* to that ledger, not the ledger itself; final decisions land in `design/decisions.md`
as each system is ported.

**Severity scale:** `critical` (exploit / data loss / crash in live paths) Â· `high` (visible
gameplay/feature breakage) Â· `medium` (noticeable behavior or fragile correctness) Â· `low`
(subtle/latent) Â· `info` (documentation-only; no port impact).

**Recommendation vocabulary:**

| verdict | meaning |
|---|---|
| **preserve** | replicate the live behavior exactly â€” it is gameplay/wire-visible and the 1999 binaries are the oracle |
| **preserve (wire)** | the bytes on the wire/disk must match; internals may be clean |
| **fix (ledger)** | deviate deliberately; requires a quirks-ledger entry in decisions.md when implemented |
| **n/a (do not port)** | dead/unreachable/platform-specific; disappears in the remake â€” recorded here only |
| **verify first** | needs runtime/binary confirmation (A/B against the prebuilt client/server) before deciding |

Entry counts: rendering 23 Â· client core 20 Â· client UI 20 Â· networking 11 Â· server game logic 29
Â· server world 33 Â· login & account 11 Â· asset formats 17 Â· dead code 13 â€” **177 total**.

---

## rendering (R1â€“R23)

**R1. Colorkey setter clobbers pixel (1,0) of every sprite sheet** â€” `reference/original/Client/DXC_ddraw.cpp:390` â€” severity: low
`_dwColorMatch(WORD)` writes the 16-bit colorkey as a 32-bit DWORD at the surface origin and never restores it: pixel (0,0) gets the key (no-op), pixel (1,0) becomes 0x0000 black. Invisible only because sheet borders are key-colored; byte-diffs of converted surfaces will see it. **Recommendation:** fix â€” n/a in the new engine; the asset pipeline's byte-diff checks must mask pixel (1,0).

**R2. PutRevTransSprite out-of-bounds fade-table reads when alphaDepth > 0** â€” `reference/original/Client/Sprite.cpp:3117-3119` â€” severity: low
Column index is `S+alphaDepth` (and `S+2*alphaDepth` for the 6-bit G channel under 565) into `m_lFade*[64][64]`; with alphaDepth up to `cTempFrame/3` (Game.cpp:7046) a G value of 63 indexes past the table â€” benign-garbage reads, real OOB. **Recommendation:** fix (ledger) â€” SDL custom REV_SUBTRACT blend replaces the tables; ledger the (random) original visual.

**R3. 565 vs 555 inconsistency in PutRevTransSprite depth** â€” `reference/original/Client/Sprite.cpp:3118` vs `:3138` â€” severity: low
alphaDepth is added twice to green under RGB565 but only once under RGB555, so the subtractive effect strength differed by the user's pixel format. **Recommendation:** fix (ledger) â€” standardize on the 565 behavior (the dominant shipped path).

**R4. m_bOnCriticalSection leaks true on every early-return path** â€” `reference/original/Client/Sprite.cpp:96,112-115,150` (pattern in all Put* routines) â€” severity: low
Set true at the top of each blitter but clip rejections and `_iOpenSprite` failures return without clearing it; a sprite whose last draw was clipped out is permanently exempt from `ReleaseUnusedSprites` eviction until a later successful draw. **Recommendation:** n/a (do not port) â€” affects memory residency only; the remake's texture cache is redesigned.

**R5. iRestore ignores the night tint state** â€” `reference/original/Client/Sprite.cpp:623-641` â€” severity: low
After `DDERR_SURFACELOST` it repaints daytime pixels from the pak but does not reset `m_cAlphaDegree` or reapply `_SetAlphaDegree`, so night-flagged sprites render at day brightness until the global degree next changes. **Recommendation:** n/a (do not port) â€” surface loss does not exist under SDL3; night becomes a per-draw constant.

**R6. _SetAlphaDegree colorkey-dodge can overflow the blue channel** â€” `reference/original/Client/Sprite.cpp:2795,2821` â€” severity: low
When the night-tinted pixel equals the colorkey it writes `(iR<<11)|(iG<<5)|(iB+1)` without re-clamping; if `iB==31` the +1 carries into the green field, producing a wrong color. **Recommendation:** fix (ledger) â€” alpha is separate in the remake so the key-dodge is unnecessary.

**R7. Unconditional additive debug grid drawn over the world every frame** â€” `reference/original/Client/Game.cpp:14593-14600` â€” severity: medium
`DrawBackground` additively draws RGB(5,5,5) grid lines every 32 px across the whole view via `DrawLine` (Trans100 saturating-add tables) â€” looks like a tile-grid debug overlay left enabled in this community 3.51 build (~8% green lift in 565). **Recommendation:** verify first â€” screenshot-compare against the prebuilt client; default preserve (it is part of this build's look) until confirmed as unintended.

**R8. Pixel format 3 (BGR565) detected but unsupported by all blitters** â€” `reference/original/Client/DXC_ddraw.cpp:425-428` â€” severity: low
`_TestPixelFormat` assigns `m_cPixelFormat=3` but every blitter switches only on 1 (565) and 2 (555); such displays would render no sprites. **Recommendation:** n/a (do not port) â€” dead configuration; remake renders RGBA8888.

**R9. _bCheckCollison mis-parenthesized clip margins** â€” `reference/original/Client/Sprite.cpp:2879,2898` â€” severity: low
`szx = szx - ((dX+szx) - right-3)` computes `(dX+szx)-right-3` where `(dX+szx)-(right-3)` was intended: right/bottom clip off by 6 px. Masked by the Â±3 mouse-margin early rejects above it. **Recommendation:** fix (ledger) â€” correct the clip; no observable change expected due to the masking rejects.

**R10. FPS counter is fabricated (~2Ã— with a floor bump)** â€” `reference/original/Client/Game.cpp:30891-30899` â€” severity: low (cosmetic)
Drawn frames add 256 to the counter (+1 per skipped loop spin), `m_sFPS = count >> 7` counts each rendered frame as 2, then `if (m_sFPS < 10) m_sFPS += 6`. The displayed fps is ~2Ã— reality with a +6 floor. *(Merged: rendering + client-core.)* **Recommendation:** fix (ledger) â€” show a real frame counter.

**R11. ChangeDisplayMode leaks m_lpPDBGS on every alt-tab reactivation** â€” `reference/original/Client/DXC_ddraw.cpp:227-301` (triggered from `Wmain.cpp:115`) â€” severity: low
Releases back/front/flip surfaces but never `m_lpPDBGS` before re-creating it; the destructor (DXC_ddraw.cpp:44-55) also never releases it. **Recommendation:** n/a (do not port).

**R12. Stale surface pointers used outside Lock/Unlock everywhere** â€” `reference/original/Client/DXC_ddraw.cpp:129-132`, `reference/original/Client/Sprite.cpp:2275-2278` â€” severity: info
Back-buffer and sprite pixel pointers are cached at Lock then used after Unlock for the program's lifetime â€” UB per the DirectDraw contract, survivable only because `DDCREATE_EMULATIONONLY` (DXC_ddraw.cpp:70) forces system-memory software surfaces. **Recommendation:** n/a (do not port) â€” the pattern disappears entirely.

**R13. Shadow routines clip inconsistently and one pixel short** â€” `reference/original/Client/Sprite.cpp:682,787` â€” severity: medium
`PutShadowSprite` ignores `m_rcClipArea`, using hardcoded `x<799, y<547` (798 max x â€” one short of the screen edge; 547 = HUD top), while `PutShadowSpriteClip` pre-clips the unskewed rect and guards only the left edge during the skew; the two also use different projection models. **Recommendation:** preserve the two projection models (visually distinct, gameplay-visible); normalize clipping to the new HUD top edge per decisions.md (already ledgered there).

**R14. Dead alphaDepth parameters and dead draw routines** â€” `reference/original/Client/Sprite.h:57,59`; `Sprite.cpp:812,938` â€” severity: info
`PutTransSprite(alphaDepth=30)` and `PutTransSprite_NoColorKey(alphaDepth=0)` ignore the parameter entirely; `PutSpriteFastDst`, `PutSpriteFastFrontBuffer`, `PutFadeSpriteDst`, `PutTransSpriteRGB_NoColorKey` have zero call sites. **Recommendation:** n/a (do not port).

**R15. Tint/additive blend lookup tables floor at 1, not 0** â€” `reference/original/Client/Wmain.cpp:309-325` â€” severity: medium
`G_iAddTable31/63` clamp the tinted channel to minimum 1 (`iSum <= 0 â†’ 1`), so `PutSpriteRGB` can never output a fully black channel and additive results never reach pure black â€” a one-LSB brightness floor in the 5/6-bit channels affecting dyed items and night dimming. *(Merged: rendering + client-core.)* **Recommendation:** preserve â€” replicate the floor in the tint math for bit-fidelity; ledger if the 8-bit pipeline makes exact replication moot.

**R16. Desktop bpp churn at init; windowed debug mode forces desktop to 16bpp** â€” `reference/original/Client/DXC_ddraw.cpp:78-79,103` â€” severity: low
Fullscreen init sets the desktop to 32 bpp via `ChangeDisplaySettings` then the DD mode to 16; the debug windowed path permanently switches the user's desktop to 16 bpp. **Recommendation:** n/a (do not port).

**R17. DrawShadowBox has no bounds checking** â€” `reference/original/Client/DXC_ddraw.cpp:508-559` â€” severity: low
Raw pointer fills trusting caller coordinates; holds only because all call sites use constants â‰¤ (799,599). The later `DrawItemShadowBox` (DXC_ddraw.cpp:828-914) got clamps. **Recommendation:** n/a (do not port).

**R18. `if (this == 0) return;` null-this guards in every CSprite method** â€” `reference/original/Client/Sprite.cpp:92` (et al.) â€” severity: info
Relied-upon UB: callers do invoke methods on possibly-null sprite slots. **Recommendation:** fix â€” explicit null checks at call sites in the port; never rely on null-this.

**R19. Unbounded strcpy/memcpy of pak names into fixed buffers** â€” `reference/original/Client/Sprite.cpp:45`, `Mydib.cpp:14-15`, `Game.cpp:3348-3349` â€” severity: low
16-byte `m_cPakFileName` and 28-byte path buffers, no bounds checks; safe only because all shipped names are short. **Recommendation:** n/a (do not port) â€” the asset compiler validates names.

**R20. Per-pixel zero-size guard happens too late (`< 0` vs `<= 0` asymmetry)** â€” `reference/original/Client/Sprite.cpp:897` â€” severity: low
The per-pixel families test `(szx==0 || szy==0)` only after the surface is opened and `m_rcBound` set; the Fast family rejects `szx <= 0` in the clipper. Harmless, but the asymmetry is easy to port wrong. **Recommendation:** fix â€” one consistent clip-reject rule in the new renderer.

**R21. iFlip discards the BltFast error** â€” `reference/original/Client/DXC_ddraw.cpp:194-195` â€” severity: low
In the fullscreen path the `BltFast` result is immediately overwritten by `Flip`'s; a lost-surface condition during the copy is only caught if the flip also fails. **Recommendation:** n/a (do not port).

**R22. Duplicate blend-table sets (members + globals)** â€” `reference/original/Client/DXC_ddraw.cpp:137-168`, `Sprite.cpp:2524` â€” severity: info
Identical values computed twice into `m_lTrans*` members and `G_lTrans*` globals; `PutTransSpriteRGB`'s blue channel mixes the member table in among global lookups â€” same numbers, two sources of truth. **Recommendation:** n/a (do not port) â€” tables die with SDL blend modes.

**R23. Software-only DirectDraw (DDCREATE_EMULATIONONLY)** â€” `reference/original/Client/DXC_ddraw.cpp:70` â€” severity: info
The client deliberately opts out of hardware acceleration; every blit is CPU. Context that explains (and excuses) the lock-once pointer caching (R12). **Recommendation:** n/a (do not port) â€” context note only.

---

## client core (C1â€“C20)

**C1. OnTimer lag/chat check uses the wrong clock variable** â€” `reference/original/Client/Game.cpp:4146` â€” severity: medium
The 2-second chat/lag housekeeping assigns `m_dwCheckChatTime = m_dwTime` (timestamp of the last *received packet*) instead of `dwTime` (now). Whenever no packet arrived in the last 2 s the condition stays permanently true, so `ReleaseTimeoverChatMsg` and the net-lag counter run every 1 s tick instead of every 2 s â€” halving the lag-disconnect time to ~7 s of â‰¥6 unconfirmed commands (`m_iNetLagCount >= 7` forces ONCONNECTIONLOST). **Recommendation:** preserve â€” the effective disconnect timing is live behavior; ledger candidate for a later fix.

**C2. ClearInputString zeroes only sizeof(pointer) bytes** â€” `reference/original/Client/Game.cpp:18099` â€” severity: low
`ZeroMemory(m_pInputBuffer, sizeof(m_pInputBuffer))` clears 4 bytes (pointer size), not the caller's buffer length; text input works only because callers usually pre-zero their buffers â€” recalled chat (End key) can survive a "clear". **Recommendation:** fix â€” modern string handling; ledger the End-key recall edge case.

**C3. Dead "CalcSocket" anti-cheat subsystem with a live kill switch** â€” `reference/original/Client/Wmain.cpp:45-61`, `Game.cpp:4159-4187, 30409-30422` â€” severity: info
`G_pCalcSocket` is never created and `G_bIsCalcSocketConnected` never set false, yet OnTimer carries a 5 s heartbeat sender and watchdog, and `WM_USER+600` routes to `_CalcSocketClosed()` which force-quits the game. Unreachable scaffolding for a removed external watchdog process. **Recommendation:** n/a (do not port).

**C4. `rand() % 1` port randomization is always zero** â€” `reference/original/Client/Game.cpp:20041, 24722, 24786, 25668` â€” severity: low (cosmetic)
Every login-socket connect uses `bConnect(addr, m_iLogServerPort + (rand() % 1), ...)`; `rand()%1 == 0` always â€” vestige of multi-port login cluster load balancing. **Recommendation:** fix â€” drop the term; zero behavior change.

**C5. Screenshot timestamp wsprintf format/argument mismatch** â€” `reference/original/Client/Game.cpp:23278-23281` â€” severity: low (cosmetic)
Format `"%02d:%02d - %02d:%02d:%02d"` (5 specifiers) is given 6 arguments including the map name, which is silently dropped from the on-image stamp (benign under cdecl). Screenshots are also watermarked with credits/server name before capture. **Recommendation:** fix.

**C6. WAV loader: fixed 44-byte header, trusted size, locked-buffer leak, lazy load** â€” `reference/original/Client/SoundBuffer.cpp:12-27, 103-171` â€” severity: medium
The `Waveheader` struct hard-codes the canonical RIFF/WAVE/fmt(16)/data layout, so any WAV with LIST/fact chunks or non-PCM format silently misparses; `dwDSize` is trusted blindly for buffer allocation; `_LoadWavContents` returns early without `Unlock` if `fread` fails mid-buffer; loading is lazy, so the first Play of every sound hits the disk mid-frame. All 227 shipped WAVs are canonical, so the parser bugs are latent. *(Merged: client-core + asset-formats.)* **Recommendation:** fix (ledger) â€” robust chunk-walking importer that re-canonicalizes WAVs; preload or async-load; miniaudio replaces the DS buffer dance.

**C7. DSCAPS member never initialized but copied everywhere** â€” `reference/original/Client/YWSound.h:21`, `SoundBuffer.cpp:38` â€” severity: low
`YWSound::m_DSCaps` is passed by value into every `CSoundBuffer` but `GetCaps` is never called â€” it is stack/heap garbage. Unused downstream, but a trap for any port that starts consulting it. **Recommendation:** n/a (do not port).

**C8. Anti-speedhack tripwire silently disconnects with no message** â€” `reference/original/Client/Game.cpp:31397-31412` â€” severity: medium
If `m_bCommandAvailable` is true while `(now âˆ’ m_dwCommandTime) < 300 ms`, CommandProcessor deletes the game socket and returns to the main menu with no user-visible explanation. Unreachable in normal flow (only fires on memory-patched clients) but indistinguishable from a network drop. **Recommendation:** fix (ledger) â€” do not port the client-side tripwire; the server's frequency checks are authoritative.

**C9. ReadSettings aborts on first missing registry value; shortcut slot 5 never persisted** â€” `reference/original/Client/Game.cpp:53-95, 98-146` â€” severity: low
Each `RegQueryValueEx` failure returns immediately, so a missing `ShortCut1` also discards ShortCut2â€“4; `m_sShortCut` has 6 slots but `WriteSettings` saves only Magic + ShortCut0â€“4 â€” slot 5 (F12-mapped) is lost on every restart. **Recommendation:** fix â€” settings.json replaces the registry.

**C10. Main loop busy-spins at 100% CPU when frames are skipped** â€” `reference/original/Client/Wmain.cpp:246-258`, `Game.cpp:30901-30907` â€” severity: medium
EventLoop has no sleep while active; pacing relies on DirectDraw Flip vsync. When `iObjectFrameCounter` returns 0 (nothing animated, <40 ms since the forced update) nothing is drawn and no flip happens, so the loop spins unthrottled between 40 ms animation ticks. **Recommendation:** fix (ledger) â€” fixed-timestep accumulator per decisions.md; preserve the 40 ms world tick and animation cadences as data.

**C11. Unreachable game modes 17/18/19/21** â€” `reference/original/Client/Game.h:125-129`, `Game.cpp:852-854, 3293, 29360` â€” severity: info
ONVERSIONNOTMATCH (17), ONINTRODUCTION (18), ONAGREEMENT (19, dispatch commented out), ONINPUTKEYCODE (21) are defined and partially implemented but no `ChangeGameMode` call site ever enters them in this build. **Recommendation:** n/a (do not port).

**C12. Focus regain rebuilds surfaces, re-runs anti-hack checks, resets only the Ctrl flag** â€” `reference/original/Client/Wmain.cpp:105-126` â€” severity: low
Every `WM_ACTIVATEAPP` activation calls `ChangeDisplayMode` (full surface recreation), `bCheckImportantFile()` (failure quits) and `__FindHackingDll__` again; only `m_bCtrlPressed` is cleared â€” a Shift held across focus loss stays stale until the next key event. **Recommendation:** fix â€” SDL3 focus events; clear all modifier state on focus change.

**C13. Sound volume slider changes audible range, not just loudness** â€” `reference/original/Client/Game.cpp:20881-20915` â€” severity: medium
`PlaySound` computes `iVol = (m_cSoundVolume-100)*20 âˆ’ 200*dist` and culls anything not louder than âˆ’2000 (dist capped at 10); lowering the slider tightens the cull radius (volume 90 mutes everything at dist â‰¥ 9) â€” an emergent coupling of volume and audible distance. **Recommendation:** fix (ledger) â€” replicate the âˆ’200/dist attenuation curve but decouple the cull radius from the user volume.

**C14. Almost all keyboard actions fire on key release** â€” `reference/original/Client/Game.cpp:24990+` â€” severity: medium (gameplay feel)
Potions, screenshots, dialogs, attacks-by-key all trigger in `OnKeyUp`; OS key-repeat does nothing. **Recommendation:** preserve â€” gameplay-visible input feel.

**C15. m_wEnterGameType type-punning carries the character-slot number** â€” `reference/original/Client/Game.cpp:20160` â€” severity: low
A wire enum field is reused to carry the character-slot index (1â€“4) into the delete-character flow. **Recommendation:** preserve (wire) â€” bytes identical; use a properly named field internally.

**C16. Mixed coordinate spaces in the dialog geometry table** â€” `reference/original/Client/Game.cpp:293-543` â€” severity: medium (porting hazard)
Most dialog rects embed SCREENX/SCREENY, but slots 9, 29, 30, 44, 49, 54, 58 are raw 800Ã—600 screen coordinates; the guide-map snap clamps to y=547 (HUD top edge, Game.cpp:31368). **Recommendation:** fix â€” the decisions.md coordinate-normalization pass must special-case these (per-dialog catalog is in client-ui.md Â§2.2).

**C17. bInitSkillCfgList path typo (double backslash)** â€” `reference/original/Client/Game.cpp:8240-8243` â€” severity: low (cosmetic)
Builds `"contents\\\\Skillcfg.txt"`; works on Windows, would break a strict VFS. **Recommendation:** fix.

**C18. CGame::operator new zero-init reliance (plus anti-RE heap noise)** â€” `reference/original/Client/Game.h:301-309`, `Wmain.cpp:154-163` â€” severity: high (porting hazard)
`operator new` uses `HeapAlloc(HEAP_ZERO_MEMORY)`, silently guaranteeing zero-init that hundreds of never-explicitly-initialized members rely on; a naive port to plain `new` exposes them. Also: the unused 1â€“100 byte `pJammer` allocation and the Caesar-decoded `"search.dll"` string are anti-RE noise. **Recommendation:** fix â€” explicit member initialization everywhere; drop the noise.

**C19. Player animation half-rate toggle (m_bSpriteOmit)** â€” `reference/original/Client/MapData.cpp:1827-1836` â€” severity: high (gameplay)
Player types 1â€“6 advance their animation frame only every *second* elapsed period except in STOP â€” the effective player animation period is 2Ã— the table value for non-idle actions, and it gates footstep sounds (MapData.cpp:1944). Movement/attack cadence derives from this. **Recommendation:** preserve exactly â€” the de-facto movement/attack speed of the game.

**C20. UpdateScreen_OnQuit auto-exits at frame counter 100** â€” `reference/original/Client/Game.cpp:25568-25573` â€” severity: low (cosmetic)
The credits/quit screen destroys the window automatically after ~a few seconds even with no input. **Recommendation:** preserve â€” harmless fidelity.

---

## client UI (U1â€“U20)

**U1. Stale gauge-panel rect creates a 157Ã—53 click-dead zone in the playfield** â€” `reference/original/Client/Game.cpp:414-417, 692, 16047-16269, 4191-4347` â€” severity: high
Dialog 29 (gauge panel) keeps its vanilla 640Ã—480 rect (0,434)-(157,487) while the gauges are actually drawn at yâ‰ˆ549â€“595. Dialog 29 is permanently pinned in `m_cDialogBoxOrder[60]` and hit-tested FIRST by every loop but has no case in the focus/click switches, so any click inside that mid-left-screen rect is consumed and does nothing (no world click, no walk, no target). **Recommendation:** fix (ledger) â€” the client-ui doc is explicit: the remake must NOT reproduce this.

**U2. bItemDrop_IconPannel is unreachable dead code (stale 640Ã—480 hitboxes)** â€” `reference/original/Client/Game.cpp:7500-7515` â€” severity: medium
Drop-to-pack (453..486, 440..475) and drop-to-equip (425..448, 440..475) hitboxes are vanilla 640Ã—480 HUD coordinates; the icon panel rect in this build is y â‰¥ 548, so the y-checks can never pass â€” dropping items on the HUD icons silently discards the action. **Recommendation:** n/a (do not port the dead hitboxes); decide via ledger whether HUD drop targets return (vanilla behavior) or stay dead (this build's behavior).

**U3. GetItemName zeroes sizeof(char*) bytes instead of the output buffers** â€” `reference/original/Client/Game.cpp:30140-30142` â€” severity: low
`ZeroMemory(pStr1, sizeof(pStr1))` on pointer parameters clears only 4 bytes of each 64-byte caller buffer; works by accident because callers test `strlen()` and byte 0 is always cleared. **Recommendation:** fix â€” proper string outputs.

**U4. Draw function mutates live stats (HP/MP/SP clamp inside the gauge render)** â€” `reference/original/Client/Game.cpp:18670, 18689, 18700` â€” severity: medium
`DrawDialogBox_GaugePannel` computes max HP/MP/SP and writes the clamped value back into `m_iHP/m_iMP/m_iSP` as a side effect of drawing the bars every frame. **Recommendation:** fix (ledger) â€” keep the clamping behavior (it is a client-visible display correction) but move it into the simulation update, never the renderer.

**U5. Guide map uses m_sMapSizeX for the Y axis** â€” `reference/original/Client/Game.cpp:16530, 16539, 28538-28539` â€” severity: medium
Overview-mode minimap scaling and double-click walk-target conversion divide both axes by `m_sMapSizeX`; correct only for square maps â€” wrong Y coordinates on the three non-square maps (arejail/elvjail 200Ã—120, bisle 274Ã—250). **Recommendation:** fix (ledger).

**U6. Press-to-front re-runs EnableDialogBox side effects** â€” `reference/original/Client/Game.cpp:16053, 16947, 16817-16819, 17254` â€” severity: medium
Clicking any dialog calls `EnableDialogBox(id,0,0,0)` to raise it. Unguarded cases re-execute on every press: dialog 20 re-enables the item being given (`m_bIsItemDisabled[sV1]=false`), dialog 52 resets its mode to 0, and the default branch kills any active text input. **Recommendation:** fix (ledger) â€” guard the side effects; verify none are load-bearing (the input-cancel may be relied upon).

**U7. Dead else-if branch in EnableDialogBox case 34** â€” `reference/original/Client/Game.cpp:17148, 17154` â€” severity: low
Both branches test `m_bIsDialogEnabled[34]==false`, so the second branch (Stone of Xelima/Merien auto-detection) is unreachable. **Recommendation:** n/a (do not port) â€” record the lost auto-detect intent.

**U8. Resurrect dialog enable drops the SCREENX/SCREENY offset (and friends)** â€” `reference/original/Client/Game.cpp:516-517` vs `17245-17246` â€” severity: low
Dialog 50 is initialized at 185+SCREENX,100+SCREENY but `EnableDialogBox` case 50 resets it to raw (185,100), opening 80/60 px up-left of nominal. Related: dialogs 44/49/54/58 are initialized in absolute 800Ã—600 coords with no SCREENX at all (Game.cpp:498-543). **Recommendation:** fix â€” folded into the coordinate-normalization pass (C16), ledger.

**U9. Icon panel hover vs click hitbox mismatches** â€” `reference/original/Client/Game.cpp:18622-18654` vs `17494-17548` â€” severity: low
Character icon hover x is 500..537 but click is 503..537; hover rows use y 556..598 while click rows use 554..595 â€” edge pixels highlight without responding to clicks and vice versa. **Recommendation:** fix (ledger) â€” one hitbox per widget.

**U10. Inclusive vs exclusive dialog bounds between focus and click paths** â€” `reference/original/Client/Game.cpp:16051-16052` vs `4201-4202` â€” severity: low
`_iCheckDlgBoxFocus` uses `<=`/`>=` while click/double-click/drop use `<`/`>`; a click exactly on a dialog border selects the dialog but never dispatches the click. **Recommendation:** fix (ledger) â€” consistent bounds.

**U11. Double-click unequip mixes two item-id sources** â€” `reference/original/Client/Game.cpp:28479-28510` â€” severity: medium
`DlbBoxDoubleClick_Character` finds `cItemID` by pixel collision but the unequip branch operates on `m_stMCursor.sSelectedObjectID` from the preceding press; if the press selected nothing or a different item, the wrong item can be released. **Recommendation:** fix (ledger) â€” operate on one source.

**U12. NPC action query dialog size vs clamp mismatch** â€” `reference/original/Client/Game.cpp:362-363` vs `4577-4579, 30544-30546` â€” severity: low
Dialog 20's rect is 252Ã—87 but its cursor-relative re-anchor clamps with 235Ã—100, allowing it to rest up to 17 px past the right screen edge. **Recommendation:** fix.

**U13. DWORD exp underflow + dead statement in exp-bar math** â€” `reference/original/Client/Game.cpp:18713, 18718` â€” severity: low
`uTemp = m_iExp âˆ’ iGetLevelExp(level)` is unsigned; exp below the level base wraps to a huge value (then clamps to a full bar). The following `uTemp = uTemp âˆ’ iMaxPoint3` result is never used. **Recommendation:** fix â€” signed/clamped math; drop the dead statement.

**U14. Guide-map clamp off-by-one between draw and snap** â€” `reference/original/Client/Game.cpp:16490` vs `31359, 28526` â€” severity: low
Draw clamps the minimap to x = 800âˆ’128 while drag-release snap and double-click use 799âˆ’128 â€” a 1 px disagreement between drawn and interactive position. **Recommendation:** fix.

**U15. Double-click requires pixel-identical cursor position** â€” `reference/original/Client/Game.cpp:31253-31254` â€” severity: medium
A double click registers only within `DEF_DOUBLECLICKTIME` (300 ms) AND with `msX/msY` exactly equal to the previous click pixel; any 1 px drift cancels it â€” unreliable with modern high-DPI mice. *(Merged: client-core + client-ui.)* **Recommendation:** fix (ledger) â€” small movement tolerance; both docs recommend it.

**U16. PutString_SprFont treats pure black as "no tint" (draws white)** â€” `reference/original/Client/Game.cpp:7870-7872` â€” severity: low
Passing RGB(0,0,0) takes the `PutSpriteFast` path which renders the glyph untinted; callers wanting dark text pass (10,10,10) or (1,1,8) instead. **Recommendation:** preserve â€” call-site convention is load-bearing; document the (10,10,10) idiom for ported coordinates.

**U17. Chat history dialog initialized with SCREENY added twice, overlaps the HUD strip** â€” `reference/original/Client/Game.cpp:299-302` â€” severity: low
Dialog 10's `sY = 273 + SCREENY + SCREENY = 393`; with height 162 its bottom (555) extends under the always-on-top icon panel (y â‰¥ 548), so the HUD covers its bottom edge when dragged down. **Recommendation:** fix â€” normalize in the coordinate pass (the double offset was an intentional-looking nudge toward the HUD band), ledger.

**U18. Duplicated condition in inventory double-click repair check** â€” `reference/original/Client/Game.cpp:28581` â€” severity: low
`(m_bIsDialogEnabled[23]==false)` is tested twice in the same expression; the second was presumably meant for a different dialog. **Recommendation:** preserve effective behavior (single test); note the unknown intent.

**U19. HUD order slots 59/60 protected only by loop bounds** â€” `reference/original/Client/Game.cpp:692-693, 17274-17287` â€” severity: info
The gauge/icon panels are pinned by hand-tuned loop limits (compaction runs 0..58, init reset 0..57); overflow appends are silently dropped. Works, but fragile by construction. **Recommendation:** fix â€” model the pinned HUD as an explicit always-on-top layer.

**U20. "Level Up!/Restart" HUD text hotspot overlaps the playfield** â€” `reference/original/Client/Game.cpp:31204-31232` â€” severity: low
The hotspot (725..785, 510..525) is handled inline in CommandProcessor (not DlgBoxClick) and eats world clicks there whenever visible; Restart is also reachable via the sys-menu (double path). **Recommendation:** preserve â€” original behavior; revisit with the HUD re-anchor ledger entry.

---

## networking & wire protocol (N1â€“N11)

**N1. Character-list appr-color width mismatch (server writes 8 bytes, client reads 4)** â€” `reference/original/HGServer/LoginServer.cpp:139, 232` vs `reference/original/Client/CharInfo.h:26` + `Client/Game.cpp:13800` â€” severity: high
`GetCharList` pushes appr-color via `Push(cp2, iApprColor)` where `iApprColor` is u64 (8 bytes â†’ 46-byte records); the client `Pop`s into `int m_iApprColor` (4 bytes â†’ 42-byte records). The client walks `cp` continuously, so every character after the first is misaligned by 4 bytes Ã— prior count â€” masked only because appr-color is always 0 (see L4). *(Merged: networking + login-account.)* **Recommendation:** fix (ledger) â€” one identical width on both ends (recommend 8-byte appr-color) and re-anchor per record; bit-identical replication of the broken stream is pointless.

**N2. MSGID_REQUEST_CREATENEWACCOUNT field offsets disagree client vs server** â€” `reference/original/Client/Game.cpp:1272-1325` vs `reference/original/HGServer/LoginServer.cpp:983-988` â€” severity: medium
Client writes gender/age/country/SSN between email and quiz; the server `Pop`s quiz at offset 76 and answer at 121 â€” where the client put gender/age/SSN. Stored account-Quiz/Answer are garbage; inert because never read back. Only name(10)/password(10)/email(50) are reliably aligned. *(Merged: networking + login-account.)* **Recommendation:** preserve (wire) the client packet bytes; the new login server may parse the true offsets (ledger).

**N3. Enter-game handoff ignores the server-sent game address/port** â€” `reference/original/Client/Game.cpp:14154-14170` + `reference/original/HGServer/LoginServer.cpp:1338-1342` â€” severity: medium
On `DEF_ENTERGAMERESTYPE_CONFIRM` the client parses the 16-byte address + WORD port + 20-byte name into locals, then connects to `m_cLogServerAddr : m_iGameServerPort` (login address + login.cfg port) instead; the server also stuffs the *login* port into the "game port" field. Multi-HG world routing is dead; bytes are still consumed so framing stays aligned. *(Merged: client-core + networking + login-account.)* **Recommendation:** preserve (wire) â€” emit the 38-byte CONFIRM body and consume the fields; functionally honor the handoff in the remake's separate-loginserver design behind a ledger entry.

**N4. MSGID_COMMAND_COMMON 27-byte form under-runs the server's 57-byte parse** â€” `reference/original/Client/Game.cpp:1701-1733` vs `reference/original/HGServer/Game.cpp:11963-11996` â€” severity: medium
The client sends a 27-byte (no-string) common form, but `ClientCommonHandler` always reads the 57-byte layout including `pString(30)+iV4(4)` past the sent bytes â€” works only because the queue scratch `m_pMsgBuffer` is ZeroMemory'd and the relevant handlers don't use the over-read fields. **Recommendation:** preserve (wire) the per-type sizes the client sends; fix the parse to size each common-type body explicitly.

**N5. CMisc::bEncode/bDecode are dead no-ops but still called** â€” `reference/original/HGServer/Misc.cpp:237, 253` (client `Misc.cpp:217, 227`) â€” severity: low
Both return true before performing any XOR; the server calls `bDecode` on name/account/password after the XSocket XOR-decrypt (Game.cpp:1550) â€” it does nothing. The "two-layer encryption" is really one layer. **Recommendation:** fix â€” drop the dead layer (no wire change); see L5 for the security consequence.

**N6. Server XSocket uses scalar delete on array-new buffers (UB)** â€” `reference/original/HGServer/XSocket.cpp:49-53, 61-62` â€” severity: low
Destructor and `bInitBufferSize` use `delete` on `new char[...]` buffers; only the client copy (Client/XSocket.cpp:44-47) correctly uses `delete[]`. **Recommendation:** n/a (do not port) â€” disappears with `std::vector` in shared/net.

**N7. Accept-path auto-ban writes BannedList.cfg on >9 connections per IP** â€” `reference/original/HGServer/Game.cpp:393-412` â€” severity: high (operational)
More than 9 concurrent connections from one IP appends `banned-ip = <ip>` to GameConfigs/BannedList.cfg and permanently bans it â€” a NAT/proxy/LAN-cafÃ© of legitimate players self-bans. **Recommendation:** fix (ledger) â€” rate-limit shared IPs; never write permanent bans from the accept path.

**N8. MSGID value collision: 0x0EA03202 is TELEPORT_LIST (client) and CITYHALLTELEPORT (server)** â€” `reference/original/Client/NetMessages.h:328` vs `reference/original/HGServer/NetMessages.h:381` + `Game.cpp:11662` â€” severity: medium
The client sends 0x0EA03202 as a teleport-list request; the server's dispatch treats it as a cityhall teleport. Same value, divergent names across the two NetMessages.h copies â€” the server's handler is what actually runs. **Recommendation:** preserve (wire) the value; single-source the constant in shared/net under one name with the server's semantics.

**N9. Frame size underflow when wMsgSize < 3** â€” `reference/original/Client/XSocket.cpp:233-248` â€” severity: low
Body length is computed as `*wp âˆ’ 3` into `m_dwReadSize`; a crafted frame with `wMsgSize < 3` underflows to a huge value, caught by the next `m_dwReadSize > m_dwBufferSize` check (reset, no overflow). **Recommendation:** fix â€” explicitly reject frames smaller than 6 bytes (minimum header) in shared/net.

**N10. Object-id banding is the only event-body type discriminator** â€” `reference/original/Client/Game.cpp:40335, 13611` â€” severity: info (protocol invariant)
Event bodies have no type/length field beyond the frame size; the client decides player/NPC/short-form purely from id ranges (<10000 player, <30000 NPC, â‰¥30000 short-form). An id in the wrong band silently mis-parses the rest of the frame. **Recommendation:** preserve (wire) â€” document the bands as protocol invariants in shared/net.

**N11. cKey is 1..255, never 0 (and 0 means plaintext)** â€” `reference/original/Client/Game.cpp:1128` â€” severity: info
`cKey = rand()%255 + 1` â€” never 0 (good) but only 255 distinct keys. **Recommendation:** preserve (wire) â€” keep identical for compat.

---

## server game logic (G1â€“G29)

**G1. Stat-respec mapping bug in bChangeState** â€” `reference/original/HGServer/Game.cpp:24223` â€” severity: high
`DEF_VIT` increments the Int counter, `DEF_DEX` increments Vit, `DEF_INT` increments Dex (only Str/Mag/Chr map correctly); the HP/MP/SP pool reductions at :24152 then operate on the misassigned counters â€” every majestic stat redistribution moves the wrong stats. **Recommendation:** fix (ledger) â€” a character-corrupting defect in a mod feature, not a quirk players relied on.

**G2. bCheckLevelUp always returns false; starter-gold code dead and wrong** â€” `reference/original/HGServer/Game.cpp:23997, 33510-33531` â€” severity: low
`bCheckLevelUp` unconditionally returns false, so `CalcExpStock`'s levelâ‰¤5 / levelâ‰¤20 gold grants never run â€” and had they run, both grant 100000 gold against comments saying 100/300. **Recommendation:** preserve â€” the dead code stays dead (no starter gold); n/a for the grant blocks.

**G3. PK exp-loss unsigned underflow (insta-max-level exploit)** â€” `reference/original/HGServer/Game.cpp:24899-24901, 25250-25251`; `Client.h:106` â€” severity: critical
`m_iExp` is DWORD but `ApplyPKpenalty`/`ApplyCombatKilledPenalty` subtract exp and test `< 0` (never true unsigned). Low-exp players wrap to ~4 billion exp and the level-up loop takes them to max â€” the classic exploited Helbreath bug. **Recommendation:** fix (ledger) â€” signed/clamped exp; the game-logic doc calls this a mandatory fix entry.

**G4. Party exp bonus integer-divided to zero** â€” `reference/original/HGServer/Game.cpp:45860` â€” severity: medium
`unit = (exp + exp*(members/DEF_MAXPARTYMEMBERS))/members` performs integer division `members/100` before the float cast, so the intended party bonus is always 0 for parties under 100 members. **Recommendation:** preserve â€” the live balance never had the bonus; ledger candidate for a deliberate buff later.

**G5. BerserkWand magic damage bonus is dead code** â€” `reference/original/HGServer/Game.cpp:28176` â€” severity: low
`iDamage *= (int)1.2` truncates the constant to 1 before multiplying; the +20% magic damage for wands 732/738 never applies. **Recommendation:** preserve â€” no bonus was live; ledger.

**G6. Magic kills NPCs only at HP < 0 (zombie mobs at exactly 0)** â€” `reference/original/HGServer/Game.cpp:28541` vs `:54447` â€” severity: medium
`Effect_Damage_Spot` checks `m_iHP < 0` while melee uses `<= 0`; a spell leaving an NPC at exactly 0 HP leaves it alive until the next hit. **Recommendation:** preserve â€” gameplay-visible combat quirk; ledger.

**G7. Null-check inversion that can only crash** â€” `reference/original/HGServer/Game.cpp:53410` â€” severity: low
`if ((m_pMapList[x] == 0) && (m_pMapList[x]->m_bIsHeldenianMap) ...)` dereferences the pointer just confirmed null; with valid pointers the condition is always false, so the intended Heldenian early-out never ran. **Recommendation:** preserve effective behavior (treat the whole condition as false); ledger the intended check â€” "fixing" it to the obvious `!= 0` would enable logic that never ran live.

**G8. m_pClientList dereferenced before its null check in PlayerMagicHandler** â€” `reference/original/HGServer/Game.cpp:17547-17549` â€” severity: low
`m_bMagicConfirm = true` is written through `m_pClientList[iClientH]` two lines before the null guard. **Recommendation:** fix â€” reorder; no behavior change for valid handles.

**G9. Wrong client index in special-ability swap notify** â€” `reference/original/HGServer/Game.cpp:32941` â€” severity: medium
`SendNotifyMsg(0, i, DEF_NOTIFY_SPECIALABILITYSTATUS, 3, ...)` uses stale loop variable `i` instead of `iClientH`, so the cooldown notice goes to the wrong (or no) client. **Recommendation:** fix (ledger) â€” misrouted packets are defects, not behavior.

**G10. Special-ability/jail/dead-penalty timers tick 3Ã— too fast** â€” `reference/original/HGServer/Game.cpp:3933, 3950, 3958` vs `:47052` â€” severity: high
`CheckClientResponseTime` decrements `m_iSpecialAbilityTime`, `m_iLockedMapTime`, `m_iDeadPenaltyTime` by 3 per ~1 s pass (a leftover from a 3 s cadence): the 1200 s hero cooldown really lasts ~400 s, the "3 minute" jail ~1 minute â€” while shut-up/rating timers in the same function decrement by 1. **Recommendation:** preserve â€” the Ã—3 speed is the live behavior players knew; ledger with the derivation so the constants aren't "corrected" by accident.

**G11. Rare poison-blade attribute procs on swing, not on hit** â€” `reference/original/HGServer/Game.cpp:10115-10138` â€” severity: medium
The poison weapon attribute (main rare type 2) is applied in the attack-motion handler before any hit roll, so whiffed attacks still poison the target. **Recommendation:** preserve â€” live combat behavior; ledger.

**G12. December candy condition always true, plus silent no-drop in bucket 9** â€” `reference/original/HGServer/Game.cpp:48345-48352` â€” severity: low
`(m_sType == 61 || 55)` is constant-true, so *every* mob type drops candy on the 10001â€“12000 loot roll in December (not just Rudolph/Rabbit); outside December `iItemID` stays 0 and `_bInitItemAttr` fails, silently producing no drop for that bucket. *(Merged: server-game-logic + server-world.)* **Recommendation:** preserve â€” seasonal flavor of the oracle; ledger.

**G13. Boss multi-drop switch fall-through skews probabilities** â€” `reference/original/HGServer/Game.cpp:48088-48168` â€” severity: high (economy)
Wyvern/Fire-Wyvern/Abaddon tier `switch(iDice(1,n))` cases lack breaks between gated assignments, so low rolls also evaluate all higher cases â€” actual drop odds differ substantially from the apparent tables. **Recommendation:** preserve exactly â€” drop statistics are part of the oracle; ledger documents the true (post-fall-through) distribution.

**G14. Duplicate condition in DarkKnight weapon upgrade** â€” `reference/original/HGServer/Game.cpp:52228` â€” severity: medium
`(m_sIDnum == 709) || (m_sIDnum == 709)` repeats the same ID; the second comparison was presumably meant for 718/727, so those items miss the transmute path. **Recommendation:** preserve â€” those items simply lacked the path live; ledger candidate fix.

**G15. Equip stat-requirement failure releases the wrong item** â€” `reference/original/HGServer/Game.cpp:12662-12664` â€” severity: medium
On failing an armor stat requirement the server notifies ITEMRELEASED for the *new* item index but calls `ReleaseItemHandler` on the currently equipped slot item, desyncing client/server equip state. **Recommendation:** fix (ledger) â€” client/server desyncs are defects.

**G16. iGetComboAttackBonus guard permits out-of-bounds table reads** â€” `reference/original/HGServer/Game.cpp:37269-37272` â€” severity: low
Combo counts 5â€“6 pass the `>6` guard but the static bonus arrays only have indices 0â€“4; latent because the combo counter wraps to 1 after 4 (:53984). **Recommendation:** fix the guard â€” no behavior change on the live wrap.

**G17. Mana always consumed at MAGIC_NOEFFECT** â€” `reference/original/HGServer/Game.cpp:20108-20124` â€” severity: medium
Spells that abort with no effect (already-buffed target, invalid target via goto MAGIC_NOEFFECT) still charge full mana and grant magic SSN â€” exploited historically for AFK magic training. **Recommendation:** preserve â€” players relied on it; ledger.

**G18. Repair price arithmetic: near-free repairs, negative price edge, unvalidated confirm** â€” `reference/original/HGServer/Game.cpp:31675-31681, 31710` â€” severity: medium
`sPrice = wPrice/2 âˆ’ (cur/max)*wPrice/2` approaches 0 for nearly-new items (by design-ish); for `cur > maxLife` (possible via lifespan mods) the short-cast price goes negative â€” then `(DWORD)sPrice` fails the gold check with "not enough gold" (per the world doc) and one reading of the confirm path would *add* gold via `SetItemCount(gold âˆ’ sPrice)`; the confirm handler also never re-validates `cRepairWhom`. *(Merged: server-game-logic + server-world.)* **Recommendation:** preserve the price formula; fix (ledger) the negative-price edge with a clamp at 0 and re-validate the repairer.

**G19. Hammer skill SSN cap inconsistent between code paths** â€” `reference/original/HGServer/Game.cpp:25674` vs `:25815` â€” severity: medium
`CalculateSSN_ItemIndex` caps skill 14 (Hammer) by DexÃ—2; `CalculateSSN_SkillIndex` caps it by IntÃ—2 â€” training caps differ depending on which path raised the skill. **Recommendation:** preserve both paths as-is; ledger.

**G20. Illusion-Movement spells shipped as damage type** â€” `reference/original/Files/GameConfigs/Magic.cfg:68, 79` â€” severity: high
Illusion-Movement (77) and Mass-Illusion-Movement (95) are configured as `m_sType 21` (DAMAGE_AREA_NOSPOT) with 7d7+20 dice instead of confuse subtype 4 â€” as shipped these "buffs" are area damage spells. Data/code mismatch. **Recommendation:** preserve the shipped data (oracle behavior); ledger the canon decision (the confuse-subtype code path exists if a fix is ever chosen).

**G21. Archery super-attack demotion turns a bow request into melee** â€” `reference/original/HGServer/Game.cpp:35650-35656` â€” severity: medium
`_CheckAttackType` case 25 demotes failed bow supers to type 2, then the final `wType < 40` check rewrites it to 1 (melee) for non-bow wielders instead of rejecting. **Recommendation:** preserve â€” live combat edge; ledger.

**G22. bCheckTotalSkillMasteryPoints down-skill case 3 falls through** â€” `reference/original/HGServer/Game.cpp:29914-29935` â€” severity: low
`case 3:` (Magic-Resistance) has no body and falls into `default`, so MR is drained like any other skill despite the comment implying special handling. **Recommendation:** preserve; ledger.

**G23. _PenaltyItemDrop re-search path double-penalizes** â€” `reference/original/HGServer/Game.cpp:25295-25308` â€” severity: medium
If the cached Zemstone index is stale, the re-search drops the found Zemstone and then `goto PID_DROP` also runs the normal random drops when no replacement is found. **Recommendation:** preserve â€” rare live path; ledger.

**G24. Crafting reuses recipe fields with inverted semantics** â€” `reference/original/HGServer/Game.cpp:36423, 36442-36470` â€” severity: medium (porting hazard)
For `crafting =` recipes the SkillLimit field means *loss-risk percent* and Difficulty means *success percent* (`1d100 > difficulty` fails) â€” the opposite of the alchemy semantics. Trivially ported wrong. **Recommendation:** preserve semantics exactly; the asset compiler renames the fields to what they mean.

**G25. dwTimeGap >= 0 always true in the move-frequency check** â€” `reference/original/HGServer/Game.cpp:46998` â€” severity: low
DWORD comparison `>= 0` is vacuous; wrapped negative gaps pass the speedhack check â€” a lost signed-comparison intent. **Recommendation:** n/a (do not port) â€” the remake's anti-cheat uses server-side clocks (per the game-logic doc), not client timestamps.

**G26. Dead else-if branch in GetExp dungeon exp reduction** â€” `reference/original/HGServer/Game.cpp:45820-45825` â€” severity: low
The level â‰¥ 80 aresdend1/elvined1 branch shadows the second (exp/4) branch â€” effectively only the /10 rule exists. **Recommendation:** preserve â€” only /10 was live.

**G27. Magic.cfg Cancellation gold cost âˆ’200 = never purchasable** â€” `reference/original/Files/GameConfigs/Magic.cfg:67` â€” severity: low
Negative cost means "not for sale", so the magic shop can never sell Cancellation; only item/GM routes grant it. **Recommendation:** preserve â€” shipped data.

**G28. Drop config shipped as "always drop, almost always valuable"** â€” `reference/original/Files/GameConfigs/Settings.cfg` + `Game.cpp:48238` â€” severity: high (economy canon decision)
`primary-drop-rate = 1` / `secondary-drop-rate = 1` turn the code's documented 35% / standard-vs-valuable economy into ~100% drops; code comments describe retail intent of 6500. **Recommendation:** verify first / ledger â€” decide whether the remake oracle is the shipped cfg (this fork's live economy) or the code defaults.

**G29. DEF_CHARPOINTLIMIT = 1000 is a mod balance value** â€” `reference/original/HGServer/Game.h:92` â€” severity: info
Retail HB capped stats far lower (~200); 1000 is baked into every stat check in this fork. **Recommendation:** preserve â€” this fork is the oracle; note the lineage question (see server-game-logic open questions).

---

## server world (W1â€“W33)

**W1. Transposed tile stride (sizeY used as row stride)** â€” `reference/original/HGServer/Map.cpp:186, 525` and ~40 sites (e.g. `Game.cpp:1407, 23563, 53963, 39936`) â€” severity: high (3 maps)
Every tile access computes `m_pTile + x + y*m_sSizeY` instead of `y*m_sSizeX`. Loader and readers agree, so it cancels on square maps â€” but `arejail`/`elvjail` (200Ã—120) and `bisle` (274Ã—250) are non-square: distinct coordinates alias the same CTile (e.g. arejail (130,0) == (10,1)), scrambling collision/owner/item state. Stays in-bounds because SizeX > SizeY in all three. *(Merged: server-world + asset-formats.)* **Recommendation:** fix (ledger) â€” correct the stride (identical behavior on square maps), assert squareness when importing legacy maps, and ledger the divergence on the three non-square maps.

**W2. Fly-space check truncates Y to char** â€” `reference/original/HGServer/Map.cpp:193` â€” severity: medium
`bCheckFlySpaceAvailable(short sX, char sY, ...)` declares Y as `char`; projectile pass-through checks are wrong beyond y=127 on large maps (most of 524Ã—524 middleland). **Recommendation:** preserve initially (oracle combat behavior), flagged as a fix candidate after archery A/B against the prebuilt server â€” ledger either way.

**W3. Tile item-stack overflow silently deletes the oldest item** â€” `reference/original/HGServer/Map.cpp:370-372` â€” severity: medium
`bSetItem` deletes the item in slot 11 when a 13th item lands on a tile; players can grief-destroy drops by stacking 12 items. **Recommendation:** preserve â€” known live behavior; ledger.

**W4. mobevent-amount keyword poisons the whole map .txt parse** â€” `reference/original/HGServer/Game.cpp:23264-23277` â€” severity: low (latent)
The handler resets `cReadModeB` but never `cReadModeA`, so all subsequent tokens (including `[END-MAP-INFO]`) are swallowed and the final state check rejects the entire map file. No shipped map uses the keyword. **Recommendation:** n/a at runtime; the asset compiler rejects/warns on the keyword.

**W5. Heldenian tower kill counter indexes the NPC list with a map index** â€” `reference/original/HGServer/Game.cpp:11251-11259` â€” severity: high
`NpcKilledHandler` reads `m_pNpcList[m_pNpcList[iNpcH]->m_cMapIndex]->m_cSide` â€” an unrelated or null NPC â€” when tallying destroyed towers; counters can corrupt or crash. **Recommendation:** fix (ledger) â€” required if Heldenian is ever functional; crash class.

**W6. HeldenianTower map directive never stores the Y coordinate** â€” `reference/original/HGServer/Game.cpp:23516-23526` â€” severity: high
Parser case 4 validates the Y token then only does `iIndex++`; `m_stHeldenianTower[i].dY` stays 0. The `iIndex` counter is also shared with strike-point/item-event/door sections, scattering records. **Recommendation:** fix (ledger) â€” Heldenian config is unusable as parsed; the compiler parses it correctly.

**W7. Automated Heldenian scheduling is entirely dead (broken starter, never ticked)** â€” `reference/original/HGServer/Game.cpp:55769-55811, 55485-55499, 47125-47133`; `Game.h:1160-1162` â€” severity: high
`HeldenianWarStarter`/`Ender` are brace-less `for` loops with the schedule match inverted (`day != && hour != && minute !=`), read `m_stHeldenianSchedule[10]` / `m_pMapList[100]` out of bounds, use IDA placeholder members (var_88C/var_89C/var_8A0), and `OnTimer` never even calls the starter (only Crusade/Apocalypse tick). Only GM manual start works. *(Merged: server-world Ã—2 + dead-code.)* **Recommendation:** n/a (do not port the broken decompiled functions); re-derive scheduling from the live `GlobalStartHeldenianMode` GM path â€” ledger.

**W8. RANDOMWAYPOINT spawn rolls different waypoints for X and Y** â€” `reference/original/HGServer/Game.cpp:8737-8738` â€” severity: low
`bCreateNewNpc` takes x from one randomly-rolled waypoint and y from another, so spawns can land at coordinate combinations belonging to no configured waypoint. **Recommendation:** preserve â€” live spawn spread; ledger.

**W9. Crusade middleland skip breaks the entire MobGenerator loop** â€” `reference/original/HGServer/Game.cpp:25897` â€” severity: high (during crusade)
The middleland check uses `break` instead of `continue`, so every map after middleland in the array gets no random mob generation while crusade runs. **Recommendation:** preserve â€” live crusade-period world behavior; ledger (strong fix candidate, but it changes wartime spawn pressure).

**W10. NPC attack-speed jitter DWORD underflow** â€” `reference/original/HGServer/Game.cpp:8973-8980` â€” severity: low
`dwActionTime âˆ’ 700` underflows for NPCs with action time < 700 ms; the `< 600` clamp cannot catch the wrap, so the NPC skips that action window. **Recommendation:** preserve; ledger.

**W11. RANDOMWAYPOINT with one waypoint divides by zero** â€” `reference/original/HGServer/Game.cpp:26940` (also `:8806`) â€” severity: medium (crash, data-dependent)
`rand() % (m_cTotalWaypoint âˆ’ 1)` crashes when a RANDOMWAYPOINT NPC is configured with exactly one waypoint; no shipped data triggers it. **Recommendation:** fix â€” guard; no behavior change on shipped data.

**W12. TargetSearch self-check aborts the scan column** â€” `reference/original/HGServer/Game.cpp:10429` â€” severity: medium
Finding itself executes `break` in the inner Y loop instead of `continue`, leaving an aggro blind spot in the tiles below the NPC in its own column. **Recommendation:** preserve â€” live AI behavior; ledger.

**W13. Frost/Nizie fall through into Beholder's attack case** â€” `reference/original/HGServer/Game.cpp:10885-10886` â€” severity: medium
Missing `break` between case 63/79 and case 53 in `NpcBehavior_Attack`: Frost and Nizie run the freeze-proc logic twice per ranged attack. **Recommendation:** preserve â€” live mob freeze rates; ledger.

**W14. Reversed exp dice ranges become huge unsigned iDice ranges** â€” `reference/original/HGServer/Game.cpp:16888` with `:17037`; data in `reference/original/Files/GameConfigs/NPC.cfg` â€” severity: medium
`iDice` takes a DWORD range; templates with expMax < expMin (Demon 10500â†’1200, Claw-Turtle 1600â†’1200) produce `rand()%huge` â€” exp far below intent. Fire-Wyvern's row is also column-shifted. **Recommendation:** preserve â€” shipped data + code are the oracle; the compiler reports the reversed pairs; ledger.

**W15. Shop purchase price truncated to WORD** â€” `reference/original/HGServer/Game.cpp:13641-13656` â€” severity: medium
The deducted gold and treasury credit pass through 16-bit `wTempPrice`; any post-discount price over 65535 undercharges the buyer. **Recommendation:** fix (ledger) â€” an undercharge exploit vector, not a behavior players depended on.

**W16. Sell-confirm casts depreciated weapon price to short** â€” `reference/original/HGServer/Game.cpp:31282` (vs quote path `:31117`) â€” severity: medium
`ReqSellItemConfirmHandler` uses `(short)d3` while the quote path uses `(int)`; expensive weapons can quote one price and pay another (garbage/clamped-to-1). **Recommendation:** fix (ledger) â€” quote and confirm must agree.

**W17. Warehouse location checks disabled for banking** â€” `reference/original/HGServer/Game.cpp:24569-24570, 24777-24778` â€” severity: high (exploit)
The `m_bIsInsideWarehouse` guards are commented out ("wh remove"); the server honors bank deposit/retrieve packets from anywhere â€” exploitable with a modified client (mid-fight stashing). **Recommendation:** fix (ledger) â€” restore the location check; note this was a deliberate fork deviation, so the ledger entry records the canon choice.

**W18. Schedule.cfg shares one index across all event types** â€” `reference/original/HGServer/Game.cpp:47193-47331` â€” severity: medium
A single `iIndex` is incremented by entries of all schedule types (crusade/apocalypse/heldenian), so interleaved entries burn slots in the other arrays, leading slots stay {0,0,0} (which would match Sunday 00:00), and the capacity warnings fire early. The shipped file avoids it by ordering. *(Merged: server-world + asset-formats.)* **Recommendation:** fix â€” the config compiler parses each list independently; runtime behavior preserved trivially since shipped data dodges the bug.

**W19. Construction-kit clearance loop bounded by dX instead of dY** â€” `reference/original/HGServer/Game.cpp:42773-42774` â€” severity: medium
`__bSetConstructionKit` scans `for (iy = dYâˆ’3; iy <= dX+5; iy++)` â€” the Y loop bound uses the X coordinate, so the structure clearance area is wrong whenever dX â‰  dY. **Recommendation:** fix (ledger) â€” coordinate-typo class; live behavior depended unintendedly on build position.

**W20. Heldenian winner reward re-adds the player's total exp** â€” `reference/original/HGServer/Game.cpp:56255-56258` â€” severity: critical (balance)
`CheckHeldenianResultCalculation` computes `GetExp(client, playerTotalExp + 1.2*contribution)` â€” doubling a winner's lifetime exp. Almost certainly a decompile artifact of `exp += contribution*1.2`. **Recommendation:** fix (ledger) â€” implement the evident intent; preserve would double-exp every Heldenian winner.

**W21. RequestHeldenianTeleport always rejects and sends a zeroed buffer** â€” `reference/original/HGServer/Game.cpp:55731-55758` â€” severity: high
The result is unconditionally overwritten with REJECT; the payload is written through a pointer into the *received* packet while the zeroed `cTxt` buffer is what gets sent (36 bytes of zeros). **Recommendation:** fix (ledger) â€” required if Heldenian is revived; live behavior = the Gail teleporter never works.

**W22. Guild GUID is a collision-prone sum** â€” `reference/original/HGServer/Game.cpp:13328` â€” severity: medium
`GUID = wYear+wMonth+wDay+wHour+wMinute+timeGetTime()`; near-simultaneous guild creations can collide, corrupting crusade contribution routing and war-unit ownership. **Recommendation:** fix (ledger) â€” unique ids internally; preserve the wire/save field width.

**W23. Guild teleport/construct LRU eviction writes out of bounds** â€” `reference/original/HGServer/Game.cpp:47559, 44413` â€” severity: high (memory corruption)
After the eviction search loop, both `GSM_SetGuildTeleportLoc` and `GSM_SetGuildConstructLoc` write `m_pGuildTeleportLoc[i]` with `i == DEF_MAXGUILDS` (1000) instead of `iIndex` â€” heap corruption once the cache fills. **Recommendation:** fix â€” crash/corruption class; no observable pre-corruption behavior to preserve.

**W24. Rain fire-lifetime reduction math inconsistent** â€” `reference/original/HGServer/Game.cpp:25512-25514` â€” severity: low
Status 1 halves fire lifetime, but status 2 computes `t/2 âˆ’ t/3 = t/6` and status 3 `t/3 âˆ’ t/4 = t/12` â€” clearly not the intended progressive reduction. **Recommendation:** preserve â€” live decay rates; ledger.

**W25. Fish/mineral generators break instead of continue on an unconfigured spawn point** â€” `reference/original/HGServer/Game.cpp:34711, 36724` â€” severity: medium
Rolling an index whose point is (âˆ’1,âˆ’1) aborts the whole per-map loop, silently starving all maps later in the array of fish/minerals that tick. **Recommendation:** preserve â€” live world behavior; ledger (fix candidate).

**W26. bPlantSeedBag compares the owner handle to an owner type** â€” `reference/original/HGServer/Game.cpp:53053` â€” severity: low
`sOwnerH == DEF_OWNERTYPE_NPC` compares the tile owner *handle* to the constant 2; the "cannot plant on a structure" check only fires when the owner happens to be NPC handle 2. **Recommendation:** preserve effective behavior (check ~absent); ledger.

**W27. Crop counter cannot decrement once at cap** â€” `reference/original/HGServer/Map.cpp:640-663` â€” severity: medium
Both `bAddCropsTotalSum` and `bRemoveCropsTotalSum` are gated by `m_iTotalAgriculture < DEF_MAXAGRICULTURE` (200); once a map hits the cap the counter can never go down, permanently blocking planting until restart. **Recommendation:** fix (ledger) â€” a restart-dependent lockout, not a gameplay rule.

**W28. MobGenerator reads uninitialized locals** â€” `reference/original/HGServer/Game.cpp:25879, 26491, 26619, 26683` â€” severity: medium
`bIsSpecialEvent` is never initialized false (stack garbage on the first map); `bMaster` is read when naming-value allocation fails; `cWaypoint[11]` is passed uninitialized for RANDOM movetype spawns. **Recommendation:** fix â€” the original behavior was nondeterministic garbage, so there is nothing deterministic to preserve.

**W29. NpcBehavior_Flee with no target uses an uninitialized flee vector** â€” `reference/original/HGServer/Game.cpp:11354-11367` â€” severity: medium
If TargetSearch finds nothing and `m_cTargetType` is 0, the switch leaves dX/dY uninitialized before the mirror-flee calculation (and target index 0 would be dereferenced). **Recommendation:** fix â€” same nondeterminism rationale as W28.

**W30. UpdateHeldenianStatus reads uninitialized flags** â€” `reference/original/HGServer/Game.cpp:56293-56318` â€” severity: medium
`bFlag` and `iShortCutIndex` are only assigned when a heldenian map is found but are tested on every map iteration â€” stack garbage controls notification loops. **Recommendation:** fix.

**W31. iRegisterOccupyFlag null-checks the array pointer, not the new element** â€” `reference/original/HGServer/Map.cpp:715` â€” severity: low
`if (m_pOccupyFlag == 0)` after `new COccupyFlag` checks the member array address (never null) instead of the allocation â€” dead error path. **Recommendation:** fix â€” check the allocation; no behavior change.

**W32. Weather table deliberately diverged from stock (rain vs snow)** â€” `reference/original/HGServer/Game.cpp:34845-34847` â€” severity: medium (canon decision)
This fork rolls `iDice(1,3)` (rain) where stock code rolled `iDice(1,3)+3` (snow), commented "This original code looks fucked" â€” a deliberate fork deviation. **Recommendation:** preserve the fork behavior (this build is the oracle); ledger the stock alternative as the documented canon decision.

**W33. Bank list compaction is a single bubble pass** â€” `reference/original/HGServer/Game.cpp:24638-24644` â€” severity: low (cosmetic)
Only one gap is closed per retrieve; multiple holes persist in the 200-slot bank list (explains scattered bank inventories). **Recommendation:** preserve â€” cosmetic fidelity of bank layouts; ledger.

---

## login & account (L1â€“L11)

**L1. Created characters lose their entire starting kit (items/skills/equip/EOF)** â€” `reference/original/HGServer/LoginServer.cpp:637-694` â€” severity: critical
`ResponseCharacter` appends all `[ITEMLIST]`/`[MAGIC-SKILL-MASTERY]`/`[ITEM-EQUIP-STATUS]`/`[EOF]` content to `pData` (the inbound network buffer) instead of `cFile`, then `fwrite(cFile, ...)` at :694 writes only `cFile`, which ends at `\n\n[ITEMLIST]\n\n`. New character files have no starting items, no skill/magic mastery (the default `0 0 0 3 20 24 0 24` is never applied), no equip status, no `[EOF]`. Almost certainly a port regression in this tree, not 1999 behavior. **Recommendation:** fix (ledger) â€” the remake's character creation persists the full starting kit.

**L2. Cross-account character deletion exploit** â€” `reference/original/HGServer/LoginServer.cpp:735-749` â€” severity: critical (security)
`DeleteCharacter` builds the character file path purely from the packet's charname and `DeleteFile`s it with no check that the charname belongs to the authenticated account's char list â€” any client with one valid account+password can delete any character file by name. **Recommendation:** fix â€” validate ownership; never preserve security holes.

**L3. No account-to-character ownership validation at enter-game** â€” `reference/original/HGServer/Game.cpp:1525, 4788, 7279-7404` â€” severity: critical (security)
`RequestEnterGame`, `RequestInitPlayerHandler`, and `_bDecodePlayerDatafileContents` never verify the logged-in account owns the requested character; the char-file loader has no account-name keyword (the field is write-only). Knowing any character's name plus holding any valid account lets a player log in as that character. **Recommendation:** fix â€” session-token / ownership check per the login-account doc's modern mapping.

**L4. appr-color never populated in the char list (key name mismatch)** â€” `reference/original/HGServer/LoginServer.cpp:211` â€” severity: low
`GetCharList` scans for token `appr-color-new`, but the game server saves `appr-color` (Game.cpp:7952) and character creation writes no appr-color line at all â€” `iApprColor` stays 0, so the char-select preview never shows the saved appearance color. (Also masks N1.) **Recommendation:** fix (ledger) â€” read the real key; resolves alongside N1.

**L5. Passwords stored and compared in plaintext; no-op encode/decode** â€” `reference/original/HGServer/LoginServer.cpp:1051-1055, 344`; `Misc.cpp:232-261` â€” severity: critical (security)
Account files store `account-password = <pw>` verbatim and `AccountLogIn` string-compares plaintext; `CMisc::bEncode/bDecode` are dead no-ops (N5), and the only wire transform is the reversible XSocket framing key. **Recommendation:** fix â€” salt+hash storage; the *wire* remains byte-compatible (plaintext-after-XOR) in legacy-compat mode, recorded in the ledger.

**L6. Auth bypass when the account-password line is absent** â€” `reference/original/HGServer/LoginServer.cpp:344-396` â€” severity: high (latent security)
`AccountLogIn` only returns NoPass if it *encounters* an `account-password` token that mismatches; a malformed account file lacking the line falls through to `return Ok` with no password check. **Recommendation:** fix.

**L7. Unbounded 30000-byte stack buffer in the character loader** â€” `reference/original/HGServer/Game.cpp:5650-5667` â€” severity: high
`_bDecodePlayerDatafileContents` reads the char file into `char cData[30000]` then memcpy's `dwFileSize` bytes with no bound check; a character file over 30000 bytes (large 200-item bank) smashes the stack. File size is trusted from disk. **Recommendation:** fix â€” sized I/O.

**L8. GetCharList leaks the handle / aborts the list on a single missing char file** â€” `reference/original/HGServer/LoginServer.cpp:121-125` â€” severity: medium
On `CreateFile` failure it calls `CloseHandle` on INVALID_HANDLE_VALUE and returns out of the whole loop, abandoning the remaining characters and the partially built reply. **Recommendation:** fix â€” skip the missing file, continue the list.

**L9. Login default ports (2848/9900) differ from the shipped config (2500/9907)** â€” `reference/original/Client/GlobalDef.h:25-26` â€” severity: low
`bReadLoginConfigFile` falls back to `DEF_SERVER_PORT 2848` / `DEF_GSERVER_PORT 9900` when login.cfg is missing/invalid, but the shipped login.cfg/GServer.cfg use 2500/9907 â€” a missing login.cfg silently points the client at the wrong ports. **Recommendation:** fix â€” explicit "using defaults" diagnostics; settings.json schema-validated per decisions.md.

**L10. SaveAccountInfo modes 2/3 are buggy and dead** â€” `reference/original/HGServer/LoginServer.cpp:1148-1224` â€” severity: low
Double `fread`s (second with size 0) and fragile memcpy splicing; mode 3 can underflow `memcpy(cTxt2, cData, iTest-1)` when `iTest==0`. The live delete/password paths use fstream rewrites instead. **Recommendation:** n/a (do not port).

**L11. First-byte directory sharding sign inconsistency** â€” `reference/original/HGServer/LoginServer.cpp:260` vs `:1379` â€” severity: low
`AscII%d` paths use `name[0]` as a *signed* char in most call sites but `LocalSavePlayerData` casts to unsigned â€” names beginning with a high-bit byte (Korean) would shard save vs load into different directories (`AscII-NN` vs `AscII200+`). **Recommendation:** n/a (do not port) â€” the account store is replaced; the migration importer must check both shard spellings.

---

## asset & data formats (A1â€“A17)

**A1. NPC.cfg header comment contradicts the parser field order (Exp vs Gold; AreaSize unparsed)** â€” `reference/original/HGServer/Game.cpp:16545-16600` vs the `NPC.cfg` header line â€” severity: medium (porting hazard)
The cfg comment lists GoldMin GoldMax ExpMin ExpMax, but parser cases 7â€“10 read ExpDiceMin/Max first, then GoldDiceMin/Max â€” the shipped numbers feed Exp first. The file's 28th column (AreaSize) is never parsed. **Recommendation:** preserve â€” the parser is authoritative; the compiler emits parser-true field names.

**A2. AdminList/BannedList length clamp computed then ignored (buffer overflow)** â€” `reference/original/HGServer/Game.cpp:50414-50417, 50483-50486` â€” severity: medium
`len` is clamped to 10 (GM name) / 20 (banned IP) but the `memcpy` uses `strlen(token)`, overflowing the fixed-size struct fields for longer entries. **Recommendation:** fix â€” the compiler validates entry lengths; runtime never parses raw cfg.

**A3. 50,000-byte stack buffer for config file reads** â€” `reference/original/HGServer/Game.cpp:8149-8161` (cloned at `41247-41256` and elsewhere) â€” severity: medium (latent)
`char cData[50000]` on the stack receives a `ReadFile` of the whole config with no size check; any GameConfigs file over 50,000 bytes smashes the stack (largest shipped: Item3.cfg, 22,061 B). **Recommendation:** fix â€” sized I/O in the importer; runtime parses compiled JSON only.

**A4. Unchecked record indices in nearly all table decoders** â€” `reference/original/HGServer/Game.cpp:8183-8196` (items), `21127+` (magic), client `Game.cpp:8098-8104, 8271-8277`, map point indices in `__bReadMapInfo` â€” severity: medium
`atoi(token)` from the file is used directly as an array subscript with no upper-bound check against DEF_MAXITEMTYPES=5000, DEF_MAXMAGICTYPE=100, DEF_MAXSKILLTYPE=60, waypoint/fish/mineral/initial-point caps â€” malformed config = OOB write. **Recommendation:** fix â€” compiler bounds-checks every index against the original caps.

**A5. Prefix-only keyword matching makes parse correctness depend on if-statement order** â€” `reference/original/HGServer/Game.cpp:23631` vs `23644` (npc / npc-avoidrect), `8491`, `36246`; `reference/original/Client/Game.cpp:7836` â€” severity: high (porting hazard)
`memcmp(token,"npc",3)` also matches `npc-avoidrect` and works only because the longer keyword's check executes later and overwrites the mode; the client shop trigger compares only 4 bytes of "ItemForSale"; the potion trigger 5 bytes. Any reordering changes parsing semantics. **Recommendation:** preserve in the legacy importer (replicate exact precedence); new formats use strict keys.

**A6. Settings.cfg contains keys no parser reads; validations are vacuous** â€” `reference/original/HGServer/Game.cpp:5461-5480` (keyword table), `5240, 5255` (checks); `reference/original/Files/GameConfigs/Settings.cfg` â€” severity: low
`rare-drop-rate`, `jail-mode`, `farm-mode`, `neutral-creatures` exist in the shipped file but match no keyword and are silently ignored; the "must be 1 to 10000" validations test `strlen(token)`, not the numeric value. **Recommendation:** fix â€” compiler warns on unknown keys; document the dead keys as never-functional.

**A7. Client truncates contents1000.txt on an empty noticement payload (latent)** â€” `reference/original/Client/Game.cpp:22458-22464`; `reference/original/HGServer/Game.cpp:41449-41488, 11553-11554` â€” severity: low (latent)
`NoticementHandler` writes the payload on both CONFIRM and REJECT with `fwrite(cp, strlen(cp), ...)`; an empty CONFIRM would truncate the local news file to 0 bytes. Harmless only because the server's size-compare dispatch is commented out and the login-time push always includes full content. **Recommendation:** fix â€” the remake's content sync never truncates on empty payloads.

**A8. Client ignores the .amd TILESIZE header field** â€” `reference/original/Client/MapData.cpp:823-824` vs `reference/original/HGServer/Map.cpp:503, 524` â€” severity: low (latent)
The client bulk-reads `MAPSIZEX*MAPSIZEY*10` bytes assuming 10-byte tile records while the server honors the TILESIZE token per record; a non-10 TILESIZE map would desync client prediction from server collision (none shipped). **Recommendation:** fix â€” one shared map parser in `shared/`.

**A9. Item.cfg negative price encodes not-for-sale** â€” `reference/original/HGServer/Game.cpp:8357-8362` â€” severity: medium (porting hazard)
Price < 0 sets `m_bIsForSale=false` and stores `abs(price)` as the price; several hundred shipped items use the sign-as-flag encoding. **Recommendation:** preserve in the importer; the compiled item JSON gets an explicit `for_sale` flag.

**A10. _iConvertFileXor error path leaks the destination file handle** â€” `reference/original/Client/Misc.cpp:320-332` â€” severity: low
On decoded-header size mismatch it returns false after `fopen(pDestFn,"wt")` without fclose, leaking the FILE* and leaving a zero-byte tmp; `pContents` is also leaked. **Recommendation:** n/a (do not port) â€” the XOR-35 obfuscation is dropped; the importer decodes once.

**A11. Map .txt item-event trailing columns documented but never parsed** â€” `reference/original/HGServer/Game.cpp:23184-23260` vs the `middleland.txt` header comment â€” severity: low
The parser consumes only index, itemName, amount, totalNum, month, day; the documented `type` and `mob_list â€¦ EOL` columns become stray tokens that fall back into the keyword matcher and happen to match nothing. **Recommendation:** preserve parser behavior (6 fields); the compiler reports the dead columns.

**A12. Copy-paste error messages misname fields** â€” `reference/original/HGServer/Game.cpp:8474` (ItemColor logged as "Category"), `41285` (DupItemID logged as "magic number") â€” severity: info
Log text does not match the assigned field in several decoders. **Recommendation:** n/a â€” trust assignments, not messages, when porting.

**A13. Five loader-referenced sound files missing from SOUNDS/** â€” `reference/original/Client/Game.cpp:4092-4105` vs `reference/original/Helbreath/SOUNDS/` â€” severity: low
The loader expects C1-24, M1-156, E1-53; M104, M136â€“M139 and E48 do not exist. Missing files become silent no-op buffers at play time. **Recommendation:** preserve â€” the remake must tolerate the gaps, not error.

**A14. Sound arrays sized 200 vs loader ranges** â€” `reference/original/Client/Game.h:81` (DEF_MAXSOUNDEFFECTS), `Game.cpp:4092-4105` â€” severity: info
Arrays hold 200 slots but only C24/M156/E53 are filled by hardcoded loops; new ids require loader edits, not just files. **Recommendation:** n/a â€” the manifest-driven sound system replaces the convention.

**A15. Typo'd field names baked into the source (m_cGederLimit, Whether*)** â€” `reference/original/HGServer/Game.cpp:8412` et al. â€” severity: info
"GederLimit" (gender) and "Whether" (weather) spellings pervade members and functions. **Recommendation:** fix â€” keep a rename map in the compiler/port notes, never the typos.

**A16. Name-keyed lookups are 20-byte memcmps (prefix collisions possible)** â€” `reference/original/HGServer/Game.cpp:8532`, client `Game.cpp:22053` â€” severity: low
Item names sharing a 20-char prefix would collide in recipe/shop matching; shipped data avoids it. **Recommendation:** fix â€” the compiler asserts uniqueness of truncated names.

**A17. Behavior encoded in map/file names, not data** â€” `reference/original/HGServer/Game.cpp:21952-21956` (fightzone*/icebound), client BGM prefix table (`Game.cpp:30959-30972`), `defaultmw` subdirectory special case (`Game.cpp:40234-40235`) â€” severity: medium (porting hazard)
Fight-zone status, permanent snow, BGM choice and one map-subdirectory rule are keyed off name prefixes. **Recommendation:** fix â€” the compiler bakes explicit flags/fields into per-map JSON, preserving the resulting behavior exactly.

---

## dead & vestigial code (D1â€“D13)

**D1. bReadIP() vs bReadIp() casing mismatch makes the hard-coded-IP fallback dead and unlinkable** â€” `reference/original/Client/Game.cpp:630` and `:14298` â€” severity: low (latent build bug)
The only call site uses `bReadIP()` but the sole definition is `bReadIp()` â€” distinct identifiers; it compiles only because the call sits in the dropped `#else` of `#ifdef DEF_USE_LOGIN`. If DEF_USE_LOGIN were ever turned off the client would fail to link; the 127.0.0.1/2848/9900 fallback is permanently unreachable. **Recommendation:** n/a (do not port).

**D2. Wire-protocol opcode collision 0x0A25 (CLEARGUILDNAME vs REQ_GETOCCUPYFIGHTZONETICKET)** â€” `reference/original/Client/NetMessages.h:80, 84` (also `HGServer/NetMessages.h:94`) â€” severity: medium
Both `DEF_COMMONTYPE_*` names are #defined to 0x0A25; the server only handles the occupy-ticket case (Game.cpp:12263), so any CLEARGUILDNAME send would dispatch into the occupy-ticket handler. **Recommendation:** preserve (wire) the value with the occupy-ticket semantics; retire the CLEARGUILDNAME name in shared/net.

**D3. MSGID_GAMEITEMLOG and MSGID_GAMECRUSADELOG share value 0x210A914F** â€” `reference/original/HGServer/NetMessages.h:520, 527` â€” severity: low
Two distinct log message ids defined to the same DWORD; harmless today because both route to file logging, but a real clash. **Recommendation:** fix â€” internal serverâ†”server ids have no external oracle; reassign before reviving socket log routing.

**D4. Uninitialized forcedIn from a missing default: in the raid-time weekday switch (dead functions)** â€” `reference/original/HGServer/Game.cpp:47871-47882` (`SetTimeOut`/`CheckTimeOut`) â€” severity: low
`int forcedIn;` is set only in cases 0..6 of `switch(wDayOfWeek)` with no default. Both functions are dead (abandoned auto-recall feature), so the parsed `m_sRaidTime*` config is consumed only by the *live* `SetForceRecallTime` path. **Recommendation:** n/a (do not port).

**D5. Server profanity filter bCheckBadWord is a no-op stub** â€” `reference/original/HGServer/Game.cpp:33165` â€” severity: medium (abuse gap)
Walks the input string with an empty loop body and returns false; all profanity/exploit-name filtering is client-only (CGameMonitor/CCurse), trivially bypassed by a custom client. **Recommendation:** fix (ledger) â€” one server-authoritative filter in shared/game.

**D6. NO_MSGSPEEDCHECK guard defined but the guarded code was deleted** â€” `reference/original/HGServer/Game.h:204` â€” severity: medium
`#define NO_MSGSPEEDCHECK` exists but is referenced nowhere; the intended message-rate/flood check was removed while the toggle survived â€” the server has no packet-rate anti-cheat. **Recommendation:** fix â€” shared/net rate limiting is already mandated by decisions.md.

**D7. Remote .bat execution opcodes baked into the protocol** â€” `reference/original/HGServer/NetMessages.h` (MSGID_REQUEST_EXEC_1DOTBAT / _2DOTBAT) â€” severity: info (critical if revived)
Control-server message ids that ran 1.bat/2.bat on the game server; no live handler remains, but an RCE-by-design relic. **Recommendation:** n/a (do not port) â€” must never be revived.

**D8. ~30 bStockMsgToGateServer() call sites are silent no-ops** â€” `reference/original/HGServer/Game.cpp:43649` â€” severity: info
The function body is fully commented out and returns true; call sites across guild/crusade/apocalypse code look like cross-server broadcasts but do nothing (`m_cGateServerStockMsg`, Game.h:1001, is never written). **Recommendation:** n/a â€” porters must not assume these events propagate.

**D9. Client integrity checks effectively disabled** â€” `reference/original/Client/Game.cpp:8201-8221` â€” severity: info
`bCheckImportantFile` only verifies badword.txt exists (release builds); the TREES1.PAK size anti-tamper check is commented out ("inutile ca peut se modifier sans changer la taille!"). No meaningful client file-integrity validation remains. **Recommendation:** n/a (do not port) â€” the remake's integrity strategy is separate.

**D10. CNpc::m_vNpcItem.size()/.at() are syntactically invalid functions left in source** â€” `reference/original/HGServer/Npc.cpp:63-90` â€” severity: info
Raw IDA decompiler output (a std::vector member rendered as free functions with `pTempNpcItem->8` and `>>5` artifacts) wrapped in a `/* */` block â€” documents that NPC loot was a `std::vector<CNpcItem>` in the original binary, reimplemented here as `m_pTempNpcItem[1000]`. **Recommendation:** n/a â€” provenance note only.

**D11. CMap::iAnalyze is an empty shell behind a full signature (and ClearSectorInfo is never called)** â€” `reference/original/HGServer/Map.cpp:678, 724` â€” severity: info
The war-situation analysis helper is stubbed (the Korean comment says it should return a position); the adjacent complete `ClearSectorInfo` is also uncalled (live path uses `ClearTempSectorInfo`). **Recommendation:** n/a (do not port).

**D12. "GayDave" watermark builder with a fragile fixed-60-byte memcpy** â€” `reference/original/HGServer/Game.cpp:973-1056` â€” severity: low
A per-character pointer-walked credits watermark ("Server by Locobans â€¦ www.hb-zion.com â€¦ TEST SERVER MODE") ending in a fixed-size 60-byte memcpy from a possibly-shorter literal. **Recommendation:** n/a (do not port) â€” fork-era credits cruft.

**D13. Reverse-engineered systems shipped with pasted x86 disassembly** â€” `reference/original/Client/Game.cpp:43026-43276` (character colorize, "; colore le personage"), `reference/original/HGServer/Game.cpp:1425-1437` (motion handler) â€” severity: info (fidelity caveat)
These systems were reconstructed from the 3.5x binary, not ported from clean source â€” their behavior is an *approximation* of retail. **Recommendation:** n/a â€” record as a fidelity caveat: for these regions the shipped *binaries*, not this source, are the strongest oracle.
