# client-ui â€” dialog framework, HUD, chat, and drag-drop UI of the original client

Analysis of the in-game UI layer of `reference/original/Client/Game.cpp` (Snoopy/Diuuude 3.51-lineage client,
~44k lines). Everything here is in **800Ã—600 screen space** unless stated otherwise; the 640Ã—480
game view is centered at offset `SCREENX 80` / `SCREENY 60` (reference/original/Client/GlobalDef.h:28-29).
Where a coordinate has the offset baked in I list the raw expression so the remake can normalize.

Companion docs: `reference/analysis/rendering.md` (blits, blends), `design/decisions.md` (porting rules).

---

## 1. coordinate spaces and the y=547 HUD boundary

Three distinct UI coordinate facts the remake must internalize:

| fact | value | source |
|---|---|---|
| display mode | 800Ã—600Ã—16 | reference/original/Client/DXC_ddraw.cpp (mode set) |
| game view | 640Ã—480 at origin (80,60), i.e. x 80..720, y 60..540 | GlobalDef.h:28-29, baked into literals everywhere |
| HUD strip (icon panel, dialog 30) | y = 548..600, full width 0..799 | reference/original/Client/Game.cpp:420-423 |
| shadow clip ceiling | sprite shadows clipped to `x<799 && y<547` | reference/original/Client/Sprite.cpp:682, :700 |
| guide-map snap floor | minimap may not go below `547 - 128` | reference/original/Client/Game.cpp:31368, :28527, :16491 |
| chat-input shadow box | rect (0,531)-(799,549) | reference/original/Client/Game.cpp:30734 |

So in this 800Ã—600 build the bottom HUD lives **entirely inside the bottom letterbox band**
(540..600), below the game view. Shadows are allowed to spill 7 px past the view bottom (540â†’547)
before being clipped â€” the "7px grace" noted in decisions.md. Several leftovers in the code still
use the *vanilla 640Ã—480* HUD position (`yâ‰ˆ434..487`), which produces the bugs catalogued in
Â§12 (dialog 29 rect, `bItemDrop_IconPannel` hitboxes).

**Modern mapping:** the new client is a true 640Ã—480 window. The HUD cannot live in a letterbox
band; it must overlay the playfield (as the vanilla 1999 640Ã—480 client did, anchored at
yâ‰ˆ434). All coordinates in this doc that contain `+SCREENX` / `+SCREENY` (or the literal pairs
`resx=80`, `resy=120`, `resi=120`, `addx=10`) must be stripped/re-anchored; a single
`HudAnchor{x,y}` constant should replace the scattered literals. Quirks ledger entry required for
the HUD overlap change and the shadow-clip rule (clip at new HUD top edge).

Note `resy`/`resi` = 120 = `2*SCREENY` â€” the Snoopy mod shifted the HUD down by a *double* Y
offset to push it into the bottom band, while X uses `resx(80)+addx(10)` = 90 (not 80). These are
mod-era fudge constants, not clean view offsets.

---

## 2. the dialog data model

### 2.1 `m_stDialogBoxInfo[61]` (reference/original/Client/Game.h:730-752)

```c
struct {
    int   sV1..sV14;          // general-purpose state (item ids, npc ids, counters) - was short in v1.4
    DWORD dwV1, dwV2, dwT1;   // timers (e.g. upgrade animation start)
    bool  bFlag;
    short sX, sY;             // top-left, 800x600 screen space (drag updates these)
    short sSizeX, sSizeY;     // hit-test extent (NOT always the drawn size)
    short sView;              // scroll offset / sub-view index
    char  cStr[32], cStr2[32], cStr3[32], cStr4[32]; // names typed/selected
    char  cMode;              // dialog-local mode/state machine
    bool  bIsScrollSelected;  // scrollbar thumb grabbed
} m_stDialogBoxInfo[61];      // Snoopy comment: was 41 (vanilla), then 60 (Alastor), now 61
char m_cDialogBoxOrder[61];   // z-order, slot value = dialog id, 0 = empty
int  m_bIsDialogEnabled[61];  // open/closed (was bool)
```

Exchange has a side-array `m_stDialogBoxExchangeInfo[8]` (Game.h:756-760): per trade-slot
`sV1..sV7, sItemID, dwV1, cStr1[32], cStr2[32]`.

### 2.2 initial geometry table (constructor, reference/original/Client/Game.cpp:242-543)

"init x,y" is the raw source expression; "view x,y" = value minus (80,60) for the remake's
640Ã—480 space. Sizes are hit-test sizes. SCREENX=80, SCREENY=60.

| id | name (constructor comment) | init x,y (raw) | 800Ã—600 x,y | view x,y | size wÃ—h | line |
|---|---|---|---|---|---|---|
| 1 | Character info (F5) | 30+SX, 30+SY | 110,90 | 30,30 | 270Ã—376 | 245 |
| 2 | Inventory (F6) | 380+SX, 210+SY | 460,270 | 380,210 | 225Ã—185 | 251 |
| 3 | Magic circle (F7) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—328 | 257 |
| 4 | Item-drop confirm | 0+SX, 0+SY | 80,60 | 0,0 | 270Ã—105 | 263 |
| 5 | under-15 age warning | 0+SX, 0+SY | 80,60 | 0,0 | 310Ã—170 | 269 |
| 6 | "battle area" warning | 0+SX, 0+SY | 80,60 | 0,0 | 310Ã—170 | 275 |
| 7 | Guild menu | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 281 |
| 8 | Guild operation | 337+SX, 57+SY | 417,117 | 337,57 | 295Ã—346 | 287 |
| 9 | Guide map (minimap) | 799-128, 0 | 671,0 | â€” (screen-anchored) | 128Ã—128 | 293 |
| 10 | Chat history (F9) | 135+SX, 273+SY+SY | 215,393 | 135,333 | 364Ã—162 | 299 |
| 11 | Shop sale menu | 70+SX, 50+SY | 150,110 | 70,50 | 258Ã—339 | 305 |
| 12 | Level-up settings | 0+SX, 0+SY (re-anchored to dlg1+20,+20 on enable, 16873) | 80,60 | 0,0 | 258Ã—339 | 311 |
| 13 | City hall menu | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 317 |
| 14 | Bank | 60+SX, 50+SY (sV1=13) | 140,110 | 60,50 | 258Ã—339 | 323 |
| 15 | Skill menu (F8) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 330 |
| 16 | Magic shop | 30+SX, 30+SY | 110,90 | 30,30 | 304Ã—328 | 336 |
| 17 | Drop-amount query | 0+SX, 0+SY (re-anchored to msX-140,msY-70 on use) | 80,60 | 0,0 | 215Ã—87 | 342 |
| 18 | Text dialog (scrolling pages) | 20+SX, 65+SY | 100,125 | 20,65 | 258Ã—339 | 348 |
| 19 | System menu (F12) | 337+SX, 107+SY | 417,167 | 337,107 | 258Ã—268 | 354 |
| 20 | NPC action query | 237+SX, 57+SY (re-anchored to msX-117,msY-50, clamp 799-235 / 599-100) | 317,117 | 237,57 | 252Ã—87 | 360 |
| 21 | NPC talk | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 366 |
| 22 | Map (full map) | 336+SX, 88+SY (resized 290Ã—290 on enable, 16972) | 416,148 | 336,88 | 270Ã—346 | 372 |
| 23 | Sell-or-repair item | 337+SX, 57+SY (snaps to dlg11 pos when cType==2, 16983) | 417,117 | 337,57 | 258Ã—339 | 378 |
| 24 | Fishing | 193+SX, 241+SY | 273,301 | 193,241 | 263Ã—100 | 384 |
| 25 | Noticement / shutdown msg | 162+SX, 40+SY | 242,100 | 162,40 | 315Ã—171 | 390 |
| 26 | Manufacture / skill dialog | 100+SX, 60+SY (resized per mode: 195Ã—215 modes 1/2/7/8 (17024); 270Ã—381 modes 3/6 (17049)) | 180,120 | 100,60 | 258Ã—339 | 396 |
| 27 | Exchange (multitrade) | 100+SX, 30+SY | 180,90 | 100,30 | 520Ã—357 | 402 |
| 28 | Quest | 0+SX, 0+SY (re-anchored to dlg1+20,+20 on enable, 17124) | 80,60 | 0,0 | 258Ã—339 | 408 |
| 29 | **Gauge panel (HUD)** | 0, 434 | 0,434 | â€” stale vanilla coords, see Â§12 | 157Ã—53 | 414 |
| 30 | **Icon panel (HUD)** | 0, 548 | 0,548 | â€” re-anchor | 799Ã—52 | 420 |
| 31 | Sell list | 170+SX, 70+SY | 250,130 | 170,70 | 258Ã—339 | 426 |
| 32 | Party | 0+SX, 0+SY (re-anchored to dlg1+20,+20 on enable, 17132) | 80,60 | 0,0 | 258Ã—339 | 432 |
| 33 | Crusade job | 360+SX, 65+SY | 440,125 | 360,65 | 258Ã—339 | 438 |
| 34 | Item upgrade | 60+SX, 50+SY | 140,110 | 60,50 | 258Ã—339 | 444 |
| 35 | Help (F1/Ctrl+H) | 358+SX, 65+SY | 438,125 | 358,65 | 258Ã—339 | 450 |
| 36 | Crusade commander | 20+SX, 20+SY | 100,80 | 20,20 | 310Ã—386 | 456 |
| 37 | Crusade constructor | 20+SX, 20+SY | 100,80 | 20,20 | 310Ã—386 | 462 |
| 38 | Crusade soldier | 20+SX, 20+SY | 100,80 | 20,20 | 310Ã—386 | 468 |
| 39 | "Give item ???" (state holder, **never drawn**) | 0+SX, 0+SY | 80,60 | 0,0 | 291Ã—413 | 474 |
| 40 | Slates (3.51) | 100+SX, 60+SY (resized 180Ã—183 on enable, 17225) | 180,120 | 100,60 | 258Ã—339 | 480 |
| 41 | Exchange confirmation | 285+SX, 200+SY | 365,260 | 285,200 | 270Ã—105 | 486 |
| 42 | Majestic stat change | 0+SX, 0+SY (re-anchored to dlg12+10,+10 on enable, 17236) | 80,60 | 0,0 | 258Ã—339 | 492 |
| 44 | Enchant upgrade window | 380, 180 (raw, no SX) | 380,180 | 300,120 | 160Ã—85 | 498 |
| 48 | Mob kill count (F11) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 504 |
| 49 | Upgrade all | 185, 100 (raw) | 185,100 | 105,40 | 350Ã—105 | 510 |
| 50 | Resurrection prompt | 185+SX, 100+SY (but enable resets to raw 185,100 â€” see Â§12) | 265,160 | 185,100 | 270Ã—105 | 516 |
| 51 | CMD hall menu (Gail/Heldenian) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 522 |
| 52 | Repair all (50Cent) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 528 |
| 54 | Enchanting bag | 140, 110 (raw) â€” width later forced to `(short)(265*2.3f)`=609 (43824, 44191) | 140,110 | 60,50 | 258Ã—350 | 534 |
| 58 | Enchanting | 140, 110 (raw) | 140,110 | 60,50 | 258Ã—399 | 540 |
| â€” | 43,45,46,47,53,55,56,57,59,60 | unused slots | | | | |

