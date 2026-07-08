# client-ui â€” dialog framework, HUD, chat, and drag-drop UI of the original client

Refined/verified analysis of the in-game UI layer of `reference/original/Client/Game.cpp` (Snoopy/Diuuude
3.51/3.82-lineage client, ~44k lines). Verified field-by-field against source 2026-06-10; see the
**verification log** at the end for what was checked, what was wrong, and what remains open.

**Coordinate convention:** everything here is in **800Ã—600 screen space** unless stated otherwise.
The 640Ã—480 game view is centered at offset `SCREENX 80` / `SCREENY 60`
(`reference/original/Client/GlobalDef.h:28-29`). Where a coordinate has the offset baked in, the raw source
expression is given so the remake can normalize to its **true 640Ã—480, origin-(0,0)** window
(per `design/decisions.md` rendering direction).

**Scope tags** (per `design/decisions.md` scope directive): each subsystem is tagged
`core-logic` (1999-standard, bug-for-bug fidelity), `fork-addition (cut candidate)` (non-standard
fork extra â€” tagged, not yet decided), or `replace-with-modern` (rebuilt from scratch). The
fork-addition and replace sections are gathered at the end (Â§13, Â§14). The body leads with the
core, portable UI logic.

Companion docs: `reference/analysis/rendering.md` (blits, blends, fonts), `reference/analysis/refined/...`,
`design/decisions.md` (porting rules).

---

## 1. coordinate spaces and the y=547 HUD boundary  â€” core-logic (geometry is fork-shifted)

Three UI coordinate facts the remake must internalize:

| fact | value | source |
|---|---|---|
| display mode | 800Ã—600Ã—16 | `Client/DXC_ddraw.cpp` (mode set) |
| game view | 640Ã—480 at origin (80,60), i.e. x 80..720, y 60..540 | `GlobalDef.h:28-29`, baked into literals everywhere |
| HUD strip (icon panel, dialog 30) | y = 548..600, full width 0..799 | `Game.cpp:420-423` |
| shadow clip ceiling | sprite shadows clipped to `x<799 && y<547` | `Sprite.cpp:682, :700` |
| guide-map snap floor | minimap may not go below `547 - 128` | `Game.cpp:31368, :28526, :16491` |
| chat-input shadow box | `DrawShadowBox(0,531,799,549)` | `Game.cpp:30734` |

In this 800Ã—600 build the bottom HUD lives **entirely inside the bottom letterbox band**
(540..600), below the game view. Shadows may spill 7 px past the view bottom (540â†’547) before being
clipped â€” the "7px grace" noted in decisions.md. The vanilla *640Ã—480* HUD position (`yâ‰ˆ434..487`)
survives only as **fossils** that produce the bugs in Â§12 (dialog 29 rect, `bItemDrop_IconPannel`).

`resy`/`resi` = 120 = `2*SCREENY` and `resx` = 80 = `SCREENX`, with `addx` = 10: the Snoopy mod
shifted the HUD down by a *double* Y offset to push it into the bottom band, while X uses
`resx(80)+addx(10)` = 90. These are mod-era fudge constants, not clean view offsets â€” see Â§13 for
the modern re-anchoring direction.

---

## 2. the dialog data model  â€” core-logic

### 2.1 `m_stDialogBoxInfo[61]` (`Game.h:730-752`)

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

Exchange has a side-array `m_stDialogBoxExchangeInfo[8]` (`Game.h:756-760`): per trade-slot
`sV1..sV7, sItemID, dwV1, cStr1[32], cStr2[32]`.

**Modern mapping:** replace the parallel arrays with a `DialogId` enum + `struct Dialog { Rect
bounds; int z; bool open; variant state; }` registry; positions stored in view space; default
geometry in a data table (JSON via assets), not code.

### 2.2 initial geometry table (constructor, `Game.cpp:242-543`)

"init x,y" is the raw source expression; "view x,y" = value minus (80,60) for the remake's
640Ã—480 space. Sizes are hit-test sizes. SCREENX=80, SCREENY=60. **Verified field-by-field against
the constructor; all rows match.**

| id | name (constructor comment) | init x,y (raw) | 800Ã—600 x,y | view x,y | size wÃ—h | line | tag |
|---|---|---|---|---|---|---|---|
| 1 | Character info (F5) | 30+SX, 30+SY | 110,90 | 30,30 | 270Ã—376 | 245 | core |
| 2 | Inventory (F6) | 380+SX, 210+SY | 460,270 | 380,210 | 225Ã—185 | 251 | core |
| 3 | Magic circle (F7) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—328 | 257 | core |
| 4 | Item-drop confirm | 0+SX, 0+SY | 80,60 | 0,0 | 270Ã—105 | 263 | core |
| 5 | under-15 age warning | 0+SX, 0+SY | 80,60 | 0,0 | 310Ã—170 | 269 | core (stubbed) |
| 6 | "battle area" warning | 0+SX, 0+SY | 80,60 | 0,0 | 310Ã—170 | 275 | core |
| 7 | Guild menu | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 281 | core |
| 8 | Guild operation | 337+SX, 57+SY | 417,117 | 337,57 | 295Ã—346 | 287 | core |
| 9 | Guide map (minimap) | 799-128, 0 | 671,0 | â€” (screen-anchored) | 128Ã—128 | 293 | core |
| 10 | Chat history (F9) | 135+SX, 273+SY+SY | 215,393 | 135,333 | 364Ã—162 | 299 | core |
| 11 | Shop sale menu | 70+SX, 50+SY | 150,110 | 70,50 | 258Ã—339 | 305 | core |
| 12 | Level-up settings | 0+SX, 0+SY (re-anchored to dlg1+20,+20 on enable, 16873) | 80,60 | 0,0 | 258Ã—339 | 311 | core |
| 13 | City hall menu | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 317 | core |
| 14 | Bank | 60+SX, 50+SY (sV1=13) | 140,110 | 60,50 | 258Ã—339 | 323 | core |
| 15 | Skill menu (F8) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 330 | core |
| 16 | Magic shop | 30+SX, 30+SY | 110,90 | 30,30 | 304Ã—328 | 336 | core |
| 17 | Drop-amount query | 0+SX, 0+SY (re-anchored to msX-140,msY-70 on use) | 80,60 | 0,0 | 215Ã—87 | 342 | core |
| 18 | Text dialog (scrolling pages) | 20+SX, 65+SY | 100,125 | 20,65 | 258Ã—339 | 348 | core |
| 19 | System menu (F12) | 337+SX, 107+SY | 417,167 | 337,107 | 258Ã—268 | 354 | core (volume rows mod) |
| 20 | NPC action query | 237+SX, 57+SY (re-anchored to msX-117,msY-50, clamp 799-235 / 599-100) | 317,117 | 237,57 | 252Ã—87 | 360 | core |
| 21 | NPC talk | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 366 | core |
| 22 | Map (full map) | 336+SX, 88+SY (resized 290Ã—290 on enable, 16972) | 416,148 | 336,88 | 270Ã—346 | 372 | core |
| 23 | Sell-or-repair item | 337+SX, 57+SY (snaps to dlg11 pos when cType==2, 16983) | 417,117 | 337,57 | 258Ã—339 | 378 | core |
| 24 | Fishing | 193+SX, 241+SY | 273,301 | 193,241 | 263Ã—100 | 384 | core |
| 25 | Noticement / shutdown msg | 162+SX, 40+SY | 242,100 | 162,40 | 315Ã—171 | 390 | core |
| 26 | Manufacture / skill dialog | 100+SX, 60+SY (resize: 195Ã—215 modes 1/2/7/8 (17024); 270Ã—381 modes 3/6 (17049)) | 180,120 | 100,60 | 258Ã—339 | 396 | core |
| 27 | Exchange (multitrade) | 100+SX, 30+SY | 180,90 | 100,30 | 520Ã—357 | 402 | core |
| 28 | Quest | 0+SX, 0+SY (re-anchored to dlg1+20,+20 on enable, 17124) | 80,60 | 0,0 | 258Ã—339 | 408 | core |
| 29 | **Gauge panel (HUD)** | 0, 434 | 0,434 | â€” stale vanilla coords, see Â§12 | 157Ã—53 | 414 | core (geometry fork-shifted) |
| 30 | **Icon panel (HUD)** | 0, 548 | 0,548 | â€” re-anchor | 799Ã—52 | 420 | core (geometry fork-shifted) |
| 31 | Sell list | 170+SX, 70+SY | 250,130 | 170,70 | 258Ã—339 | 426 | core |
| 32 | Party | 0+SX, 0+SY (re-anchored to dlg1+20,+20 on enable, 17132) | 80,60 | 0,0 | 258Ã—339 | 432 | core |
| 33 | Crusade job | 360+SX, 65+SY | 440,125 | 360,65 | 258Ã—339 | 438 | **fork (cut candidate, crusade)** |
| 34 | Item upgrade | 60+SX, 50+SY | 140,110 | 60,50 | 258Ã—339 | 444 | core (majestic branch is fork) |
| 35 | Help (F1/Ctrl+H) | 358+SX, 65+SY | 438,125 | 358,65 | 258Ã—339 | 450 | core |
| 36 | Crusade commander | 20+SX, 20+SY | 100,80 | 20,20 | 310Ã—386 | 456 | **fork (cut candidate, crusade)** |
| 37 | Crusade constructor | 20+SX, 20+SY | 100,80 | 20,20 | 310Ã—386 | 462 | **fork (cut candidate, crusade)** |
| 38 | Crusade soldier | 20+SX, 20+SY | 100,80 | 20,20 | 310Ã—386 | 468 | **fork (cut candidate, crusade)** |
| 39 | "Give item ???" (state holder, **never drawn** â€” confirmed no draw case) | 0+SX, 0+SY | 80,60 | 0,0 | 291Ã—413 | 474 | core (state only) |
| 40 | Slates (3.51) | 100+SX, 60+SY (resized 180Ã—183 on enable, 17225) | 180,120 | 100,60 | 258Ã—339 | 480 | **fork (cut candidate, slate)** |
| 41 | Exchange confirmation | 285+SX, 200+SY | 365,260 | 285,200 | 270Ã—105 | 486 | core |
| 42 | Majestic stat change | 0+SX, 0+SY (re-anchored to dlg12+10,+10 on enable, 17236) | 80,60 | 0,0 | 258Ã—339 | 492 | **fork (cut candidate, majestic)** |
| 44 | Enchant upgrade window | 380, 180 (raw, no SX) | 380,180 | 300,120 | 160Ã—85 | 498 | **fork (cut â€” enchant, decided)** |
| 48 | Mob kill count (F11) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 504 | core |
| 49 | Upgrade all | 185, 100 (raw) | 185,100 | 105,40 | 350Ã—105 | 510 | **fork (cut â€” enchant, decided)** |
| 50 | Resurrection prompt | 185+SX, 100+SY (but enable resets to raw 185,100 â€” see Â§12) | 265,160 | 185,100 | 270Ã—105 | 516 | core |
| 51 | CMD hall menu (Gail/Heldenian) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 522 | **fork (cut candidate, heldenian)** |
| 52 | Repair all (50Cent) | 337+SX, 57+SY | 417,117 | 337,57 | 258Ã—339 | 528 | **fork (cut candidate)** |
| 54 | Enchanting bag | 140, 110 (raw) â€” width later forced to `(short)(265*2.3f)`=609 (43824, 44191) | 140,110 | 60,50 | 258Ã—350 | 534 | **fork (cut â€” enchant, decided)** |
| 58 | Enchanting | 140, 110 (raw) | 140,110 | 60,50 | 258Ã—399 | 540 | **fork (cut â€” enchant, decided)** |
| â€” | 43,45,46,47,53,55,56,57,59,60 | unused slots | | | | | â€” |

