# rendering â€” DirectDraw layer and CSprite blitters (refined)

Verified/refined analysis of the original client's rendering stack. Source files:
`reference/original/Client/DXC_ddraw.cpp/.h` (913/85 lines), `reference/original/Client/Sprite.cpp/.h`
(3,153/105 lines), `reference/original/Client/Mydib.cpp/.h` (BMP loader), init/table code in
`reference/original/Client/Wmain.cpp`, constants in `reference/original/Client/GlobalDef.h`, and call-site patterns
in `reference/original/Client/Game.cpp`.

**Scope tagging (per `design/decisions.md`).** The DirectDraw *plumbing* (surfaces, lock-once
pointer caching, pixel-format duality, surface-loss handling, GDI text-on-surface) is
**replace-with-modern** â€” the remake rebuilds it on SDL3 and preserves none of the byte layout.
But the **logic carried by that plumbing is core-logic and must survive bit-for-bit where it is a
correctness contract**: the blend math (additive / 50-mix / subtractive / tint), the coordinate
spaces and viewpoint easing, the animation-tick cadence, the night-tint deltas, the shadow
projection geometry, weather particle motion. Each routine below is tagged. Fork additions
(Snoopy-era extras) are flagged inline and consolidated in Â§11.

Terminology follows decisions.md: "keyed" (colorkey sprites), "additive effects", "opaque" tiles;
the remake targets SDL3's renderer with `SDL_BlendMode` per draw class.

---

## PART A â€” CORE LOGIC (must survive)

The behaviors in this part are the correctness oracle. The DirectDraw *mechanism* that implements
them is replace-with-modern (Part B), but the *numbers and geometry* below are bug-for-bug.

---

## 1. blend math â€” the per-pixel contract

All per-pixel blending in 1999 is table-driven LUTs (1999 CPUs could not afford per-pixel
arithmetic). The **tables are an implementation detail; the math they encode is the contract.**
`D` = destination channel, `S` = source channel, both already quantized to 5-bit (R/B, all of
555) or 6-bit (G in 565). `max` = 63 for 6-bit G under 565, else 31.

### 1.1 the two table families and their generators

`_CalcMaxValue(iS, iD, cMode, cMethod, dAlpha)` (DXC_ddraw.cpp:432-469) generates the additive /
mix families; `_CalcMinValue(iS, iD, cMode)` (DXC_ddraw.cpp:471-497) generates the subtract family.
Built once in `bInit` (DXC_ddraw.cpp:135-169) **after** `_TestPixelFormat`, so the clamp limit is
format-aware. Verified math:

```
_CalcMaxValue method 1:  S' = (int)(iS * dAlpha);  Sum = S' + iD;  if (Sum < iD) Sum = iD;   // floor S, saturating add
_CalcMaxValue method 2:  Sum = (iS + iD) / 2;                                                 // floored 50/50 mix
clamp (both):            mode 'G' && fmt 565 -> min(Sum,63); else -> min(Sum,31)
_CalcMinValue:           Sum = iD - iS;  if (Sum < 0) Sum = 0;                                // floored subtract
                         (same clamp, inert here)
```

The `if (Sum < iD) Sum = iD` in method 1 is a vestigial wrap guard that can never fire (non-negative
addend). Tables are written **both** to members (`m_lTrans*`) and globals (`G_lTrans*`,
Wmain.cpp:32-36) â€” identical values, duplicated so Sprite.cpp can use the globals (Sprite.cpp:12-16).

| table (member / global) | generator | math |
|---|---|---|
| `m_lTransRB100`/`G_lTransRB100`, `â€¦G100` | method 1, Î±=1.0 | `D' = min(D + S, max)` â€” full saturating ADD |
| `â€¦RB70 / â€¦G70` | method 1, Î±=0.7 | `D' = min(D + floor(S*0.7), max)` |
| `â€¦RB50 / â€¦G50` | method 1, Î±=0.5 | `D' = min(D + floor(S*0.5), max)` |
| `â€¦RB25 / â€¦G25` | method 1, Î±=0.25 | `D' = min(D + floor(S*0.25), max)` |
| `â€¦RB2 / â€¦G2` | method 2 | `D' = (D + S) / 2` â€” true 50% mix |
| `m_lFadeRB / m_lFadeG` (member only) | `_CalcMinValue` | `D' = max(D - S, 0)` â€” subtract |

### 1.2 the tint tables (Wmain.cpp:309-325)

Four extra LUTs feed the tinted draws (Â§3.5â€“3.6). The 510-wide axis is a signed offset biased by
+255 (`iY` âˆˆ 0..509 â‡’ offset `iY-255` âˆˆ -255..+254). Verified exact source:

```
G_iAddTable31[v][off+255]    = clamp(v + off, 1, 31)     // NOTE: floor is 1, not 0
G_iAddTable63[v][off+255]    = clamp(v + off, 1, 63)
G_iAddTransTable31[w+255][d] = clamp(w, d, 31)  = max(d, min(w, 31))   // floors at the destination value
G_iAddTransTable63[w+255][d] = clamp(w, d, 63)  = max(d, min(w, 63))
```

Two consequences that **must be replicated for fidelity** (or explicitly ledgered):
- A tinted source channel can never collapse to 0 (floor 1) â€” `PutSpriteRGB` output is always â‰¥1
  per channel, slightly lifting shadows.
- The "AddTrans" tables clamp from below at the *destination* value â€” a tinted additive blend can
  never darken the existing pixel.

Build-order fragility (ledger note): `Initialize()` calls `bInit` (Wmain.cpp:304) **before**
filling these four tables (309-325). It works because nothing tinted draws before the loading
screen, but the remake must build all constants before any frame.

### 1.3 SDL3 mapping for the blend math (decisions.md already records most of these)

| original op | SDL3 equivalent | fidelity note |
|---|---|---|
| ADD 100/70/50/25 | `SDL_BLENDMODE_ADD` + alpha-mod 255/179/128/64 | in 5/6-bit space `floor(v*Î±)` and `floor(v*aMod/255)` agree exactly; rendered at 8 bits the remake is a *superset* of original precision |
| true 50/50 (`Trans2`) | `SDL_BLENDMODE_BLEND` + alpha-mod 128 | 8-bit rounding vs floor: â‰¤1 LSB |
| subtract (`Fade*`) | `SDL_ComposeCustomBlendMode(ONE, ONE, REV_SUBTRACT, â€¦)` | `D' = D - S` saturating |
| 25% darken (`Fade`/shadow) | black silhouette Î±=191 in BLEND, or custom `dst*const` | `D*64/255 â‰ˆ D*0.251` vs exact `floor(D/4)`, â‰¤1 LSB |
| additive tint of source (`AddTable`) | two-pass (opaque + flat-color ADD/REV_SUBTRACT split) or shader | no stock mode does "tint source then opaque write"; floor-at-1 is the only non-exact part |

The remake works in RGBA8888 â€” the entire 565/555 duality (Â§5) collapses to one path. Where 1999
quantized to 5/6 bits *before* blending, the remake blends at 8 bits: a strict precision
improvement, not bit-identical to 1999 screenshots (ledger note).

---

## 2. coordinate spaces, viewpoint, and the frame loop (core-logic)

These govern *where* everything draws and *when* animation advances â€” both are gameplay-visible
and must port exactly. The remake strips the 800Ã—600 frame to a true 640Ã—480 origin (decisions.md),
so **every ported coordinate must be tagged with its space**.

### 2.1 the four coordinate spaces

- **Screen space**: 800Ã—600, origin top-left. HUD bottom-panel top edge = y 547; shadows clip
  there (Â§4). Mouse is screen space.
- **View/world space**: `m_sViewPointX/Y` = world-pixel coordinate of the screen origin.
  World pixel = tile Ã— 32. Screen = world âˆ’ viewpoint. The view destination centers the player at
  tile offset (13, 9): `m_sViewDstX = (m_sPlayerX-13)*32; m_sViewDstY = (m_sPlayerY-9)*32`
  (Game.cpp:31033-31034, verified); each move shifts the destination Â±32 (Game.cpp:22528-22533).
- **Tile-window indexing**: `sDivX = (m_sViewPointX - m_pMapData->m_sPivotX*32)/32`,
  `sModX = â€¦ % 32` (Game.cpp:30688-30695). Mouseâ†’tile:
  `((sDivX + sPivotX)*32 + sModX + msX - 17)/32 + 1` (Game.cpp:30917).
