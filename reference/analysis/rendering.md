# rendering â€” DirectDraw layer and CSprite blitters

Analysis of the original client's entire rendering stack: `reference/original/Client/DXC_ddraw.cpp/.h`
(913/85 lines), `reference/original/Client/Sprite.cpp/.h` (3,153/105 lines), `reference/original/Client/Mydib.cpp/.h`
(BMP loader used by the sprite path), init/table code in `reference/original/Client/Wmain.cpp`, constants in
`reference/original/Client/GlobalDef.h`, and every call-site pattern in `reference/original/Client/Game.cpp`.

Terminology follows `design/decisions.md`: "keyed" (colorkey sprites), "additive effects",
"opaque" tiles; the remake targets SDL3's renderer with `SDL_BlendMode` per draw class.

---

## 1. display initialization and surface topology

### 1.1 objects

`DXC_ddraw` (DXC_ddraw.h:22-83) owns:

| member | meaning |
|---|---|
| `m_lpDD4` | `IDirectDraw7` interface |
| `m_lpFrontB4` | primary surface (the screen) |
| `m_lpBackB4flip` | back buffer of the fullscreen flip chain (fullscreen only) |
| `m_lpBackB4` | **the actual render target**: an 800Ã—600 16-bpp offscreen surface in *system memory* |
| `m_lpPDBGS` | "Pre-Draw BackGround Surface", 832Ã—632 (800+32 Ã— 600+32) tile cache (DXC_ddraw.cpp:125) |
| `m_pBackB4Addr`, `m_sBackB4Pitch` | cached pixel pointer + pitch (in WORDs) of `m_lpBackB4` |
| `m_rcClipArea` | software clip rect used by every CSprite routine |
| `m_rcFlipping` | source/dest rect used at present time |
| `m_cPixelFormat` | 1 = RGB565, 2 = RGB555, 3 = BGR565 (see 1.4) |
| `m_lTrans*`, `m_lFade*` | blend lookup tables (see Â§2) |
| `m_hFontInUse`, `m_hDC` | GDI font (Tahoma 16 px) + DC for text |
| `res_x/res_y/res_x_mid/res_y_mid` | 800/600/400/300, hardcoded in `bInit` (DXC_ddraw.cpp:63-66) |

### 1.2 `bInit` (DXC_ddraw.cpp:57-176)

1. `res_x=800, res_y=600`; `m_rcClipArea = (0,0,800,600)` (DXC_ddraw.cpp:63-68).
2. `DirectDrawCreateEx((GUID*)DDCREATE_EMULATIONONLY, ...)` (DXC_ddraw.cpp:70) â€” **the
   DirectDraw object is created in emulation-only (HEL) mode**. All blits and surface ops are
   software; there is zero hardware acceleration in this client. This is what makes the
   "lock once, keep the pointer" pattern (below) survivable.
3. Fullscreen path (default; `DEF_WINDOWED_MODE` exists only under `_DEBUG`, GlobalDef.h:43-50):
   - `SetCooperativeLevel(EXCLUSIVE|FULLSCREEN)`,
   - `ChangeBPP(CHANGE32BPP)` â€” sets the *desktop* to 32 bpp via `ChangeDisplaySettings`
     (DXC_ddraw.cpp:78, 819-826), then
   - `SetDisplayMode(800, 600, 16, 0, 0)` (DXC_ddraw.cpp:79) â€” the actual game mode:
     **800Ã—600Ã—16**,
   - primary surface with `dwBackBufferCount = 1` flip chain (DXC_ddraw.cpp:83-93),
   - `m_rcFlipping = (0,0,800,600)`.
4. Windowed (debug) path: `ChangeBPP(CHANGE16BPP)` forces the whole desktop to 16 bpp
   (DXC_ddraw.cpp:103), window repositioned to center (with a `cy -= 40` fudge if `cy > 340`,
   DXC_ddraw.cpp:104-107), primary surface only, `m_rcFlipping` = the window rect on the desktop.
5. `InitFlipToGDI` attaches an `IDirectDrawClipper` bound to the HWND to the primary surface
   (DXC_ddraw.cpp:600-635); required for the windowed `Blt` and the IME `FlipToGDISurface` path.
6. `m_lpBackB4 = pCreateOffScreenSurface(800, 600)`; `m_lpPDBGS = pCreateOffScreenSurface(832, 632)`
   (DXC_ddraw.cpp:121-126). `pCreateOffScreenSurface` (DXC_ddraw.cpp:310-324) creates
   `DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY` surfaces and **rounds width up to the next
   multiple of 4** (`if ((wSzX % 4) != 0) wSzX += 4 - (wSzX % 4);`, DXC_ddraw.cpp:316).
7. **Lock-once pattern**: `m_lpBackB4` is locked, `m_pBackB4Addr` (pixel pointer) and
   `m_sBackB4Pitch = lPitch >> 1` (pitch in 16-bit pixels) are cached, then the surface is
   immediately unlocked (DXC_ddraw.cpp:128-132). Every per-pixel blitter in Sprite.cpp writes
   through this stale pointer *without holding a lock*. Legal only because the surface is
   system-memory + emulated.
8. `_TestPixelFormat()` then the 64Ã—64 table build (Â§2).
9. Font: `CreateFont(16, ..., FW_NORMAL, ..., NONANTIALIASED_QUALITY, VARIABLE_PITCH, "Tahoma")`
   (DXC_ddraw.cpp:172).

`ChangeDisplayMode` (DXC_ddraw.cpp:220-308) re-runs essentially the same sequence; it is called
from `WM_ACTIVATEAPP` activation (Wmain.cpp:115) to rebuild surfaces after alt-tab, alongside
`m_bIsRedrawPDBGS = true`.

**Modern mapping**: one SDL3 window 640Ã—480 (per decisions.md the remake strips the 800Ã—600
frame), `SDL_CreateRenderer`, all "surfaces" become `SDL_Texture`s; the back-buffer-with-pointer
pattern disappears entirely. `SDL_SetRenderLogicalPresentation` later for scaling.

### 1.3 present â€” `iFlip` (DXC_ddraw.cpp:178-218)