**Modern mapping:** replace the parallel arrays with a `DialogId` enum + `struct Dialog { Rect
bounds; int z; bool open; variant state; }` registry; positions stored in view space; default
geometry in a data table (JSON via assets), not code.

---

## 3. open/close, z-order, focus

### 3.1 z-order array semantics

- `m_cDialogBoxOrder[i]` holds dialog ids bottomâ†’top; index 58 is the top *regular* slot.
- HUD pinning: constructor sets `m_cDialogBoxOrder[60] = 29; m_cDialogBoxOrder[59] = 30;`
  (Game.cpp:692-693). All other order loops in Enable/Disable run only `0..58`
  (17274-17287, 17433-17442), and the game-init reset clears only `0..57` (4808-4809,
  comment "58 because 2 last ones already defined"). So **gauge panel and icon panel are
  permanently in the order list and never move**.
- `m_bIsDialogEnabled[29/30]` are *false* â€” the draw and click loops test only the order array,
  not the enabled flag, so the HUD always draws and always hit-tests.
- Draw order: `DrawDialogBoxs` iterates `i = 0..60` ascending (16622), so slot 59 (icon panel)
  and 60 (gauge panel) are drawn **last = always on top of every dialog**.
- Hit-test order: all click/focus/drop loops iterate `m_cDialogBoxOrder[60-i]` for `i=0..60`
  (4196-4202, 4355-4361, 4458-4464, 16047-16052, 16274-16280) â€” top-down; gauge panel is
  tested first, then icon panel, then dialogs from top z to bottom.
- `iGetTopDialogBoxIndex()` scans 58..0 (17446-17455) â€” the HUD slots are deliberately excluded
  from "top dialog" queries (keyboard/scroll focus).

### 3.2 `EnableDialogBox(iBoxID, cType, sV1, sV2, pString=0)` (Game.cpp:16811-17288)

Per-dialog init switch; most cases guard with `if (m_bIsDialogEnabled[id] == false)` so that
re-enabling (which is also how *click-to-front* works) does not reset state. Notable cases:

- 17 (amount query): mode=1, `m_cAmountString` preset via `wsprintf("%d", sV1)`, input field
  started at (sX+40, sY+57), max 11 chars (16909-16925). Re-enable while mode==1 restarts input.
- 12/28/32: re-anchored to character dialog position +20,+20; 42 to dlg12 +10,+10.
- 26: modes 1/2 (alchemy/manufacture pick) shrink to 195Ã—215; modes 3/6 (manufacture list)
  grow to 270Ã—381; closes dialogs 17/20/23 (and 27 closes 26 too).
- 33 (crusade job): refuses to open when dead or non-citizen (`m_iHP<=0 || !m_bCitizen`, 17138).
- 16 (magic shop): if magic skill (`m_cSkillMastery[4]`) is 0, opens NPC-talk text 21 with id 480
  instead (17190-17193).
- 20: unguarded statement `m_bIsItemDisabled[m_stDialogBoxInfo[20].sV1] = false;` runs on *every*
  enable, including bring-to-front re-enables (16947).
- 52: unguarded `cMode = cType` â€” every press resets the repair-all dialog to mode 0 (16817-16819).
- Final clamp (17261-17270), skipped for the icon panel:
  `tmpx=720, tmpy=520; if sY>520 â†’ sY=530; if sX>720 â†’ sX=720; if sX+w<10 â†’ sX+=20; if sY+h<10 â†’ sY+=20;`
  then the id is moved to the top z slot (remove + compact + append, 17274-17287).
- An optional `pString` is copied into `cStr` (17272).

### 3.3 `DisableDialogBox(iBoxID)` (Game.cpp:17290-17443)

Cleanup switch: re-enables items staged in the dialog (`m_bIsItemDisabled[...] = false` for
4/5/6/17/20/26/27/31/34/40), ends text input (7/17), frees the for-sale list and resets dialog 39
state (case 11, 17313-17323), refuses to close bank in negative mode (case 14, 17325-17327),
requests `DEF_COMMONTYPE_GETMAGICABILITY` when closing NPC-talk page 500 (case 21, 17340-17343),
resets exchange slots (case 27), Slates full state reset (case 40), majestic stat deltas (case 42).
Then clears the order slot and compacts (17431-17442).

### 3.4 focus & right-click close â€” `_iCheckDlgBoxFocus(msX,msY,cButtonSide)` (Game.cpp:16040-16288)

Left press (`cButtonSide==1`), top-down over order slots:

- Bounds test is **inclusive**: `sX <= msX <= sX+sSizeX` (16051-16052) (click/double-click/drop
  use exclusive `<`/`>` â€” 1 px disagreement at edges).
- On hit: `EnableDialogBox(id,0,0,0)` (bring to front + side effects above), records drag offsets
  `sDistX/sDistY = ms - dialog origin` (16055-16058), then per-dialog:
  - 1: `bDlgBoxPress_Character` may grab an equipped item instead of the dialog (Â§9.3);
  - 2: `bDlgBoxPress_Inventory` may grab an inventory item (Â§9.1);
  - 26: `bDlgBoxPress_SkillDlg` likewise for staged materials;
  - 10/11/14/15/18/19/21/48: scrollbar thumb zones set `bIsScrollSelected=true` and return âˆ’1
    (consume without selecting). Zones: dlg10 (sX+340..360, sY+22..138); dlg11 mode 0
    (sX+240..260, sY+20..330); dlg14/15/48/18/21 (sX+240..260, sY+40..320); dlg19 has two
    slider rows (sX+126..238, sY+122..138 and sY+139..155 â€” sound/music volume);
  - whitelist of ~35 ids sets `cSelectedObjectType=DEF_SELECTEDOBJTYPE_DLGBOX (1)` +
    `sSelectedObjectID=id` â†’ dialog becomes draggable;
  - returns 1 (got a dialog), 0 (none), âˆ’1 (scrollbar).