- **Dialog space**: each dialog stores its top-left `m_stDialogBoxInfo[i].sX/sY` in screen space;
  internal layout is relative offsets (e.g. Game.cpp:18177-18207).

**SCREENX/SCREENY** (`#define SCREENX 80`, `SCREENY 60`, GlobalDef.h:28-29, verified): the legacy
640Ã—480â†’800Ã—600 centering offsets, baked into hundreds of coordinate literals â€” almost all in the
full-screen menu states (login, character select/create, loading bar:
`PutSpriteFastWidth(472 + SCREENX, 442 + SCREENY, â€¦)` Game.cpp:4122). **The in-game world view and
HUD use raw 800Ã—600 coordinates** â€” this 3.51 community client widened the playfield from the
vanilla 640Ã—480 (fork divergence; see Â§11). The remake normalizes to true 640Ã—480 origin.

### 2.2 viewpoint easing â€” `CalcViewPoint` (Game.cpp:960-991, verified)

Eases `m_sViewPointX/Y` toward the destination: velocity `m_sViewDX/DY` ramps Â±1 per frame
(toward 0 as it approaches), clamped to Â±2 when within 40 px, snaps to destination on overshoot
(`abs(dX) < abs(m_sViewDX)`). Camera shake adds `Â±m_iCameraShakingDegree` random offsets, decaying
1/frame (Game.cpp:30682-30687), saved/restored around the draw (30679-30680, 30919-30920).

**Modern mapping**: this easing IS the camera-follow feel â€” port the ramp/clamp/snap logic exactly.
Movement interpolation (decisions.md) layers on top: logic stays tile-true, rendering interpolates
between sim states.

### 2.3 frame flow and animation cadence â€” `UpdateScreen_OnGame` (Game.cpp:30448-30945)

Per-frame order: input/mouse â†’ `DrawBackground` (PDBGS tile cache + blit, 30697) â†’
`DrawEffectLights` (ground glows, 30700) â†’ `DrawObjects` (world pass, 30702) â†’ `DrawEffects`,
`DrawWhetherEffects`, `DrawChatMsgs(-100,0,800,600)` (30705-30707) â†’ map-specific overlays
(infernia fires, apocalypse gate, 30711-30727) â†’ `DrawDialogBoxs` (30729) â†’ chat-input shading
(30734) â†’ event list, dragged item + tooltips, top message â†’ fade-in dim (30879-30880) â†’ cursor
(30882-30889) â†’ `iFlip` (30906).

**The animation tick is the load-bearing part.** `iObjectFrameCounter` returns `iUpdateRet`; when
it is 0 (no animation advanced this tick) **the whole next frame's draw is skipped** â€” every draw
call is gated on `iUpdateRet != 0`. `DrawBackground` (Game.cpp:14563-14607) redraws the 832Ã—632
PDBGS tile cache only when `(sDivX, sDivY)` changed or `m_bIsRedrawPDBGS`; otherwise it blits the
existing 800Ã—600 window at `(sModX, sModY)`.

**Modern mapping**: fixed-timestep loop (decisions.md). The frame-skip trick is obsolete (GPU redraw
is free) but **`iObjectFrameCounter`'s tick cadence must be preserved for animation timing** â€” it
defines how fast sprites animate. PDBGS becomes "GPU tile atlas, batched draws, visible-region
culling (~25Ã—19 tiles)".

---

## 3. CSprite draw-routine catalog â€” exact per-pixel math (core-logic)

Common preamble for *all* routines (verified across PutSpriteFast/Trans/Shadow): null-`this`/
null-`m_stBrush` guards, frame-range check (`m_iTotalFrame-1 < sFrame || sFrame < 0`),
`m_rcBound.top = -1` sentinel, clip (Â§4.1), `m_dwRefTime = dwTime`, lazy `_iOpenSprite`, then the
night-degree reconciliation (Â§6) â€” except where noted. Counts are `->Foo(` call sites in Game.cpp.

`stBrush` (Sprite.h:22-30) â€” six little-endian `short`s per frame: `sx,sy` (top-left of frame rect
in the sheet), `szx,szy` (frame width/height), `pvx,pvy` (pivot offsets **added** to the caller's
(x,y): `dX = sX + pvx; dY = sY + pvy`, Sprite.cpp:105-106, verified).

### 3.1 opaque keyed â€” `PutSpriteFast` family

- **`PutSpriteFast(sX,sY,frame,t)`** â€” Sprite.cpp:88-177 â€” **607 calls**. Opaque keyed blit via
  `BltFast(â€¦, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT)` (Sprite.cpp:174); DirectDraw skips colorkey
  pixels. The workhorse: map objects, character base pass, items, all dialog art, cursor, sprite
  fonts. **SDL3**: keyed texture (key baked to Î±0), `SDL_BLENDMODE_BLEND` (binary alpha â‡’ exact).
- `PutSpriteFastNoColorKey` (Sprite.cpp:265-338, **2 calls**) â€” `DDBLTFAST_NOCOLORKEY`: raw opaque
  copy incl. key pixels (via `DrawNewDialogBox(â€¦, bIsNoColorKey=true)`, Game.cpp:18170). **SDL3**:
  `SDL_BLENDMODE_NONE` on the *unkeyed* texture variant.
- `PutSpriteFastNoColorKeyDst` (Sprite.cpp:341-425, **1 call**) â€” tile fill of the PDBGS cache
  (Game.cpp:14582). Opaque-tile class.
- `PutShiftSpriteFast(sX,sY,shX,shY,frame,t)` (Sprite.cpp:2930-3023, **1 call**) â€” forces
  `szx=szy=128`, offsets the source rect by `(shX,shY)`: a 128Ã—128 window into a large sheet.
  Despite the name it blits `DDBLTFAST_NOCOLORKEY`. Zoomed guide map (Game.cpp:16514).
  **SDL3**: `SDL_RenderTexture` with a shifted `srcrect`.
- `PutSpriteFastWidth(sX,sY,frame,sWidth,t,bVertical=false)` (Sprite.cpp:520-620, **8 calls**,
  verified) â€” clamps `szx = min(szx, sWidth)` (or `szy` when `bVertical`), then keyed blit. Gauges:
  loading bar (4122), HP/MP/SP/XP HUD bars (18674-18725; 18725 is the one vertical use), party HP
  bars (29206-29210). **SDL3**: partial `srcrect`/`dstrect`.
- Dead: `PutSpriteFastDst` (0 calls), `PutSpriteFastFrontBuffer` (0 calls).

### 3.2 saturating additive â€” `PutTransSprite` family

- **`PutTransSprite(sX,sY,frame,t,alphaDepth=30)`** â€” Sprite.cpp:812-936 â€” **159 calls** (verified).
  Keyed saturating additive at 100%. 565 inner loop (Sprite.cpp:906):
  `pDst = (TransRB100[Dr][Sr]<<11) | (TransG100[Dg][Sg]<<5) | TransRB100[Db][Sb]` â€” per channel
  `D' = min(D + S, max)`. 555 identical with 555 masks (Sprite.cpp:923). The `alphaDepth` parameter
  is **completely unused** (vestigial). Because `D+0 = D`, black source pixels self-key â€” soft
  edges for free (why effect sheets are black-backed). Sites: spell/effect frames, rain & snow,
  damage digits (`PutString_SprNum`), infernia fires, Xmas bulbs.
  **SDL3**: `SDL_BLENDMODE_ADD`, full alpha (additive-effects class, no pixel bake).
- `PutTransSprite_NoColorKey` (Sprite.cpp:938-1057, **64 calls**) â€” same without the key test
  (key pixels are usually black anyway). Ground light blobs under fireballs (Game.cpp:7541,7553,7563).
- **`PutTransSprite70 / 50 / 25` (+`_NoColorKey`)** (Sprite.cpp:1059-1802) â€”
  **131 / 14 / 82 (+10 / 15 / 6) calls**. Same loop, tables `â€¦70/50/25`:
  `D' = min(D + floor(S*Î±), max)`. Used throughout `DrawEffects`, plus `DrawObjects` dynamic
  objects (poison cloud 50-NCK, ice storm 70-NCK, fires randomize 25/50/70-NCK). **SDL3**: ADD +
  alpha-mod 179/128/64.