---

## 3. open/close, z-order, focus  â€” core-logic

### 3.1 z-order array semantics

- `m_cDialogBoxOrder[i]` holds dialog ids bottomâ†’top; index 58 is the top *regular* slot.
- HUD pinning: constructor sets `m_cDialogBoxOrder[60] = 29; m_cDialogBoxOrder[59] = 30;`
  (`Game.cpp:692-693`). All Enable/Disable order loops run only `0..58` (`i<59`, 17274-17287,
  17433-17442); the game-init reset clears only `0..57` ("58 because 2 last ones already defined",
  4808-4809). So **gauge panel (slot 60) and icon panel (slot 59) are permanently pinned and never
  move**.
- `m_bIsDialogEnabled[29/30]` are *false* â€” draw and click loops test the order array, not the
  enabled flag, so the HUD always draws and always hit-tests.
- Draw order: `DrawDialogBoxs` iterates `i = 0..60` ascending (16622); slot 59 (icon panel) draws,
  then slot 60 (gauge panel) draws last â€” **the HUD is always on top of every regular dialog**, and
  the gauge panel draws on top of the icon panel.
- Hit-test order: all click/focus/drop loops iterate `m_cDialogBoxOrder[60-i]` for `i=0..60`
  (4196-4202, 16047-16052, 16274-16280) â€” top-down; gauge panel (order[60]) is tested first, then
  icon panel (order[59]), then dialogs from top z to bottom.
- `iGetTopDialogBoxIndex()` scans 58..0 (17446-17455) â€” the HUD slots are excluded from
  "top dialog" queries (keyboard/scroll focus).

### 3.2 `EnableDialogBox(iBoxID, cType, sV1, sV2, pString=0)` (`Game.cpp:16811-17288`)

Per-dialog init switch; most cases guard with `if (m_bIsDialogEnabled[id] == false)` so that
re-enabling (which is also how *click-to-front* works) does not reset state. Notable cases:

- **17** (amount query): mode=1, `m_cAmountString` preset via `wsprintf("%d", sV1)`, input field
  started at (sX+40, sY+57), max 11 chars (16909-16925). Re-enable while mode==1 restarts input.
- **12/28/32**: re-anchored to character dialog position +20,+20; **42** to dlg12 +10,+10.
- **26**: modes 1/2 (alchemy/manufacture pick) shrink to 195Ã—215; modes 3/6 (manufacture list) grow
  to 270Ã—381; closes dialogs 17/20/23 (and opening 27 closes 26).
- **16** (magic shop): if magic skill (`m_cSkillMastery[4]`) is 0, opens NPC-talk text 21 with id
  480 instead (17190-17193).
- **20**: unguarded `m_bIsItemDisabled[m_stDialogBoxInfo[20].sV1] = false;` runs on *every* enable,
  including bring-to-front re-enables (16947).
- **52**: unguarded `cMode = cType` â€” every press resets the repair-all dialog to mode 0 (16817-16819).
- **33**: refuses to open when `m_iHP<=0 || !m_bCitizen` (17138).
- Final clamp (17261-17270), skipped for the icon panel (id 30):
  `tmpx=720, tmpy=520; if sY>520 â†’ sY=tmpy+10(530); if sX>720 â†’ sX=720; if sX+w<10 â†’ sX+=20; if sY+h<10 â†’ sY+=20;`
  then the id is moved to the top z slot (remove + compact + append, 17274-17287, loops `i<59`).
- An optional `pString` is copied into `cStr` (17272).
- **Full-map dialog 22 producer:** `EnableDialogBox(22, 0, w1, w2-1)` is called by
  `NotifyMsg_ShowMap` (`Game.cpp:39705-39717`), which reads two WORDs `w1`/`w2` from the server's
  ShowMap notify. `sV1=w1` selects the Newmaps plate; `sV2=w2-1` the sub-index. `w2==0` shows no
  map (event-list message instead). (Notify byte layout is a networking-protocol concern.)

### 3.3 `DisableDialogBox(iBoxID)` (`Game.cpp:17290-17443`)

Cleanup switch: re-enables items staged in the dialog (`m_bIsItemDisabled[...] = false` for
4/5/6/17/20/26/27/31/34/40), ends text input (7/17), frees the for-sale list and resets dialog 39
state (case 11, 17313-17323), refuses to close bank in negative mode (case 14, 17325-17327),
requests `DEF_COMMONTYPE_GETMAGICABILITY` when closing NPC-talk page 500 (case 21, 17340-17343),
resets exchange slots (case 27), Slates full state reset (case 40), majestic stat deltas (case 42).
Then clears the order slot and compacts (17431-17442, loops `i<59`).

### 3.4 focus & right-click close â€” `_iCheckDlgBoxFocus(msX,msY,cButtonSide)` (`Game.cpp:16040-16288`)

Left press (`cButtonSide==1`), top-down over order slots `m_cDialogBoxOrder[60-i]`:

- Bounds test is **inclusive**: `sX <= msX <= sX+sSizeX` (16051-16052). (Click/double-click/drop use
  exclusive `<`/`>` â€” 1 px disagreement at edges; quirk 8.)
- On hit: `EnableDialogBox(id,0,0,0)` (bring to front + side effects above), records drag offsets
  `sDistX/sDistY = ms âˆ’ dialog origin` (16057-16058), then per-dialog:
  - 1: `bDlgBoxPress_Character` may grab an equipped item instead of the dialog (Â§9.3);
  - 2: `bDlgBoxPress_Inventory` may grab an inventory item (Â§9.1);
  - 26: `bDlgBoxPress_SkillDlg` likewise for staged materials;
  - **scrollbar zones** set `bIsScrollSelected=true` and **return âˆ’1** (consume without selecting):
    dlg10 (sX+340..360, sY+22..138); dlg11 mode 0 (sX+240..260, sY+20..330);
    dlg14/15/18/21/48 (sX+240..260, sY+40..320); dlg19 two slider rows
    (sX+126..238, sY+122..138 and sY+139..155 â€” sound/music volume) (16117-16239);
  - a whitelist of ~35 ids sets `cSelectedObjectType=DEF_SELECTEDOBJTYPE_DLGBOX (1)` +
    `sSelectedObjectID=id` â†’ dialog becomes draggable;
  - returns 1 (got a dialog), 0 (none), âˆ’1 (scrollbar).

**Scroll-thumb tracking (verified, gap closed):** for dialogs **10, 11, 14, 15, 18, 21, 48** the
*draw* function, while `cLB!=0` and the dialog is `iGetTopDialogBoxIndex()`, recomputes `sView`
directly from `msY` against the rail rect every frame (dlg14 32613-32619; dlg21 18922-18932;
dlg15 ~36041; dlg18 ~18760; dlg10 19103-19114; dlg48 ~3010). So 14/15/21 **do** track the thumb
while held â€” contrary to the original doc's "only 10/18/48 consume cLB" caveat. `bIsScrollSelected`
is set on grab and cleared in each draw function's `else` (cLB==0) branch (3017, 18786, 18935,
19116, 32622, 35661, 36041, 36834); for 14/15/21/48 the flag is largely vestigial because the
tracking is driven each frame by the live `cLB`+`msY`, not by the flag.

Right press (`cButtonSide==2`, 16271-16287): 300 ms debounce via `m_dwDialogCloseTime`; exclusive
bounds; closes the top-most dialog under the cursor **except** ids 5, 6, 8, 12, 24, 27, 33, 34, 23
(when cModeâ‰¥3), and 32 (when cMode==1 or 3) (16281-16282). Universal "right-click closes a window".

### 3.5 click routing â€” `_bCheckDlgBoxClick` (`Game.cpp:4191-4347`)

Runs on left-button release when not a double click. Top-down hit test (**exclusive** bounds,
4201-4202), then a switch dispatches to `DlgBoxClick_*` for ids 1-8, 11-16, 18-21, 23-28, 30-38,
40-42, 44, 49-52, 54, 58. Ids **without** a click handler: 9 (guide map is double-click only), 10,
17, 22, 29, 39 (10/18/48 handle their scroll clicks inside their draw functions using the live
`cLB` parameter instead). Returns true if any dialog consumed the click â€” the world never sees it.