- Fullscreen, no IME (the shipping config): `m_lpBackB4flip->BltFast(0,0, m_lpBackB4,
  &m_rcFlipping, DDBLTFAST_NOCOLORKEY)` (copy sysmem back buffer into the flip chain's back
  buffer) then `m_lpFrontB4->Flip(m_lpBackB4flip, DDFLIP_WAIT)` (DXC_ddraw.cpp:194-195).
  `DDFLIP_WAIT` blocks until the flip can be queued â€” present is the frame's blocking point
  (matches the remake's main-loop decision).
- Fullscreen with `DEF_USING_WIN_IME`: `m_lpFrontB4->Blt(0, m_lpBackB4, ...)` plus
  `FlipToGDISurface()` when the IME edit window exists (DXC_ddraw.cpp:188-191).
- Windowed: `m_lpFrontB4->Blt(&m_rcFlipping, m_lpBackB4, 0, DDBLT_WAIT, 0)` â€” stretch-free blit
  to the window's rect on the primary (DXC_ddraw.cpp:202).
- On `DDERR_SURFACELOST`: `Restore()` both surfaces, re-cache `m_pBackB4Addr`, return
  `DDERR_SURFACELOST` (DXC_ddraw.cpp:205-216); callers react with
  `if (m_DDraw.iFlip() == DDERR_SURFACELOST) RestoreSprites();` (Game.cpp:3342, 20 call sites) â€”
  `RestoreSprites` (Game.cpp:1035-1039) calls `iRestore()` on all 25,000 sprite slots.

`ClearBackB4` (DXC_ddraw.cpp:499-506) locks and `memset`s `lPitch * 600` bytes to 0 (black);
called when entering the game mode (Game.cpp:30461).

**Modern mapping**: `SDL_RenderPresent`; surface loss does not exist; `RestoreSprites` maps to
nothing (or device-reset handling inside SDL).

### 1.4 the dual pixel-format paths â€” `_TestPixelFormat` (DXC_ddraw.cpp:405-430)

Reads the back buffer's `ddpfPixelFormat.dwRBitMask`:

| `dwRBitMask` | `m_cPixelFormat` | meaning | channel layout (bits) |
|---|---|---|---|
| `0x0000F800` | 1 | RGB 5:6:5 | R 15-11, G 10-5 (6 bits), B 4-0 |
| `0x00007C00` | 2 | RGB 5:5:5 | R 14-10, G 9-5, B 4-0 |
| `0x0000001F` | 3 | BGR 5:6:5 | detected but **never handled by any blitter** |

Every single blitter in Sprite.cpp / DXC_ddraw.cpp is a `switch (m_cPixelFormat)` with `case 1:`
and `case 2:` only. The 565 path extracts with `(p & 0xF800) >> 11`, `(p & 0x7E0) >> 5`,
`p & 0x1F`; the 555 path with `(p & 0x7C00) >> 10`, `(p & 0x3E0) >> 5`, `p & 0x1F`. Format 3
machines would silently draw nothing from all per-pixel routines.

**Modern mapping**: gone. The remake works in RGBA8888; pixel format duality is replaced by one
code path. Where the original quantized to 5/6-bit *before* blending, the remake blends at 8
bits â€” a strict precision improvement but not bit-identical to 1999 screenshots (ledger note).

---

## 2. the blend lookup tables â€” exact construction

All per-pixel blending is table-driven. Two families exist.

### 2.1 DXC_ddraw tables (DXC_ddraw.cpp:135-169, _CalcMaxValue 432-469, _CalcMinValue 471-497)

Built once in `bInit` *after* `_TestPixelFormat` (so the clamping limit is format-aware). Each is
`long [64][64]` indexed **`[iD][iS]` = [destination][source]**. The same values are written to
member tables (`m_lTrans*`) *and* to globals (`G_lTrans*`, declared Wmain.cpp:32-36) â€” duplicated
on purpose so Sprite.cpp can use globals (Sprite.cpp:12-16).

`_CalcMaxValue(iS, iD, cMode, cMethod, dAlpha)`:

```
method 1:  Sum = iD + (int)(iS * dAlpha)        // saturating additive, source pre-scaled, floor
           if (Sum < iD) Sum = iD               // vestigial wrap guard (can't trigger)
method 2:  Sum = (iS + iD) / 2                  // 50/50 average (floor)
clamp:     mode 'G' && format 565: Sum = min(Sum, 63)
           mode 'G' && format 555: Sum = min(Sum, 31)
           mode 'R' (and any other): Sum = min(Sum, 31)
```

`_CalcMinValue(iS, iD, cMode)`:

```
Sum = max(iD - iS, 0)                            // subtractive, floored at 0
same clamp as above (meaningless here, kept for symmetry)
```

| table | built as | semantic |
|---|---|---|
| `m_lTransRB100` / `G_lTransRB100`, `...G100` | method 1, Î± = 1.0 | `dst' = min(dst + src, max)` â€” full saturating ADD |
| `...RB70 / G70` | method 1, Î± = 0.7 | `dst' = min(dst + floor(src*0.7), max)` |
| `...RB50 / G50` | method 1, Î± = 0.5 | `dst' = min(dst + floor(src*0.5), max)` |
| `...RB25 / G25` | method 1, Î± = 0.25 | `dst' = min(dst + floor(src*0.25), max)` |
| `...RB2 / G2` | method 2 | `dst' = (dst + src) / 2` â€” true 50 % mix |
| `m_lFadeRB / m_lFadeG` (member only) | `_CalcMinValue` | `dst' = max(dst - src, 0)` â€” subtract |

`max` = 63 for the G table under 565, else 31. RB tables always clamp at 31.

### 2.2 Wmain tables (Wmain.cpp:29-30, built in `Initialize`, Wmain.cpp:309-325)

`int G_iAddTable31[64][510]`, `G_iAddTable63[64][510]`,
`int G_iAddTransTable31[510][64]`, `G_iAddTransTable63[510][64]`.
The 510-wide axis is a signed offset biased by +255 (`iY` âˆˆ 0..509 represents offset
`iY - 255` âˆˆ -255..+254).

```
G_iAddTable31[v][off+255]  = clamp(v + off, 1, 31)    // NOTE: floor is 1, not 0
G_iAddTable63[v][off+255]  = clamp(v + off, 1, 63)
G_iAddTransTable31[w+255][d] = clamp(w, d, 31)         // i.e. max(d, min(w, 31))
G_iAddTransTable63[w+255][d] = clamp(w, d, 63)
```

Exact source (Wmain.cpp:311-324): `iSum = iX + (iY - 255); if (iSum <= 0) iSum = 1;
if (iSum >= 31) iSum = 31;` etc. â€” so a tint can never push a channel fully to 0, and the
"AddTrans" tables clamp from below at the *destination* value (a tinted additive blend can never
darken the existing pixel).

Build order: `Initialize()` calls `G_pGame->bInit(...)` (Wmain.cpp:304) **before** filling these
tables (Wmain.cpp:309-325). Nothing draws tinted sprites until the loading screen, so it works,
but the dependency is fragile (ledger note for the remake: build all constants before any frame).

**Modern mapping**: none of these tables survive. They exist only because 1999 CPUs needed
LUT blending. Equivalents are SDL3 blend modes (Â§5 per routine) or, for the two tinted families,
a tiny shader / pre-baked variants.

---

## 3. sprite asset path: pak â†’ 8bpp BMP â†’ 16-bit keyed surface

### 3.1 pak byte layout (as actually read by the client)

From `CGame::MakeSprite/MakeTileSpr/MakeEffectSpr` (Game.cpp:3345-3388) and the `CSprite`
constructor (Sprite.cpp:22-47):

```
offset 0   : 20 bytes   file signature/header (client never validates it; it just seeks past)
offset 20  : int32      total sprite count in this pak           (Game.cpp:3352-3353)
offset 24  : N Ã— 8 bytes  directory; per entry the client reads only
             the first int32 = absolute file offset of the sprite record  (Sprite.cpp:36-37)
             (second int32 untouched by the client â€” presumed length; unverified)

sprite record at S:
S + 0      : 100 bytes  sprite header (comment "Sprite Confirm"; content never read)
S + 100    : int32      m_iTotalFrame                            (Sprite.cpp:39-40)
S + 104    : frames     m_iTotalFrame Ã— 12 bytes = stBrush       (Sprite.cpp:42-43)
S + 104+12N ... S+108+12N : 4 unread bytes (gap implied by the formula below)
S + 108+12N: BMP file   m_dwBitmapFileStartLoc = S + 108 + 12*N  (Sprite.cpp:41)
             starts with BITMAPFILEHEADER (14 bytes), then BITMAPINFOHEADER,
             palette (256 RGBQUADs for 8bpp), pixel rows
```

`stBrush` (Sprite.h:22-30) â€” six little-endian `short`s per frame:

| field | meaning |
|---|---|
| `sx, sy` | top-left of the frame rect inside the sheet |
| `szx, szy` | frame width/height |
| `pvx, pvy` | pivot offsets, **added** to the caller's (x, y): `dX = sX + pvx; dY = sY + pvy` (Sprite.cpp:105-106) |

### 3.2 BMP decode â€” `CMyDib` (Mydib.cpp:8-42)

- Re-opens `sprites\<pakname>.pak` by name each time (path built with
  `wsprintf(PathName, "sprites\\%s.pak", szFilename)`, Mydib.cpp:15 â€” 28-byte buffer).
- Seeks to `m_dwBitmapFileStartLoc`, reads the 14-byte `BITMAPFILEHEADER`, allocates
  `bfSize - 14` and reads the whole DIB (info header + palette + pixels) (Mydib.cpp:17-21).
- `m_wColorNums` from `biClrUsed`, defaulting by `biBitCount` (8 bpp â†’ 256) (Mydib.cpp:26-32).
- `PaintImage(hDC)` = `SetDIBitsToDevice(hDC, 0,0, w,h, 0,0,0, h, m_lpDib + *(LPDWORD)m_lpDib +
  4*m_wColorNums, m_bmpInfo, DIB_RGB_COLORS)` (Mydib.cpp:41) â€” pixel data offset computed as
  `biSize (first DWORD of the info header, normally 40) + 4*paletteEntries`.

**The 8bppâ†’16bpp palette conversion is done by GDI** at surface-fill time, against whatever
pixel format the surface has (565 or 555). The engine never sees palette indices.

### 3.3 surface creation and THE COLORKEY RULE â€” `_pMakeSpriteSurface` (Sprite.cpp:55-85)

1. `CMyDib mydib(name, startLoc)`; `m_wBitmapSizeX/Y` = BMP dimensions (Sprite.cpp:65-67).
2. `pCreateOffScreenSurface(w, h)` â€” sysmem 16-bpp surface, width rounded up to Ã—4 (Â§1.2.6).
3. `GetDC` â†’ `mydib.PaintImage(hDC)` â†’ `ReleaseDC` â€” GDI converts the palette image into the
   surface (Sprite.cpp:70-72).
4. Lock/unlock to get the pixel pointer, then:
   **`m_wColorKey = *wp;` â€” the colorkey is the first pixel (0,0) of the converted sheet**
   (Sprite.cpp:79-80). Keys therefore vary per sheet (black, teal, green, orange, ...) and are
   *post-quantization* 16-bit values.

`_iOpenSprite` (Sprite.cpp:2266-2282) then:
- `m_pDDraw->iSetColorKey(m_lpSurface, m_wColorKey)` â€” sets `DDCKEY_SRCBLT` low==high
  (DXC_ddraw.cpp:335-342). The WORD-overload `_dwColorMatch` (DXC_ddraw.cpp:378-397) **writes the
  key as a 32-bit DWORD into the surface's first pixels** (`*dwp = (DWORD)wColorKey;`,
  DXC_ddraw.cpp:390): pixel (0,0) gets the key (no-op by definition), pixel (1,0) gets 0x0000
  (black) and is never restored â€” see quirks.
