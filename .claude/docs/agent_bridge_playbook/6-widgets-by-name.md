# agent bridge playbook sect. 6 - widgets by name, and the old coordinates as a fallback

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before clicking a menu or dialog control; use `hb_widgets` first, the logical 640x480 coordinates only as a fallback. Section numbers cited inside are the playbook's (the index maps each to its file).*

**Ask the client what is on screen instead of remembering pixels.** `hb_widgets` reports every
interactive control of the active screen and any open dialog - a stable id, the visible label,
LOGICAL bounds, enabled, and a value where it has one - front to back in hit-test order.
`hb_click_widget {id}` resolves that id and clicks its centre IN THE SAME FRAME, so the coordinate
cannot be stale. Both are batchable, so "enumerate, then click Start" is one call.

```
hb_widgets ->
  ui 640x480 - 5 widget(s), front to back (a click resolves the first match)
    screen:login
      login.account   text_field  (231,225 177x18)  "Account"   = botprobe
      login.password  text_field  (231,267 177x18)  "Password"  = ********
      login.remember  checkbox    (231,293 18x17)   "Remember username"  = off
      login.login     button      (238,334 73x19)   "Login"
      login.return    button      (327,334 73x19)   "Return"
```

Notes that save a session:

- **A masked field reports asterisks of the right length**, never the plaintext - enough to prove a
  `set_text` landed, without a live password in a tool result.
- **A disabled widget is REPORTED, and `hb_click_widget` REFUSES it** (`widget is disabled: <id>`).
  "The button is there and dead" and "the button is missing" are different findings. An unknown id
  errors too - a click that silently does nothing is the failure this removes. A widget another surface sits
  over is listed `[COVERED by <owner>]` and `hb_click_widget` refuses it (`widget is covered by ...`) rather than
  clicking whatever is in front; close the cover first.
- **`char_create.preset0..N` carry the archetype NAME**, which kills the old "(205,438) is
  BATTLEMAGE" trap - the measured order is Archer / Battlemage / Mage / Support / Warrior, and it
  comes from server data, so read it rather than assume it.
- `char_create.create` reports `enabled:false` while the name is empty or stat points remain, which
  is exactly the state that used to produce a silently-ignored click.
- **Item slots are widgets now.** `inventory.slot0..N` is one row per carried item (the bag has no fixed grid:
  items float at their own positions, so the index is the order the owner fed them, and the bounds are the item's
  opaque art), labelled with the item's display name. `character_sheet.slot0..10` are the 11 equip slots in layout
  order: `value` names the slot (Head, Body, ...), `label` the worn item, and an empty slot is REPORTED but disabled
  (a drop target, not a source). Both carry `slot` (the index), `item_id` (absent = empty) and `quantity`; the
  `hb_widgets` row ends `slot N item #id xQty` or `slot N empty`. `big_map` / `minimap` have no discrete controls and
  still need coordinates.
- **Settings controls are widgets, in the world and on the front-end Settings screen.** A row is
  `settings.<name>` (`settings.vsync`, `settings.show_stat_values`: its label key minus `settings.row_`); the front-end
  screen adds `settings.cat_<name>` for its sidebar, `settings.back` and, for the scale rows, `_preview`. The Sound
  rows are `settings.sound_<master|ambiance|effect|music|ui>_volume` (a slider) and `..._enabled` (a checkbox: on =
  plays). In the in-world window the footer adds `settings.switch_character`, `settings.logout` and, while a display
  change is staged, `settings.apply`.
- **Optional fields on a widget row.** `visible:false` (only ever reported false): the row is laid out but scrolled out
  of its window's viewport - `hb_widgets` tags it `[HIDDEN]` and `hb_click_widget` REFUSES it (`widget is scrolled out
  of view: <id>`) with a hint to scroll first (`hb_wheel` over the window, then re-list). A slider reports `track` and
  `thumb` rects (a click on the rail jumps to that step) and its `value`. A dropdown reports `options`, `selected`
  and `value` (the selected text), and while its list is OPEN `option_rects` with `option_first` (the index of
  `option_rects[0]`: only the rows the open list shows). Aim at an option's rect to pick it. **While the list is open
  every shown row is also a widget of its own, `<dropdown id>.option<N>` (N = the option index), kind `list_item`, label
  the option text, value `on` for the selected one: `hb_click_widget {id:"<dropdown id>.option2"}`** (HB-0718).
  `hb_widgets` filters: `screen` (owner substring), `prefix` (id prefix), `contains` (id or label substring).
- **Inventory slots carry an `aim` point (HB-0718).** A bag item floats at its own position and a press picks by the
  art's opaque pixels, so the slot's `x y w h` box can hold transparent pixels where a press grabs the WINDOW. `aim` is
  `{x,y}` (logical) on a solid pixel the real pick resolves to that item; `hb_drag_slot {from:"slot3", to_x, to_y}`
  (or `to_widget`) presses there, moves in legs and releases. No `aim` = no pixel of the art reaches it (covered).
- **`npc_dialogue.*` ids** (HB-0361): `offering<N>`, `choice<N>`, `back` and `leave`. A way back is always `back`
  - the talk root's local Back and an answer node's authored "(back)" choice alike - and `choice<N>` is never the back
  button, so `npc_dialogue.back` is the same id on every node that has one (a second way back would be `back1`). Before
  this, `choice0` BECAME the back button on an answer node and `back` did not exist there; a test written to that
  shifting id is stale.
- Widgets cover UI only. In-world targeting is `space:"window"` + `hb_probe`; a creature is not a
  widget.

### The old coordinates (LOGICAL 640x480) - fallback only

Kept because `hb_widgets` needs a running client and these do not, and because they cross-check a
widget report. Verified 2026-09-05 to agree with it: `login.account` centre resolves to (319,234)
and `char_select.slot0` to (136,142), matching the figures below exactly.

- **login_screen**: account field ~(320,234), password ~(320,276), Login button ~(274,343) or `Enter`;
  Return ~(377,343) or `Escape`.
- **character_select_screen**: character slot 0 ~(136,142) (grid is 3 cols x 2 rows); nav buttons row at
  y=447: Start 72, New Character 196, Delete 320, Change Password 444, Log Out 568.
- **character_create_screen**: name field ~(245,117); archetype presets in the form-panel bottom band
  (order comes from server data - VERIFY visually, do not assume); Create ~(434,438), Cancel ~(524,438).
- **account_create_screen**: fields x-centre 460, tops y 146/194/242/290 (account/password/confirm/email);
  Create ~(374,382), Clear ~(460,382), Cancel ~(546,382).

In-world, do NOT use hardcoded logical coords - use `space:"window"` + `hb_probe`.

## Gotchas

*Moved here from sect. 7 (HB-0703): the stale-bounds gotcha.*

- **`hb_widgets` can report STALE BOUNDS for a dialog that re-centres.** Measured 2026-09-06: the
  Spell Book was reported at logical (315,91) while it was actually drawn at ~(707,131). The hit area
  follows the DRAWING, not the report, so `hb_click_widget` on a row silently no-ops - it returns
  `ok`, nothing happens, and a `hb_wait_for` on the effect it should have produced then times out and
  reads as "the arm never landed". It cost a large share of one agent's verification budget. If a
  widget click does nothing, screenshot and compare the drawn position against the reported one
  before believing the report.
