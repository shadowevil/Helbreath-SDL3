# the dialog base: scale scope, chrome, input routing and the widget report (BUILT)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Rationale moved out of `src/client/dialog.cpp` / `dialog.h` comments by the 2026-09-30 wave 3 sweep (batch w3c1,
HB-0168). What the base IS (registry, drag broker, capability sub-bases, `dialog_id`) is
[`ui-window-system.md`](ui-window-system.md); the settings-page press gating is there too. This file is the WHY behind
the base's behaviour._

_Size assessment (documentation_standards sect. 1): KEPT WHOLE. A reader comes with one question about the base
window, but the sections share one vocabulary (the scale scope, the local vs screen space), so a split would cost a
second hop._

## the scale scope and the two coordinate spaces

- **A window renders inside the renderer's scale-about-pivot scope, pivoted on its panel centre.** Events are mapped
  back into the window's UNSCALED local space (`dialog_local_point`), so every hit test runs against native layout
  rects. The forward map (a local rect to the logical screen rect it is drawn at) and the inverse share ONE integer
  pivot helper so the two cannot drift. That matters because the agent bridge's widget report is only ever checked
  against a screenshot: a silently wrong mapping at a non-default UI scale reads as "the button moved", not "the
  report is wrong". The helpers are free functions in one file-local namespace because `dialog` and `dialog_manager`
  both use them and neither owns them. A full-screen window opts out of the UI scale, so its events map at 1.0.
  (`dialog.cpp`.)
- **The forward map must stay OUTSIDE `DEF_CLAUDE_TESTING`.** It was inside, and that broke the RELEASE build (C3861 at
  the call in `dialog_manager::keep_grip_reachable`): the widget report is only one of its two callers, the other is
  ordinary gameplay (keeping a drag grip above the action bar). The guard belongs to the CALLER, never to the helper.
  (`dialog.cpp`.)
- **The scope is applied at EVERY scale, 1.0 included**, because it also snaps sliced chrome to whole WINDOW pixels.
  That keeps tabs, borders and the scrollbar seam-free at non-integer display scales (2.5x at 1600x1200), where edges
  would otherwise land on fractional window pixels. At 1.0 the scaling is the identity and only the snap applies (a
  no-op at integer display scales). Snapping is by edge, as `hud-bar.md` records. (`dialog.cpp`.)
- **Dragging runs in RAW screen coordinates**: the window renders scaled about its centre, so moving the panel N
  logical px moves the drawn window N px, tracking the cursor 1:1. The grab offset is captured raw for the same reason;
  the hit test that starts the drag is in mapped space, the offset is not. (`dialog.cpp`.)
- **Windows are remembered per `dialog_id`.** The position on close is stored and restored on the next open (the
  registry mints a fresh instance each time); a first-ever open keeps `on_open`'s default. The restore is clamped
  (`min_restored_visible`) so a position saved at a wider resolution cannot park the window fully off-screen. (`dialog.cpp`.)

## the drag floor and click-through

The action bar and its floor are in `in-game-screen.md` (hit-test order follows draw order). Three details live here:

- **The floor is applied to the band as DRAWN, not as authored.** A window at a UI scale other than 1.0 renders scaled
  about its own centre, so the authored band and the on-screen one are different rows of pixels; clamping the authored
  one would let the drawn grip sit under the bar at every other scale. (`dialog.cpp`, `keep_grip_reachable`.)
- **A window that draws its OWN art is skipped by the floor.** It has no header strip (the whole panel is the grip), so
  any sliver still above the bar is grabbable and it cannot be stranded. Skipping it also leaves the minimap's corner
  snap alone, which the floor would otherwise fight. (`dialog.cpp`.)
- **The front-most window under the cursor owns a drop and it NEVER falls through** to one it covers. If that window
  is a target that accepts, it consumes the drop; otherwise the drop is rejected right there. The case that made it a
  rule: an inventory refusing a same-bag move must not equip through the Character sheet underneath it. (`dialog.cpp`,
  `dialog_manager::deliver_drop`.)

## chrome

- **The title plate stretches to the title, and a long title widens the panel.** A plate at a fixed share of the panel
  width clipped every long title (the spell book studying at a teacher names that teacher), and clipped INVISIBLY, because
  the dark title ink vanishes into the header bar the moment it leaves the parchment. `dialog::title_content_width`
  returns the plate width with `set_content_size`'s chrome overhead taken back off, so a window that fits itself to its
  content treats the title as one more claimant on the width (the widest of list, strip and title decides the panel).
  The ornate header takes the size cache and a logical HEIGHT rather than a face: a title too wide for the parchment is
  shrunk to fit, only the helper knows that ratio, so only it can ask for an atlas baked at the density the shrunk draw
  lands at. (`dialog.cpp`, `dialog.h`, `content_box.h`.)
- **Content seats just inside the TOP BORDER.** The header straddles ABOVE the panel and does not push content down;
  seating at the top border, not the header height, removes the large gap above the content. (`dialog.cpp`.)