Double click â€” `_bCheckDlgBoxDoubleClick` (4349-4377): only ids 1 (un-equip), 2 (use item),
9 (walk-to on minimap).

### 3.6 mouse state machine (CommandProcessor, `Game.cpp:31194-31394`)

`m_stMCursor.cPrevStatus` âˆˆ NULL(0)/PRESSED(1)/SELECTED(2)/DRAGGING(3) (`Game.h:134-137`).

- **NULL + LB down:** `_iCheckDlgBoxFocus(...,1)`: 1â†’SELECTED; âˆ’1â†’stay; 0â†’PRESSED (world click).
  Before settling on PRESSED, the inline "Level Up!"/"Restart" HUD text hotspot (msX 725..785,
  i.e. `720+5..780+5`; msY 510..525) is handled (31204-31232): opens dlg12 if `m_iLU_Point>0`;
  if dead and `m_cRestartCount==-1` starts a 5 s restart countdown.
- **NULL + RB down:** `_iCheckDlgBoxFocus(...,2)` (right-click close).
- **SELECTED + LB up:** double click if `(dwTime âˆ’ dwSelectClickTime) < DEF_DOUBLECLICKTIME (300 ms)`
  (`Game.h:142`) **and** the cursor hasn't moved a pixel (`msX==sClickX && msY==sClickY`,
  31253-31254), else single click via `_bCheckDlgBoxClick`; then if an ITEM is selected â†’
  `_bCheckDraggingItemRelease` (31274-31279). Dialogs 12 and 42 bypass the double-click branch
  entirely ("ZeroEoyPnk - Bye delay", 31249-31251).
- **SELECTED + LB held + cursor moved:** â†’ DRAGGING; dragging the icon panel is cancelled
  (`sSelectedObjectID==30` resets to NULL, 31291-31295); active inputs in dlg7/17 are parked in
  mode 20 while dragging (31297-31310).
- **DRAGGING + LB held:** dialog follows `msX âˆ’ sDistX, msY âˆ’ sDistY` (31321-31322) â€” unclamped.
- **DRAGGING + LB up:** dlg7/17 input restored from mode 20 (31333-31348); guide map snaps to a
  screen corner: `sX = (msX<400) ? 0 : 799 âˆ’ sSizeX`, `sY = (msY<273) ? 0 : 547 âˆ’ sSizeY`
  (31350-31371, sSize=128); ITEM selection â†’ `_bCheckDraggingItemRelease`.

Mouse wheel: `m_DInput.m_sZ` is zeroed at the start of `DrawDialogBoxs` (16620) and after each
consumer; scrollables consume it only while they are top dialog: dlg18 `sView -= msZ/60`, dlg10
`sView += msZ/30` (19077), dlg48 `sView -= msZ/60`.

**Modern mapping:** a focused-widget model with capture (SDL3 mouse capture) replaces the implicit
status machine; double-click via OS/click-timestamp with small move tolerance (the exact-pixel rule
is a fidelity quirk â€” ledger). Keep the right-click-close whitelist as data.

---

## 4. master draw â€” `DrawDialogBoxs(msX,msY,msZ,cLB)` (`Game.cpp:16616-16789`)  â€” core-logic

Called near the end of `UpdateScreen_OnGame` (16622 dispatch invoked at 30729), after world+effects
and before the chat input overlay, event list, dragged item ghost, top message and cursor
(30731-30889). Skipped entirely in observer mode (16619). Iterates order slots ascending 0..60 and
dispatches to `DrawDialogBox_*` (draw functions also do hover feedback and some click handling â€”
immediate-mode UI). **No `case 39` exists in the dispatch â€” dialog 39 is never rendered.**

After the loop it draws the **super-attack indicator** (16777-16788; fork â€” see Â§13): if current
weapon skill mastery is 100 and `m_iSuperAttackLeft > 0`, holding ALT additively blits
`ND_ICONPANNEL` (GameDialog.pak sprite 6) frame 3 at (455,560) (`368+resx+7, 440+resy`) and prints
the count via SprFont2 at (465,574) white; with mastery <100 the count prints dark (10,10,10) via
SprFont.

Dialog transparency: `m_bDialogTrans` (toggled by Ctrl+W, 25056-25059; shown in system menu)
makes `DrawNewDialogBox` use `PutTransSprite2` (50/50 mix) instead of `PutSpriteFast`. `bIsNoColorKey`
uses `PutSpriteFastNoColorKey`.

### 4.1 UI sprite sources (load sites `Game.cpp:658-679, 3397-3477`) â€” verified against load calls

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
| DEF_SPRID_INTERFACE_ND_NEWEXCHANGE | 68 | GameDialog.pak / 10 | exchange grid plate |
| DEF_SPRID_INTERFACE_ND_ICONPANNEL2 | 65 | GameDialog2.pak / 6 | **whole bottom HUD** (bg frame 14, icons, bars) |
| DEF_SPRID_INTERFACE_ND_TEXT | 70 | DialogText.pak / 0 | per-dialog title/text plates (frames 0..22) |
| DEF_SPRID_INTERFACE_ND_BUTTON | 71 | DialogText.pak / 1 | buttons, frame pairs (normal, hover) |
| DEF_SPRID_INTERFACE_ND_PARTYSTATUS | 80 | PartySprite.pak / 0 | over-head HP bars (frames 18 bg, 19 fill, 75 px) 29206-29210 |
| DEF_SPRID_INTERFACE_GUIDEMAP | 420 | Telescope.pak (32 spr) at +0..+31, Telescope2.pak (4 spr) at +35.. | minimap images |
| DEF_SPRID_INTERFACE_MONSTER | 50 | monster.pak / 0 | minimap monster-event blip |

The Telescope/Telescope2 load is `MakeSprite("Telescope", GUIDEMAP, 32)` (3475) and
`MakeSprite("Telescope2", GUIDEMAP+35, 4)` (3476). (The "telescope1.pak" reference in the 16476
comment is a stale comment; the load string is "Telescope2".)

Standard button metrics (`Game.h:67-71`): `DEF_BTNSZX 74`, `DEF_BTNSZY 20`, `DEF_LBTNPOSX 30`,
`DEF_RBTNPOSX 154`, `DEF_BTNPOSY 292`. Buttons render as ND_BUTTON frame `n` (idle) / `n+1`
(hover), e.g. 0/1 OK-Cancel right button, 32/33 left button, 18/19 and 2/3 in NPC-talk.

### 4.2 draw-function catalogue

(id â†’ function, line, background plates; geometry beyond Â§2 listed where it matters. Verified the
dispatch list and per-id function pointers; spot-checked geometry on 1,2,10,17,19,29,30,31.)