Right press (`cButtonSide==2`, 16271-16287): 300 ms debounce via `m_dwDialogCloseTime`; closes the
top-most dialog under the cursor **except** ids 5, 6, 8, 12, 24, 27, 33, 34, 23 in mode â‰¥3, and 32
in modes 1/3 (16281-16282). This is the universal "right-click closes a window" rule.

### 3.5 click routing â€” `_bCheckDlgBoxClick` (Game.cpp:4191-4347)

Runs on left-button release when not a double click. Top-down hit test (exclusive bounds), then a
switch dispatches to `DlgBoxClick_*` for ids 1-8, 11-16, 18-21, 23-28, 30-38, 40-42, 44, 49-52, 54,
58. Ids **without** a click handler: 9 (empty case â€” guide map is double-click only), 10, 17, 22,
29, 39 (10/18/48 handle their scroll clicks inside their draw functions using the live `cLB`
parameter instead). Returns true if any dialog consumed the click â€” the world never sees it.

Double click â€” `_bCheckDlgBoxDoubleClick` (4349-4377): only ids 1 (un-equip), 2 (use item),
9 (walk-to on minimap).

### 3.6 mouse state machine (CommandProcessor, Game.cpp:31194-31394)

`m_stMCursor.cPrevStatus` âˆˆ NULL(0)/PRESSED(1)/SELECTED(2)/DRAGGING(3) (Game.h:134-137).

- NULL + LB down: `_iCheckDlgBoxFocus(...,1)`: 1â†’SELECTED; âˆ’1â†’stay; 0â†’PRESSED (world click),
  but first the "Level Up!"/"Restart" HUD text hotspot (msX 725..785, msY 510..525) is handled
  inline (31204-31232).
- NULL + RB down: `_iCheckDlgBoxFocus(...,2)` (right-click close).
- SELECTED + LB up: double click if `<DEF_DOUBLECLICKTIME (300 ms)` (Game.h:142) **and** cursor
  hasn't moved a pixel (`msX==sClickX && msY==sClickY`, 31253-31254), else single click via
  `_bCheckDlgBoxClick`; then if an ITEM is selected â†’ `_bCheckDraggingItemRelease` (31274-31279).
  (Dialogs 12 and 42 bypass the double-click branch entirely â€” "ZeroEoyPnk - Bye delay", 31250.)
- SELECTED + LB held + cursor moved: â†’ DRAGGING; dragging the icon panel is cancelled
  (`sSelectedObjectID==30` resets to NULL, 31291-31295); active inputs in dlg7/17 are parked in
  mode 20 while dragging (31297-31310).
- DRAGGING + LB held: dialog follows `msX - sDistX, msY - sDistY` (31320-31323) â€” unclamped.
- DRAGGING + LB up: dlg7/17 input restored from mode 20 (31333-31348); guide map snaps to a screen
  corner: `sX = msX<400 ? 0 : 799-128`, `sY = msY<273 ? 0 : 547-128` (31350-31371); ITEM selection
  â†’ `_bCheckDraggingItemRelease`.

Mouse wheel: `m_DInput.m_sZ` is zeroed at the start of `DrawDialogBoxs` (16620) and after each
consumer; scrollables consume it only while they are top dialog: dlg18 `sView -= msZ/60` (18744-18748),
dlg10 `sView += msZ/30` (19076-19079), dlg48 `sView -= msZ/60` (3018-3022).

**Modern mapping:** a focused-widget model with capture (SDL3 mouse capture) replaces the implicit
status machine; double-click via OS/click-timestamp with small move tolerance (the exact-pixel rule
is a fidelity quirk â€” ledger). Keep the right-click-close whitelist as data.

---

## 4. master draw â€” `DrawDialogBoxs(msX,msY,msZ,cLB)` (Game.cpp:16616-16789)

Called near the end of `UpdateScreen_OnGame` (30729), after world+effects and before the chat
input overlay, event list, dragged item ghost, top message and cursor (30731-30889). Skipped
entirely in observer mode. Iterates order slots ascending and dispatches to `DrawDialogBox_*`
(draw functions also do hover feedback and some click handling â€” immediate-mode UI).

After the loop it draws the **super-attack indicator** (16777-16788): if current weapon skill
mastery is 100 and `m_iSuperAttackLeft > 0`, holding ALT additively blits `ND_ICONPANNEL`
(GameDialog.pak sprite 6) frame 3 at (455,560) and prints the count with the gold sprite font at
(465,574) white; with mastery <100 the count prints dark (10,10,10).

Dialog transparency: `m_bDialogTrans` (toggled by Ctrl+W, 25056-25059; shown in system menu)
makes `DrawNewDialogBox` use `PutTransSprite2` (50/50 mix) instead of `PutSpriteFast`
(18160-18171). `bIsNoColorKey=true` uses `PutSpriteFastNoColorKey`.

### 4.1 UI sprite sources (load sites Game.cpp:658-679, 3397-3477)

| sprite id (SpriteID.h) | value | pak / sprite index | used for |
|---|---|---|---|
| DEF_SPRID_MOUSECURSOR | 0 | interface.pak / 0 | cursor frames |
| DEF_SPRID_INTERFACE_SPRFONTS | 22 | interface.pak / 1 | legacy sprite font |
| DEF_SPRID_INTERFACE_ADDINTERFACE | 27 | interface2.pak / 0 | digit font (frames 6..15 = '0'..'9') |
| DEF_SPRID_INTERFACE_SPRFONTS2 | 28 | interface2.pak / 1 | outlined font, 95-frame banks per "type" |
| DEF_SPRID_INTERFACE_F1HELPWINDOWS | 29 | interface2.pak / 2 | help window art |
| DEF_SPRID_INTERFACE_CRAFTING | 32 | interface2.pak / 3 | crafting UI art |
| DEF_SPRID_INTERFACE_FONT1 | 30 | sprfonts.pak / 0 | `PutString_SprFont/2` glyphs (ASCII 33..122) |
| DEF_SPRID_INTERFACE_FONT2 | 31 | sprfonts.pak / 1 | `PutString_SprFont3(type=-1)` glyphs (32..126) |
| DEF_SPRID_INTERFACE_NEWMAPS1..5 | 35-39 | Newmaps.pak / 0-4 | full-map dialog 22 backgrounds |
| DEF_SPRID_INTERFACE_ND_GAME1..4 | 60-63 | GameDialog.pak / 0-3 | dialog background plates |
| DEF_SPRID_INTERFACE_ND_CRUSADE | 72 | GameDialog.pak / 4 | crusade UI + map markers (frames 21,37,41,42) |
| DEF_SPRID_INTERFACE_ND_ICONPANNEL | 64 | GameDialog.pak / 6 | super-attack icon (frame 3) |
| DEF_SPRID_INTERFACE_ND_INVENTORY | 67 | GameDialog.pak / 7 | inventory + slates plates |
| DEF_SPRID_INTERFACE_ND_ICONPANNEL2 | 65 | GameDialog2.pak / 6 | **whole bottom HUD** (bg frame 14, icons, bars) |
| DEF_SPRID_INTERFACE_ND_TEXT | 70 | DialogText.pak / 0 | per-dialog title/text plates (frames 0..22) |
| DEF_SPRID_INTERFACE_ND_BUTTON | 71 | DialogText.pak / 1 | buttons, frame pairs (normal, hover) |
| DEF_SPRID_INTERFACE_ND_PARTYSTATUS | 80 | PartySprite.pak / 0 | over-head HP bars (frames 18 bg, 19 fill, 75 px) Game.cpp:29206-29210 |
| DEF_SPRID_INTERFACE_GUIDEMAP | 420 | Telescope.pak (32 spr) + Telescope2.pak (+35, 4 spr) | minimap images |
| DEF_SPRID_INTERFACE_MONSTER | 50 | monster.pak / 0 | minimap monster-event blip |

Standard button metrics (Game.h:67-71): `DEF_BTNSZX 74`, `DEF_BTNSZY 20`, `DEF_LBTNPOSX 30`,
`DEF_RBTNPOSX 154`, `DEF_BTNPOSY 292`. Buttons render as ND_BUTTON frame `n` (idle) / `n+1`
(hover), e.g. 0/1 OK-Cancel right button (18788-18790), 32/33 left button (18889-18890),
18/19 and 2/3 in NPC-talk (18863-18868).

### 4.2 draw-function catalogue

(id â†’ function, line, background plates; geometry beyond Â§2 listed where it matters)