- **A window with its own art has no chrome bands**: the content fills the whole panel, the WHOLE panel is the drag
  band, and there are no tabs. (`dialog.cpp`.)
- **Draw order inside a window**: the content-box close button is DEFERRED until after the scroll view and tabs, so the
  scrollbar and content pass behind it; an open dropdown's popup draws LAST, so it tops the footer and
  the bottom tabs it overlaps. A window with its own background draws no content-box X. (`dialog.cpp`.)
- **A countdown line is ONE substituted `lang.json` entry with a `{}` placeholder**, not a concatenation, so a
  translation can put the number wherever its grammar does (the keep-or-revert confirm). (`dialog.cpp`.)

## seating, fitting and tiers: the small fixed windows

_From the 2026-09-30 wave 3 sweep of `drop_confirm_dialog`, `quantity_dialog`, `entering_dialog`, `resurrect_offer_dialog`,
`revive_dialog`, `bigmap_dialog`, `minimap_dialog`, `inventory_dialog` and `settings_dialog` (batch w3c2)._

- **A window seats itself in `on_open`, against the LIVE window, BEFORE its first render.** A constructor can only centre
  in the 640 default, which sits left of centre once the window is wide, so `on_open` re-centres against `ui_width()` and
  the fixed 480 view height (`center_in`); doing it before the first render is what avoids a one-frame flash at the
  top-left. After that the base owns the position: the whole-window drag and the manager's remembered-position restore.
  **Centre the LOGICAL panel**, because the base scales the window about its centre and a centred logical panel stays
  centred on screen at any UI scale. The Settings-spawned confirm centres the same way.
- **A window's title may resolve in its constructor.** The registry mints a window lazily, when the player opens it, long
  after `lang::load` at boot, so the lookup cannot run early; every titled window relies on the same order.
  (`settings_dialog::settings_dialog`.)
- **A window that fits its content sets a placeholder size in the constructor and sizes for the WORST case in `on_open`.**
  The message is set after the dialog opens, so the panel is sized for a two-line message, the checkbox row and the button
  row (the button row is the widest fixed element). The resurrect offer re-fits on every `set_offer`, because the message
  only exists once the offer arrives and a longer caster name wraps; two lines is what the question needs with a name of
  any reasonable length, and a third would leave a blank band under every ordinary offer.
  (`drop_confirm_dialog::on_open`, `resurrect_offer_dialog::fit`.)
- **The revive window's scroll content is kept comfortably UNDER its interior viewport**, so its `scroll_view` never
  reports overflow and shows no scrollbar; `content_rect` is always the viewport, so the button bottom-anchors.
  (`revive_dialog`.)
- **Which tier a fixed window takes is a decision about what must stay reachable.**
  - The drop confirmation, the quantity picker and the resurrection offer are `notification_dialog`s: MODAL (dim and block)
    with no X, so their buttons are the only way out. The offer's countdown lapse is the one other exit, and it closes
    without answering (`decisions/creatures-and-npcs/combat-identity-and-zones.md`).
  - The "You have died" window is NORMAL-tier and movable, so Settings stays reachable while dead. It has no close button
    and ignores Escape and right-click, so only the Revive button or leaving the world clears it, which makes Revive the
    one control a death test cannot do without. (`revive_dialog`.)
  - The "entering the world" popup is NORMAL-tier, not modal, so Escape still reaches the connecting or failed screen to
    bail out to character select (where Escape goes is `in-game-screen.md`, sect. input ordering). It carries no controls;
    the screen owns its lifetime. Bug 0005 is the earlier report that this popup could strand the player.
- **The quantity picker is ONE instance reconfigured per use.** `configure(prompt, max, confirm_label)` sets the prompt, the
  range [1, max] and the confirm label, and resets the field to `max` (the whole stack). The result callback is set per
  open, so a single instance serves a stack drop, a sell and any later transfer; it fires (confirmed, amount) on OK or
  Enter and (false, 0) on Cancel. Its widget report names the field as the value worth reading back after a stepper
  click, and the steppers report inert at the range ends, which is where a stuck test would otherwise be left guessing.
  (`quantity_dialog`.)

## input routing

- **The wheel is region-aware without extra code.** `scroll_view` takes the wheel only when it overflows AND the cursor
  is over its viewport, which excludes the fixed header and footer bands. Anything else falls through to the page
  handler: a window with its own nested scroll region, a fixed band whose wheel means something else (the spell book's
  circle strip), or a list too short to scroll. (`dialog.cpp`.)