| id | function (line) | plates (pak frame) | notes |
|---|---|---|---|
| 1 | DrawDialogBox_Character (32648) | ND_TEXT 0 | full stat sheet; stats rows; paper-doll Â§9.3; buttons Quest/Party/LevelUp 74Ã—20 (20798-20812) |
| 2 | DrawDialogBox_Inventory (19505) | ND_INVENTORY 0 | Â§9.1 |
| 3 | DrawDialogBox_Magic (34436) | ND_GAME1 1 + ND_TEXT 7 | spell list, 10 circles; cast on click |
| 4 | DrawDialogBox_ItemDrop (18821) | ND_GAME1 2 | confirm drop; Yes/No buttons at (30,55)/(170,55) (18863-18868) |
| 5 | DrawDialogBox_15AgeMsg (18793) | â€” | stubbed `return;` (Snoopy removed) |
| 6 | DrawDialogBox_WarningMsg (18800) | ND_GAME4 2 | battle-area warning; button at (122,127) |
| 7 | DrawDialogBox_GuildMenu (34035) | ND_GAME2 2 + ND_TEXT 19 | guild create/join; name input at (sX+75, sY+140) max 21 chars |
| 8 | DrawDialogBox_GuildOperation (34322) | ND_GAME2 0 + ND_TEXT 19 | guildsman list ops |
| 9 | DrawDialogBox_GuideMap (16471) | Telescope frames | Â§7 |
| 10 | DrawDialogBox_Chat (19067) | ND_GAME2 4 + ND_TEXT 22 | Â§8.3 |
| 11 | DrawDialogBox_Shop (35619) | ND_GAME2 2 + ND_TEXT 11 | shop list w/ scroll; per-item GetItemName lines |
| 12 | DrawDialogBox_LevelUpSetting (33364) | ND_GAME2 0 + ND_TEXT 2 | +/- stat spinners; step 1, Ctrl=5 (19249-19262) |
| 13 | DrawDialogBox_CityHallMenu (33496) | ND_GAME2 2 + ND_TEXT 18 | citizenship/quests |
| 14 | DrawDialogBox_Bank (32517) | ND_GAME2 2 + ND_TEXT 21 | bank list, scroll rail frame 3 (32609); thumb-tracks cLB (32613) |
| 15 | DrawDialogBox_Skill (35969) | ND_GAME2 0 + ND_TEXT 1 | 24-skill list w/ percent; thumb-tracks cLB |
| 16 | DrawDialogBox_MagicShop (34600) | ND_GAME4 1 + ND_TEXT 14 | spell purchase; circle tabs (20848-20867) |
| 17 | DrawDialogBox_QueryDropItemAmount (35201) | ND_GAME2 5 | amount text (sX+40,sY+57), hint "(0 ~ %d)" |
| 18 | DrawDialogBox_Text (18728) | ND_GAME2 0 (+1 rail, +7 thumb) | 17 visible lines, height 13, rows y+50+i*13; thumb (sX+242, sY+35+ptr), ptr=274*view/(lines-17); first-char codes `_`=white, `;`=dark blue; OK at RBTN |
| 19 | DrawDialogBox_SysMenu (36670) | ND_GAME1 0 + ND_TEXT 6 | detail level y+63; sound/music y+84; whisper/shout y+106; volume knobs frame 8 at sX+130+vol (0..100); transparency y+158; minimap y+180; local time y+204; world name y+41 |
| 20 | DrawDialogBox_NpcActionQuery (34733) | ND_GAME2 5 or 6 | npc name (33,23); give/sell/repair confirm |
| 21 | DrawDialogBox_NpcTalk (18871) | ND_GAME2 2 | scrolling NPC text; thumb-tracks cLB (18922); Next button SprFont (190,270) |
| 22 | DrawDialogBox_Map (22606) | NEWMAPS1..5 0/1 | world maps w/ player blip; per-map inner origin/extent table 22619-22719; blip `(player*sz)/mapSize` |
| 23 | DrawDialogBox_SellorRepairItem (35479) | ND_GAME2 2 + ND_TEXT 11/10 | sell vs repair quote modes |
| 24 | DrawDialogBox_Fishing (34002) | ND_GAME1 2 | "Casting" gauge SprFont (120,150) |
| 25 | DrawDialogBox_ShutDownMsg (34695) | ND_GAME4 2 | server notice/shutdown countdown |
| 26 | DrawDialogBox_SkillDlg (36053) | ND_GAME3 0 + ND_TEXT 8 | manufacture/alchemy/crafting; staged ids sV1..sV6 |
| 27 | DrawDialogBox_Exchange (33796) | ND_NEWEXCHANGE 0 | 4+4 trade grid from `m_stDialogBoxExchangeInfo` |
| 28 | DrawDialogBox_Quest (35246) | ND_GAME2 2 + ND_TEXT 4 | quest status lines y+50.. |
| 29 | DrawDialogBox_GaugePannel (18664) | ICONPANNEL2 12/13/17/18 | Â§6 â€” ignores its own rect entirely |
| 30 | DrawDialogBox_IconPannel (18551) | ICONPANNEL2 14 + icons | Â§5 |
| 31 | DrawDialogBox_SellList (35372) | ND_GAME2 2 + ND_TEXT 11 | 12 rows y+55+i*15 (DEF_MAXSELLLIST=12); row click removes; Sell (30,292), Cancel (154,292) |
| 32 | DrawDialogBox_Party (35016) | ND_GAME2 0 + ND_TEXT 3 | member list from `m_stPartyMember` |
| 33 | DrawDialogBox_CrusadeJob (39855) | ND_GAME2 0 | duty selection â€” **fork** |
| 34 | DrawDialogBox_ItemUpgrade (41510) | ND_GAME2 0 (+ND_GAME3 3 inset) | modes 1 majestic(fork), 2 anim, 3..12 results; cost `iValue*(iValue+6)/8+2` majestic pts |
| 35 | DrawDialogBox_Help (41454) | ND_GAME2 2 | help topic list â†’ opens text dlg 18 |
| 36 | DrawDialogBox_Commander (40544) | ND_TEXT 15 + ND_CRUSADE 21 | map 278Ã—272 at (15,60); coords `(524*dx)/279` â€” **fork** |
| 37 | DrawDialogBox_Constructor (40881) | ND_TEXT 16 + ND_CRUSADE 21 | build-structure placement â€” **fork** |
| 38 | DrawDialogBox_Soldier (41104) | ND_CRUSADE 21 + ND_TEXT 17 | teleport request UI â€” **fork** |
| 40 | DrawDialogBox_Slates (18938) | ND_INVENTORY 4 | 4 slate slots; combine button â€” **fork** |
| 41 | DrawDialogBox_ConfirmExchange (33765) | ND_GAME1 2 | accept/cancel trade |
| 42 | DrawDialogBox_ChangeStatsMajestic (42157) | ND_GAME2 0 + ND_TEXT 2 | majestic respec spinners â€” **fork** |
| 44 | DrawDialogBox_EnchantingUpgrade (43424) | (small plate) | enchant one item â€” **cut (enchant)** |
| 48 | DrawDialogBox_MobKills (2971) | ND_GAME2 2 (+1/+7 scroll) | 18 rows y+45+i*15; cols x+30 name, x+123 progress, x+208 level |
| 49 | DrawDialogBox_EnchantingUpgradeAll (43341) | ND_GAME2 2 + ND_TEXT 10 | mass enchant â€” **cut (enchant)** |
| 50 | DrawDialogBox_Resurect (42674) | ND_GAME1 2 | accept resurrection Y/N |
| 51 | DrawDialogBox_CMDHallMenu (42752) | ND_GAME2 2 | Heldenian teleports â€” **fork** |
| 52 | DrawDialogBox_RepairAll (44364) | ND_GAME2 2 + ND_TEXT 10 | total from `m_stRepairAll[]`, `totalPrice` â€” **fork** |
| 54 | DrawDialogBox_EnchantingBag (43811) | (wide plate) | bag grid (width 609) â€” **cut (enchant)** |
| 58 | DrawDialogBox_Enchanting (43508) | (plate) | enchant stone slot via `bItemDrop_Enchanting` â€” **cut (enchant)** |

---

## 5. bottom HUD â€” icon panel (dialog 30)  â€” core-logic (geometry fork-shifted)

`DrawDialogBox_IconPannel` (`Game.cpp:18551-18662`) + `DlgBoxClick_IconPannel` (17457-17549) +
`bItemDrop_IconPannel` (7500-7515). Internal constants: `resx=80, resy/resi=120, addx=10`.

Background: ICONPANNEL2 frame 14 at (0,548) (18564). Strip rect (0,548)-(799,600).

### 5.1 geometry table (absolute 800Ã—600 px â€” derived from `+resx/+resy/+addx`, verified)

| element | rect / anchor | draw | click action |
|---|---|---|---|
| panel background | (0,548) 799Ã—52 | frame 14 (18564) | swallows all clicks in strip; not draggable (31291-31295) |
| "Level Up!" / "Restart" text | text at (725,510); hotspot (725..785, 510..525) | SprFont2, color cycles `(timeGetTime()/3)%255` on R,G; B=0 (18568/18575) | opens dlg12 if `m_iLU_Point>0`; dead â†’ starts 5 s restart count (31204-31232) â€” handled in CommandProcessor, *not* in DlgBoxClick |
| HP bar | origin (103,557) `=23+resx,437+resy`, 101 px wide | frame 12 width-clipped to `101 âˆ’ HP*101/HPmax` (18674) | â€” |
| HP digits | (160,561) `=80+resx,441+resy` | digit font white w/ 1px black shadow (18683-18684); poisoned: digits at (165,561) tinted `m_wR[5]*11`, plus "Poisoned" SprFont3 at (115,559) (18678-18679) | â€” |
| MP bar | (103,579) `=23+resx,459+resy`, 101 px | frame 12 clipped to `101 âˆ’ MP*101/MPmax` (18693) | â€” |
| MP digits | (160,583) `=80+resx,463+resy` (+1 shadow) | (18695-18696) | â€” |
| SP bar | (227,554) `=147+resx,434+resy`, 167 px | frame 13 clipped to `167 âˆ’ SP*167/SPmax` (18704) | â€” |
| SP digits | (308,555) `=228+resx,435+resy` | (18706-18707) | â€” |
| EXP bar | (0,549) `=0,427+resy+2`, full width | frame 18 clipped to `(expInto*799)/expSpan` clamp [0,799] (18717) | â€” |
| hunger bar | (401,558), vertical | frame 17 clipped to `35 âˆ’ hunger*35/100` (18725) | hover (400..410, msY>552): tooltip `Hunger (%d%%)` with `100âˆ’m_iHungerStatus` (18656-18658) |
| map name + coords | aligned in (220..403) at y=576 `=456+resy` | `"%s (%d,%d)"`, double-printed (0,0,0) shadow + (200,200,120) (18619-18620); Ctrl held â†’ `Rest Exp: %d` (18603-18614) | â€” |
| crusade duty icon **(fork)** | hover region (412..445, 554..595) `=322+resx+addx..355+resx+addx, 434+resi..475+resi` | aresden: hover frame 1 else 2; elvine: hover frame 0 else 15 (18590-18599) | opens 38/37/36 for duty 1/2/3 (17472-17492) |
| combat mode icon | (456..457,560); hover region (452..494, 554..595) `=362+resx+addx..404+resx+addx` | safe-attack: frame 4 at (458,560); combat: frame 5 at (459,560); hover ring frame 16 + tooltip "Safe Attack"/"Attack"/"Peace" (18578-18587) | sends `DEF_COMMONTYPE_TOGGLECOMBATMODE` (17494-17498) |
| Character icon | hover (500..537, 556..598) frame 6 at (502,554) (18624-18627) | click (503..537, 554..595) toggles dlg 1 (17501-17506) |
| Inventory icon | hover (537..574) frame 7 at (538,554) | click (537..574) toggles dlg 2 (17509-17514) |
| Magic icon | hover (574..611) frame 8 at (574,554) | click toggles dlg 3 (17517-17522) |
| Skills icon | hover (611..648) frame 9 at (612,554) | click toggles dlg 15 (17525-17532) |
| Chat-log icon | hover (648..685) frame 10 at (648,554) | click toggles dlg 10 (17535-17540) |
| System icon | hover (685..721) frame 11 at (686,554) | click toggles dlg 19 (17543-17548) |

The menu-icon hover band is `msY > 436+resy (556) && msY < 478+resy (598)` (18622); clicks use
`434+resi (554) < msY < 475+resi (595)` (17501-17548) â€” a 2 px vertical mismatch (quirk 7). The
hover X for Character is `410+resx+addx (500)`; the click X is `413+resx+addx (503)` (quirk 7).
All icon hovers also print a tooltip at (msXâˆ’10, msYâˆ’20) (or âˆ’20,âˆ’20 for "System Menu") in
RGB(250,250,220) (18627 etc.).

Item drop onto the panel (`bItemDrop_IconPannel`, 7500-7515): hitboxes (453..486, 440..475) â†’ drop
into inventory at a random slot, and (425..448, 440..475) â†’ equip. **These are vanilla 640Ã—480
coordinates; the panel starts at y=548 in this build, so yâˆˆ(440,475) is unreachable â€” dead code**
(quirk 2).