| id | function (line) | plates (pak frame) | notes |
|---|---|---|---|
| 1 | DrawDialogBox_Character (32648) | ND_TEXT 0 | full stat sheet; text columns at sX+180..250; stats rows y+285/+302; paper-doll Â§9.3; buttons Quest(15,340) Party(98,340) LevelUp(180,340) all 74Ã—20 (20798-20812) |
| 2 | DrawDialogBox_Inventory (19505) | ND_INVENTORY 0 | Â§9.1 |
| 3 | DrawDialogBox_Magic (34436) | ND_GAME1 1 + ND_TEXT 7 | spell list, 10 circles; cast on click |
| 4 | DrawDialogBox_ItemDrop (18821) | ND_GAME1 2 | confirm drop; Yes/No buttons at (30,55)/(170,55) sized per frames 19/18 and 3/2 (18863-18868) |
| 5 | DrawDialogBox_15AgeMsg (18793) | â€” | stubbed `return;` (Snoopy removed) |
| 6 | DrawDialogBox_WarningMsg (18800) | ND_GAME4 2 | battle-area warning; button at (122,127) |
| 7 | DrawDialogBox_GuildMenu (34035) | ND_GAME2 2 + ND_TEXT 19 | guild create/join; name input at (sX+75, sY+140) max 21 chars |
| 8 | DrawDialogBox_GuildOperation (34322) | ND_GAME2 0 + ND_TEXT 19 | guildsman list ops |
| 9 | DrawDialogBox_GuideMap (16471) | Telescope frames | Â§7 |
| 10 | DrawDialogBox_Chat (19067) | ND_GAME2 4 + ND_TEXT 22 | Â§8.3 |
| 11 | DrawDialogBox_Shop (35619) | ND_GAME2 2 + ND_TEXT 11 | shop list w/ scroll; per-item GetItemName lines |
| 12 | DrawDialogBox_LevelUpSetting (33364) | ND_GAME2 0 + ND_TEXT 2 | +/- stat spinners at (sX+195..205, rows y+127/146/165/...) step 1, Ctrl=5 (19249-19262) |
| 13 | DrawDialogBox_CityHallMenu (33496) | ND_GAME2 2 + ND_TEXT 18 | citizenship/quests |
| 14 | DrawDialogBox_Bank (32517) | ND_GAME2 2 + ND_TEXT 21 | bank list, scroll rail frame 3 (32609) |
| 15 | DrawDialogBox_Skill (35969) | ND_GAME2 0 + ND_TEXT 1 | 24-skill list w/ percent |
| 16 | DrawDialogBox_MagicShop (34600) | ND_GAME4 1 + ND_TEXT 14 | spell purchase; circle tabs at y+248..260 (20848-20867) |
| 17 | DrawDialogBox_QueryDropItemAmount (35201) | ND_GAME2 5 | amount text at (sX+40,sY+57), hint "(0 ~ %d)" at (sX+38,sY+62) |
| 18 | DrawDialogBox_Text (18728) | ND_GAME2 0 (+1 rail, +7 thumb) | 17 visible lines, line height 13, text rows y+50+i*13, cols sX+24..236; scroll thumb at (sX+242, sY+35+ptr), ptr = 274*view/(lines-17) (18752-18759); first-char codes: `_`=white, `;`=dark blue (18765-18768); OK button at RBTN |
| 19 | DrawDialogBox_SysMenu (36670) | ND_GAME1 0 + ND_TEXT 6 | detail level row y+63 (Low x+121 / Normal x+153 / High x+205); sound/music y+84; whisper/shout y+106; volume knobs frame 8 at sX+130+vol, y+129/+145 (0..100); transparency y+158; minimap y+180; local time y+204; world name y+41 |
| 20 | DrawDialogBox_NpcActionQuery (34733) | ND_GAME2 5 or 6 | npc name at (33,23); options rows ~ (25..100, 55..70) etc.; give/sell/repair confirm |
| 21 | DrawDialogBox_NpcTalk (18871) | ND_GAME2 2 | scrolling NPC text; Next button SprFont at (190,270) |
| 22 | DrawDialogBox_Map (22606) | NEWMAPS1..5 0/1 | world maps w/ player blip; per-map inner origin/extent table at 22626-22719 (e.g. aresden dX,dY=19,20 sz=260; middleland 11,31 sz 280Ã—253); blip = `(player*sz)/mapSize` + SprFont3 coords text (22738) |
| 23 | DrawDialogBox_SellorRepairItem (35479) | ND_GAME2 2 + ND_TEXT 11/10 | sell vs repair quote modes |
| 24 | DrawDialogBox_Fishing (34002) | ND_GAME1 2 | "Casting" gauge SprFont at (120,150) (18972-18973 region) |
| 25 | DrawDialogBox_ShutDownMsg (34695) | ND_GAME4 2 | server notice/shutdown countdown |
| 26 | DrawDialogBox_SkillDlg (36053) | ND_GAME3 0 + ND_TEXT 8 | manufacture/alchemy/crafting slots; staged item ids in sV1..sV6 |
| 27 | DrawDialogBox_Exchange (33796) | ND_NEWEXCHANGE 0 | 4+4 trade grid from `m_stDialogBoxExchangeInfo` |
| 28 | DrawDialogBox_Quest (35246) | ND_GAME2 2 + ND_TEXT 4 | quest status lines y+50.. (rows +20/+45/+60/+75/+90) |
| 29 | DrawDialogBox_GaugePannel (18664) | ICONPANNEL2 12/13/17/18 | Â§6 â€” ignores its own rect entirely |
| 30 | DrawDialogBox_IconPannel (18551) | ICONPANNEL2 14 + icons | Â§5 |
| 31 | DrawDialogBox_SellList (35372) | ND_GAME2 2 + ND_TEXT 11 | 12 rows at y+55+i*15 (DEF_MAXSELLLIST=12); row click removes (19206-19225); Sell btn (30,292), Cancel (154,292) |
| 32 | DrawDialogBox_Party (35016) | ND_GAME2 0 + ND_TEXT 3 | member list from `m_stPartyMember` |
| 33 | DrawDialogBox_CrusadeJob (39855) | ND_GAME2 0 | duty selection |
| 34 | DrawDialogBox_ItemUpgrade (41510) | ND_GAME2 0 (+ND_GAME3 3 inset) | modes: 1 majestic, 2 anim (dwV1 timer), 3..12 results; cost `iValue*(iValue+6)/8+2` majestic points (19128-19130) |
| 35 | DrawDialogBox_Help (41454) | ND_GAME2 2 | help topic list â†’ opens text dlg 18 |
| 36 | DrawDialogBox_Commander (40544) | ND_TEXT 15 + ND_CRUSADE 21 | map 278Ã—272 at (15,60); click â†’ map coords via `(524*dx)/279` (18211-18219); 5 buttons 46Ã—52 at y+340, x = 20/+50/+100/+150/+224 |
| 37 | DrawDialogBox_Constructor (40881) | ND_TEXT 16 + ND_CRUSADE 21 | build-structure placement |
| 38 | DrawDialogBox_Soldier (41104) | ND_CRUSADE 21 + ND_TEXT 17 | teleport request UI |
| 40 | DrawDialogBox_Slates (18938) | ND_INVENTORY 4 | 4 slate slots; combine button; "Casting" text |
| 41 | DrawDialogBox_ConfirmExchange (33765) | ND_GAME1 2 | accept/cancel trade |
| 42 | DrawDialogBox_ChangeStatsMajestic (42157) | ND_GAME2 0 + ND_TEXT 2 | majestic stat respec spinners |
| 44 | DrawDialogBox_EnchantingUpgrade (43424) | (small plate) | enchant one item |
| 48 | DrawDialogBox_MobKills (2971) | ND_GAME2 2 (+1/+7 scroll) | 18 rows at y+45+i*15; cols x+30 name, x+123 progress, x+208 level |
| 49 | DrawDialogBox_EnchantingUpgradeAll (43341) | ND_GAME2 2 + ND_TEXT 10 | mass enchant |
| 50 | DrawDialogBox_Resurect (42674) | ND_GAME1 2 | accept resurrection Y/N |
| 51 | DrawDialogBox_CMDHallMenu (42752) | ND_GAME2 2 | Heldenian teleports |
| 52 | DrawDialogBox_RepairAll (44364) | ND_GAME2 2 + ND_TEXT 10 | total from `m_stRepairAll[]`, `totalPrice` |
| 54 | DrawDialogBox_EnchantingBag (43811) | (wide plate) | bag grid (width 609) |
| 58 | DrawDialogBox_Enchanting (43508) | (plate) | enchant stone slot via `bItemDrop_Enchanting` (4513-4530) |

---

## 5. bottom HUD â€” icon panel (dialog 30)