- **A right-press on the title band belongs to the window.** The band hangs ABOVE the panel and is what a player reads
  as the title bar; a chrome window's panel only overlaps its bottom sliver, so testing the panel alone silently dropped a
  right-press on the rest of the strip. The band never asks the page (nothing scrolled lives above the panel), so a
  right-press there is whitespace and goes straight to the close check. Over the panel the page gets first refusal (the
  inventory closes and cancels its drag) but only over the VISIBLE scrolled content, so a right-press on whitespace over a
  scrolled-out control closes the window instead of reaching the hidden control. The middle button (the Level-Up
  steppers' hold-to-repeat) goes to the page under the same visible-content gate and only if the page consumes it.
  (`dialog.cpp`.)
- **A band's own controls get the RELEASE first, then it is blocked.** Swallowing the release outright was the earlier
  rule: it kept the release off the controls hidden behind the band, but also off the band's own, so a footer control that
  commits on release could never commit. Nothing noticed because every footer control committed on the PRESS until the
  spell book's circle strip, the first that does not. (`dialog.cpp`.)
- **A click raises its window unless the handler changed the stack.** A handler that opened or re-opened another dialog
  fronts that one, and raising the clicked window would bury it. The guard checks BOTH the size and the front-most being
  unchanged, so a same-size re-open is caught too and the saved index stays valid. This is what lets Level Up ->
  allocate keep focus. (`dialog.cpp`.)
- **An occluded window shows no hover.** The manager calls `dialog::clear_hover` on any window the cursor does not own
  because one in front covers it (the hover-through-layers bug: an item behind the front window lit up). It also
  guarantees at most one live hover, so exactly one tooltip shows; with a modal up only the modal's tooltip draws.
  (`dialog.cpp`, `dialog.h`.)

## cursor-anchored overlays (tooltips)

- **Tooltips draw in their own pass AFTER the HUD/action bar**, so one near the bottom sits above the bar instead of
  under it. Each overlay is wrapped in ITS OWN window's UI scale about the CURSOR (`dialog_manager::render_tooltip_overlay`), so it
  is the same size as its window while the point it hangs from stays under the mouse. Same shape as
  `drag_broker::render_overlay` for the floating icon, for the same reason: it draws outside the window's scope and does
  not inherit the transform. An overlay lays out in plain logical units and reads `renderer::active_ui_scale()` for
  anything that must match the density (font atlases, clamping to the view).
- **The incident: "tooltips are 25% too big".** Drawn raw, every tooltip rendered at 1 / `ui_scale_reference` = 1.33x its
  window, and the item tooltip's post-scaled text sat on an atlas baked at a density it was never drawn at. (`dialog.cpp`.)
- **A tooltip's face is the DIALOG-density one**, because the scope it draws in is at that density: screen density times
  the UI scale, exactly what the `dialog_font_*` set is baked at, and a glyph atlas is crisp only where bake and draw
  densities match. The Settings hint was first drawn with the screen-density face and that was the 1.33x fault, the same
  mismatch the incident above names, seen on a hint instead of an item tooltip. (`settings_dialog::render_cursor_overlay`;
  the density instances are indexed in `fonts-and-text.md`.)
- **A tooltip clamps to the PRE-IMAGE of the view under the active scope** (`cursor_overlay_bounds`), not to the view
  itself. The overlay draws scaled about the cursor, so clamping to the raw view stops the box (1 - scale) x (its
  distance from the cursor) short of the real screen edge. (`inventory_panel::draw_item_tooltip`.)

## the agent-bridge widget report from a window

The mapping rule (forward through the same transform) is in `plans/completed/agent_bridge_streaming.md`. What the base
adds:

- **`agent_widgets` is NOT virtual, on purpose.** The base collects the chrome (title-bar grip, bottom tabs, close
  button), asks the derived window for its page controls in UNSCALED local space, and maps every rect forward itself.
  Leaving the mapping to each window would give a report right at scale 1.0 and quietly wrong at every other, the worst
  failure shape available, so no override can forget it. Ids are BARE ("revive", "confirm") and the base prefixes the
  `dialog_id` name, so a window cannot disagree with itself about what it is called. (`dialog.h`.)
- **A window is re-laid-out before it reports.** A window is normally reported after its frame has drawn, but one opened
  this frame has never laid its page out, and a row of zero rects reads as "the controls are gone". The base re-runs
  the chrome bands and `layout_page`; the header band and the footer band are recomputed by `agent_header_rect` /
  `agent_footer_rect`, kept beside the ones render runs so the two cannot drift. Windows that lay out their own header
  or footer controls in render (the shop's search field and filters, the spell book's circle strip) re-run that layout
  for the same reason. (`dialog.cpp`, `dialog.h`, `shop_dialog.cpp`, `spell_book_dialog.cpp`.)
- **The close button is reported even when it cannot act**: a dead X socket and a missing one are different findings
  (`agent_widget::enabled`), and this window class has both shapes. (`dialog.cpp`.)
- **Ids name the thing, never its row number.** A list row is named by the item's raw internal name or the effect/spell
  id it arms - stable across a re-filtered, re-ordered or grown list - with a fallback index only for a cache-missed
  nameless item or a genuine duplicate (the buy-back pool can hold two of the same), so an id is never ambiguous in one
  report. Only rows inside the scroll viewport are reported, the same clip render draws through; otherwise a long list
  reports rows above and below the panel that read as clickable and are not. (`shop_dialog.h`, `spell_book_dialog.cpp`.)