### 3.3 true 50/50 mix â€” `PutTransSprite2` (Sprite.cpp:1805-1919, **57 calls**)

Keyed `D' = (D + S)/2` via `â€¦2` tables (Sprite.cpp:1889). **Skips the night-degree
reconciliation** (only `_iOpenSprite` if empty). Used for translucent dialogs
(`DrawNewDialogBox(â€¦, bIsTrans=true)` when `m_bDialogTrans` is on, Game.cpp:18167), see-through
trees when the player is behind them (2278), the mini guide map (16527), fish shadows (2343).
**SDL3**: `SDL_BLENDMODE_BLEND` + alpha-mod 128 (8-bit rounding vs floor: â‰¤1 LSB).
- `PutShiftTransSprite2` (Sprite.cpp:1921-2038, **1 call**) â€” 128Ã—128 shifted-window variant for the
  zoomed map with transparency on (16513).

### 3.4 destination darken to 25% â€” `PutFadeSprite` (Sprite.cpp:2041-2151, **2 calls**, verified)

Darkens the destination wherever the *source silhouette* lands (source is a mask only):

```
565: if (pSrc[ix] != key) pDst[ix] = (pDst[ix] & 0xE79C) >> 2;
555: if (pSrc[ix] != key) pDst[ix] = (pDst[ix] & 0x739C) >> 2;
```

The mask clears the low bits before `>>2` so each channel divides by 4 cleanly (no cross-channel
bleed): exactly `channel >> 2`. Sites: tree-shadow sprite when the player is under the canopy
(`m_pTileSpr[sObjSpr+50]`, Game.cpp:2277) and one effect (6911). **SDL3**: black silhouette Î±=191 in
BLEND (`D*64/255 â‰ˆ D*0.251` vs exact `floor(D/4)`, â‰¤1 LSB â€” ledger).
- Dead: `PutFadeSpriteDst` (0 calls).

### 3.5 opaque tinted source â€” `PutSpriteRGB(sX,sY,frame,sR,sG,sB,t)` (Sprite.cpp:2295-2422, **344 calls**, verified)

Keyed **opaque draw of the tinted source â€” destination NOT blended.** 565 (Sprite.cpp:2392):

```
D' = AddTable31[Sr][sR+255]<<11 | AddTable63[Sg][sG+255]<<5 | AddTable31[Sb][sB+255]
// per channel: out = clamp(S + tint, 1, max); destination ignored
```

555 uses `AddTable31` for all three channels (2409). Tints are signed channel deltas (-255..+254);
floor at **1** (never 0). Sites: item color dyes (`m_wR/G/B`, `m_wWR/WG/WB`; ground items 2010-2015,
dragged item 30748-30756), sprite-font coloring (7869-7872), night-dimming flicker of light halos
(negative tints, 2228-2230, 2317), and the equipment-dye draws in the `DrawObject_*` state machines.
**SDL3**: no stock mode does additive tint then opaque write; options: (a) two-pass opaque + flat
silhouette ADD/REV_SUBTRACT split, (b) shader, (c) pre-bake (item dye tints are a small fixed table).
Option (a) is exact except the floor-at-1.

### 3.6 tinted saturating additive, clamped from below at dst â€” `PutTransSpriteRGB` (Sprite.cpp:2425-2554, **189 calls**, verified)

565 (Sprite.cpp:2524):

```
w  = G_lTransRB100[Dr][Sr] + (sR + 255)        // saturated add, then biased tint
D' = G_iAddTransTable31[w][Dr]                  // = clamp(addResult + tint, Dr, 31)
   (G uses TransG100 + AddTransTable63; B mixes via the MEMBER m_lTransRB100 â€” same values)
```

Net: `D' = max(D, min(min(D+S, max) + tint, max))` â€” additive blend, tinted, but never darker than
the existing destination. 555 (2541) uses 31-clamp tables for all channels. Sites: tinted
glows/ghosts, translucent sprite-font text (7929,7950), night window flicker (2228-2230),
`DrawEffectLights` dim halos (7542,7554,7581). **SDL3**: same two-pass/shader treatment as Â§3.5;
`SDL_SetTextureColorMod` only approximates (multiplicative, no floor).
- Dead: `PutTransSpriteRGB_NoColorKey` (0 calls).

### 3.7 subtractive â€” `PutRevTransSprite(sX,sY,frame,t,alphaDepth=0)` (Sprite.cpp:3025-3152, **6 calls**)

565 (Sprite.cpp:3117-3120):

```
iR = m_lFadeRB[Dr][Sr + alphaDepth];               // = max(D - (S+depth), 0)
iG = m_lFadeG [Dg][Sg + alphaDepth + alphaDepth];  // NOTE: depth added TWICE for 6-bit G
iB = m_lFadeRB[Db][Sb + alphaDepth];
```

555 (3137-3139) adds `alphaDepth` once per channel. Index can exceed 63 when `alphaDepth > 0` â€”
out-of-bounds table read (Â§11 quirk). Sites: dark/smoke effects (6930; 7046 `depth=cTempFrame/3`;
7072 `depth=cTempFrame>>2`; 7080,7105,7363). **SDL3**:
`SDL_ComposeCustomBlendMode(ONE, ONE, REV_SUBTRACT, â€¦)` â‡’ `D' = D - S` saturating; the `alphaDepth`
bias = brighten the source first (two-pass additive constant, or fold depth into the frames).

### 3.8 projected shadows (core-logic geometry)

- **`PutShadowSprite(sX,sY,frame,t)`** â€” Sprite.cpp:643-711 â€” **25 calls** (verified). Skewed,
  3:1-squashed shadow; darkens the destination to 25% wherever the *source silhouette* lands. **No
  `m_rcClipArea` use â€” hardcoded screen clip.** Per source row band (`iy` steps by 3):

```
for iy in 0,3,6,â€¦ < szy:
  for ix in 0..szx-1:
    iSangX = sX+pvx+ix+(iy-szy)/3        // skew: top row shifted left by szy/3, bottom by 0
    iSangY = sY+pvy+(iy+szy+szy)/3       // squash: occupies vertical band [2*szy/3, szy]
    if (pSrc[ix] != key && 0 <= iSangX < 799 && 0 <= iSangY < 547)
      dst = (dst & 0xE79C) >> 2          // 0x739C for 555 â€” same 25% masks as PutFadeSprite
  pSrc += 3*pitch
```

  The **799/547 clip**: x âˆˆ [0,798], y âˆˆ [0,546]; 547 = HUD top edge; x stops one short of the
  screen edge. Sites: map-object shadows (2198,2211), minerals (2348,2364), NPC/monster shadows.
- **`PutShadowSpriteClip(sX,sY,frame,t)`** â€” Sprite.cpp:714-809 â€” **21 calls** (verified). Same 25%
  darken but bottom-up projection, and this one *does* run the standard `m_rcClipArea` pre-clip on
  the unskewed rect:

```
pSrc = src + sx + (sy+szy-1)*pitch        // last source row
pDst = back + dX + (dY+szy-1)*backPitch    // bottom row of would-be sprite rect
for iy in 0,3,6,â€¦ < szy:
  for ix in 0..szx-1:
    if (pSrc[ix] != key && (dX - iy/3 + ix) > 0)   // left-edge guard only
      pDst[ix] = (pDst[ix] & 0xE79C) >> 2          // 0x739C for 555
  pSrc -= 3*pitch; pDst -= backPitch + 1            // up one row, left one pixel
```

  Each drawn row consumes 3 source rows, shifts 1px left â‡’ shadow height = szy/3, left-leaning,
  anchored at the sprite's bottom. Used by character draw paths.

  **SDL3 (both)**: render the silhouette (alpha-only texture) as a sheared quad â€”
  `SDL_RenderGeometry` with the top edge offset left by `szy/3` and height `szy/3` â€” using the Â§3.4
  darken blend; clip with `SDL_SetRenderClipRect` to the HUD top edge. The original's 547 in 800Ã—600
  is 7 px below the 480-view bottom (already ledgered in decisions.md).

### 3.9 picking / bounds helpers (core-logic â€” drives input hit-testing)

- `m_rcBound` contract: each draw sets `m_rcBound = (dX, dY, dX+szx, dY+szy)` post-clip;
  `top == -1` â‡’ nothing drawn.