- caches `m_pSurfaceAddr` and `m_sPitch = lPitch >> 1` (lock-once pattern again,
  Sprite.cpp:2275-2277),
- `m_bIsSurfaceEmpty = false`, applies `_SetAlphaDegree()` (night tint, Â§7).

The DirectDraw colorkey only affects `BltFast(..., DDBLTFAST_SRCCOLORKEY)` (the `PutSpriteFast`
family). All per-pixel routines test `pSrc[ix] != m_wColorKey` themselves.

### 3.4 lifecycle / cache / eviction

- `CSprite` ctor (Sprite.cpp:22-47): metadata only â€” frame table read, **no pixels**.
  `m_bAlphaEffect` ctor parameter decides if night tint applies; `m_cAlphaDegree = 1` (day).
  Constructor does `memcpy(m_cPakFileName, cPakFileName, strlen(...))` into a 16-byte buffer
  (Sprite.cpp:30,45) â€” no bounds check.
- Sprites live in three arrays (Game.h:835-837): `m_pSprite[DEF_MAXSPRITES=25000]`,
  `m_pTileSpr[DEF_MAXTILES=1000]`, `m_pEffectSpr[DEF_MAXEFFECTSPR=300]` (Game.h:78-80), filled by
  `MakeSprite/MakeTileSpr/MakeEffectSpr(FileName, sStart, sCount, bAlphaEffect)`
  (Game.cpp:3345-3388). ID layout in `SpriteID.h` (cursor 0, fonts 22/27-31, dialogs 51-72,
  item ground/equip/pack/dynamic pivots 100/200/300/400, player bodies from 500, equipment from
  1400 (M) / 11400 (W), mobs from `DEF_SPRID_MOB` 17000).
- Every `Put*` call stamps `m_dwRefTime = dwTime`.
- On first draw (`m_bIsSurfaceEmpty`), `_iOpenSprite()` loads pixels lazily.
- `ReleaseUnusedSprites` (Game.cpp:14379-14408), driven from `OnTimer` every 8 s while active
  (Game.cpp:4131-4134), calls `_iCloseSprite()` on any sprite whose surface is loaded, not
  `m_bOnCriticalSection`, and unused for > 60,000 ms. (Sounds use 30,000 ms.)
- `_iCloseSprite` (Sprite.cpp:2284-2293): releases the surface, `m_bIsSurfaceEmpty = true`,
  `m_cAlphaDegree = 1`. Refuses to run if the surface is lost (`IsLost() != DD_OK` â†’ early
  return â€” lost surfaces are *not* freed here, they wait for `iRestore`).
- `iRestore` (Sprite.cpp:623-641): on surface-lost, `Restore()` + re-paint from the pak. It does
  **not** re-run `_SetAlphaDegree` or reset `m_cAlphaDegree` (see quirks).
- `m_bOnCriticalSection` is set true at the top of every blitter and false at the very end; it
  exists to keep the timer-driven evictor from releasing a surface mid-blit (cooperative flag,
  not a real lock).

**Modern mapping**: pakâ†’PNG conversion is offline (decisions.md asset pipeline): keyed sheets get
keyâ†’alpha-0 baked, frames/pivots stay 1:1 in the manifest. At runtime each sheet is one
`SDL_Texture` (or an atlas page); lazy load + LRU eviction is optional (a few hundred MB of
textures is nothing today) but the 60 s eviction can be replicated for fidelity of memory
behavior if desired. The colorkey rule lives on only in the asset compiler.

---

## 4. clipping, coordinates, bounds

### 4.1 `m_rcClipArea` management

Set in exactly three places:

1. `(0, 0, 800, 600)` at init / mode change (DXC_ddraw.cpp:68, 244).
2. `(0, 0, 832, 632)` temporarily while `DrawBackground` fills the 832Ã—632 PDBGS tile cache,
   restored to `(0,0,800,600)` right after (Game.cpp:14573, 14587).

Every CSprite routine clips against it identically (e.g. Sprite.cpp:108-144):

```
dX = sX + pvx; dY = sY + pvy;
if (dX < left)            { sx += left-dX; szx -= left-dX; reject if szx<=0; dX = left; }
else if (dX+szx > right)  { szx -= (dX+szx) - right;       reject if szx<=0; }
   (same for Y against top/bottom)
```

Right/bottom are **exclusive** (pixels drawn up to `right-1`). Rejection writes the sentinel
`m_rcBound.top = -1` and returns. The `PutSpriteFast` family rejects on `szx <= 0`; the
per-pixel families reject on `szx < 0` and instead bail later on `(szx==0 || szy==0)`
(e.g. Sprite.cpp:897) â€” after the surface was opened and bounds set.

### 4.2 `m_rcBound` contract

Each draw sets `m_rcBound = (dX, dY, dX+szx, dY+szy)` post-clip (e.g. Sprite.cpp:169-172);
`top == -1` means "nothing drawn". `_GetSpriteRect(sX, sY, sFrame)` (Sprite.cpp:2681-2745)
computes the same rect without drawing (plus `m_sPivotX/Y`), used 21Ã— for mouse picking and the
player-behind-tree test (Game.cpp:2268, 2275-2276). `_bCheckCollison(sX, sY, frame, msX, msY)`
(Sprite.cpp:2831-2928) is pixel-accurate picking: clips with a Â±3 margin, then scans a 7Ã—7 box
around the mouse for any non-colorkey pixel (82 call sites).

### 4.3 coordinate spaces

- **Screen space**: 800Ã—600, origin top-left of the display. The HUD bottom panel's top edge is
  y = 547; shadows clip there (Â§5.10). Mouse is screen space.
- **View/world space**: `m_sViewPointX/Y` = world-pixel coordinate of the screen origin.
  World pixel = tile Ã— 32. Screen = world âˆ’ viewpoint. View destination centers the player at
  tile offset (13, 9): `m_sViewDstX = (m_sPlayerX-13)*32; m_sViewDstY = (m_sPlayerY-9)*32`
  (Game.cpp:31033-31034); each move shifts the destination Â±32 (Game.cpp:22528-22533).
  `CalcViewPoint` (Game.cpp:960-991) eases the viewpoint toward the destination: velocity
  `m_sViewDX/DY` ramps Â±1 per frame, clamped to Â±2 when within 40 px, snap on overshoot.
  Camera shake adds `Â±m_iCameraShakingDegree` random offsets, decaying 1/frame
  (Game.cpp:30682-30687), with save/restore around the draw (Game.cpp:30679-30680, 30919-30920).
- **Tile indexing into the loaded map window**: `sDivX = (m_sViewPointX - m_pMapData->m_sPivotX*32)/32`,
  `sModX = ... % 32` (Game.cpp:30688-30695). Mouseâ†’tile:
  `((sDivX + sPivotX)*32 + sModX + msX - 17)/32 + 1` (Game.cpp:30917).
- **Dialog space**: each dialog stores its top-left `m_stDialogBoxInfo[i].sX/sY` in screen space;
  all internal layout is relative offsets from it (e.g. Game.cpp:18177-18207).