`DrawDialogBox_IconPannel` (Game.cpp:18551-18662) + `DlgBoxClick_IconPannel` (17457-17549) +
`bItemDrop_IconPannel` (7500-7515). Constants inside: `resx=80, resy/resi=120, addx=10`.

Background: ICONPANNEL2 frame 14 at (0,548) (18564). Strip rect (0,548)-(799,600).

### 5.1 geometry table (absolute 800Ã—600 px)

| element | rect / anchor | draw | click action |
|---|---|---|---|
| panel background | (0,548) 799Ã—52 | frame 14 (18564) | swallows all clicks in strip; not draggable (31291-31295) |
| "Level Up!" / "Restart" text | text at (725,510); hotspot (725..785, 510..525) | SprFont2, color cycles `(timeGetTime()/3)%255` on R,G (18567-18575) | opens dlg12 if `m_iLU_Point>0`; dead â†’ starts 5 s restart count (31204-31232) â€” handled in CommandProcessor, *not* in DlgBoxClick |
| HP bar | bar origin (103,557), 101 px wide | frame 12 clipped to `101 - HP*101/HPmax` px (18671-18674) | â€” |
| HP digits | (160,561) | digit font white w/ 1px black shadow (18683-18684); poisoned: digits at (165,561) tinted `m_wR[5]*11`, plus "Poisoned" SprFont3 at (115,559) (18677-18680) | â€” |
| MP bar | (103,579), 101 px | frame 12 clipped to `101 - MP*101/MPmax` (18690-18693) | â€” |
| MP digits | (160,583+1) | (18695-18696) | â€” |
| SP bar | (227,554), 167 px | frame 13 clipped to `167 - SP*167/SPmax` (18701-18704) | â€” |
| SP digits | (308,555) | (18706-18707) | â€” |
| EXP bar | (0,549), full width | frame 18 clipped to `((exp-curLvlExp)*799)/(nextLvlExp-curLvlExp)` clamp [0,799] (18711-18717) | â€” |
| hunger bar | (401,558), vertical | frame 17 clipped vertically to `35 - hunger*35/100` (18721-18725) | hover (400..410, >552): tooltip `Hunger (%d%%)` with `100-m_iHungerStatus` (18656-18659) |
| map name + coords | centered in (220..403) at y=577 | `"%s (%d,%d)"`, double-printed black shadow + (200,200,120) (18617-18620); Ctrl held â†’ `Rest Exp: %d` (18603-18614) | â€” |
| crusade duty icon | (412,554), hover region (412..445, 554..595) | aresden: hover frame 1 (at 413) else 2; elvine: hover frame 0 else 15 (18590-18601) | opens 38/37/36 for duty 1/2/3 (17472-17492) |
| combat mode icon | (456..457,560); hover region (452..494, 554..595) | safe-attack: frame 4 at (458,560); combat: frame 5 at (459,560); hover ring frame 16 at (451,554) + tooltip "Safe Attack"/"Attack"/"Peace" (18578-18588) | sends `DEF_COMMONTYPE_TOGGLECOMBATMODE` (17494-17498) |
| Character icon | hover (500..537, 556..598) frame 6 at (502,554) (18624-18628) | click (503..537, 554..595) toggles dlg 1 (17501-17506) |
| Inventory icon | hover (537..574) frame 7 at (538,554) | click (537..574) toggles dlg 2 (17509-17514) |
| Magic icon | hover (574..611) frame 8 at (574,554) | click toggles dlg 3 (17517-17522) |
| Skills icon | hover (611..648) frame 9 at (612,554) | click toggles dlg 15 (17525-17532) |
| Chat-log icon | hover (648..685) frame 10 at (648,554) | click toggles dlg 10 (17535-17540) |
| System icon | hover (685..721) frame 11 at (686,554) | click toggles dlg 19 (17543-17548) |

All icon hovers also print a tooltip string at (msXâˆ’10, msYâˆ’20) (or âˆ’20,âˆ’20 for "System Menu")
in RGB(250,250,220) (18627 etc.).

Item drop onto the panel (`bItemDrop_IconPannel`, 7500-7515): hitboxes (453..486, 440..475) â†’
drop into inventory at a random slot, and (425..448, 440..475) â†’ equip. **These are vanilla
640Ã—480 coordinates; in this build the panel starts at y=548, so both branches are unreachable
dead code** (Â§12).

**Modern mapping:** one HUD component with named child widgets and data-driven rects; bar fill via
`SDL_RenderTexture` with a src-rect width = `filledPx` (equivalent of `PutSpriteFastWidth`,
Sprite.cpp:520-620 â€” plain colorkey blit with clipped width/height). The "draw the *empty* overlay
with width = missing fraction" trick should be replaced by drawing the fill directly; verify
against the oracle that frame 12/13 are depletion overlays drawn left-anchored.

---

## 6. bottom HUD â€” gauge panel (dialog 29) formulas

`DrawDialogBox_GaugePannel()` (Game.cpp:18664-18726) ignores `m_stDialogBoxInfo[29]` completely
and draws at hardcoded `resx/resy` offsets (positions in Â§5.1). Exact math:

```
HPmax = Vit*3 + Level*2 + (Str + AngelicStr)/2          // 18669
if (HP > HPmax) HP = HPmax;                              // 18670  â† display clamps the live stat!
hpEmptyPx = clamp(101 - HP*101/HPmax, 0, 101)            // 18671-18673

MPmax = (Mag + AngelicMag)*2 + Level*2 + (Int + AngelicInt)/2   // 18688 (+ clamp write-back)
mpEmptyPx = clamp(101 - MP*101/MPmax, 0, 101)

SPmax = Level*2 + (Str + AngelicStr)*2                   // 18699 (+ clamp write-back)
spEmptyPx = clamp(167 - SP*167/SPmax, 0, 167)

expSpan  = iGetLevelExp(L+1) - iGetLevelExp(L)           // 18711
expInto  = m_iExp - iGetLevelExp(L)                      // 18713 (DWORD; underflows if exp < level base)
expPx    = clamp(expInto*799/expSpan, 0, 799)            // 18714-18716

hungerPx = clamp(35 - hunger*35/100, 0, 35)              // 18722-18724 (vertical)
```

These HP/MP/SP max formulas duplicate the character-sheet formulas (32708, 32713, 32718) â€” in the
remake they belong in `shared/game` (same formulas exist server-side).

---

## 7. guide map (dialog 9) and full map (dialog 22)

Guide map (`DrawDialogBox_GuideMap`, 16471-16614): 128Ã—128, screen-anchored. Draw clamps a copy of
the position (`sX<20â†’0`, `sX>800-128-20â†’800-128`, same for y vs `547-128`) without writing back
(16488-16491). A 2 px gray border is drawn with `PutPixel` loops (16492-16505). Two modes
(`m_bZoomMap`, toggled by keypad +/âˆ’, 25162-25166):

- zoomed: blits a 128Ã—128 window of the full-res map sprite centered on the player
  (`PutShiftSpriteFast`, or `PutShiftTransSprite2` when transparent), player marker = ND_CRUSADE
  frame 37 at the player's pixel (16506-16515);
- overview: whole map scaled into 128 px; **both axes divide by `m_sMapSizeX`**
  (`shX=(pX*128)/sizeX; shY=(pY*128)/sizeX;` 16529-16530) â€” correct only for square maps.

Monster-event blip: `monster.pak` frame `m_sMonsterID` blinks (370/500 ms duty) for 30 s
(16517-16525). Hover prints `"x, y"` map coords, replaced by hardcoded landmark names for map
indices 11 (aresden), 3 (elvine), 5/6 (farms) (16566-16611). Double-click = walk/run command to
clicked tile (`DlbBoxDoubleClick_GuideMap`, 28514-28549, same sizeX-for-Y bug at 28538-28539).
Sprite ids: `DEF_SPRID_INTERFACE_GUIDEMAP` 420 + mapIndex+1 (Telescope.pak, maps 0..30) and
+35.. for Heldenian maps â‰¥35 (16472-16482).

Full map (dialog 22): static Newmaps plates with per-map inset origin/extent (table at
22619-22719), player blip at `(player * extent) / mapSize` and SprFont3 coordinate text (22738).

---

## 8. chat, text input, and text rendering

### 8.1 input line

- Enter (when no input active) starts input at **(10,532)**, buffer `m_cChatMsg[64]`
  (30646-30661, Game.h:1053); if the previous message started with `! @ # $ ^` the prefix is
  pre-seeded (30647-30656). Enter again ends input, rate-limits 700 ms (30668), runs the curse
  filter `m_curse.ConvertString` (30671), checks IME validity for `!`/`~` (shout) messages, and
  sends `MSGID_COMMAND_CHATMSG` (30676).