**Modern mapping:** one HUD component with named child widgets and data-driven rects; bar fill via
`SDL_RenderTexture` with a src-rect width = `filledPx` (equivalent of `PutSpriteFastWidth`,
`Sprite.cpp:520-620` â€” plain colorkey blit with clipped width/height). The original draws the
*empty/depletion* overlay with width = missing fraction; the remake should draw the fill directly.
Verify against the oracle that frames 12/13/17/18 are depletion overlays drawn from the bar origin
(see open questions â€” pak not frame-dumped).

---

## 6. bottom HUD â€” gauge panel (dialog 29) formulas  â€” core-logic

`DrawDialogBox_GaugePannel()` (`Game.cpp:18664-18726`) ignores `m_stDialogBoxInfo[29]` completely
and draws at hardcoded `resx/resy` offsets (positions in Â§5.1). **All formulas verified field-by-
field against 18669-18725:**

```
HPmax = Vit*3 + Level*2 + (Str + AngelicStr)/2          // 18669
if (HP > HPmax) HP = HPmax;                              // 18670  â† display clamps the live stat!
hpEmptyPx = clamp(101 - HP*101/HPmax, 0, 101)           // 18671-18673 â†’ PutSpriteFastWidth frame 12

MPmax = (Mag + AngelicMag)*2 + Level*2 + (Int + AngelicInt)/2   // 18688 (+ clamp write-back 18689)
mpEmptyPx = clamp(101 - MP*101/MPmax, 0, 101)                   // 18690-18692 â†’ frame 12

SPmax = Level*2 + (Str + AngelicStr)*2                   // 18699 (+ clamp write-back 18700)
spEmptyPx = clamp(167 - SP*167/SPmax, 0, 167)            // 18701-18703 â†’ frame 13

expSpan  = iGetLevelExp(L+1) - iGetLevelExp(L)           // 18711
expInto  = m_iExp - iGetLevelExp(L)                      // 18713 (DWORD; underflows if exp < level base)
expPx    = clamp(expInto*799/expSpan, 0, 799)            // 18714-18716 â†’ frame 18
                                                         // 18718: `uTemp = uTemp - iMaxPoint3;` is dead

hungerPx = clamp(35 - hunger*35/100, 0, 35)              // 18722-18724 (vertical) â†’ frame 17, x=401 y=558
```

These HP/MP/SP max formulas duplicate the character-sheet formulas (32708, 32713, 32718). `Angelic*`
terms are a fork addition (Angels, Snoopy 3.82) â€” see Â§13; vanilla 1999 has `Vit*3 + Level*2 + Str/2`
etc. In the remake the **base** formula belongs in `shared/game` (same formula server-side); the
Angelic terms become a tagged opt-in.

---

## 7. guide map (dialog 9) and full map (dialog 22)  â€” core-logic

Guide map (`DrawDialogBox_GuideMap`, 16471-16614): 128Ã—128, screen-anchored. Draw clamps a *copy* of
the position (`sX<20â†’0`, `sX>800-128-20â†’800-128`, same for y vs `547-128`) without writing back
(16488-16491). A 2 px gray border (50,50,50) is drawn with `PutPixel` loops (16492-16505). Two modes
(`m_bZoomMap`, toggled by keypad +/âˆ’, 25162-25166):

- **zoomed:** blits a 128Ã—128 window of the full-res map sprite centered on the player
  (`PutShiftSpriteFast`, or `PutShiftTransSprite2` when transparent, 16513-16514), player marker =
  ND_CRUSADE frame 37 at the player's pixel (16515);
- **overview:** whole map scaled into 128 px; **both axes divide by `m_sMapSizeX`**
  (`shX=(pX*128)/sizeX; shY=(pY*128)/sizeX;` 16529-16530) â€” correct only for square maps (quirk 5).

Monster-event blip: `monster.pak` frame `m_sMonsterID` blinks (`(t%500)<370`) for 30 s
(16517-16520). Hover prints `"x, y"` map coords, replaced by hardcoded landmark names for map
indices 11 (aresden), 3 (elvine), 5/6 (farms) (16566-16611). Double-click = walk/run command to
clicked tile (`DlbBoxDoubleClick_GuideMap`, 28514-28549, same sizeX-for-Y bug at 28538-28539).
Sprite ids: `DEF_SPRID_INTERFACE_GUIDEMAP + m_cMapIndex + 1` (Telescope, maps 0..30) and `+35..`
for Heldenian maps â‰¥35 (16472-16482).

Full map (dialog 22): static Newmaps plates with per-map inset origin/extent (table at 22619-22719);
player blip at `(player * extent) / mapSize` and SprFont3 coordinate text (22738). The plate is
selected by `sV1`/`sV2`, produced by `NotifyMsg_ShowMap` (Â§3.2).

---

## 8. chat, text input, and text rendering  â€” core-logic

### 8.1 input line

- Enter (when no input active) starts input at **(10,532)**, buffer `m_cChatMsg[64]` (30646-30661,
  `Game.h:1053`); if the previous message started with `! @ # $ ^` the prefix is pre-seeded
  (30647-30656). Enter again ends input, rate-limits 700 ms (30668), runs the curse filter
  `m_curse.ConvertString` (30671), checks IME validity for `!`/`~` messages (30673-30674), and sends
  `MSGID_COMMAND_CHATMSG` (30676).
- While typing, a darken box `DrawShadowBox(0,531,799,549)` is drawn under the text unless the
  guild-name (dlg7 cMode==1) or amount (dlg17 cMode==1) inputs own the focus (30731-30734).
- `StartInputString(x,y,maxLen,buffer,bIsHide)` (18106-18129): stores pos/len/buffer; with
  `DEF_USING_WIN_IME` creates a hidden RichEdit window for IME composition (compiled out in this
  build). `ShowReceivedString` (18071-18095) draws the live buffer with 3 black offsets + white,
  appends a blinking `_` caret (`(G_dwGlobalTime%400) < 210`, 18089), `*`-masks when hiding.
- VK_END recalls `m_cBackupChatMsg` (25236-25245); Ctrl+T = whisper helper `/to <name>`
  (25131-25160); arrow-up cycles stored whisper targets.

### 8.2 over-head chat bubbles

`ChatMsgHandler` (14423-14527): packet = objectID(WORD), x, y(short), name[10], msgType(char),
text. Filters: ignore list (`bCheckExID`), IME validity for types 0/2/3, whisper off (type 20),
shout off (types 2/3). The text is word-wrapped to â‰¤305 px via GDI text measurement
(`iGetTextLengthLoc`, 14480) with a Korean double-byte parity fix, pushed into the 80-entry scroll
list (newest at [0], 14410-14421), and attached to the map object (`bSetChatMsgOwner`, 14515).
Non-normal types also echo into the event list when dialog 10 is closed (14520-14524).

Bubble lifetimes (`ReleaseTimeoverChatMsg`, 14529-14561): types 1..20 â†’ `DEF_CHATTIMEOUT_A` 4000 ms;
21..40 â†’ B 500 ms; 41..60 â†’ C 2000 ms; others â†’ A (`Game.h:86-88`).

`DrawChatMsgs(-100,0,800,600)` (17553-17594) draws boxed types (41,42,21,22,23) first, then plain
types. `DrawChatMsgBox` (19751-19900+): splits into 3 lines of 20 chars (Korean-aware), width
estimate 4 px/ASCII, 5 px/double-byte pair (19829-19837); type 1 white, 20 yellow (after a 650 ms
delay), 41/42 red (42 delayed); types 21..23 use the outlined sprite font with `iFontSize = 23âˆ’type`
bank selection (19880).

### 8.3 chat history dialog (10)

Plates GAME2 frame 4 + TEXT frame 22 (19073-19074). Shows 8 lines bottom-up at
`(sX+25, sY+127 âˆ’ i*13)`; **color selected by `m_pChatScrollList[]->m_dwTime`** (used as a type
field): 0 (230,230,230), 1 (130,200,130), 2 (255,130,130), 3 (130,130,255), 4 (230,230,130),
10 (180,255,180), 20 (150,150,170) (19093-19099). Scroll thumb GAME2 frame 7 at
`(sX+346, sY+33 + 105 âˆ’ 105*view/72)` (19083-19088, `DEF_MAXCHATSCROLLMSGS-8 = 72`); click zones:
rail (336..361, 28..140) maps linearly, (336..361, 18..28) jumps oldest (view=72),
(336..361, 140..163) jumps newest (view=0) (19104-19114). Wheel: `view += msZ/30` (19077). Ctrl+T on
a visible row (sX+20..360, sY+35..139, row `(139âˆ’msY+sY)/13`) whispers to that line's speaker
(25131-25151).

### 8.4 event list and top message

`AddEventList(text, color, bDupAllow=false)` (5518-5542): two 6-slot FIFO histories (newest written
at index [5], shift toward [0]) â€” color **10** goes to `m_stEventHistory2` ("system/item" feed),
everything else to `m_stEventHistory` (game events); a duplicate of the current newest line
(`m_stEventHistory[5]`) is suppressed unless `bDupAllow`. `ShowEventList` (39973-40034): history1 at
(10, 10+i*15), history2 at (10, 322+i*15+120) = (10, 442+i*15), 5000 ms expiry; plus the
"skill in use" notice at (411,388) (`440âˆ’29, 440âˆ’52`) while `m_bSkillUsingStatus` (40029-40032).

Event-list color map (39979-40027): 0 â†’ RGB(225,225,225), 1 (130,255,130), 2 (255,130,130),
3 (130,130,255), 4 (230,230,130), 10 (180,255,180), 20 (150,150,170). **NB:** this differs from the
chat-history map (Â§8.3) only for color 0 â€” event list uses (225,225,225), chat history uses
(230,230,230). (The original doc claimed the maps were identical; they are not, for color 0.)