- **SCREENX/SCREENY** (`#define SCREENX 80`, `SCREENY 60`, GlobalDef.h:28-29): the legacy
  640Ã—480â†’800Ã—600 centering offsets, baked into 557 coordinate literals in Game.cpp â€” almost all
  in the full-screen menu states (login, character select/create, loading bar:
  `PutSpriteFastWidth(472 + SCREENX, 442 + SCREENY, ...)` Game.cpp:4122; mouse rects
  Game.cpp:19983-19992). The in-game world view and HUD use raw 800Ã—600 coordinates (this 3.51
  community client widened the playfield). The remake normalizes per decisions.md (true 640Ã—480
  origin; offsets stripped) â€” every ported coordinate must be tagged with its space.

### 4.4 frame flow and the frame-skip optimization (`UpdateScreen_OnGame`, Game.cpp:30448-30945)

Order per frame: input/mouse â†’ `DrawBackground` (PDBGS tile cache + blit, Game.cpp:30697) â†’
`DrawEffectLights` (ground glows, 30700) â†’ `DrawObjects` (world pass, 30702) â†’ `DrawEffects`,
`DrawWhetherEffects`, `DrawChatMsgs(-100, 0, 800, 600)` (30705-30707) â†’ map-specific overlays
(infernia fires, apocalypse gate, 30711-30727) â†’ `DrawDialogBoxs` (30729) â†’ chat-input shading
`DrawShadowBox(0,531,799,549)` (30734) â†’ event list, dragged item + tooltips, top message â†’
fade-in dim (`DrawShadowBox(0,0,799,599)` once or twice while `m_cGameModeCount < 6/2`,
30879-30880) â†’ cursor (observer mode = 5 white `PutPixel`s, else cursor sprite, 30882-30889) â†’
`iFlip` (30906) â†’ `iObjectFrameCounter` returns `iUpdateRet`; **if 0 (no animation advanced) the
whole next frame's draw is skipped** â€” every draw call above is gated on `iUpdateRet != 0`.
`DrawBackground` (Game.cpp:14563-14607) redraws the 832Ã—632 PDBGS only when `(sDivX, sDivY)`
changed or `m_bIsRedrawPDBGS`; otherwise it just blits the 800Ã—600 window at `(sModX, sModY)`.

**Modern mapping**: fixed-timestep loop per decisions.md; the frame-skip trick is obsolete (GPU
redraw is free) but `iObjectFrameCounter`'s tick cadence must be preserved for animation timing.
PDBGS becomes "GPU tile atlas, batched draws, visible-region culling".

---

## 5. CSprite draw-routine catalog â€” exact per-pixel math + SDL3 mapping

Common preamble for *all* routines: null-`this`/null-`m_stBrush` guards, frame range check,
`m_rcBound.top = -1` sentinel, clip (Â§4.1), `m_dwRefTime = dwTime`, lazy `_iOpenSprite`, and the
night-degree reconciliation (Â§7) â€” except where noted. `D` = dest channel, `S` = source channel,
already in 5-bit (R/B, and all of 555) or 6-bit (G in 565) space. Counts are `->Foo(` call sites
in Game.cpp.

### 5.1 `PutSpriteFast(sX, sY, frame, t)` â€” Sprite.cpp:88-177 â€” **607 calls**
Opaque keyed blit: `BltFast(dX, dY, surf, &rc, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT)`
(Sprite.cpp:174). Colorkey pixels skipped by DirectDraw. The workhorse: map object sprites,
characters' base pass, items, all dialog art, cursor, sprite fonts.
**SDL3**: keyed texture (key baked to alpha 0), `SDL_BLENDMODE_BLEND` (or NONE + alpha test
semantics; with binary alpha BLEND is exact).

Variants of the same blit:
- `PutSpriteFastDst(lpDstS, ...)` (Sprite.cpp:179-262, **0 calls** â€” dead) â€” arbitrary dest surface.
- `PutSpriteFastNoColorKey` (Sprite.cpp:265-338, **2 calls**) â€” `DDBLTFAST_NOCOLORKEY`: raw
  opaque copy incl. key pixels. Used via `DrawNewDialogBox(..., bIsNoColorKey=true)`
  (Game.cpp:18170). **SDL3**: `SDL_BLENDMODE_NONE` on the *unkeyed* texture variant.
- `PutSpriteFastNoColorKeyDst` (Sprite.cpp:341-425, **1 call**) â€” tile fill of the PDBGS cache
  (Game.cpp:14582). Opaque tiles class.
- `PutSpriteFastFrontBuffer` (Sprite.cpp:427-517, **0 calls** â€” dead) â€” keyed blit straight to
  the primary surface.
- `PutShiftSpriteFast(sX, sY, shX, shY, frame, t)` (Sprite.cpp:2930-3023, **1 call**) â€” forces
  `szx = szy = 128` (Sprite.cpp:2942-2943), offsets the source rect by `(shX, shY)`: a 128Ã—128
  window into a large sheet. Despite the name it blits `DDBLTFAST_NOCOLORKEY`
  (Sprite.cpp:3020). Used for the zoomed guide map (Game.cpp:16514).
  **SDL3**: `SDL_RenderTexture` with a shifted `srcrect`.
- `PutSpriteFastWidth(sX, sY, frame, sWidth, t, bVertical=false)` (Sprite.cpp:520-620,
  **8 calls**) â€” clamps `szx = min(szx, sWidth)` (or `szy` when `bVertical`), then keyed blit.
  Gauges: loading bar (Game.cpp:4122), HP/MP/SP/XP hud bars (Game.cpp:18674-18725; 18725 is the
  one vertical use), party HP bars (Game.cpp:29206-29210).
  **SDL3**: partial `srcrect`/`dstrect`.

### 5.2 `PutTransSprite(sX, sY, frame, t, alphaDepth=30)` â€” Sprite.cpp:812-936 â€” **159 calls**
Keyed **saturating additive at 100 %**. 565 inner loop (Sprite.cpp:906):

```
if (pSrc[ix] != m_wColorKey)
  pDst[ix] = (TransRB100[Dr][Sr] << 11) | (TransG100[Dg][Sg] << 5) | TransRB100[Db][Sb];
// i.e. per channel: D' = min(D + S, max)
```

555 path identical with 555 masks/shifts (Sprite.cpp:923). The `alphaDepth` parameter is
**completely unused** (vestigial). Because `dst+0 = dst`, black source pixels are self-keying â€”
soft edges for free (this is why effect sheets are black-backed).
Call sites: spell/effect frames, rain & snow (Game.cpp:21176-21217), damage digits
(`PutString_SprNum`, Game.cpp:7972-7975), infernia fires (Game.cpp:30712-30721), Xmas bulbs
(Game.cpp:2296).
**SDL3**: `SDL_BLENDMODE_ADD`, full alpha. (decisions.md: additive effects class, no pixel bake.)

- `PutTransSprite_NoColorKey` (Sprite.cpp:938-1057, **64 calls**) â€” same without the key test
  (whole rect adds; key pixels are usually black anyway). Ground light blobs
  (`m_pEffectSpr[0]`, frame 1) under fireballs etc. (Game.cpp:7541, 7553, 7563).
  **SDL3**: identical ADD; with black-keyed sheets the result equals the keyed version.

### 5.3 `PutTransSprite70 / 50 / 25` (+ `_NoColorKey`) â€” Sprite.cpp:1059-1184, 1187-1306, 1308-1433, 1436-1554, 1556-1681, 1684-1802 â€” **131 / 14 / 82 (+10 / 15 / 6) calls**
Same loop, tables `G_lTrans*70/50/25`: `D' = min(D + floor(S*Î±), max)`, Î± = 0.7 / 0.5 / 0.25.
Used throughout `DrawEffects` (Game.cpp:6671+) for spells, `DrawObjects` dynamic objects
(poison cloud 50 NCK Game.cpp:2304-2312, ice storm 70 NCK 2318, fires randomize 25/50/70 NCK
2324-2326), subtle glows (25).
**SDL3**: `SDL_BLENDMODE_ADD` + `SDL_SetTextureAlphaMod` 179 / 128 / 64. In 5/6-bit space
`floor(v*Î±)` and `floor(v*aMod/255)` agree for all channel values; rendered at 8 bits the remake
is a superset of the original precision (decisions.md already records this mapping).