- While typing, a darken box `DrawShadowBox(0,531,799,549)` is drawn under the text unless the
  guild-name or amount inputs own the input focus (30731-30736).
- `StartInputString(x,y,maxLen,buffer,bIsHide)` (18106-18129): stores pos/len/buffer; with
  `DEF_USING_WIN_IME` creates a hidden RichEdit window for IME composition at the same position.
  `ShowReceivedString` (18071-18095) draws the live buffer with 3 black offsets + white, appends a
  blinking `_` caret (`(G_dwGlobalTime%400) < 210`, 18089), `*`-masks when hiding (passwords).
- VK_END recalls `m_cBackupChatMsg` (25236-25245); Ctrl+T = whisper helper `/to <name>`
  (25131-25160); arrow-up cycles stored whisper targets (25307+).

### 8.2 over-head chat bubbles

`ChatMsgHandler` (14423-14527): packet = objectID(WORD), x, y(short), name[10], msgType(char),
text. Filters: ignore list (`bCheckExID`), IME validity for types 0/2/3, whisper off (type 20),
shout off (types 2/3). The text is word-wrapped to â‰¤305 px using GDI text measurement
(`iGetTextLengthLoc`, 14480) with a Korean double-byte parity fix, pushed into the 80-entry scroll
list (newest at [0], 14410-14421), and attached to the map object as the active bubble
(`bSetChatMsgOwner`, 14515). Non-normal types also echo into the event list when dialog 10 is
closed (14520-14524).

Bubble lifetimes (`ReleaseTimeoverChatMsg`, 14529-14561): types 1..20 â†’ `DEF_CHATTIMEOUT_A`
4000 ms; 21..40 â†’ B 500 ms; 41..60 â†’ C 2000 ms (Game.h:86-88).

`DrawChatMsgs(-100,0,800,600)` (17553-17594) draws boxed types (41,42,21,22,23) first, then plain
types under a single backbuffer DC. `DrawChatMsgBox` (19751-19900+): splits into 3 lines of 20
chars (Korean-aware), width estimate 4 px/ASCII char, 5 px/double-byte pair (19829-19837);
type 1 white, 20 yellow (drawn only after a 650 ms delay), 41/42 red (42 delayed); types 21..23
use the outlined sprite font with `iFontSize = 23 - type` bank selection (19880).

### 8.3 chat history dialog (10)

Plates GAME2 frame 4 + TEXT frame 22 (19073-19074). Shows 8 lines bottom-up at
`(sX+25, sY+127 âˆ’ i*13)`; colors by type: 0 (230,230,230), 1 (130,200,130), 2 (255,130,130),
3 (130,130,255), 4 (230,230,130), 10 (180,255,180), 20 (150,150,170) (19093-19099). Scroll thumb
GAME2 frame 7 at `(sX+346, sY+33 + 105 âˆ’ 105*view/(80âˆ’8))` (19083-19088); click zones: rail
(336..361, 28..140) maps linearly, (336..361, 18..28) jumps oldest, (336..361, 140..163) jumps
newest (19104-19114). Wheel: `view += msZ/30` (19076-19079). Ctrl+T on a visible row whispers to
that line's speaker (25131-25151).

### 8.4 event list and top message

`AddEventList(text, color, bDupAllow=false)` (5518-5542): two 6-slot FIFO histories â€” color 10
goes to history2 ("system/item" feed), everything else to history1 (game events); duplicate of the
newest line suppressed. `ShowEventList` (39973-40034): history1 at (10, 10+i*15), history2 at
(10, 442+i*15) (`322 + i*15 + 120`), 5000 ms expiry, color map identical to Â§8.3; plus the
"skill in use" notice at (411,388) while `m_bSkillUsingStatus` (40029-40032).

`SetTopMsg/DrawTopMsg` (18528-18548): full-width shadow box (0,0)-(799,30), yellow centered text
blinking on a 250 ms cadence, expires after `iLastSec` seconds.

### 8.5 text rendering primitives

- GDI path: `PutString` family (7981-8046) â€” `DXC_ddraw::TextOut` on the locked backbuffer DC with
  the global font `Tahoma 16px` (DXC_ddraw.cpp:172, selected at :584); outline style `cBGtype 1` =
  3 offset black passes; `PutString2` = 3-offset black + color; `PutAlignedString` = GDI `DrawText`
  centered in a rect with `DT_CENTER|DT_NOCLIP|DT_WORDBREAK|DT_NOPREFIX` (DXC_ddraw.cpp:594-597).