`SetTopMsg/DrawTopMsg` (18528-18548): full-width shadow box (0,0)-(799,30), yellow centered text
blinking on a 250 ms cadence, expires after `iLastSec` seconds.

### 8.5 text rendering primitives

- **GDI path:** `PutString` family (7981-8046) â€” `DXC_ddraw::TextOut` on the locked backbuffer DC
  with the global font `Tahoma 16px` (`DXC_ddraw.cpp:172`, selected at :584); outline style
  `cBGtype 1` = 3 offset black passes; `PutString2` = 3-offset black + color; `PutAlignedString` =
  GDI `DrawText` centered with `DT_CENTER|DT_NOCLIP|DT_WORDBREAK|DT_NOPREFIX` (`DXC_ddraw.cpp:594`).
- **Sprite fonts:** `PutString_SprFont` (7857, FONT1, ASCII 33..122, advance table `__cSpace[]`,
  default 5), `PutString_SprFont2` (7879, bold, double-offset), `PutString_SprFont3` (7905,
  SPRFONTS2 with 95-glyph banks via `iType` (`iAdd=95*iType`), or FONT2 when `iType==-1`; per-glyph
  advance from `m_stBrush[].szx`), `PutString_SprNum` (7960, ADDINTERFACE frames 6..15, advance
  `__cSpace2[]={6,4,6,6,6,6,6,6,6,6}`, additive blends for glow).
- **Quirk:** `PutString_SprFont` passing pure black (0,0,0) draws the *uncolored* (white) glyph,
  because black means "no tint" (7870-7872) â€” callers wanting black use (10,10,10)/(1,1,8).

**Modern mapping:** replace GDI text with a pre-rasterized bitmap font atlas (the original FONTS/
*.FNT or a baked TTF) rendered through the sprite path; keep the sprite fonts as plain atlases. The
IME RichEdit hack maps to `SDL_StartTextInput` + `SDL_EVENT_TEXT_INPUT/TEXT_EDITING`.
Word-wrap-by-measurement maps to font atlas metrics. Chat/event lists become ring buffers.

---

## 9. inventory / equipment drag-drop flow  â€” core-logic

### 9.1 inventory dialog (2) layout & item picking

- Background ND_INVENTORY frame 0. Items render at `(sX+32+item.sX, sY+44+item.sY)` with pack
  sprites `DEF_SPRID_ITEMPACK_PIVOTPOINT(300)+m_sSprite` frame `m_sSpriteFrame` (19521-19553); new
  items spawn at item pos (40,30) (16332-16333). Color tint: weapons (`EquipPos` L/R/two-hand) use
  the `m_wWR/WG/WB` weapon palette, everything else `m_wR/G/B` (palettes built at 702-726), applied
  as `PutSpriteRGB(... m_wR[c]-m_wR[0] ...)` deltas. Items "disabled" (pending server op or staged
  in another dialog) draw 50 % translucent (`PutTransSprite2`/`PutTransSpriteRGB`).
- Stack counts for CONSUME/ARROW types print comma-formatted at `(sX+39+item.sX, sY+51+item.sY)`
  gray (200,200,200) (19555-19559).
- Buttons on the plate: (sX+23..76, sY+172..184) â†’ item-upgrade dialog 34 mode 5; (sX+140..212,
  sY+172..184) â†’ manufacture dialog 26 mode 3; both have hover overlays ND_INVENTORY frames 1/2
  (19561-19566).
- Picking (`bDlgBoxPress_Inventory`, 4380-4427): blocked while dialogs 17 or 4 are open; iterates
  `m_cItemOrder[]` from topmost; per item gets the *frame bounding box* (`_GetSpriteRect`) then a
  pixel-exact `_bCheckCollison`; on hit moves the item to the top of the order (`_SetItemOrder`,
  4429-4452), and either fulfils a pending "pointing mode" item-target command (4411-4417) or
  starts a drag (`cSelectedObjectType=ITEM, sSelectedObjectID=itemId, sDistX = msX - bound.left +
  pivotX`, 4419-4423).

### 9.2 drag ghost & drag tooltip

While `cSelectedObjectType==ITEM`, `UpdateScreen_OnGame` draws the item sprite at
`(msX âˆ’ sDistX, msY âˆ’ sDistY)` with its tint (30741-30759) and a floating tooltip below the cursor
(30761-30808): line 1 = item name at (msX, msY+25) â€” green RGB(0,255,50) if `m_bIsSpecial` else
white; lines 2/3 = attribute strings at +15 each, gray (150,150,150); then conditionally
`Level limit: %d` (only if `sLevelLimit!=0` and attr bit 0 unset), `Weight: %d` (only if equippable
and `wWeight>=1100`, shown as ceil(weight/100)), `LifeSpan: %d/%d` (any equippable); if exactly one
extra line was shown, a count of identical items in the pack (`Total: %d`) prints at (msX, msY+40)
(30798-30808).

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
| 1 character | bItemDrop_Character (36862) â†’ ItemEquipHandler (41989) | client-side checks: not equipped, equip pos != NONE, lifespan>0, `weight/100 <= Str+AngelicStr`, level limit (skipped for completed customs, attr bit 0), no skill in use, gender limit; then `DEF_COMMONTYPE_EQUIPITEM`, optimistic local equip + mutual-exclusion releases (two-hand vs L/R hand, fullbody vs 6 body slots, 42035-42060), angelic pendant stat side effects (42066-42081, fork) |
| 2 inventory | bItemDrop_Inventory (36866) | repositions item: `dX=clamp(msX-sX-32-distX, 0,170)`, `dY=clamp(msY-sY-44-distY, -10,95)` (36878-36883); sends `MSGID_REQUEST_SETITEMPOS`; **Shift held = move all stacks with the same name to the same spot** (36893-36901); if the item was equipped this is the un-equip path |
| 14 bank | bItemDrop_Bank (37010) | refuses while dialogs 17/20(modes 1-2)/23/4 are open; stacks >1 open amount dialog 17 with `sV3=1002`; else `DEF_COMMONTYPE_GIVEITEMTOCHAR` to the warehouse NPC stored in dlg39.sV4/sV5/sV6; bank cap `DEF_MAXBANKITEMS-1`=120 |
| 26 skill dialog | bItemDrop_SkillDialog (37049) | stage materials into sV1..sV6 |
| 27 exchange | bItemDrop_ExchangeDialog | stacks open dlg17 `sV3=1000`; else `DEF_COMMONTYPE_SETEXCHANGEITEM` |
| 30 icon panel | bItemDrop_IconPannel (7500) | dead code in this build (quirk 2) |
| 31 sell list | bItemDrop_SellList (36932) | rejects Gold, lifespan==0, dupes; stacks open dlg17 `sV3=1001`; else append to `m_stSellItemList` (12 max) |
| 34 upgrade | bItemDrop_ItemUpgrade (36985) | slot the item (modes 1/6), disable in pack |
| 40 slates | bItemDrop_Slates | slate slots (fork) |
| 58 enchanting | bItemDrop_Enchanting (4513) | slot the item (cut â€” enchant) |
| none (world) | bItemDrop_ExternalScreen (4532-4667) | see below |

`bItemDrop_ExternalScreen`: if the cursor is over another character/NPC within 8 tiles, stacks>1 open
amount dialog 17 (pre-filled with target name and `sV3=ownerType`), single items open the
give-confirmation dialog 20 (mode 1 player / 2 shop-repair NPCs 15,24 / 3 warehouse NPC 20),
positioned at `clamp(msX-117, 0, 799-235), clamp(msY-50, 0, 599-100)`; other NPC types send
`GIVEITEMTOCHAR` immediately. Not over an object: stacks open dialog 17 (drop amount); singles either
send `DEF_COMMONTYPE_ITEMDROP` directly or, if the item name is in the drop-history list
(`_ItemDropHistory` â€” valuables), open confirm dialog 4 first (4650-4664). In every path the item is
grayed (`m_bIsItemDisabled=true`) until the server answers.

The Enter-key handler of dialog 17 (30491-30644) routes the typed amount to the right verb: give to
char/NPC, exchange slot (`sV3==1000`), sell list (`1001`), bank deposit (`1002`), or plain drop
(`sV1==0`).

### 9.5 double-click in inventory (28551-28630+)

Pixel-precise top-down item search, then: blacksmith repair page (`dlg11 && !dlg23 &&
dlg39.sV3==24`, 28581) â†’ repair request; bank open â†’ deposit; sell-list open â†’ stage sale; upgrade
open â†’ slot item; enchanting open â†’ slot; else for usable types (USE_DEPLETE, USE_PERM, ARROW, EAT)
sends `DEF_COMMONTYPE_REQ_USEITEM` (scroll types blocked for 10 s after taking damage, 28613-28623).

**Modern mapping:** a `DragContext{itemId, hotspot, originSlot}` plus drop-target interfaces on UI
components; **optimistic equip/release must be preserved exactly** (the server echoes corrections) â€”
ledger note that the client mutates equip state before the server confirms.

---

## 10. item tooltip text â€” `GetItemName` (30133-30277, overload 30279+)  â€” core-logic

Output is up to 3 strings (also sets the global `m_bIsSpecial` that turns the name green). **Attribute
decoding verified bit-for-bit against 30181-30276:**

1. **display name** (replaced via `m_pItemNameList` originNameâ†’name mapping, 30144-30149); ~30
   hardcoded name-prefix `memcmp` checks set `m_bIsSpecial` (30151-30180).
2. **attr bit 0** (`dwAttribute & 0x00000001`) = custom/crafted item: name goes alone on line 1 and
   line 2 becomes `Purity: %d%%` (MATERIAL type, `sItemSpecEffectValue2`) or `Completion: +%d`
   (`sItemSpecEffectValue2`, **+100 except LFINGER** which omits the +100) (30181-30192); otherwise
   stacks >1 prefix the count (`"%d %s"`).