### 5.4 `PutTransSprite2(sX, sY, frame, t)` â€” Sprite.cpp:1805-1919 â€” **57 calls**
Keyed **true 50/50 mix**: `D' = (D + S) / 2` via `G_lTrans*2` tables (Sprite.cpp:1889).
NOTE: this routine *skips* the night-degree reconciliation (only `_iOpenSprite` if empty,
Sprite.cpp:1867-1869). Used for translucent dialogs (`DrawNewDialogBox(..., bIsTrans=true)` when
the user enables `m_bDialogTrans`, Game.cpp:18167), see-through trees when the player stands
behind them (Game.cpp:2278), the mini guide map (Game.cpp:16527), fish shadows (Game.cpp:2343).
**SDL3**: `SDL_BLENDMODE_BLEND` with `SDL_SetTextureAlphaMod(128)` â†’ `D' = S*0.5 + D*0.5`
(8-bit rounding vs floor: off by â‰¤1 LSB; ledger note).
- `PutShiftTransSprite2` (Sprite.cpp:1921-2038, **1 call**) â€” the 128Ã—128 shifted-window variant
  for the zoomed map with transparency on (Game.cpp:16513).

### 5.5 `PutSpriteRGB(sX, sY, frame, sR, sG, sB, t)` â€” Sprite.cpp:2295-2422 â€” **344 calls**
Keyed **opaque draw of the tinted source** (destination not blended!). 565 (Sprite.cpp:2392):

```
D' = AddTable31[Sr][sR+255] << 11 | AddTable63[Sg][sG+255] << 5 | AddTable31[Sb][sB+255]
// per channel: out = clamp(S + tint, 1, max); destination ignored
```

555 path uses `AddTable31` for all three channels (Sprite.cpp:2409). Tints are signed channel
deltas (range -255..+254). Floor at **1** (never 0) â€” a tinted pixel can't collapse to pure
black. Call sites: item color dyes (`m_wR/G/B`, `m_wWR/WG/WB` tables; ground items
Game.cpp:2010-2015, dragged item 30748-30756), sprite-font coloring (Game.cpp:7869-7872),
night-dimming flicker of light halos (negative tints, Game.cpp:2228-2230, 2317), and the
hundreds of equipment-dye draws in the DrawObject_* state machines.
**SDL3**: no stock blend mode does additive *tint of source then opaque write*. Options:
(a) two-pass: opaque draw, then ADD/REV_SUBTRACT a flat-color silhouette (positive/negative tint
split); (b) small fragment shader (`SDL_GPU` / render-geometry color path); (c) pre-bake â€” item
dye tints come from a small fixed table, so baked variants are feasible. Decision left to the
client design; (a) reproduces the math exactly except the floor-at-1.

### 5.6 `PutTransSpriteRGB(sX, sY, frame, sR, sG, sB, t)` â€” Sprite.cpp:2425-2554 â€” **189 calls**
Keyed **tinted saturating additive, clamped from below at dst**. 565 (Sprite.cpp:2524):

```
w  = TransRB100[Dr][Sr] + (sR + 255)            // saturated add, then biased tint
D' = AddTransTable31[w][Dr]                      // = clamp(addResult + tint, Dr, 31)
   (G uses TransG100 + AddTransTable63 under 565; B uses the member m_lTransRB100 â€” same values)
```

So: `D' = max(D, min(min(D+S, max) + tint, max))` â€” additive blend whose result is tinted but can
never be darker than the existing destination. 555 path (Sprite.cpp:2541) uses 31-clamp tables
for all channels. Used for tinted glows/ghost effects, translucent sprite-font text
(Game.cpp:7929, 7950), night window flicker (Game.cpp:2228-2230), `DrawEffectLights` dim halos
(Game.cpp:7542, 7554, 7581).
**SDL3**: ADD blend + per-draw `SDL_SetTextureColorMod` approximates only multiplicative tint;
the original is additive tint with a floor â€” needs the same two-pass/shader treatment as 5.5.
- `PutTransSpriteRGB_NoColorKey` (Sprite.cpp:2556-2679, **0 calls** â€” dead).

### 5.7 `PutFadeSprite(sX, sY, frame, t)` â€” Sprite.cpp:2041-2151 â€” **2 calls**
Keyed **destination darken to 25 %** using the source only as a mask:

```
565: if (pSrc[ix] != key) pDst[ix] = (pDst[ix] & 0xE79C) >> 2;
555: if (pSrc[ix] != key) pDst[ix] = (pDst[ix] & 0x739C) >> 2;
```

Mask semantics: `0xE79C` keeps the top 3 of R(5), top 4 of G(6), top 3 of B(5); `0x739C` keeps
the top 3 of each 5-bit channel; the `>> 2` then divides every channel by 4 without cross-channel
bleed. Exactly `channel >> 2`. Call sites: tree-shadow sprite when the player is under the canopy
(`m_pTileSpr[sObjSpr+50]->PutFadeSprite`, Game.cpp:2277) and one effect (Game.cpp:6911).
**SDL3**: draw the silhouette as black with alpha 191 in `SDL_BLENDMODE_BLEND`
(`D*(1-191/255) = D*64/255 â‰ˆ D*0.251` vs exact `floor(D/4)`, â‰¤1 LSB difference), or a custom
blend `dstColor * constant` via `SDL_ComposeCustomBlendMode(ZERO, ONE_MINUS_SRC_ALPHA, ...)` with
alpha-191 texture. Ledger the rounding.
- `PutFadeSpriteDst(pDstAddr, sPitch, ...)` (Sprite.cpp:2153-2263, **0 calls** â€” dead).

### 5.8 `PutRevTransSprite(sX, sY, frame, t, alphaDepth=0)` â€” Sprite.cpp:3025-3152 â€” **6 calls**
Keyed **subtractive blend**, with `alphaDepth` boosting the subtracted amount. 565
(Sprite.cpp:3117-3120):

```
iR = m_lFadeRB[Dr][Sr + alphaDepth];             // = max(D - (S+depth), 0)  [table lookup]
iG = m_lFadeG [Dg][Sg + alphaDepth + alphaDepth];// NOTE: depth added twice for 6-bit G
iB = m_lFadeRB[Db][Sb + alphaDepth];
pDst[ix] = (iR<<11) | (iG<<5) | iB;
```