- Sprite fonts: `PutString_SprFont` (7857, FONT1, ASCII 33..122, advance table `__cSpace[]` at
  7853-7856, default advance 5), `PutString_SprFont2` (7879, bold variant, double-offset),
  `PutString_SprFont3` (7905, SPRFONTS2 with 95-glyph banks selected by `iType` (`iAdd=95*iType`),
  or FONT2 when `iType==-1`; per-glyph advance from the sprite's own `m_stBrush[].szx`),
  digit font `PutString_SprNum` (7960, ADDINTERFACE frames 6..15, advance `__cSpace2[]`=
  {6,4,6,6,6,6,6,6,6,6}, additive blends for glow).

**Modern mapping:** replace GDI text with a pre-rasterized bitmap font atlas (the original FONTS/
*.FNT files or a baked TTF) rendered through the normal sprite path so text obeys the same scaling;
keep the sprite fonts as plain atlases. The IME RichEdit hack maps to `SDL_StartTextInput` +
`SDL_EVENT_TEXT_INPUT/TEXT_EDITING`. Word-wrap-by-measurement maps to the font atlas metrics.
Chat history/event list become ring buffers (`std::deque`) with timestamped entries.

---

## 9. inventory / equipment drag-drop flow

### 9.1 inventory dialog (2) layout & item picking

- Background ND_INVENTORY frame 0. Items render at `(sX+32+item.sX, sY+44+item.sY)` with pack
  sprites `DEF_SPRID_ITEMPACK_PIVOTPOINT(300)+m_sSprite` frame `m_sSpriteFrame` (19513-19554);
  new items spawn at item pos (40,30) (16332-16333). Color tint: weapons (`EquipPos` L/R/two-hand)
  use the `m_wWR/WG/WB` weapon palette, everything else `m_wR/G/B` (palettes built at 702-726),
  applied as `PutSpriteRGB(... m_wR[c]-m_wR[0] ...)` deltas. Items "disabled" (pending server op or
  staged in another dialog) draw 50 % translucent (`PutTransSprite2`/`PutTransSpriteRGB`).
- Stack counts for CONSUME/ARROW types print comma-formatted at `(sX+39+item.sX, sY+51+item.sY)`
  gray (19555-19559).
- Buttons on the plate: (23..76, 172..184) â†’ item-upgrade dialog 34 mode 5; (140..212, 172..184) â†’
  manufacture dialog 26 mode 3 (requires skill 13 and the manual item, 20747-20783); both have
  hover overlays ND_INVENTORY frames 1/2 (19561-19566).
- Picking (`bDlgBoxPress_Inventory`, 4380-4427): blocked while dialogs 17 or 4 are open; iterates
  `m_cItemOrder[]` from topmost; per item gets the *frame bounding box* (`_GetSpriteRect`) then a
  pixel-exact `_bCheckCollison`; on hit moves the item to the top of the order (`_SetItemOrder`,
  4429-4452), and either fulfils a pending "pointing mode" item-target command (4411-4417) or
  starts a drag: `cSelectedObjectType=ITEM, sSelectedObjectID=itemId,
  sDistX = msX - bound.left + pivotX` (4419-4423).

### 9.2 drag ghost & drag tooltip

While `cSelectedObjectType==ITEM`, `UpdateScreen_OnGame` draws the item sprite at
`(msX - sDistX, msY - sDistY)` with its tint (30741-30759) and a floating tooltip below the cursor
(30761-30808): line 1 = item name at (msX, msY+25) â€” green RGB(0,255,50) if `m_bIsSpecial` else
white; lines 2/3 = attribute strings at +15 each, gray (150,150,150); then conditionally
`Level limit: %d` (only if `sLevelLimit!=0` and attr bit 0 unset), `Weight: %d`
(only if equippable and `wWeight>=1100`, shown as ceil(weight/100)), `LifeSpan: %d/%d`
(any equippable); if exactly one extra line was shown, a count of identical items in the pack
(`Total: %d`) prints at (msX, msY+40) (30798-30808).

### 9.3 character dialog (1) paper-doll & equip slots

Drawn body at anchor (sX+171, sY+290) (male types 1-3: pivot sprite 200+0, hair 200+18 RGB-tinted,
underwear 200+19; female types 4-6: +40 offsets) (32779-32787, 16791-16808). Equip overlay anchors
(used identically for draw, press, and double-click pixel tests):

| slot | male anchor (sX+,sY+) | female anchor |
|---|---|---|
| BODY / PANTS / ARMS / BOOTS / FULLBODY | 171,290 | 171,290 |
| BACK (cape) | 41,137 | 45,143 |
| LHAND | 90,170 | 84,175 |
| RHAND / TWOHAND | 57,186 | 60,191 |
| NECK | 35,120 | 35,120 |
| RFINGER | 32,193 | 32,193 |
| LFINGER | 98,182 | 98,182 |
| HEAD | 72,135 | 72,139 |

(sources: draw 32789-32907+, press 20184-20273+, double-click 28296-28477; equip sprite base =
`DEF_SPRID_ITEMEQUIP_PIVOTPOINT(200) + m_sSprite` (+40 female)).

Pressing an equipped item starts an ITEM drag with `sDistX/Y = 0` (20204-20208). Dropping it
anywhere that is not a dialog = ground drop; dropping on the inventory = un-equip
(`DEF_COMMONTYPE_RELEASEITEM` + local state clear, 36904-36929). Double-clicking an equipped item
un-equips in place (28479-28511) â€” or, if a blacksmith repair page is open
(`dlg11 && !dlg23 && dlg39.sV3==24`), sends a repair request instead (28481-28482).

### 9.4 drop-target dispatch â€” `_bCheckDraggingItemRelease` (4454-4511)

Top-down dialog hit test; the hit dialog is re-enabled (to front) and routed:

| target dialog | handler (line) | behavior |
|---|---|---|
| 1 character | bItemDrop_Character (36862) â†’ ItemEquipHandler (41989) | client-side checks: not equipped, equip pos != NONE, lifespan>0, `weight/100 <= Str+AngelicStr`, level limit (skipped for completed customs, attr bit 0), no skill in use, gender limit; then `DEF_COMMONTYPE_EQUIPITEM`, optimistic local equip + mutual-exclusion releases (two-hand vs L/R hand, fullbody vs 6 body slots, 42035-42060), angelic pendant stat side effects (42066-42081) |
| 2 inventory | bItemDrop_Inventory (36866) | repositions item: `dX=clamp(msX-sX-32-distX, 0,170)`, `dY=clamp(msY-sY-44-distY, -10,95)` (36878-36883); sends `MSGID_REQUEST_SETITEMPOS`; **Shift held = move all stacks with the same name to the same spot** (36893-36901); if the item was equipped this is the un-equip path |
| 14 bank | bItemDrop_Bank (37010) | refuses while dialogs 17/20(modes 1-2)/23/4 are open; stacks >1 open amount dialog 17 with `sV3=1002`; else `DEF_COMMONTYPE_GIVEITEMTOCHAR` to the warehouse NPC stored in dlg39.sV4/sV5/sV6; bank cap `DEF_MAXBANKITEMS-1`=120 |
| 26 skill dialog | bItemDrop_SkillDialog (37049) | stage materials into sV1..sV6 |
| 27 exchange | bItemDrop_ExchangeDialog | stacks open dlg17 `sV3=1000`; else `DEF_COMMONTYPE_SETEXCHANGEITEM` |
| 30 icon panel | bItemDrop_IconPannel (7500) | dead code in this build (Â§12) |
| 31 sell list | bItemDrop_SellList (36932) | rejects Gold, lifespan==0, dupes; stacks open dlg17 `sV3=1001`; else append to `m_stSellItemList` (12 max) |
| 34 upgrade | bItemDrop_ItemUpgrade (36985) | slot the item (modes 1/6), disable in pack |
| 40 slates | bItemDrop_Slates | slate slots |
| 58 enchanting | bItemDrop_Enchanting (4513) | slot the item |
| none (world) | bItemDrop_ExternalScreen (4532-4667) | see below |

`bItemDrop_ExternalScreen`: if the cursor is over another character/NPC within 8 tiles, stacks>1
open amount dialog 17 (pre-filled with target name and `sV3=ownerType`), single items open the
give-confirmation dialog 20 (mode 1 player / 2 shop-repair NPCs 15,24 / 3 warehouse NPC 20),
positioned at `clamp(msX-117, 0, 799-235), clamp(msY-50, 0, 599-100)`; other NPC types send
`GIVEITEMTOCHAR` immediately. Not over an object: stacks open dialog 17 (drop amount); singles
either send `DEF_COMMONTYPE_ITEMDROP` directly or, if the item name is in the drop-history list
(`_ItemDropHistory` â€” valuables), open confirm dialog 4 first (4650-4664). In every path the item
is grayed (`m_bIsItemDisabled=true`) until the server answers.

The Enter-key handler of dialog 17 (30491-30644) then routes the typed amount to the right verb:
give to char/NPC, exchange slot (`sV3==1000`), sell list (`1001`), bank deposit (`1002`),
or plain drop (`sV1==0`).

### 9.5 double-click in inventory (28551-28630+)

Pixel-precise top-down item search, then: blacksmith repair page â†’ repair request; bank open â†’
deposit; sell-list open â†’ stage sale; upgrade open â†’ slot item; enchanting open â†’ slot; else for
usable types (USE_DEPLETE, USE_PERM, ARROW, EAT) sends `DEF_COMMONTYPE_REQ_USEITEM` (scroll types
blocked for 10 s after taking damage, 28613-28623).

**Modern mapping:** a `DragContext{itemId, hotspot, originSlot}` plus drop-target interfaces on UI
components; optimistic equip/release should be preserved exactly (the server echoes corrections)
â€” ledger note that the client mutates equip state before the server confirms.

---

## 10. item tooltip text â€” `GetItemName` (30133-30277, overload 30279+)

Output is up to 3 strings (also sets the global `m_bIsSpecial` that turns the name green):

1. display name (replaced via `m_pItemNameList` originNameâ†’name mapping); ~30 hardcoded
   name-prefix checks set `m_bIsSpecial` (30151-30180);
2. attr bit 0 (`dwAttribute & 0x00000001`) = custom/crafted item: name goes alone on line 1 and
   line 2 becomes `Purity: %d%%` (MATERIAL type) or `Completion: +%d` (`sItemSpecEffectValue2`,
   +100 except LFINGER) (30181-30192); otherwise stacks >1 prefix the count (`"%d %s"`);
3. magic affixes from `dwAttribute & 0x00F0F000`:
   `type1=(attr>>20)&0xF, value1=(attr>>16)&0xF, type2=(attr>>12)&0xF, value2=(attr>>8)&0xF`
   (30200-30205). type1 prepends a prefix word (Critical/Poisoning/Righteous/Agile/...) and line 2
   gets its effect with multipliers: crit `+v1`, poison `+v1*5`, agile `Attack Speed -1`,
   `+v1*4`, `+v1*7`, `+v1*3`, `+v1`, `+v1` (table 30228-30239); type2 fills line 3 with suffix
   effects Ã—7 (types 1-7), Ã—3 (8-9), Ã—1 (10), Ã—10 (11-12) (30246-30257);
4. upgrade level `(attr>>28)&0xF` appended as `+N` â€” merging with an existing trailing `+n`
   by *string parsing* (`atoi` of the last char, 30262-30276).

**Modern mapping:** `shared/game` attribute decoder returning a struct; tooltip strings via
lang.json format entries. The attribute bit layout must match the server's encoder exactly
(see server-game-logic doc).

---

## 11. keyboard shortcuts (in-game)

| key | action | line |
|---|---|---|
| F1 | use shortcut slot 1 (`UseShortCut(1)`) | 25296-25305 |
| F2 / F3 | shortcut slots 2/3 | 25169-25175 |
| F4 | cast `m_sMagicShortCut` | 25247-25250 |
| F5/F6/F7/F8/F9 | toggle dialogs 1/2/3/15/10 | 25252-25280 |
| F11 | toggle mob-kills dialog 48 | 25282-25287 |
| F12 | toggle system menu 19 (not while typing) | 25289-25294 |
| Ctrl+H | help dialog 35 (+ closes text 18) | 25046-25054 |
| Ctrl+W | toggle `m_bDialogTrans` | 25056-25060 |
| Ctrl+X | toggle system menu 19 | 25062-25068 |
| Ctrl+M | toggle guide map 9 | 25070-25076 |
| Ctrl+R | run/walk toggle | 25089-25098 |
| Ctrl+S | music/sound cycle | 25100-25129 |
| Ctrl+T | whisper helper (chat-row aware) | 25131-25161 |
| keypad +/âˆ’ | minimap zoom | 25162-25167 |
| Insert / Delete | drink red (sprite 6 frame 1â†’2) / blue (frame 3â†’4) potion | 25177-25234 |
| End | recall last chat line | 25236-25245 |
| Enter | chat input toggle / dialog inputs | 30475-30677 |
| Alt (hold) | super-attack mode flag | 31190-31192 |

---

## 12. quirks and bugs

1. **Stale gauge-panel rect swallows world clicks.** Dialog 29 keeps its vanilla 640Ã—480 rect
   (0,434)-(157,487) (Game.cpp:414-417) but the gauges are actually drawn at yâ‰ˆ549..595. Since 29
   is permanently in the z-order (Game.cpp:692) and is checked *first* by every hit-test loop, any
   click inside that mid-left-screen rect is consumed: `_iCheckDlgBoxFocus` re-enables dialog 29
   and returns 1 (16047-16269, no case 29 â†’ no selection), and `_bCheckDlgBoxClick` returns true
   with no handler (4191-4347). Result: a 157Ã—53 dead zone for world clicks inside the playfield.
   The remake must NOT reproduce this (ledger: fix).
2. **`bItemDrop_IconPannel` is dead code.** Its hitboxes (453..486 / 425..448, y 440..475)
   (Game.cpp:7507-7514) are vanilla 640Ã—480 HUD coordinates; the panel rect in this build is
   y â‰¥ 548, so the function can be entered only via a drop inside the panel rect where both
   y-checks are always false. Drop-to-equip / drop-to-pack via the HUD silently does nothing.
3. **`GetItemName` zeroes 4 bytes, not the buffers.** `ZeroMemory(pStr1, sizeof(pStr1))` on
   `char*` parameters zeroes `sizeof(char*)`=4 bytes (Game.cpp:30140-30142) â€” works by accident
   because callers only test `strlen()` and byte 0 is always cleared. Port as proper
   `std::string`/`std::array` outputs.
4. **Display function mutates game state.** `DrawDialogBox_GaugePannel` clamps `m_iHP`, `m_iMP`,
   `m_iSP` to the computed maxima as a side effect of drawing (Game.cpp:18670, 18689, 18700).
5. **Guide map uses `m_sMapSizeX` for the Y axis** in overview scaling and double-click walk
   targets (Game.cpp:16530, 16539, 28538-28539) â€” wrong for non-square maps.
6. **Guide-map clamp off-by-one:** draw clamps to `800-128` (Game.cpp:16490) but the drag-release
   snap and double-click clamp use `799-128` (31359, 28526) â€” 1 px disagreement.
7. **Hover vs click hitbox mismatches on the icon panel.** Character icon hover is x 500..537
   (18624) but click is 503..537 (17501); icon hover rows use y 556..598 (18622) while clicks use
   554..595 (17501-17548). Edge pixels highlight without clicking and vice versa.
8. **Inclusive vs exclusive bounds:** focus uses `<=`/`>=` (16051-16052), click/double-click/drop
   use `<`/`>` (4201-4202) â€” clicks exactly on a dialog edge select but don't dispatch.
9. **Press-to-front side effects.** Clicking any dialog calls `EnableDialogBox(id,0,0,0)`
   (16053). Unguarded enable cases therefore re-run on every press: dialog 20 re-enables the item
   being given (`m_bIsItemDisabled[sV1]=false`, 16947); dialog 52 resets its mode to 0
   (16817-16819); the default branch kills any active text input (`EndInputString`, 17254).
10. **Dead `else if` in EnableDialogBox case 34:** both branches test
    `m_bIsDialogEnabled[34] == false` (Game.cpp:17148 and 17154) â€” the stone-counting branch is
    unreachable.
11. **Dialog 50 enable drops the screen offset.** Init pos is `185+SCREENX, 100+SCREENY`
    (Game.cpp:516-517) but `EnableDialogBox` case 50 resets to raw (185,100) (17245-17246) â€” the
    resurrect prompt opens 80/60 px up-left of its nominal position. Same family: dialogs 44/49/54/58
    are initialized without any SCREENX at all (498-541) â€” Snoopy-era additions in absolute coords.
12. **Order slots 59/60 are write-protected by loop bounds, not by design.** Enable/Disable compact
    only 0..58; if 61 dialogs were ever opened the append loop (17283-17287) silently drops the
    overflow. Harmless today, fragile pattern.
13. **Duplicated condition** `(m_bIsDialogEnabled[23] == false) && (m_bIsDialogEnabled[23] == false)`
    (Game.cpp:28581) â€” second was presumably meant to be another dialog.
14. **Double-click unequip mixes two item-id sources.** `DlbBoxDoubleClick_Character` finds
    `cItemID` by pixel collision but then operates on `m_stMCursor.sSelectedObjectID`
    (28484-28510) â€” correct only because the preceding press selected the same item; a press that
    selected nothing (sSelectedObjectID stale) can unequip the wrong item.
15. **Dialog 20 size vs clamp mismatch:** rect is 252Ã—87 (362-363) but its re-anchor clamps with
    235Ã—100 (4577-4579, 30544-30546) â€” it can rest 17 px off the right screen edge.
16. **Chat dialog init uses `SCREENY` twice** (`273 + SCREENY + SCREENY`, Game.cpp:300), an
    intentional-looking hack to push it toward the HUD band; its bottom (393+162=555) overlaps the
    icon panel strip, so the panel (always on top) covers its last line if dragged down.
17. **Exp underflow:** `uTemp = m_iExp - iGetLevelExp(m_iLevel)` is DWORD math (18713); if the
    server ever reports exp below the level base, the bar wraps to full (clamped to 799 anyway).
    Also `uTemp = uTemp - iMaxPoint3;` at 18718 is dead code.
18. **Restart double-path:** the "Restart" countdown can be triggered both by the HUD text hotspot
    (31204-31232) and `DlgBoxClick_SysMenu`; the HUD hotspot (725..785, 510..525) is active even
    though it overlaps the playfield, eating clicks there whenever it is visible.
19. **`PutString_SprFont` color quirk:** passing pure black (0,0,0) draws the *uncolored* glyph
    (white) instead, because black is treated as "no tint" (7870-7872) â€” callers wanting black use
    (10,10,10) or (1,1,8) (e.g. 16787, 2982).
20. **Edge-exact double-click:** double-click requires the two clicks at the *identical pixel*
    (31254) â€” high-DPI mice make this noticeably unreliable; consider a small tolerance with a
    ledger entry.

## open questions

- **GameDialog2.pak frame semantics.** The whole HUD reads ICONPANNEL2 frames 0..18; the pak is
  BMP-only (no PNG remaster) and not yet frame-dumped, so the assumed meanings (12=HP/MP depletion
  overlay drawn left-anchored, 13=SP overlay, 17=vertical hunger, 18=exp fill) are inferred from
  the width math only. Needs a paktool dump + screenshot comparison to confirm whether the bars
  deplete left-to-right or right-to-left visually.
- **Whether `m_pSprite[DEF_SPRID_INTERFACE_ND_ICONPANNEL2]` can be null** (GameDialog2.pak
  missing): load site checks the file handle (3457-3461) but `DrawDialogBox_IconPannel` calls
  through unconditionally (18564) â€” vanilla-data clients presumably always ship the pak.
- **Exact frame meanings of DialogText.pak sprite 0 (ND_TEXT frames 0..22)** â€” each frame is a
  dialog's title/text plate; the per-frame â†’ dialog mapping is recorded here from call sites only.
- **Dialog 39's full life cycle.** It is a state holder for bank/give flows (sV1..sV6 set in many
  places) and was clearly a drawable dialog once (291Ã—413 size); whether any code path still
  expects it to render is unverified.
- **`m_stDialogBoxInfo[22]` (map) `sV1/sV2` producers** â€” set from `CommonEventHandler`/map
  change; which server messages select which Newmaps plate was not traced.
- **Scroll-thumb drag for dialogs 14/15/21/48** â€” `bIsScrollSelected` is set by focus, but only
  10/18/48 visibly consume `cLB` in their draw functions; whether 14/15/21 track the thumb while
  held (vs only on click) needs runtime verification.
- **Vanilla 1999 geometry.** This is a Snoopy 3.51-lineage source; the vanilla 640Ã—480 client's
  HUD geometry (yâ‰ˆ434) survives only as fossils (dialog 29 rect, bItemDrop_IconPannel). If the
  remake targets vanilla look-and-feel at 640Ã—480, the authoritative HUD layout must be
  reconstructed from GameDialog(2).pak frame sizes, not from these literals.
- **`m_stMCursor.sCursorFrame` producers** (cursor shape selection per hover target) were not
  traced â€” owned by the world-interaction side of CommandProcessor, outside this doc's dialog scope.