3. **magic affixes** from `dwAttribute & 0x00F0F000` (30200-30260):
   `type1=(attr>>20)&0xF, value1=(attr>>16)&0xF, type2=(attr>>12)&0xF, value2=(attr>>8)&0xF`.
   - **type1** prepends a prefix word (case 1 Critical, 2 Poisoning, 3 Righteous, 5 Agile, â€¦ 30209)
     and line 2 (`pStr2`) gets its effect (30227-30240): case 1 `Critical Hit Damage +v1`,
     2 `Poison Damage +v1*5`, 3/4 empty, 5 `Attack Speed -1` (fixed), 6 `+v1*4`, 7 fixed string,
     8 `+v1*7`, 9 fixed string, 10 `+v1*3`, 11 `+v1`, 12 `+v1`.
   - **type2** fills line 3 (`pStr3`, 30246-30257): cases 1-7 `Ã—7`, case 8 `Ã—3`, case 9 `Ã—3`,
     case 10 `Ã—1`, case 11 `Ã—10`, case 12 `Ã—10`.
4. **upgrade level** `(attr>>28)&0xF` appended as `+N` â€” merging with an existing trailing `+n` by
   *string parsing* (`pStr1[strlen-2]=='+'`, `atoi` of the last char, 30262-30276).

**Quirk:** `ZeroMemory(pStr1, sizeof(pStr1))` on `char*` params zeroes only `sizeof(char*)`=4 bytes
(30140-30142) â€” works by accident because callers only test `strlen()` and byte 0 is always cleared.

**Modern mapping:** `shared/game` attribute decoder returning a struct; tooltip strings via lang.json
format entries. The attribute bit layout must match the server's encoder exactly (server-game-logic).

---

## 11. keyboard shortcuts (in-game)  â€” core-logic (Ctrl+Q is replace-with-modern)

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
| keypad +/âˆ’ | minimap zoom (`m_bZoomMap`) | 25162-25167 |
| Insert / Delete | drink red (sprite 6 frame 1â†’2) / blue (frame 3â†’4) potion | 25177-25234 |
| End | recall last chat line | 25236-25245 |
| Enter | chat input toggle / dialog inputs | 30475-30677 |
| Alt (hold) | super-attack mode flag | 31190-31192 |
| **Ctrl+Q** (`_DEBUG` only) | seeds `/enableadmincommand 147258 ` into chat input (25079-25086) | replace-with-modern (GM) |

---

## 12. quirks and bugs (preserve/fix recommendations feed the ledger)

1. **Stale gauge-panel rect swallows world clicks** *(fix)*. Dialog 29 keeps its vanilla 640Ã—480
   rect (0,434)-(157,487) (414-417) but the gauges are drawn at yâ‰ˆ549..595. Since 29 is permanently
   in z-order (692) and tested *first*, any click in that mid-left rect is consumed: focus re-enables
   29 (no case â†’ no selection) returns 1, and `_bCheckDlgBoxClick` returns true with no handler. A
   157Ã—53 dead zone inside the playfield. The remake must NOT reproduce this.
2. **`bItemDrop_IconPannel` is dead code** *(drop)*. Hitboxes y 440..475 (7507-7514) are vanilla
   640Ã—480; the panel is yâ‰¥548, so both branches are unreachable. Drop-to-equip / drop-to-pack via
   the HUD silently does nothing.
3. **`GetItemName` zeroes 4 bytes, not the buffers** *(fix on port)*. `ZeroMemory(pStr1,
   sizeof(pStr1))` on `char*` = 4 bytes (30140-30142). Port as `std::string`/`std::array`.
4. **Display function mutates game state** *(fix on port)*. `DrawDialogBox_GaugePannel` clamps
   `m_iHP/m_iMP/m_iSP` to the computed maxima while drawing (18670, 18689, 18700). Move clamping out
   of render.
5. **Guide map uses `m_sMapSizeX` for the Y axis** *(fix)* in overview scaling and double-click walk
   targets (16530, 28538-28539) â€” wrong for non-square maps.
6. **Guide-map clamp off-by-one** *(harmless; normalize)*: draw clamps to `800-128` (16490) but the
   drag-release snap and double-click clamp use `799-128` (31359, 28526).
7. **Hover vs click hitbox mismatches on the icon panel** *(fix)*. Character icon hover x 500..537
   (18624) vs click 503..537 (17501); hover y 556..598 (18622) vs click 554..595 (17501-17548).
8. **Inclusive vs exclusive bounds** *(fix)*: focus uses `<=`/`>=` (16051-16052), click/double-
   click/drop use `<`/`>` (4201-4202) â€” clicks exactly on a dialog edge select but don't dispatch.
9. **Press-to-front side effects** *(fix)*. Clicking any dialog calls `EnableDialogBox(id,0,0,0)`
   (16053). Unguarded cases re-run on every press: dialog 20 re-enables the given item
   (`m_bIsItemDisabled[sV1]=false`, 16947); dialog 52 resets mode to 0 (16817-16819); the default
   branch kills active text input (`EndInputString`, 17254).
10. **Dead `else if` in EnableDialogBox case 34** *(drop)*: both branches test
    `m_bIsDialogEnabled[34]==false` (17148, 17154) â€” the stone-counting branch is unreachable.
11. **Dialog 50 enable drops the screen offset** *(fix)*. Init pos `185+SX, 100+SY` (516-517) but
    `EnableDialogBox` case 50 resets to raw (185,100) (17245-17246) â€” opens 80/60 px up-left. Same
    family: 44/49/54/58 are initialized with no SCREENX (498-541) â€” fork-era absolute coords.
12. **Order slots 59/60 are write-protected by loop bounds, not by design** *(harmless; redesign)*.
    Enable/Disable compact only 0..58; if 61 dialogs were ever opened the append loop (17283-17287)
    silently drops the overflow.
13. **Duplicated condition** *(harmless)* `(m_bIsDialogEnabled[23]==false) &&
    (m_bIsDialogEnabled[23]==false)` (28581) â€” second was presumably meant to be another dialog.
14. **Double-click unequip mixes two item-id sources** *(fix)*. `DlbBoxDoubleClick_Character` finds
    `cItemID` by pixel collision but operates on `m_stMCursor.sSelectedObjectID` (28484-28510) â€”
    correct only because the preceding press selected the same item; a stale selection can unequip
    the wrong item.
15. **Dialog 20 size vs clamp mismatch** *(fix)*: rect is 252Ã—87 (362-363) but its re-anchor clamps
    with 235Ã—100 (4577-4579, 30544-30546) â€” it can rest 17 px off the right screen edge.
16. **Chat dialog init uses `SCREENY` twice** *(intentional fork hack; re-anchor)* (`273 + SCREENY +
    SCREENY`, 300); its bottom (393+162=555) overlaps the icon panel strip, so the panel (always on
    top) covers its last line if dragged down.
17. **Exp underflow** *(harmless)*: `uTemp = m_iExp âˆ’ iGetLevelExp(m_iLevel)` is DWORD math (18713);
    if exp dips below the level base the bar wraps (clamped to 799). `uTemp = uTemp âˆ’ iMaxPoint3;`
    at 18718 is dead.
18. **Restart double-path** *(fix)*: the "Restart" countdown can be triggered by both the HUD text
    hotspot (31204-31232) and `DlgBoxClick_SysMenu`; the HUD hotspot (725..785, 510..525) overlaps
    the playfield, eating clicks there whenever it is visible.
19. **`PutString_SprFont` color quirk** *(preserve)*: pure black (0,0,0) draws the *uncolored*
    (white) glyph (7870-7872); callers wanting black use (10,10,10)/(1,1,8).
20. **Edge-exact double-click** *(fix with tolerance)*: double-click requires the two clicks at the
    *identical pixel* (31254) â€” high-DPI mice make this unreliable.

---

## 13. fork-additions found in the UI layer (cut candidates â€” tagged, not decided)

Per the scope directive, these are non-standard fork extras. Decided cuts are noted; the rest are
flagged for the user to decide.

- **Enchanting system UI** *(cut â€” already decided)*: dialogs **44/49/54/58**
  (`DrawDialogBox_EnchantingUpgrade/All/Bag/Enchanting`, 43341-44364), `bItemDrop_Enchanting`
  (4513-4530), the (265*2.3f)=609 forced width hack (43824). All four open in absolute coords with no
  SCREENX. Remove entirely.
- **Majestic (MJ) system UI** *(cut candidate)*: dialog **42** (`DrawDialogBox_ChangeStatsMajestic`,
  42157) and the majestic branch of dialog **34** (cost `iValue*(iValue+6)/8+2` majestic points,
  19128-19130). Tied to a fork stat-respec economy.
- **Angels / Angelic stats** *(cut candidate)*: `m_iAngelicStr/Mag/Int` appear in the Â§6 HP/MP/SP
  formulas and the equip weight check (Â§9.4), and angelic-pendant stat side effects on equip
  (42066-42081). Vanilla formulas omit the Angelic terms. If Angels are cut, the formulas revert to
  `Vit*3 + Level*2 + Str/2`, `(Mag*2)+Level*2+Int/2`, `Level*2+Str*2`.
- **Crusade UI** *(cut candidate)*: dialogs **33** (job), **36/37/38** (commander/constructor/
  soldier, 40544-41104, with the crusade overview map and `(524*dx)/279` coordinate mapping), the
  crusade duty icon on the HUD (18590-18601, 17472-17492), ND_CRUSADE map markers (frames 21/37/41/
  42). Crusade is a large fork-era war system.
- **Heldenian UI** *(cut candidate)*: dialog **51** (`DrawDialogBox_CMDHallMenu` / Gail teleports,
  42752) and Telescope2 Heldenian minimaps (maps â‰¥35, 16478-16482).
- **Slates (3.51)** *(cut candidate)*: dialog **40** (`DrawDialogBox_Slates`, 18938), `bItemDrop_
  Slates`, ND_INVENTORY frame 4 plate. A Diuuude 3.51 combine minigame.