- `_GetSpriteRect(sX,sY,sFrame)` (Sprite.cpp:2681-2745) â€” computes the same rect without drawing
  (plus `m_sPivotX/Y`); **21 calls** for mouse picking and the player-behind-tree test
  (Game.cpp:2268,2275-2276).
- `_bCheckCollison(sX,sY,frame,msX,msY)` (Sprite.cpp:2831-2928) â€” pixel-accurate picking: clips with
  a Â±3 margin, then scans a 7Ã—7 box around the mouse for any non-colorkey pixel; **82 calls**. (Has
  an off-by-6 clip bug, Â§11 quirk 15, masked by the Â±3 margin.)

---

## 4. clipping and bounds (core-logic)

### 4.1 `m_rcClipArea` and the clip algorithm

Set in three places: `(0,0,800,600)` at init/mode-change (DXC_ddraw.cpp:68,244); temporarily
`(0,0,832,632)` while `DrawBackground` fills the 832Ã—632 PDBGS cache, restored after
(Game.cpp:14573,14587). Every per-pixel routine clips identically (e.g. Sprite.cpp:108-144):

```
dX = sX + pvx; dY = sY + pvy;
if (dX < left)            { sx += left-dX; szx -= left-dX; reject; dX = left; }
else if (dX+szx > right)  { szx -= (dX+szx) - right;       reject; }
   (same for Y against top/bottom)
```

Right/bottom are **exclusive** (drawn up to `right-1`). **Verified asymmetry** (port carefully):
the `PutSpriteFast`/`PutSpriteFastWidth` family rejects on `szx <= 0` (Sprite.cpp:112,121); the
per-pixel families (`PutTransSprite*`, shadows) reject on `szx < 0` (Sprite.cpp:838,847) and then
bail later on `(szx==0 || szy==0)` *after* the surface is opened and `m_rcBound` set
(Sprite.cpp:897).

---

## 5. the dual pixel-format paths â€” `_TestPixelFormat` (DXC_ddraw.cpp:405-430, verified)

Reads the back buffer's `ddpfPixelFormat.dwRBitMask`:

| `dwRBitMask` | `m_cPixelFormat` | meaning | channel layout |
|---|---|---|---|
| `0x0000F800` | 1 | RGB 5:6:5 | R 15-11, G 10-5 (6-bit), B 4-0 |
| `0x00007C00` | 2 | RGB 5:5:5 | R 14-10, G 9-5, B 4-0 |
| `0x0000001F` | 3 | BGR 5:6:5 | detected but **never handled by any blitter** |

Every blitter is a `switch (m_cPixelFormat)` with `case 1:` and `case 2:` only. 565 extracts with
`(p&0xF800)>>11, (p&0x7E0)>>5, p&0x1F`; 555 with `(p&0x7C00)>>10, (p&0x3E0)>>5, p&0x1F`. Format 3
machines render nothing from per-pixel routines.

**Modern mapping**: gone â€” the remake is RGBA8888, one path. This whole duality (and the 565-vs-555
table variants throughout Â§1, Â§3) collapses. (See Â§11 quirk 3.)

---

## 6. night / darkness / fades â€” the alpha-degree machinery (core-logic)

The day/night dim is a gameplay-visible server-driven state and must port exactly (the *deltas*,
not the in-place mutation mechanism).

`G_cSpriteAlphaDegree` (Wmain.cpp:43): 1 = day, 2 = night. Set by `NotifyMsg_TimeChange`
(Game.cpp:22939-22954) and initial map data (40197-40211); value 3 = "special night with Christmas
bulbs" â‡’ sets `m_bIsXmas` (if weather is snow) and collapses to 2. Reset to 1 at character select
(19980). Changing it sets `m_bIsRedrawPDBGS = true`.

`_SetAlphaDegree()` (Sprite.cpp:2747-2829, verified) â€” **destructive in-place re-tint of the cached
surface**, only for sprites built with `bAlphaEffect == true` (world art: tiles, players, mobs;
UI passes `false`):

```
degree 1: offsets (0, 0, 0)
degree 2: sRed = -3, sGreen = -3, sBlue = +2          // night: dim + blue shift
for every non-colorkey pixel: ch = clamp(ch + offset, 0, chMax)   // chMax: R/B 31, G 63 in 565
if the result equals m_wColorKey: write (R,G,B+1) instead          // avoid accidental transparency
```

Reconciliation is lazy inside almost every `Put*` (Sprite.cpp:878-886): if loaded and
`m_cAlphaDegree != G_cSpriteAlphaDegree`, then night (2) â‡’ darken in place; back to day â‡’
`_iCloseSprite()` + `_iOpenSprite()` (**dawn = reload pixels from the pak**, since the clamped
darkening is not invertible). `PutTransSprite2`, `PutShiftTransSprite2`, and the shadow routines
skip this check. The night green delta (âˆ’3 on a 6-bit channel under 565) dims green relatively half
as much as on 555 displays.

Other darkness visuals:
- night window lights: `bAddNewEffect(65, â€¦)` per lit-window object sprite when
  `G_cSpriteAlphaDegree == 2` (Game.cpp:2235-2264);
- flickering lamp halos: `PutTransSpriteRGB` with random negative tints (2225-2230);
- Xmas tree bulbs: pixel-collision-tested random positions, `m_pEffectSpr[66+(j%6)]->PutTransSprite`
  (2283-2297);
- whole-screen fades: repeated `DrawShadowBox(0,0,799,599)` type 0 (Ã—1 = 50%, Ã—2 = 25%) during mode
  transitions (30879-30880).

**Modern mapping**: never mutate textures. Night = a per-draw additive/subtractive constant applied
to the world layer only (the `bAlphaEffect=true` class). Scaled to 8-bit the night delta is
approximately R âˆ’24, G âˆ’12, B +16 (5-bit âˆ’3 â‰ˆ 8-bit âˆ’24; 6-bit âˆ’3 â‰ˆ 8-bit âˆ’12; 5-bit +2 â‰ˆ +16). The
colorkey-collision bump becomes unnecessary (alpha is separate). Day/night becomes free and instant
â€” ledger the original's piecemeal lazy reconciliation (the world pops to night sprite-by-sprite as
each next draws).

---

## 7. weather overlays (core-logic â€” particle motion is gameplay-visible)

`DrawWhetherEffects` (Game.cpp:21149-21221, verified) draws `m_stWhetherObject[DEF_MAXWHETHEROBJECTS
= 600]` (Game.h:97) via the effect pak `m_pEffectSpr[11]`, all `PutTransSprite` (additive). The
particle count is driven by `m_cWhetherEffectType`: types 1/4 = `/5` (120 particles), 2/5 = `/2`
(300), 3/6 = full (600).

- **Rain** (types 1-3): falling frame `16 + cStep/6` for step 0..19; splash frames = `cStep` directly
  for step 20..24 (so frames 20-24). World âˆ’ viewpoint positioning.
- **Snow** (types 4-6): frame `39 + (cStep/20)*3 + rand()%3`; flakes that reach `dY >= 460` are
  pinned to `dY = 426` at `dX = sBX` with no rand jitter (the Snoopy "snow on the lower bar" extra â€”
  fork addition, Â§11). Xmas mode accumulates up to `MAXNUM = 1000` settled flakes redrawn every frame
  (21206-21218).

Particle motion in `WhetherObjectFrameCounter` (Game.cpp:21223-21299, verified, **30 ms tick**):
rain falls `cAdd = clamp(40 - cStep, â‰¥0)` px/tick with x drift âˆ’1 (when cAddâ‰ 0); snow falls
`cAdd = (80-cStep)/10` with x drift `1 - rand()%3`. Respawn region:
`sX = pivotX*32 + (rand()%940 - 200) + 300`, etc. (21256-21257, 21292-21293).
`SetWhetherStatus(bStart, cType)` (21301) sets `m_cWhetherEffectType`, seeds 600 objects with random
negative step, and starts/stops the rain sound `m_pESound[38]` (server-driven via the weather
notify, 22931-22936).

---

## 8. sprite asset path: pak â†’ 8bpp BMP â†’ 16-bit keyed surface (core-logic for the asset compiler)

### 8.1 pak byte layout (verified against real pak bytes â€” see Â§10 verification log)

From `CGame::MakeSprite/MakeTileSpr/MakeEffectSpr` (Game.cpp:3345-3388) and the `CSprite` ctor
(Sprite.cpp:22-47):