555 path adds `alphaDepth` once on every channel (Sprite.cpp:3137-3139). Index can exceed 63 when
`alphaDepth > 0` â€” out-of-bounds table read (see quirks). Call sites: dark/smoke effects
(Game.cpp:6930, 7046 `depth=cTempFrame/3`, 7072 `depth=cTempFrame>>2`, 7080, 7105, 7363).
**SDL3**: `SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE,
SDL_BLENDOPERATION_REV_SUBTRACT, ...)` â†’ `D' = D - S` saturating. The `alphaDepth` bias =
brighten the source first (color-mod can't add; render the sprite into the subtract pass with a
small additive constant via two-pass, or fold depth into the effect's frames).

### 5.9 `PutShadowSprite(sX, sY, frame, t)` â€” Sprite.cpp:643-711 â€” **25 calls**
Projected, skewed, 3:1-squashed shadow drawn by darkening the destination to 25 % wherever the
*source silhouette* lands. No `m_rcClipArea` use at all â€” hardcoded screen clip. Per source row
band (`iy` steps by 3, source pointer advances 3 rows per iteration):

```
for iy in 0,3,6,... < szy:
  for ix in 0..szx-1:
    iSangX = sX + pvx + ix + (iy - szy)/3        // skew: row 0 shifted left by szy/3, bottom by 0
    iSangY = sY + pvy + (iy + 2*szy)/3           // squash: occupies vertical band [2szy/3, szy]
    if (pSrc[ix] != key && 0 <= iSangX < 799 && 0 <= iSangY < 547)
      dst = (dst & 0xE79C) >> 2                  // same 25% masks as PutFadeSprite (0x739C for 555)
```

The **799/547 clip**: x âˆˆ [0, 798], y âˆˆ [0, 546] â€” 547 is the HUD top edge; x stops one short of
the screen edge. Call sites: map object shadows (Game.cpp:2198, 2211), minerals
(Game.cpp:2348, 2364), NPC/monster shadows in DrawObject_* handlers.

### 5.10 `PutShadowSpriteClip(sX, sY, frame, t)` â€” Sprite.cpp:714-809 â€” **21 calls**
Same 25 % darkening but a different projection walking bottom-up, and this one *does* run the
standard `m_rcClipArea` pre-clip (on the unskewed rect):

```
pSrc = src + sx + (sy+szy-1)*pitch               // last source row
pDst = back + dX + (dY+szy-1)*backPitch          // bottom row of the would-be sprite rect
for iy in 0,3,6,... < szy:
  for ix in 0..szx-1:
    if (pSrc[ix] != key && (dX - iy/3 + ix) > 0)  // left-edge guard only
      pDst[ix] = (pDst[ix] & 0xE79C) >> 2;        // 0x739C for 555
  pSrc -= 3*pitch; pDst -= backPitch + 1;          // up one screen row, left one pixel
```

Each drawn screen row consumes 3 source rows and shifts 1 px left â†’ shadow height = szy/3,
left-leaning, anchored at the sprite's bottom row. Used by character draw paths.

**SDL3 (both shadow routines)**: render the silhouette (same texture, alpha-only) as a sheared
quad â€” `SDL_RenderGeometry` with the top edge offset left by `szy/3` and height `szy/3` â€” using
the Â§5.7 darken blend; clip with `SDL_SetRenderClipRect` to the HUD top edge (new client clips at
the HUD line per decisions.md; the original's 547 in 800Ã—600 = 7 px below the 480-view bottom â€”
already ledgered).

### 5.11 helper routines on DXC_ddraw

- **`DrawShadowBox(sX, sY, dX, dY, iType=0)`** (DXC_ddraw.cpp:508-559): rectangle ops on the back
  buffer, inclusive corners, no bounds checking.
  - type 0: `dst = (dst & 0xF7DE) >> 1` (565) / `(dst & 0x7BDE) >> 1` (555) â€” clear each
    channel's low bit then halve â†’ exact `channel >> 1` (50 % darken).
  - type 1: fill with `0x38E7` (565) / `0x1CE7` (555) = channels (7,7,7) â€” dark grey.
  - type 2: fill with `0x1863` (565) / `0x0C63` (555) = channels (3,3,3) â€” near black.
  Call sites: full-screen dim during fade-in (Game.cpp:30879-30880, 23395, 25627-25630), top
  message banner `(0,0,799,30)` (Game.cpp:18540), chat input row `(0,531,799,549)`
  (Game.cpp:30734). **SDL3**: type 0 = black fill rect with alpha 128 in BLEND (â‰¤1 LSB off the
  exact `>>1`); types 1/2 = opaque `SDL_RenderFillRect` with RGB(56,56,56)/(24,24,24).
- **`DrawItemShadowBox`** (DXC_ddraw.cpp:828-914): Snoopy addition â€” clamps coords to
  0..799/0..599, draws a 2-px border with `PutPixel(...,152,123,54)` (gold), then the same body
  as `DrawShadowBox`. Used for item-slot highlights.
- **`PutPixel(sX, sY, wR, wG, wB)`** (DXC_ddraw.cpp:561-579): bounds-checked (`>799 / >599`
  reject), packs 8-bit inputs: 565 `((R>>3)<<11)|((G>>2)<<5)|(B>>3)`, 555
  `((R>>3)<<10)|((G>>3)<<5)|(B>>3)`. Used for observer-mode cursor cross (Game.cpp:30883-30887),
  guide-map border (Game.cpp:16494-16504), item shadow boxes.
- **`CGame::DrawLine` / `DrawLine2`** (Game.cpp:21337-21411 / 21414-21480): Bresenham lines
  writing through `m_pBackB4Addr`, bounds-checked per pixel (`< 799 / < 599` â€” excludes
  x = 799 / y = 599). `DrawLine` blends each pixel through the **Trans100** tables (saturating
  additive line of channel values iR/iG/iB); `DrawLine2` uses **Trans50**. `DrawLine` is called
  unconditionally from `DrawBackground` to draw a faint additive (5,5,5) grid every 32 px
  (Game.cpp:14593-14600) â€” see quirks. **SDL3**: `SDL_RenderLine` with ADD blend.
- **`ColorTransferRGB(COLORREF, &iR, &iG, &iB)`** (DXC_ddraw.cpp:637-666): converts a
  `0x00BBGGRR` COLORREF to native channel values; 565 G = `(fcolor & 0xFC00) >> 10` (6-bit),
  otherwise 5-bit `>>3`-style extracts. Twin: `CMisc::ColorTransfer` (Misc.cpp:180-213) packs and
  unpacks per format. Used to feed format-correct channel values into tinted draws.
- **`Screenshot(FileName, lpDDS)`** (DXC_ddraw.cpp:670-817): GDI `GetDC`/`BitBlt`/`GetDIBits` â†’
  writes a .bmp. **SDL3**: `SDL_RenderReadPixels` + PNG encode.

---

## 6. text rendering

Two stacks coexist:

### 6.1 GDI text (variable-pitch Tahoma 16 px, no antialiasing)

`_GetBackBufferDC` (DXC_ddraw.cpp:581-587) gets a GDI DC on the *back buffer surface* (this
implicitly locks the surface), selects `m_hFontInUse`, `SetBkMode(TRANSPARENT)`.
`TextOut(x, y, str, rgb)` (DXC_ddraw.cpp:399-403) and
`DrawText(rect, str, rgb)` with `DT_CENTER | DT_NOCLIP | DT_WORDBREAK | DT_NOPREFIX`
(DXC_ddraw.cpp:594-598). Game-side wrappers (Game.cpp:7981-8046):

- `PutString(x, y, str, color, bHide, cBGtype, bIsPreDC)`: `cBGtype` 0 = single offset shadow at
  (x+1, y) in the *text color*; 1 = three shadow passes at (x,y+1),(x+1,y+1),(x+1,y) in
  RGB(5,5,5); main pass at (x, y). `bHide` replaces every char with `'*'` (password fields).
  `bIsPreDC` lets callers batch many strings under one `_GetBackBufferDC` (e.g. chat,
  Game.cpp:17573-17593).
- `PutString2`: 3 black shadow passes + colored main (Game.cpp:8029-8037).
- `PutAlignedString(iX1, iX2, iY, ...)`: centered `DrawText` in `(iX1, iY, iX2, iY+15)`
  (Game.cpp:8039-8046).

**SDL3**: bitmap-font atlas or SDL_ttf with the same metrics; the GDI-on-surface hack disappears.
Shadow passes are just extra draws.

### 6.2 sprite fonts (Game.cpp:7853-7979)

- `PutString_SprFont` (FONT1, pak `sprfonts` #0): chars 33..122 map to frame `c - 33`; advance
  from the static width table `__cSpace[]` (Game.cpp:7853), default 5 px for everything else
  (incl. space). Shadow pass first: `PutSpriteRGB(x+1, y, frame, sR+11, sG+7, sB+6)` (a *tinted*
  shadow, Game.cpp:7869), then main glyph: `PutSpriteFast` if the color is (0,0,0), else
  `PutSpriteRGB(sR, sG, sB)`.
- `PutString_SprFont2`: double drop shadow via `PutSpriteFast` at (x+1,y) and (x+1,y+1), main
  glyph color converted with `ColorTransferRGB` first (Game.cpp:7886-7898).
- `PutString_SprFont3(..., bTrans, iType)`: chars 32..126, frame `c - 32 + 95*iType` on
  `SPRFONTS2` (iType â‰¥ 0) or `FONT2` (iType = -1); advance = the frame's own `szx` from
  `m_stBrush`; `bTrans` switches the main pass to `PutTransSpriteRGB` (Game.cpp:7905-7957).
- `PutString_SprNum` (digits only): frames `c - '0' + 6` of `interface2` #0
  (`ADDINTERFACE`), drawn with `PutTransSprite` Ã—2 offsets + `PutTransSprite`/`PutTransSpriteRGB`
  main â€” fully additive damage numbers (Game.cpp:7960-7979), advance table `__cSpace2[] =
  {6,4,6,6,6,6,6,6,6,6,6}` (Game.cpp:7959).

---

## 7. night / darkness / fades â€” the alpha-degree machinery

`G_cSpriteAlphaDegree` (declared Wmain.cpp:43): 1 = day, 2 = night. Server-driven:
`NotifyMsg_TimeChange` (Game.cpp:22939-22954) and initial map data (Game.cpp:40197-40211); value
3 = "special night with Christmas bulbs" â†’ sets `m_bIsXmas` (if weather is snow) and collapses to
2. Reset to 1 at character select (Game.cpp:19980). Changing it sets `m_bIsRedrawPDBGS = true`.

`_SetAlphaDegree()` (Sprite.cpp:2747-2829) â€” **destructive in-place re-tint of the cached
surface**, only for sprites constructed with `bAlphaEffect == true` (world art: tiles, players,
mobs; UI passes `false`):

```
degree 1: offsets (0, 0, 0)
degree 2: sRed = -3, sGreen = -3, sBlue = +2          // night: dim + blue shift
for every non-colorkey pixel: ch = clamp(ch + offset, 0, chMax)   // chMax: 31, G=63 in 565
if the result equals m_wColorKey: write (R,G,B+1) instead          // avoid accidental transparency
```

Reconciliation happens lazily inside almost every `Put*` (e.g. Sprite.cpp:152-162): if the
surface is loaded and `m_cAlphaDegree != G_cSpriteAlphaDegree`, then if the target is night (2)
darken in place via `_SetAlphaDegree`; otherwise (back to day) `_iCloseSprite()` +
`_iOpenSprite()` â€” i.e. **dawn = reload pixels from the pak**, because the clamped darkening is
not invertible. `PutTransSprite2`, `PutShiftTransSprite2` and the shadow routines skip this
check.

Note the asymmetric green: âˆ’3 on a 6-bit channel (565) dims green half as much, relatively, as on
555 displays.

Other darkness-related visuals:
- night window lights: `bAddNewEffect(65, ...)` spawned per lit-window object sprite at fixed
  offsets when `G_cSpriteAlphaDegree == 2` (Game.cpp:2235-2264);
- flickering lamp halos: `PutTransSpriteRGB` with random negative tints (Game.cpp:2225-2230);
- Xmas tree bulbs: pixel-collision-tested random positions on tree sprites,
  `m_pEffectSpr[66+(j%6)]->PutTransSprite` (Game.cpp:2283-2297);
- whole-screen fades: repeated `DrawShadowBox(0,0,799,599)` type 0 (Ã—1 = 50 %, Ã—2 = 25 %) during
  mode transitions (Game.cpp:30879-30880).

**Modern mapping**: never mutate textures. Night = a per-draw additive/subtractive constant
(shader uniform or an extra subtract pass with (3,3,âˆ’2) scaled to 8-bit â‰ˆ (24,12,âˆ’16): note
6-bitâˆ’3 â‰ˆ 8-bitâˆ’12 for G, 5-bitâˆ’3 â‰ˆ 8-bitâˆ’24 for R, 5-bit+2 â‰ˆ +16 for B), applied to the world
layer only (the `bAlphaEffect=true` class). The colorkey-collision bump becomes unnecessary
(alpha is separate). Day/night transition is then free and instant â€” ledger the original's lazy
per-sprite reconciliation (sprites darken only when next drawn, so the world pops to night
piecemeal).

---

## 8. weather and environment overlays (rendering side)

`DrawWhetherEffects` (Game.cpp:21149-21221): `m_stWhetherObject[DEF_MAXWHETHEROBJECTS = 600]`
(Game.h:97), intensity 1/2/3 uses 120/300/600 particles. Rain: effect pak 11, frames
`16 + step/6` falling, frames 20..24 splash; all `PutTransSprite` (additive) at world âˆ’ viewpoint
(Game.cpp:21176-21180). Snow: frames `39 + (step/20)*3 + rand()%3`; flakes that reach
`dY >= 460` are pinned to `dY = 426` on the HUD bar (Snoopy "snow on lower bar",
Game.cpp:21198-21202); Xmas mode accumulates up to 1000 settled flakes redrawn every frame
(Game.cpp:21206-21218). Particle motion in `WhetherObjectFrameCounter` (Game.cpp:21223+, 30 ms
tick): rain falls `40 - step` px/tick with x drift âˆ’1.
`m_cWhetherStatus`/`SetWhetherStatus` come from the server messages (Game.cpp:22931-22936).

---

## 9. per-routine call-count summary (Game.cpp)

| routine | calls | dominant use |
|---|---|---|
| `PutSpriteFast` | 607 | all opaque keyed art: UI, objects, characters, items, fonts |
| `PutSpriteRGB` | 344 | dyed items/equipment, colored fonts, dim flickers |
| `PutTransSpriteRGB` | 189 | tinted additive glows, translucent text |
| `PutTransSprite` | 159 | additive effects, weather, damage digits |
| `PutTransSprite70` | 131 | spell effects |
| `PutTransSprite25` | 82 | faint glows |
| `PutTransSprite_NoColorKey` | 64 | ground light blobs |
| `PutTransSprite2` | 57 | 50 % dialogs, behind-tree transparency |
| `PutShadowSprite` | 25 | object/NPC shadows |
| `PutShadowSpriteClip` | 21 | character shadows |
| `PutTransSprite50_NoColorKey` | 15 | poison clouds, fire flicker |
| `PutTransSprite50` | 14 | mid glows |
| `PutTransSprite70_NoColorKey` | 10 | ice storm, fires |
| `PutSpriteFastWidth` | 8 | HP/MP/SP/XP/loading gauges (1 vertical) |
| `PutTransSprite25_NoColorKey` | 6 | fire flicker |
| `PutRevTransSprite` | 6 | subtractive dark effects |
| `PutFadeSprite` | 2 | canopy shadow fade |
| `PutSpriteFastNoColorKey` | 2 | unkeyed dialog art |
| `PutShiftSpriteFast` / `PutShiftTransSprite2` | 1 / 1 | zoomed guide map window |
| `PutSpriteFastNoColorKeyDst` | 1 | tile cache fill (PDBGS) |
| `PutSpriteFastDst`, `PutSpriteFastFrontBuffer`, `PutFadeSpriteDst`, `PutTransSpriteRGB_NoColorKey` | 0 | dead code |
| `_bCheckCollison` | 82 | pixel-accurate mouse picking |
| `_GetSpriteRect` | 21 | bounds for picking / tree overlap |

The classification ground truth for the asset pipeline (decisions.md): a pak drawn only via the
`PutSpriteFast*` family â‡’ "keyed"; only via `PutTransSprite*` â‡’ "additive"; tile paks via the
NoColorKey tile path â‡’ "opaque".

---

## quirks and bugs

1. **Software-only DirectDraw** â€” `DirectDrawCreateEx((GUID*)DDCREATE_EMULATIONONLY, ...)`
   (reference/original/Client/DXC_ddraw.cpp:70). The client deliberately opts out of hardware acceleration;
   every blit is CPU. Explains (and excuses) the lock-once pointer caching.
2. **Colorkey setter clobbers pixel (1,0)** â€” `_dwColorMatch(pdds4, WORD)` writes the key as a
   32-bit DWORD at the surface origin and never restores: pixel (0,0) gets the key (harmless),
   pixel (1,0) becomes 0x0000/black (reference/original/Client/DXC_ddraw.cpp:390). Invisible only because
   sheet borders are key-colored; an asset-pipeline byte-diff against original surfaces will see
   it.
3. **Pixel format 3 (BGR565) detected but unsupported** â€” `_TestPixelFormat` assigns 3
   (reference/original/Client/DXC_ddraw.cpp:425-428) yet every blitter switches only on 1/2; such displays
   would render no sprites at all.
4. **Writes through stale surface pointers** â€” back buffer and sprite pixel pointers are cached
   at Lock and used after Unlock forever (reference/original/Client/DXC_ddraw.cpp:129-132,
   reference/original/Client/Sprite.cpp:2275-2278). Undefined behavior per the DirectDraw contract; works
   only for sysmem+emulated surfaces.
5. **`m_bOnCriticalSection` leaks `true` on every early return** â€” set at the top of each Put*
   (e.g. reference/original/Client/Sprite.cpp:96) but clip rejections and `_iOpenSprite` failures return
   without clearing it (e.g. Sprite.cpp:112-115, 150). A sprite whose last draw attempt was
   clipped out is permanently exempt from `ReleaseUnusedSprites` eviction until a later
   successful draw clears the flag.
6. **`PutRevTransSprite` out-of-bounds table reads** â€” fade-table column index is
   `S + alphaDepth` (and `S + 2*alphaDepth` for G under 565, reference/original/Client/Sprite.cpp:3117-3119)
   against `m_lFade*[64][64]`; with `alphaDepth` up to `cTempFrame/3` (Game.cpp:7046) a 6-bit G
   of 63 indexes past 63 â†’ reads adjacent table memory. Benign-garbage result, real OOB.
7. **565/555 inconsistency in `PutRevTransSprite`** â€” depth added twice to G under 565 but once
   under 555 (reference/original/Client/Sprite.cpp:3118 vs 3138). Same nominal effect strength renders
   differently per user's pixel format.
8. **Dead `alphaDepth` parameters** â€” `PutTransSprite(..., alphaDepth=30)` and
   `PutTransSprite_NoColorKey(..., alphaDepth=0)` never use the parameter
   (reference/original/Client/Sprite.h:57,59; Sprite.cpp:812, 938).
9. **`iRestore` ignores the night tint** â€” after surface loss it repaints day pixels from the pak
   but leaves `m_cAlphaDegree` at its old value (reference/original/Client/Sprite.cpp:623-641), so a
   night-flagged sprite renders as daytime until the global degree next changes.
10. **`_SetAlphaDegree` colorkey-dodge can overflow blue** â€” when the tinted pixel equals the
    key it writes `iB + 1` without re-clamping (reference/original/Client/Sprite.cpp:2795, 2821); if
    `iB == 31` the +1 carries into the green field.
11. **Unconditional debug grid in `DrawBackground`** â€” after blitting the tile cache it
    additively draws (5,5,5) grid lines every 32 px across the whole view
    (reference/original/Client/Game.cpp:14593-14600). Looks like a tile-grid debug overlay left enabled in
    this community build; decide keep/strip in the quirks ledger.
12. **FPS counter is fudged** â€” drawn frames add 256 to the counter, FPS = `count >> 7` (Ã—2),
    and `if (m_sFPS < 10) m_sFPS += 6` (reference/original/Client/Game.cpp:30891-30898). The displayed
    "fps" is roughly 2Ã— reality with a floor bump.
13. **`DrawShadowBox` has no bounds checking** â€” raw pointer fills trusting caller coordinates
    (reference/original/Client/DXC_ddraw.cpp:508-559); all call sites use constants â‰¤ (799,599) so it
    holds, barely. `DrawItemShadowBox` (DXC_ddraw.cpp:828-914) was given clamps later.
14. **Shadow routines clip inconsistently** â€” `PutShadowSprite` ignores `m_rcClipArea` and uses
    hardcoded x < 799, y < 547 (one pixel short of the screen's right edge,
    reference/original/Client/Sprite.cpp:682), while `PutShadowSpriteClip` pre-clips the *unskewed* rect
    and guards only the left edge during the skew (reference/original/Client/Sprite.cpp:787). Two different
    projection models (top-left lean from the top vs bottom-anchored walk-up) coexist.
15. **`_bCheckCollison` mis-parenthesized clip margins** â€” e.g.
    `szx = szx - ((dX+szx) - (short)...right-3);` (reference/original/Client/Sprite.cpp:2879, also 2898)
    computes `(dX+szx) - right - 3` where `(dX+szx) - (right-3)` was intended: clip is off by 6
    px. Masked by the Â±3 mouse-margin rejects above it.
16. **`ChangeDisplayMode` leaks the old PDBGS and back-buffer chain** â€” releases
    `m_lpBackB4flip/m_lpBackB4/m_lpFrontB4` but never `m_lpPDBGS`
    (reference/original/Client/DXC_ddraw.cpp:227-301); runs on every alt-tab reactivation
    (reference/original/Client/Wmain.cpp:115). The destructor also never releases `m_lpPDBGS`
    (DXC_ddraw.cpp:44-55).
17. **Desktop bpp churn** â€” fullscreen init sets the desktop to 32 bpp then the DD mode to 16
    (reference/original/Client/DXC_ddraw.cpp:78-79); windowed debug mode permanently switches the user's
    desktop to 16 bpp (DXC_ddraw.cpp:103).
18. **`if (this == 0) return;` null-this guards** in every CSprite method (e.g.
    reference/original/Client/Sprite.cpp:92) â€” relied-upon UB; callers do invoke methods on possibly-null
    sprite slots.
19. **Unbounded `strcpy`/`memcpy` of pak names** into `m_cPakFileName[16]`
    (reference/original/Client/Sprite.cpp:45) and into 28-byte path buffers
    (reference/original/Client/Mydib.cpp:14-15, Game.cpp:3348-3349); safe only because all shipped names
    are short.
20. **Per-pixel-family zero-size guard happens too late** â€” `(szx==0 || szy==0)` is tested after
    the surface is opened and `m_rcBound` set (e.g. reference/original/Client/Sprite.cpp:897), and the
    `do/while` loops would otherwise underflow; the Fast family instead rejects `szx <= 0` in the
    clipper. Harmless but the asymmetry (`< 0` vs `<= 0`) is easy to port wrong.
21. **`iFlip` discards the BltFast error** â€” in the fullscreen path the `BltFast` result is
    immediately overwritten by `Flip`'s (reference/original/Client/DXC_ddraw.cpp:194-195); a lost-surface
    condition during the copy is only caught if the flip also fails.
22. **Duplicate table sets** â€” identical values computed twice into `m_lTrans*` members and
    `G_lTrans*` globals (reference/original/Client/DXC_ddraw.cpp:137-168); Sprite.cpp uses the globals
    while `PutTransSpriteRGB`'s blue channel mixes in the member `m_lTransRB100`
    (reference/original/Client/Sprite.cpp:2524) â€” same numbers, two sources of truth.
23. **Tint floor of 1** â€” `G_iAddTable31/63` clamp at minimum 1, not 0
    (reference/original/Client/Wmain.cpp:312-317), so `PutSpriteRGB` can never output a fully black
    channel; combined with night tinting this slightly lifts shadows. Must be replicated for
    bit-fidelity (or ledgered).

## open questions

- The 4 bytes between the frame table and the BMP payload in each sprite record
  (`m_dwBitmapFileStartLoc = start + 108 + 12*N` vs reads ending at `start + 104 + 12*N`,
  reference/original/Client/Sprite.cpp:39-43): meaning unknown; likewise the second DWORD of each 8-byte
  pak directory entry and the contents of the 20-byte file header / 100-byte sprite header
  ("Sprite Confirm"). paktool treats them as opaque; confirm against the pak spec before the
  asset compiler relies on them.
- Exact GDI paletteâ†’16bpp conversion rounding (`SetDIBitsToDevice` into a 565/555 surface,
  reference/original/Client/Mydib.cpp:41): the colorkey is derived *after* this conversion, so the
  RGB888â†’565 collision check in the asset pipeline must match GDI's rounding. Not verified
  against a real surface dump.
- `DrawEffects` (reference/original/Client/Game.cpp:6671-7518) was sampled, not exhaustively tabulated:
  the full effect-type â†’ (effect pak, Put* routine, offsets) table belongs in the
  effects-system analysis; the blend-class conclusions here (mostly 70 %/100 % additive,
  6 subtractive sites) are from grep coverage of the whole file.
- Whether any shipped display ever hit pixel format 3 (BGR565) or the
  `DEF_USING_WIN_IME` flip path â€” both are effectively dead configurations; behavior described
  from code only.
- The 800Ã—600 playfield of this 3.51 community client vs the 1999 640Ã—480 original: decisions.md
  targets a 640Ã—480 native view. The exact crop/extension rules (which UI literals are
  640-based + SCREENX vs natively 800-based, e.g. HUD at y=547, chat row at 531-549) need a
  per-dialog catalog during the UI analysis to normalize coordinates safely.
- `m_lpPDBGS` is 832Ã—632 but `DrawBackground`'s fill loops run to `599+48` / `799+48` with tiles
  stamped at `-16+sMod` offsets (reference/original/Client/Game.cpp:14575-14584); whether the rightmost/
  bottom tile row can ever be clipped by the 832Ã—632 clip rect during extreme scroll values was
  not exhaustively verified.
- Whether the `(5,5,5)` additive grid (quirk 11) appears visibly on real hardware (it adds
  ~8 % green in 565) â€” needs a screenshot comparison against the prebuilt client binary before
  deciding preserve vs fix in the quirks ledger.