- **Repair-all ("50Cent")** *(cut candidate)*: dialog **52** (`DrawDialogBox_RepairAll`, 44364) and
  `m_stRepairAll[]` aggregation. A convenience mod.
- **Super-attack indicator** *(cut candidate)*: the ALT-held mastery-100 overlay (16777-16788). Tied
  to the fork super-attack combat extra.
- **Crafting (3.82) UI** *(verify)*: dialog **26** modes 7/8 and the CRAFTING sprite (interface2/3)
  are the Snoopy 3.82 crafting addition; the alchemy/manufacture modes 1/2/3/6 are closer to retail.
  Split when porting.

(Already-decided cuts from decisions.md also present here: **NPC health bars** = the over-head
`ND_PARTYSTATUS` HP bars, Â§4.1 sprite id 80; **ground item names** are drawn in the world layer, not
this doc.)

---

## 14. replace-with-modern systems (logic to preserve, not byte formats)

- **HUD geometry / letterbox** â€” the entire `resx/resy/addx` offset scheme and the 800Ã—600
  letterbox band are a fork presentation choice. The remake is a true 640Ã—480 window; the HUD must
  overlay the playfield (vanilla 1999 anchored at yâ‰ˆ434). **Preserve the logic** (which gauge/icon
  maps to which stat/dialog, the fill math, hover/click semantics); **replace the literals** with a
  single `HudAnchor{x,y}` + data-driven child rects. Quirks 1/2/7/11/16 (the stale-coordinate bugs)
  are fork artifacts and should be fixed, not reproduced.
- **GM/admin entry** â€” the `_DEBUG` Ctrl+Q `/enableadmincommand 147258` chat seed (25079-25086) and
  the admin command channel are replaced by the remake's own admin path (decisions.md). Preserve no
  format; the only surviving logic is "admins toggle a privileged command set."
- **System-menu volume sliders** (dialog 19, sX+126..238 rows) drive DirectSound volume; replace
  with the miniaudio mixer. Preserve the 0..100 range and the two channels (sound/music).
- **Text rendering** â€” GDI `TextOut`/`DrawText` (Â§8.5) is replaced by a font atlas; preserve glyph
  ranges, advances, the 3-offset outline style, and the word-wrap-by-measurement behavior.

---

## verification log

**Method:** every byte-layout/geometry table and control-flow claim re-checked field-by-field
against `reference/original/Client/Game.cpp`, `Game.h`, `GlobalDef.h`, `Sprite.cpp`. ~45 distinct claims
checked.

**Verified correct (sample):**
- SCREENX/SCREENY = 80/60 (`GlobalDef.h:28-29`). âœ“
- Full Â§2.2 constructor geometry table â€” all ~50 rows (positions, sizes, lines) match `Game.cpp:242-543`. âœ“
- HUD pinning `order[60]=29, order[59]=30` (692-693); draw loop `0..60` ascending (16622); focus/
  click loops iterate `order[60-i]` (16047, 4196); `iGetTopDialogBoxIndex` scans 58..0 (17450). âœ“
- Â§6 gauge formulas HP/MP/SP/EXP/hunger and their clamps + write-backs (18669-18725) â€” exact. âœ“
- Â§5.1 every HUD element absolute position re-derived from `+resx(80)/+resy(120)/+addx(10)` â€” all
  match (HP 103,557; MP 103,579; SP 227,554; EXP 0,549; hunger 401,558; icon hovers/clicks). âœ“
- Â§10 `GetItemName` attribute decode: bit 0 custom (+100-except-LFINGER), `0x00F0F000` affix
  shifts, type1/type2 multiplier tables, `(attr>>28)` upgrade merge (30181-30276). âœ“
- Right-click-close whitelist 5/6/8/12/24/27/33/34/23(cModeâ‰¥3)/32(cMode 1|3) + 300 ms debounce
  (16281-16282, 16272). âœ“
- EnableDialogBox notable cases 12/16/17/20/26/33/34/50/52 + final clamp + z-compaction loops
  (16811-17288). âœ“
- Â§3.4 scrollbar focus zones for 10/11/14/15/18/19/21/48 (16117-16239) â€” exact. âœ“
- Mouse state machine NULL/PRESSED/SELECTED/DRAGGING transitions, exact-pixel double-click, dlg30
  drag cancel, dlg7/17 mode-20 parking, guide-map snap (31194-31371). âœ“
- Chat input (10,532), 700 ms limit, prefix pre-seed, shadow box (30646-30734). âœ“
- Chat-history colors + scroll thumb/zones (19067-19116); bubble timeouts A/B/C 4000/500/2000
  (14536-14551). âœ“
- Sprite/font load sites (658-679, 3397-3477) incl. Telescope/Telescope2 and GameDialog2/6. âœ“
- Constants `DEF_BTNSZX/SZY/LBTNPOSX/RBTNPOSX/BTNPOSY`, `DEF_DOUBLECLICKTIME 300`,
  `DEF_CHATTIMEOUT_*`, `DEF_MAXSELLLIST 12`, `DEF_MAXBANKITEMS 121`, cursor/objtype enums
  (`Game.h:67-142`). âœ“
- Shadow clip `<799 && <547` (`Sprite.cpp:682, :700`). âœ“
- Inventory item render offsets `sX+32/sY+44`, count `sX+39/sY+51` gray(200), button rects
  (19505-19566). âœ“
- Super-attack indicator (455,560)/(465,574), ND_ICONPANNEL frame 3 (16777-16788). âœ“

**Errors found and fixed in this refined doc:**
1. **Â§8.4 event-list color map**: the original doc said the event-list color map is "identical to
   Â§8.3" (chat history). It is not â€” event-list color 0 = RGB(225,225,225) (`Game.cpp:39981`),
   chat-history color 0 = RGB(230,230,230) (`Game.cpp:19093`). Corrected in Â§8.4 with the full
   event-list table and an explicit note.
2. **Scroll-thumb tracking understatement**: the original doc (Â§3.4 + open questions) said "only
   10/18/48 visibly consume `cLB`" and listed 14/15/21 as needing runtime verification. Verified in
   source that dialogs **14, 15, 21** also consume `cLB` and recompute `sView` from `msY` every
   frame (`Game.cpp:32613-32619`, ~36041, `18922-18932`). Corrected in Â§3.4; gap closed.

**Gaps closed (were open questions):**
- **Full-map dialog 22 `sV1/sV2` producer**: `NotifyMsg_ShowMap` (`Game.cpp:39705-39717`) reads
  `w1,w2` from the server ShowMap notify and calls `EnableDialogBox(22,0,w1,w2-1)`; `sV1=w1`
  (Newmaps plate), `sV2=w2-1`, `w2==0` shows nothing. Documented in Â§3.2/Â§7.
- **Dialog 39 render path**: confirmed there is **no `case 39`** in the `DrawDialogBoxs` dispatch
  (`Game.cpp:16624-16773`) â€” dialog 39 is a pure state holder, never rendered. Documented in Â§2.2/Â§4.
- **Scroll-thumb drag for 14/15/21/48**: closed (see error #2) â€” all track the thumb while held.

**Not verified (carried forward):**
- GameDialog2.pak frame *image* semantics (HP/MP/SP/hunger/exp depletion fill direction) â€” pak not
  frame-dumped (BMP-only, no PNG remaster).
- DialogText.pak sprite-0 per-frame (ND_TEXT 0..22) image meanings â€” recorded from call sites only.
- The 832Ã—632 PDBGS clip edge cases and on-hardware visual confirmations (rendering doc concerns).
- `m_stMCursor.sCursorFrame` producers (cursor shape per hover target) â€” world-interaction half of
  CommandProcessor, outside this doc's dialog scope.
- Full interior text-row geometry of the largest dialogs (`DrawDialogBox_Shop` 35619, `_Exchange`
  33796, crusade 40544/40881/41104) â€” catalogued at plate/anchor/major-hitbox level only.

---

## open questions (updated)

- **GameDialog2.pak frame semantics.** The HUD reads ICONPANNEL2 frames 0..18; the pak is BMP-only
  and not frame-dumped, so the assumed meanings (12=HP/MP depletion overlay, 13=SP, 17=vertical
  hunger, 18=exp fill, 14=bg) and the bar fill *direction* (left-to-right vs right-to-left) are
  inferred from width math only. Needs a paktool dump + screenshot comparison.
- **Whether `m_pSprite[DEF_SPRID_INTERFACE_ND_ICONPANNEL2]` can be null** (GameDialog2.pak missing):
  the load site checks the file handle (3457-3461) but `DrawDialogBox_IconPannel` calls through
  unconditionally (18564). Vanilla-data clients presumably always ship the pak â€” confirm on the
  asset side.
- **Exact frameâ†’dialog mapping of DialogText.pak sprite 0 (ND_TEXT frames 0..22)** â€” each frame is a
  dialog's title/text plate; recorded from call sites, not image inspection.
- **Dialog 26 modes 7/8 size** â€” assumed 195Ã—215 like modes 1/2 (the crafting/3.82 path at 17072+
  was not fully read); verify the exact sSizeX/sSizeY for the crafting modes.
- **Scroll-thumb sub-pixel behavior** for the now-confirmed 14/15/21 tracking â€” the per-dialog
  rail-rect math differs slightly (dlg14 uses `msX>=sX+230`, the focus grab uses `sX+240`); the
  10 px grab/track X discrepancy is unverified for feel but not load-bearing.
- **Vanilla 1999 geometry.** This is a Snoopy 3.51/3.82 source; the vanilla 640Ã—480 HUD geometry
  (yâ‰ˆ434) survives only as fossils (dialog 29 rect, `bItemDrop_IconPannel`). If the remake targets
  vanilla look at 640Ã—480, the authoritative HUD layout must be reconstructed from GameDialog(2).pak
  frame sizes, not from these mod literals.
- **`m_stMCursor.sCursorFrame` producers** (cursor shape selection per hover target) â€” owned by the
  world-interaction side of CommandProcessor, outside this doc's dialog scope.