```
offset 0   : 20 bytes   ASCII "<Pak file header>   " (verified â€” client just seeks past it)
offset 20  : int32      total sprite count                       (read at Game.cpp:3352-3353)
offset 24  : N Ã— 8 bytes  directory; per entry:
               +0 : int32  absolute file offset of the sprite record   (read at Sprite.cpp:36-37)
               +4 : int32  LENGTH of that sprite record                (VERIFIED â€” see below)

sprite record at S:
S + 0      : 100 bytes  ASCII "<Sprite File Header>" then uninitialized bytes  (verified)
S + 100    : int32      m_iTotalFrame                            (Sprite.cpp:39-40)
S + 104    : 12 Ã— N     stBrush frame table (12 bytes/frame)     (Sprite.cpp:42-43)
S + 104+12N: 4 bytes    zero-filled padding (verified == 00 00 00 00)
S + 108+12N: BMP file   m_dwBitmapFileStartLoc = S + 108 + 12*N  (Sprite.cpp:41)
             BITMAPFILEHEADER ("BM", 14 bytes), BITMAPINFOHEADER, palette (256 RGBQUAD), rows
```

**Verified facts (these close prior open gaps):** the directory entry's second int32 is the
**record length** â€” `offset + length` exactly equals the next entry's offset, and the last entry's
`offset + length` equals the file size (checked on Gate/interface/effect4/maptiles1 paks). The
20-byte pak header is the literal ASCII `"<Pak file header>   "`. The 100-byte sprite header begins
with ASCII `"<Sprite File Header>"` (null-terminated, then uninitialized memory; the client comment
"Sprite Confirm" was a guess). The 4 bytes between the frame table and the BMP are zero padding;
`m_dwBitmapFileStartLoc` simply skips them. Empty (frameCount=0) sprite records are 164 bytes.

### 8.2 BMP decode â€” `CMyDib` (Mydib.cpp:8-42)

Re-opens `sprites\<pakname>.pak` by name each time (`wsprintf(PathName, "sprites\\%s.pak", â€¦)`,
Mydib.cpp:15, 28-byte buffer), seeks to `m_dwBitmapFileStartLoc`, reads the 14-byte
`BITMAPFILEHEADER`, allocates `bfSize-14`, reads the DIB. `m_wColorNums` from `biClrUsed`
(8bpp â‡’ 256). `PaintImage(hDC)` = `SetDIBitsToDevice(â€¦, m_lpDib + *(LPDWORD)m_lpDib + 4*m_wColorNums,
â€¦)` (Mydib.cpp:41) â€” pixel offset = `biSize (first info-header DWORD, normally 40) + 4*paletteEntries`.
**The 8bppâ†’16bpp palette conversion is done by GDI** at surface-fill time, against the surface's
565/555 format. The engine never sees palette indices.

### 8.3 surface creation and THE COLORKEY RULE â€” `_pMakeSpriteSurface` (Sprite.cpp:55-85, verified)

1. `CMyDib mydib(name, startLoc)`; `m_wBitmapSizeX/Y` = BMP dimensions.
2. `pCreateOffScreenSurface(w, h)` â€” sysmem 16-bpp surface, width rounded up to Ã—4
   (`if ((wSzX%4)!=0) wSzX += 4-(wSzX%4)`, DXC_ddraw.cpp:316, verified).
3. `GetDC` â†’ `mydib.PaintImage(hDC)` â†’ `ReleaseDC` â€” GDI converts the palette image.
4. **`m_wColorKey = *wp;` â€” the colorkey is the first pixel (0,0) of the converted sheet**
   (Sprite.cpp:79-80, verified). Keys vary per sheet (black, teal, green, orange, â€¦) and are
   *post-quantization* 16-bit values.

`_iOpenSprite` (Sprite.cpp:2266-2282) then `iSetColorKey(m_lpSurface, m_wColorKey)` sets
`DDCKEY_SRCBLT` low==high (DXC_ddraw.cpp:335-342). The WORD-overload `_dwColorMatch`
(DXC_ddraw.cpp:378-397, verified) **writes the key as a 32-bit DWORD at the surface origin**
(`*dwp = (DWORD)wColorKey;`, line 390): pixel (0,0) gets the key (no-op), pixel (1,0) gets 0x0000
(never restored â€” Â§11 quirk 2). Then caches `m_pSurfaceAddr`/`m_sPitch` (lock-once pattern),
`m_bIsSurfaceEmpty = false`, applies `_SetAlphaDegree()` (Â§6). The DirectDraw colorkey only affects
`BltFast(â€¦, DDBLTFAST_SRCCOLORKEY)` (the `PutSpriteFast` family); all per-pixel routines test
`pSrc[ix] != m_wColorKey` themselves.

### 8.4 lifecycle / cache / eviction

- `CSprite` ctor (Sprite.cpp:22-47): metadata only â€” frame table read, **no pixels**.
  `m_bAlphaEffect` decides if night tint applies; `m_cAlphaDegree = 1` (day). `memcpy` of pak name
  into a 16-byte buffer with no bounds check (Â§11 quirk 19).
- Three arrays (Game.h:835-837): `m_pSprite[DEF_MAXSPRITES=25000]`, `m_pTileSpr[DEF_MAXTILES=1000]`,
  `m_pEffectSpr[DEF_MAXEFFECTSPR=300]` (Game.h:78-80), filled by `Make*Spr(FileName, sStart, sCount,
  bAlphaEffect)` (Game.cpp:3345-3388; each seeks to offset 20, reads the count, builds `min(sCount,
  total)` CSprites). ID layout in `SpriteID.h` (cursor 0; mobs from `DEF_SPRID_MOB = 17000`,
  verified). Every `Put*` stamps `m_dwRefTime = dwTime`.
- `ReleaseUnusedSprites` (Game.cpp:14379-14408, verified), from `OnTimer` every 8 s, calls
  `_iCloseSprite()` on any sprite loaded, not `m_bOnCriticalSection`, unused > **60,000 ms** (sounds
  use 30,000 ms).
- `_iCloseSprite` (Sprite.cpp:2284-2293): releases the surface, `m_bIsSurfaceEmpty = true`,
  `m_cAlphaDegree = 1`. Refuses to run if the surface is lost.
- `iRestore` (Sprite.cpp:623-641): on surface-lost, `Restore()` + repaint. Does **not** re-run
  `_SetAlphaDegree` (Â§11 quirk 9).
- `m_bOnCriticalSection`: cooperative flag (not a real lock) set true at blitter top / false at end,
  to keep the timer evictor from freeing a surface mid-blit. Leaks `true` on early returns (Â§11
  quirk 5).

**Modern mapping**: pakâ†’PNG conversion is offline (decisions.md): keyed sheets get keyâ†’Î±0 baked,
frames/pivots stay 1:1 in the manifest. At runtime each sheet is one `SDL_Texture` (or atlas page);
lazy load + LRU eviction is optional (a few hundred MB of textures is nothing today). The colorkey
rule lives on only in the asset compiler.

---

## PART B â€” REPLACE-WITH-MODERN (rebuilt on SDL3; logic above is what survives)

The display/surface plumbing below is **not** preserved. The remake replaces it wholesale with one
SDL3 window + renderer. Documented so the rebuild knows what behaviors it is standing in for.

### 9.1 display init and surface topology â€” `bInit` (DXC_ddraw.cpp:57-176, verified)

`DXC_ddraw` owns (DXC_ddraw.h:22-83): `m_lpDD4` (IDirectDraw7), `m_lpFrontB4` (primary),
`m_lpBackB4flip` (flip-chain back buffer, fullscreen), `m_lpBackB4` (**the real render target**: an
800Ã—600 16-bpp offscreen surface in *system memory*), `m_lpPDBGS` (832Ã—632 tile cache),
`m_pBackB4Addr`/`m_sBackB4Pitch` (cached pixel pointer + pitch-in-WORDs), `m_rcClipArea`/
`m_rcFlipping`, `m_cPixelFormat`, the blend tables, `m_hFontInUse`/`m_hDC` (Tahoma 16px). `res_x/y`
= 800/600 hardcoded (DXC_ddraw.cpp:63-66).

Init sequence: `res 800Ã—600`, clip `(0,0,800,600)`; **`DirectDrawCreateEx((GUID*)
DDCREATE_EMULATIONONLY, â€¦)`** (line 70) â€” DirectDraw is created in **emulation-only (HEL) mode**, so
all blits are software (zero hardware accel; this is what makes the lock-once pattern survivable,
Â§11 quirk 1). Fullscreen (default): `SetCooperativeLevel(EXCLUSIVE|FULLSCREEN)`,
`ChangeBPP(CHANGE32BPP)` (sets desktop to 32 bpp), `SetDisplayMode(800,600,16,0,0)` (game mode =
**800Ã—600Ã—16**), primary with a 1-deep flip chain. Windowed (debug only; `DEF_WINDOWED_MODE` is
commented out *and* `#undef`'d outside `_DEBUG`, GlobalDef.h:43-50 â€” never active in this build):
`ChangeBPP(CHANGE16BPP)` forces the whole desktop to 16 bpp. Then: `m_lpBackB4 =
pCreateOffScreenSurface(800,600)`, `m_lpPDBGS = pCreateOffScreenSurface(832,632)`
(`DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY`, width rounded up to Ã—4). **Lock-once pattern**:
`m_lpBackB4` is locked, the pixel pointer + pitch cached, then immediately unlocked
(DXC_ddraw.cpp:128-132); every per-pixel blitter writes through this stale pointer without holding a
lock (Â§11 quirk 4). Then `_TestPixelFormat`, the table build (Â§1), and the Tahoma font.

`ChangeDisplayMode` (DXC_ddraw.cpp:220-308) re-runs the sequence on `WM_ACTIVATEAPP`
(Wmain.cpp:115) after alt-tab, alongside `m_bIsRedrawPDBGS = true` (and leaks `m_lpPDBGS`, Â§11
quirk 16). **Modern**: one SDL3 640Ã—480 window (decisions.md strips the 800Ã—600 frame),
`SDL_CreateRenderer`, all surfaces â‡’ `SDL_Texture`; the lock-once pointer pattern disappears.
`SDL_SetRenderLogicalPresentation` later for scaling.

### 9.2 present â€” `iFlip` (DXC_ddraw.cpp:178-218, verified)

Shipping config (fullscreen, no IME): `m_lpBackB4flip->BltFast(0,0, m_lpBackB4, &m_rcFlipping,
DDBLTFAST_NOCOLORKEY)` then `m_lpFrontB4->Flip(m_lpBackB4flip, DDFLIP_WAIT)` (lines 194-195).
`DDFLIP_WAIT` blocks until the flip can queue â€” present is the frame's blocking point (matches the
remake's main-loop decision). On `DDERR_SURFACELOST`: `Restore()` both surfaces, re-cache
`m_pBackB4Addr`, return the error; callers do
`if (m_DDraw.iFlip() == DDERR_SURFACELOST) RestoreSprites();` (Game.cpp:3342 + ~20 sites).
`RestoreSprites` (Game.cpp:1035-1039) calls `iRestore()` on the **`m_pSprite[]` array only** (not
tiles or effects). `ClearBackB4` (DXC_ddraw.cpp:499-506) `memset`s `lPitch*600` bytes to black
(Game.cpp:30461). **Modern**: `SDL_RenderPresent`; surface loss does not exist; `RestoreSprites`
maps to nothing.

### 9.3 GDI text (variable-pitch Tahoma 16px, no AA) â€” replace-with-modern

`_GetBackBufferDC` (DXC_ddraw.cpp:581-587) gets a GDI DC on the *back buffer surface* (implicitly
locks it), selects `m_hFontInUse`, `SetBkMode(TRANSPARENT)`. `TextOut`/`DrawText`
(`DT_CENTER|DT_NOCLIP|DT_WORDBREAK|DT_NOPREFIX`). Game wrappers (Game.cpp:7981-8046):
- `PutString(x,y,str,color,bHide,cBGtype,bIsPreDC)`: `cBGtype` 0 = single offset shadow at (x+1,y)
  in the text color; 1 = three shadow passes at (x,y+1),(x+1,y+1),(x+1,y) in RGB(5,5,5); main at
  (x,y). `bHide` â‡’ all chars become `'*'`. `bIsPreDC` batches many strings under one DC.
- `PutString2`: 3 black shadow passes + colored main. `PutAlignedString`: centered `DrawText` in
  `(iX1,iY,iX2,iY+15)`.

**Sprite fonts** (Game.cpp:7853-7979) â€” core-logic where they render gameplay text/damage:
`PutString_SprFont` (FONT1, chars 33..122 â‡’ frame `c-33`, advance from `__cSpace[]` default 5px;
tinted shadow `PutSpriteRGB(x+1,y, â€¦,sR+11,sG+7,sB+6)` then main); `PutString_SprFont2` (double drop
shadow); `PutString_SprFont3(â€¦,bTrans,iType)` (chars 32..126, frame `c-32+95*iType` on SPRFONTS2 /
FONT2, advance = the frame's own `szx`); `PutString_SprNum` (digits, frames `c-'0'+6` of
`interface2` #0, fully additive via `PutTransSprite`, advance `__cSpace2[]={6,4,6,â€¦}`).
**Modern**: bitmap-font atlas or SDL_ttf with the same metrics; shadow passes are extra draws.

### 9.4 DXC_ddraw helper draws â€” replace-with-modern (math is core where used in fades/HUD)

- `DrawShadowBox(sX,sY,dX,dY,iType)` (DXC_ddraw.cpp:508-559, verified): inclusive-corner back-buffer
  fills, **no bounds checking** (Â§11 quirk 13). type 0 = `(dst & 0xF7DE) >> 1` (565) / `0x7BDE`
  (555) â€” exact 50% darken; type 1 = fill `0x38E7`(565)/`0x1CE7`(555) = (7,7,7); type 2 = fill
  `0x1863`(565)/`0xC63`(555) = (3,3,3). Sites: fade-in dim (30879-30880,23395,25627-25630), top
  banner `(0,0,799,30)` (18540), chat-input row `(0,531,799,549)` (30734). **Modern**: type 0 =
  black Î±=128 BLEND rect; types 1/2 = opaque `SDL_RenderFillRect` RGB(56,56,56)/(24,24,24).
- `PutPixel(sX,sY,wR,wG,wB)` (DXC_ddraw.cpp:561-579, verified): bounds-checked (`>799/>599`),
  565 `((R>>3)<<11)|((G>>2)<<5)|(B>>3)`, 555 `((R>>3)<<10)|((G>>3)<<5)|(B>>3)`. Sites: observer
  cursor cross, guide-map border, item shadow boxes.
- `CGame::DrawLine`/`DrawLine2` (Game.cpp:21337-21411/21414-21480, verified): Bresenham through
  `m_pBackB4Addr`, per-pixel bounds `<799/<599`. `DrawLine` blends each pixel via the **Trans100**
  tables (saturating additive); `DrawLine2` via **Trans50**. **Modern**: `SDL_RenderLine` + ADD blend.
- `ColorTransferRGB(COLORREF,&iR,&iG,&iB)` (DXC_ddraw.cpp:637-666): COLORREF â†’ native channels (565
  G is 6-bit). Twin `CMisc::ColorTransfer` (Misc.cpp:180-213).
- `Screenshot(FileName, lpDDS)` (DXC_ddraw.cpp:670-817): GDI BitBlt â†’ .bmp. **Modern**:
  `SDL_RenderReadPixels` + PNG.

---

## PART C â€” FORK ADDITIONS (cut candidates) and dead code

### 11. quirks, bugs, and fork features

Tagged per decisions.md. **CL** = core-logic (preserve bug-for-bug or ledger), **FA** = fork
addition (cut candidate), **RM** = replace-with-modern artifact (irrelevant once rebuilt).

1. **[RM] Software-only DirectDraw** â€” `DDCREATE_EMULATIONONLY` (DXC_ddraw.cpp:70). Deliberate opt-out
   of hardware accel; excuses the lock-once pointer caching. Gone in SDL3.
2. **[RM] Colorkey setter clobbers pixel (1,0)** â€” `_dwColorMatch(WORD)` writes the key as a 32-bit
   DWORD at the surface origin (DXC_ddraw.cpp:390); pixel (1,0) becomes 0x0000 and is never restored.
   Invisible only because sheet borders are key-colored; an asset-pipeline byte-diff against original
   surfaces will see it.
3. **[RM] Pixel format 3 (BGR565) detected but unsupported** â€” `_TestPixelFormat` assigns 3
   (DXC_ddraw.cpp:425-428) yet every blitter switches only on 1/2. Such displays render no sprites.
4. **[RM] Writes through stale surface pointers** â€” cached at Lock, used after Unlock forever
   (DXC_ddraw.cpp:129-132, Sprite.cpp:2275-2278). UB per the DirectDraw contract; works only for
   sysmem+emulated surfaces.
5. **[CLâ†’watch] `m_bOnCriticalSection` leaks `true` on early return** â€” set at the top of each Put*
   but clip rejections / `_iOpenSprite` failures return without clearing it (e.g. Sprite.cpp:112-115,
   150). A sprite whose last draw attempt was clipped out is permanently exempt from eviction until a
   later successful draw clears the flag. (Memory-behavior quirk; irrelevant if the remake drops LRU.)
6. **[CL] `PutRevTransSprite` out-of-bounds table reads** â€” column index `S + alphaDepth` (and
   `S + 2*alphaDepth` for G under 565, Sprite.cpp:3117-3119) against `m_lFade*[64][64]`; with
   `alphaDepth` up to `cTempFrame/3` a 6-bit G of 63 indexes past 63 â†’ adjacent table memory.
   Benign-garbage but real OOB â€” the remake's exact-port must clamp or reproduce.
7. **[CL] 565/555 inconsistency in `PutRevTransSprite`** â€” depth added twice to G under 565, once
   under 555 (Sprite.cpp:3118 vs 3138). Same effect renders differently per pixel format. (Moot once
   the remake is single-format, but ledger the *intended* strength = the 565 path.)
8. **[RM] Dead `alphaDepth` parameters** â€” `PutTransSprite(â€¦, =30)` / `_NoColorKey(â€¦, =0)` never use
   the parameter (Sprite.h:57,59; Sprite.cpp:812,938).
9. **[CL] `iRestore` ignores the night tint** â€” after surface loss it repaints day pixels but leaves
   `m_cAlphaDegree` unchanged (Sprite.cpp:623-641); a night sprite renders as daytime until the
   global degree next changes. Irrelevant once textures aren't mutated, but note the behavior.
10. **[CL] `_SetAlphaDegree` colorkey-dodge can overflow blue** â€” when the tinted pixel equals the
    key it writes `iB+1` without re-clamping (Sprite.cpp:2795,2821); if `iB == 31` the +1 carries into
    green. Microscopic; the remake's separate-alpha approach removes the need entirely.
11. **[FA] Unconditional debug grid in `DrawBackground`** â€” after blitting the tile cache it
    additively draws (5,5,5) grid lines every 32 px across the whole view (Game.cpp:14593-14600,
    verified). A tile-grid debug overlay left enabled in this community build. **Cut candidate** â€”
    decide keep/strip in the quirks ledger (needs a real-hardware screenshot to confirm visibility).
12. **[FA] FPS counter is fudged** â€” drawn frames add 256 to the counter, FPS = `count >> 7` (â‰ˆ2Ã—
    reality), and `if (m_sFPS < 10) m_sFPS += 6` (Game.cpp:30891-30898, verified). Cosmetic debug;
    drop it.
13. **[RM] `DrawShadowBox` has no bounds checking** â€” raw pointer fills trusting caller coords
    (DXC_ddraw.cpp:508-559); all call sites use constants â‰¤ (799,599) so it holds.
14. **[CL] Shadow routines clip inconsistently** â€” `PutShadowSprite` ignores `m_rcClipArea`, hardcodes
    x<799/y<547 (Sprite.cpp:682); `PutShadowSpriteClip` pre-clips the *unskewed* rect and guards only
    the left edge during the skew (Sprite.cpp:787). Two projection models (top-lean vs bottom-anchored
    walk-up) coexist â€” the remake must reproduce each where it is used.
15. **[CL] `_bCheckCollison` off-by-6 clip margin** â€” `szx = szx - ((dX+szx) - (short)â€¦right-3)`
    (Sprite.cpp:2879, also 2898) computes `(dX+szx) - right - 3` where `(dX+szx) - (right-3)` was
    intended. Masked by the Â±3 mouse-margin rejects above it; harmless in practice.
16. **[RM] `ChangeDisplayMode` leaks PDBGS + back-buffer chain** â€” releases `m_lpBackB4flip/
    m_lpBackB4/m_lpFrontB4` but never `m_lpPDBGS` (DXC_ddraw.cpp:227-301), on every alt-tab
    reactivation (Wmain.cpp:115); the destructor also never releases it.
17. **[RM] Desktop bpp churn** â€” fullscreen sets the desktop to 32 bpp then DD mode to 16
    (DXC_ddraw.cpp:78-79); windowed debug permanently switches the desktop to 16 bpp.
18. **[RM] `if (this == 0) return;` null-this guards** in every CSprite method (Sprite.cpp:92) â€”
    relied-upon UB; callers invoke methods on possibly-null sprite slots. The remake replaces null
    slots with explicit absence checks.
19. **[RM] Unbounded `strcpy`/`memcpy` of pak names** into `m_cPakFileName[16]` (Sprite.cpp:45) and
    28-byte path buffers (Mydib.cpp:14-15, Game.cpp:3348-3349); safe only because shipped names are
    short.
20. **[CLâ†’watch] Per-pixel-family zero-size guard happens too late** â€” `(szx==0||szy==0)` is tested
    after the surface is opened and `m_rcBound` set (Sprite.cpp:897); the Fast family instead rejects
    `szx <= 0` in the clipper. Harmless but the `<0` vs `<=0` asymmetry is easy to port wrong (Â§4.1).
21. **[RM] `iFlip` discards the BltFast error** â€” the fullscreen `BltFast` result is overwritten by
    `Flip`'s (DXC_ddraw.cpp:194-195); a lost surface during the copy is only caught if the flip also
    fails.
22. **[RM] Duplicate table sets** â€” identical values in `m_lTrans*` members and `G_lTrans*` globals
    (DXC_ddraw.cpp:137-168); Sprite.cpp uses globals while `PutTransSpriteRGB`'s blue channel mixes in
    the member `m_lTransRB100` (Sprite.cpp:2524) â€” same numbers, two sources.
23. **[CL] Tint floor of 1** â€” `G_iAddTable31/63` clamp at minimum 1, not 0 (Wmain.cpp:312-317), so
    `PutSpriteRGB` can never output a fully black channel; combined with night tinting this slightly
    lifts shadows. **Must be replicated for bit-fidelity (or ledgered).**

### Other fork additions found

- **[FA] `DrawItemShadowBox`** (DXC_ddraw.cpp:828-914): Snoopy addition â€” clamps coords to 0..799/
  0..599, draws a 2-px gold border (`PutPixel(â€¦,152,123,54)`), then a `DrawShadowBox` body. Used for
  item-slot highlights. Cut candidate (purely cosmetic UI dressing).
- **[FA] "Snow on the lower bar"** (Game.cpp:21197-21202, 21277-21284): snow flakes that fall past
  `dY >= 460` are pinned onto the HUD bar at `dY = 426`, accumulating. Snoopy-era visual extra;
  decisions.md already flags it (HUD-geometry section). Cut candidate.
- **[FA] Unconditional (5,5,5) tile grid** â€” see quirk 11.

These three are the rendering-side **cut candidates**. Item color-dye / equipment-layering tinting
(Â§3.5â€“3.6), night/weather, and shadows are **core-logic** (standard Helbreath visuals, not fork
extras) and survive.

---

## verification log

**Method**: every byte-layout table and formula re-checked field-by-field against source; pak byte
layout verified against real `.pak` bytes (PowerShell hexdump). 30+ factual claims checked.

### byte-layout / wire-format checks (all against source + real pak bytes)
- **pak header / directory** (Â§8.1): VERIFIED and EXTENDED. The 20-byte header is ASCII
  `"<Pak file header>   "`. Count is at offset 20 (Game.cpp:3352-3353). Directory at offset 24, 8
  bytes/entry: first int32 = record offset (Sprite.cpp:36-37). **NEW: the second int32 is the record
  LENGTH** â€” confirmed `offset+length == next offset` on Gate, interface, effect4, maptiles1 paks,
  and the last entry's `offset+length == file size`. The doc previously listed this as "presumed
  length; unverified".
- **sprite record** (Â§8.1): VERIFIED. `m_iTotalFrame` at S+100; 12-byte stBrush frame table at
  S+104; `m_dwBitmapFileStartLoc = S+108+12N` (Sprite.cpp:39-43). **NEW: the 100-byte sprite header
  is ASCII `"<Sprite File Header>"`** then uninitialized bytes (not "Sprite Confirm"); **the 4-byte
  gap at S+104+12N is zero-filled padding**; the BMP at S+108+12N starts with `42 4D` ("BM").
- **`stBrush` 6Ã—short layout** (Â§3): VERIFIED (Sprite.h; pivots added to caller x/y, Sprite.cpp:105-106).
- **`_TestPixelFormat` masks** (Â§5): VERIFIED â€” 0xF800â†’1, 0x7C00â†’2, 0x001Fâ†’3 (DXC_ddraw.cpp:417-428).
- **`pCreateOffScreenSurface` Ã—4 width rounding** (Â§8.3): VERIFIED (DXC_ddraw.cpp:316).

### formula / constant checks
- **`_CalcMaxValue` / `_CalcMinValue`** (Â§1.1): VERIFIED line-by-line (DXC_ddraw.cpp:432-497) â€”
  method 1 floors S then saturating-adds; method 2 = `(iS+iD)/2`; min = `max(iD-iS, 0)`; G/565 clamp
  63 else 31.
- **`G_iAddTable31/63` + `G_iAddTransTable31/63`** (Â§1.2): VERIFIED (Wmain.cpp:311-324) â€” floor-at-1,
  AddTrans floors at the destination value. Build order (bInit before tables) VERIFIED (Wmain.cpp:304).
- **`PutTransSprite` 565/555 loops** (Â§3.2): VERIFIED (Sprite.cpp:906/923); `alphaDepth` unused.
- **`PutFadeSprite` masks 0xE79C / 0x739C >>2** (Â§3.4): VERIFIED (Sprite.cpp:2129/2141).
- **`PutSpriteRGB` AddTable formula** (Â§3.5): VERIFIED (Sprite.cpp:2392/2409) â€” opaque, dest ignored.
- **`PutTransSpriteRGB` AddTrans nesting** (Â§3.6): VERIFIED (Sprite.cpp:2524/2541) â€” blue uses the
  member `m_lTransRB100`.
- **`PutShadowSprite` skew `(iy-szy)/3` / squash `(iy+szy+szy)/3`, 799/547 clip** (Â§3.8): VERIFIED
  (Sprite.cpp:678-702). **`PutShadowSpriteClip` bottom-up walk, left-edge guard** VERIFIED
  (Sprite.cpp:779-804).
- **`_SetAlphaDegree` night deltas (-3,-3,+2), clamps, colorkey-dodge `iB+1`** (Â§6): VERIFIED
  (Sprite.cpp:2758-2826).
- **`DrawShadowBox` types (0x F7DE>>1 / fills 0x38E7 / 0x1863)** (Â§9.4): VERIFIED (DXC_ddraw.cpp:515-558).
- **`PutPixel` packing** (Â§9.4): VERIFIED (DXC_ddraw.cpp:565-578).
- **`DrawLine` uses Trans100, `DrawLine2` uses Trans50** (Â§9.4): VERIFIED â€” DrawLine
  `m_lTransRB100`/`m_lTransG100` (Game.cpp:21370-21408); DrawLine2 `m_lTransRB50`/`m_lTransG50`
  (Game.cpp:21449-21451).
- **`PutSpriteRGB` call count = 344** (Â§3.5, Â§9 summary): VERIFIED by grep (`->PutSpriteRGB(`
  occurs exactly 344Ã— in Game.cpp), confirming the call-count table's methodology.
- **`DrawLine` debug grid `(5,5,5)` every 32px** (quirk 11): VERIFIED (Game.cpp:14593-14600).
- **FPS counter `+256`, `>>7`, `+6` if `<10`** (quirk 12): VERIFIED (Game.cpp:30891-30898).
- **`ReleaseUnusedSprites` 60000ms / sounds 30000ms** (Â§8.4): VERIFIED (Game.cpp:14379-14408).
- **`CalcViewPoint` ramp Â±1, clamp Â±2 within 40px, snap on overshoot** (Â§2.2): VERIFIED
  (Game.cpp:964-990).
- **View centering `(m_sPlayerX-13)*32`, `(m_sPlayerY-9)*32`** (Â§2.1): VERIFIED (Game.cpp:31033-31034).
- **SCREENX 80 / SCREENY 60** (Â§2.1): VERIFIED (GlobalDef.h:28-29).
- **`DEF_MAXWHETHEROBJECTS = 600`, particle counts 120/300/600, 30ms tick, rain `40-step`,
  snow `(80-step)/10`** (Â§7): VERIFIED (Game.cpp:21149-21299; Game.h:97).
- **`iFlip` BltFast+Flip(DDFLIP_WAIT), DDERR_SURFACELOST path** (Â§9.2): VERIFIED (DXC_ddraw.cpp:185-217).
- **`DDCREATE_EMULATIONONLY`, lock-once, Ã—4 rounding, leaks in ChangeDisplayMode** (Â§9.1, quirk 16):
  VERIFIED (DXC_ddraw.cpp:70,128-132,227-301).
- **`DEF_WINDOWED_MODE` commented + #undef outside `_DEBUG`** (Â§9.1): VERIFIED (GlobalDef.h:43-50).

### corrections made vs the original doc
- **Â§9.2 `RestoreSprites`**: the original doc said it "calls `iRestore()` on all 25,000 sprite
  slots", implying all three sprite arrays. CORRECTED â€” it iterates **`m_pSprite[]` only**
  (Game.cpp:1035-1039); tiles and effects are not restored here.
- **Â§7 weather variable name**: the original doc once referenced `m_cWhetherStatus`; the switch
  variable is **`m_cWhetherEffectType`** (set by `SetWhetherStatus`, Game.cpp:21301,21306).
  Clarified.
- **Â§8.1 pak/sprite header strings and directory length DWORD**: the original listed these as
  opaque/unverified; now resolved (see byte-layout checks above).

### what remains unverified (could not check from source alone)
- The exact GDI `SetDIBitsToDevice` paletteâ†’565/555 rounding (the colorkey is derived
  post-conversion) â€” needs a real surface dump; affects the asset pipeline's RGB888â†’565 collision
  check.
- Whether the 832Ã—632 PDBGS clip can crop the rightmost/bottom tile row at extreme scroll â€” not
  exhaustively traced.
- Real-hardware visual confirmation of the (5,5,5) grid (quirk 11) and snow-on-HUD-bar â€” needs a
  prebuilt-client screenshot.

---

## open questions

- **`DrawEffects` per-effect table** (Game.cpp:6671-7518): sampled + grep-covered (mostly 70%/100%
  additive, 6 subtractive sites), not exhaustively tabulated. The full effect-type â†’ (pak, Put*
  routine, offset, sound) table belongs in a dedicated **effects-system doc** (flagged in
  readme.md "missing coverage"; needed by the asset pipeline's blend-class ground truth).
- GDI paletteâ†’16bpp rounding (above) â€” still needs a surface-dump verification before the
  RGB888â†’565 key-collision check in the asset pipeline can be trusted bit-exact.
- Whether any shipped display ever hit pixel format 3 (BGR565) or the `DEF_USING_WIN_IME` flip path â€”
  both are effectively dead configurations; the remake is single-format so this is academic.
- Whether the 832Ã—632 PDBGS fill (loops to `599+48`/`799+48`, tiles at `-16+sMod`,
  Game.cpp:14575-14584) can clip the rightmost/bottom tile row at extreme scroll â€” not exhaustively
  verified (the per-tile encoding and the visible 25Ã—19 culling region make a clip unlikely but
  unproven).
- Real-hardware screenshot comparison (against the prebuilt client) for the (5,5,5) additive grid and
  the snow-on-HUD-bar behavior â€” needed to decide preserve vs strip in the quirks ledger.
- The character-animation `DrawObject_On*` state machines (Game.cpp:8384-13438) â€” equipment layering
  order, dye application per body part, per-action frame sequencing â€” are touched here only via the
  `PutSpriteRGB`/`PutSpriteFast` call sites; they need their own **character-animation doc**
  (readme.md "missing coverage").
