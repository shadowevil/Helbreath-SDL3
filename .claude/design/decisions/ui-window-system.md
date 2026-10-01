# window-resolution UI, and the in-game window system (registry + drag broker)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

## window-resolution UI (BUILT 2026-06-24, user)

The in-game UI lays out against the WINDOW - the HUD, minimap, and dialogs anchor to its edges - rather
than the fixed 640x480 letterboxed view, while menus and the front-end keep the classic centred 640
(4:3). The world fills the window under the stretch aspect; Borderless-letterbox keeps both world and UI
4:3, so letterbox vs widescreen offer identical real estate (no PVP edge). Each screen picks fill vs
centred via `screen::fills_ui()`, and the renderer's live `ui_width()` drives every horizontal anchor.
Rationale: use the widescreen space for the in-game HUD while keeping menus, dialogs, and the 1999
framing centred and crisp.

How-to and the recurring gotchas - anchor against `ui_width()` not a hardcoded 640; full-window overlays
(fades, dim veils, cursor, backdrops) draw in output space, never `fill_rect(640x480)`; world-anchored
overlays (nameplates, damage numbers) scale x by `ui_width/640` - are in coding standards section 15.

## in-game window system: registry + drag broker (BUILT 2026-06-29, user)

Every in-game window (Settings, Character, inventory, minimap) derives from one `dialog` base owned by a
single `dialog_manager`. Windows draw through an explicit two-phase contract - `render_background` (the
panel: the base draws content-box chrome, or a window overrides it for its own art like the inventory
chest), `render_contents` (the body, clipped to the scroll viewport), and `render_page_overlay` (unclipped,
topmost: dropdown popups, a fallback dragged icon). Shared opt-in features are capability sub-bases tacked
onto a window, not built into every dialog.

REGISTRY: the manager holds an id->factory map keyed on a `dialog_id` enum (`dialog_id.h` - the closed list
of windows: inventory / character_sheet / minimap / settings / settings_confirm). Only registered ids can be
opened; `open`/`toggle`/`find`/`close`/`is_open` all take the enum (no magic id strings, no drift between a
registry key and a dialog's own id). The old public `open(unique_ptr)` is now a private `install()` (the sole
mint path, which also wires the broker); the spawn-drain (a dialog spawning a child, e.g. the Settings
confirm modal) uses `install()` and is intentionally ungated. The in-game screen registers each window with a
factory that builds AND wires it, then opens/toggles purely by id. Rationale: the window set is fixed +
explicit; one place mints+wires each window; the HUD cells become clean `toggle(dialog_id::...)`.

DRAG BROKER (`drag_broker`, owned by the manager): the cross-window item drag. A source dialog populates it
on grab (a `drag_payload`: item guid/display/pack_frame/equip_position, a `drag_source_kind`, and the source
`dialog_id`); the broker owns the floating icon - drawn across every window at the live UI scale about the
cursor, between the under-hud pass and the HUD - while the held-item tooltip stays with the source. On
release the manager hands the payload to the front-most window under the cursor, which owns it: if it opts
into drops (an `item_drop_target` capability, discovered via a virtual `dialog::as_drop_target()` - no RTTI -
with the cursor mapped into that window's space) and accepts, it takes it; otherwise the drop is rejected there
and never falls through to a window it covers (`dialog-base-and-routing.md`). Only a release over NO window
reaches a registered world-drop seam; a rejected drop snaps back. BINDING coord
rule: the broker reads the cursor from `screen_context.mouse_x/mouse_y` (raw UI space) and the icon scales by
`clamp_ui_scale(ctx.graphics.ui_scale)` - NEVER from `handle_page_event`'s event coords, which are already
mapped into a specific window and would double-transform. The inventory is both a source and a target (a
same-bag drop self-guards to a local reposition; an equip-slot drop unequips); the Character window is a drag
source on its equip slots AND the doll figure (a press arms, a small move promotes; the bag's `accept_drop`
issues the unequip via the existing `unequip_request` - no new protocol). A modal appearing mid-drag cancels
cleanly. The world ground-drop is BUILT (checked against the code 2026-09-30, w3c4): the broker's world-drop seam is
`in_game_screen::drop_item_on_player_tile`, which refuses while dead, over a window or offline, runs the drop-warning
and quantity-picker chain (`in-game-screen.md`), and sends `drop_item_request` (`perform_drop`); the broker and the
dialogs never knew about the ground protocol - only that handler does.

## rationale filed from code (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **Settings rows come from one table (`settings_catalog.h`).** The in-game Settings dialog and the
  front-end Settings screen drifted because each hand-listed its rows: the dialog had `tree_sway`,
  `ground_names`, `dont_warn_drop`, `dont_warn_sell` and seven Debug toggles the screen never grew. The one
  page that stayed in step was Sound - the only one both sides GENERATED from a shared loop. The catalog
  generalises that: it declares what exists (id, control kind, label, order, category) and which field
  each row is (a read/write pair against the live settings structs plus the side effects a change asks its
  surface to run). A new setting is one catalog entry plus its config field, if new.

## UI controls (`ui_controls.h`), 2026-09-29 pass

_Moved from source comments by the 2026-09-29 rationale pass._

- **Controls compose the baked UI-kit slices (never slicing in code), hold their own small state and have no layout
  authority** - the owning dialog positions them each frame. Each exposes its laid-out rect (`bounds()`, per-tab rects)
  for callers that must REPORT rather than place it, i.e. the agent bridge's widget discovery, which hands back the
  rects a surface already hit-tests against (no parallel registry to keep in step).
- **A tab strip's width is computable without a laid-out strip** so a tabbed window sizes its panel in its constructor
  and seats its own tabs, instead of hardcoding a width that stops fitting the moment a tab is added or a label changes.
- **A dropdown's popup draws UNCLIPPED above other content**: the owner draws `render_closed()` inline but calls
  `render_popup()` last and routes events to `handle_event()` (which serves the open popup first). `captures_point` lets the
  owner keep ONE dropdown open by closing the others a click is not on. A disabled dropdown renders grey with no caret
  and ignores clicks (e.g. the resolution in borderless fullscreen, which fills the desktop at its own size; windowed and exclusive use it). A long list shows at most 14 rows before scrolling.
- **Sliders snap to discrete steps** so they carry the same preset values the old dropdown did but read as a track.
- **A settings checkbox row sits at the row's RIGHT edge with the label left** so every control shares one right margin
  and the eye runs down a single column - a left-hand checkbox would be the one thing breaking it. The whole row is
  clickable either way. Its label colour is passed by the caller: the settings pages use the same gold as their
  dropdown and slider rows so a checkbox row does not read as special.
- **The mouse cursor centre-anchors when a multi-frame animation's frames differ in size** (the grab hand): the
  pointer's hotspot is its top-left tip, but a centre-anchored cursor does not jump between frames.


## the front-end Settings screen vs the in-game window (2026-09-29 pass, `settings_screen.*`, `settings_controls.cpp`)

_The in-game window's own rules (staged rows, the revert bug, the hint pipeline, the footer-only report) and the catalog's
binding rules are `settings-window.md`._

- **One catalog, one control bank, two surfaces with different POLICY.** Both surfaces build a control per catalog row,
  seed it and write it back through the row's OWN read/write pair (`settings_catalog.h`); this screen carries no member per
  setting and no switch that knows which field a row means (it replaced ~55 hand-written seeding lines and a ~130-line
  handler chain, and the drift they invited). What stays here is LAYOUT (the wide two-column rows, section bands, inline
  "Preview" buttons) plus the Sound rows, which are generated per channel because their labels are runtime lookups keyed by
  `sound_channel` and cannot sit in a constexpr table - the one page that never drifted, since both surfaces built it from
  the same loop. The category set is the CATALOG's (System first, Debug last and dev-only), and the screen opens on the
  first category, as the in-game window opens on its first tab. A category change resets scroll to the top (carrying the old
  one over can open a short page).
- **A display change applies HERE THE MOMENT IT IS PICKED** (`commit_display`); the in-game window stages the same rows
  behind an Apply button and a keep-or-revert confirm. That is surface POLICY, not a property of the setting, which is why
  the catalog carries no staging flag. The four display rows (size, mode, aspect, rate) commit TOGETHER in catalog order,
  because a display mode is one pick and landing one without the others would ask the display for a combination the player
  never chose; the union of their declared applies runs ONCE. `run_applies` fixes the order: re-make the window, re-bake
  the fonts it will draw with, re-apply the renderer, push the mixer, THEN save - so a row carrying several flags always
  applies before it persists. Both display lists (resolutions, refresh rates - entry 0 is always the stored 0 =
  "Unlimited") are built BEFORE the controls, since the rows' option text and initial picks resolve from them; the current
  output stays selectable even if the adapter did not enumerate it, and nothing below the 640x480 logical view is offered.
  Aspect is offered in BOTH fullscreen modes and disabled windowed (a window is exactly its resolution).
- **The Sound tick is an ENABLED box (checked = plays), not a mute.** A checked box meaning "silenced" is the opposite of
  what a mixer anywhere else does; master's box is the global gate. Applying slider and box together is idempotent, so
  whichever control fired the settings end up matching the widgets. Volume sliders run 0..100% in 5% steps.
- **Headings are a LEVEL above rows**, so they are set apart three ways (a taller band, a rule under them across the
  content, rows indented beneath): with only spacing and the same ink as a label they read as more settings. The page's
  bands are looser than the in-game window's (its rows are shorter, so its headings got less air); matching them would
  move every row on one page or the other, so each keeps its own. Controls RIGHT-align to the panel edge with labels left so
  the eye runs down one column; a scale row's inline "Preview" button sits LEFT of its control so the control stays in that
  column; a sound row's slider gives up the width of its on-off tick so the two never share a pixel or a hit area. A label
  carrying a hint shows a small circled "i" (discoverable, not something to hover blindly for) and the hint appears only
  after the cursor has RESTED on the label (an instant hint would flash on every label the mouse passes). The hint belongs to
  the LABEL, not the row: resting on a control must not cover it with a tooltip while it is adjusted; it is clamped to the
  viewport so a scrolled-out row cannot claim a hover through the panel edge.
- **The scale PREVIEW** shows the action bar and a sample dialog at their CURRENT scales over the dimmed scene, exactly the
  size they appear in-game, with two track bars that adjust them live. The track bars drive the live field DIRECTLY
  (continuous), not through the UI-scale row's write - that row is a preset dropdown and writing through it would snap the
  value the preview is showing; the row is then re-seeded from the field through its own `read` and its declared applies run.
  The link is by ID, so the preview holds no pointer to a control it does not own. Text inside the sample dialog's scale
  scope MUST use the `dialog_font_*` set: glyph atlases are NEAREST-sampled, and the screen-density body face would be
  resampled by 1/s and lose whole pixel rows (`fonts-and-text.md`).
- **THE PRESS-GATING BUG (measured).** Rows live in SCROLLED content and draw clipped to the panel viewport, so a row scrolled
  out of view is hidden only VISUALLY - its control keeps a live hit rect at its scrolled position, out over the backdrop
  beside the panel. Measured: with Graphics scrolled down 124 px, a press on bare backdrop level with the title plate opened
  the Resolution list. Every control-committing PRESS is now gated on the panel's clip rect (the rule
  `dialog::handle_event` applies via `press_reaches_page`); the inline Preview button, whose rect derives from the row's
  control, needs the same gate or a press on the backdrop where a scrolled-out Preview now sits opens the preview. **PRESSES
  ONLY**: `mouse_move`, `mouse_button_up` and `mouse_wheel` stay ungated, because a slider or scrollbar grabbed INSIDE the
  viewport holds its own drag state and must keep tracking (and get its release) when the cursor is dragged past the edge -
  a blanket "reject outside the viewport" would drop a drag the moment it left; only a press commits an action. The
  open-list loop stays ungated too, because a dropdown's popup draws OUTSIDE the viewport; an open list gets the event
  exclusively so a control it overlaps can never steal the click (and it may open upward over the rows above it).
- **Layout and scroll extent share one walk** (`layout_rows` is the single accumulation; the scroll extent and the heading
  draw derive from it) so they cannot disagree with where rows land; `content_rect()` excludes the scrollbar column so rows
  reflow instead of sitting under the bar.
- **Widget ids come from lang keys** (2026-09-29 record). A settings row's stable widget id is derived from the `lang.json`
  id it already carries: the last dotted segment with a layout-flavoured prefix dropped ("settings.row_ui_scale" ->
  "ui_scale", "settings.hint_sound_music" -> "sound_music"). Derived rather than hand-listed because a second table beside a
  45-row catalog is a table that drifts, and the label id is already the one thing per row that is unique, stable and
  reviewed. **Cost: renaming a lang key renames a widget id, which is contract** - a rename there is a rename here. A
  generated Sound row (no catalog entry) names itself by its hint id (per-channel, just as stable). The widget report
  leaves out controls scrolled fully off the panel ("what is on screen right now"; the caller wheels the panel to reach them,
  as a player would); while the full-screen preview is up it swallows everything, so it is the whole report.


## drop targets, item double-click, dialog identity (2026-09-29 pass)

- **`item_drop_target` is a capability sub-base, not a dialog and carries no state.** The broker discovers it through
  `dialog::as_drop_target()` (a window without the capability returns nullptr and is never a target). The coordinates handed to
  `accept_drop` and its hit test are TARGET-LOCAL - already mapped out of the UI scale about the window's centre, the space its own
  `handle_page_event` sees - so a target hit-tests its native rects directly. **Contract: `accept_drop` MUST NOT open, close or spawn
  dialogs** (it would invalidate the manager's iteration mid-resolution); it may only fire owner callbacks that queue work. A target
  ignores a drop whose `source_dialog_id` is its own. The floating icon draws at the live UI scale ABOUT the cursor (top-left = cursor
  minus the native grab offset, then scale-about-cursor puts the grab point back on the cursor) so the grabbed point stays exactly
  under the cursor at the size the source window drew it.
- **`dialog_id` is the closed list of registerable windows** (a new window adds a value and must be registered before it can open);
  `settings_confirm` is the spawned confirm-revert modal - never registry-opened, but it needs an identity for find/close.
- **Item double-click is synthesized** (there is no native double-click event): a second press on the same item within one time window
  and pixel slop is a double-click that equips a bag item or unequips a worn slot. The window/slop live in `item_ui_constants.h`,
  shared by every window hosting interactive items (inventory panel, inventory dialog, the character sheet's equip slots) so the feel
  is identical. The on-doll equip-overlay anchor table from the 1999 client (equip_position 1..12, separate male/female columns, each
  overlay anchored off the doll reference point) is the ONE source shared by every paper-doll view (the Character sheet and the
  action-bar portrait) so a placement tweak lands in both at once.
- **`events.h` carries two keyboard facts** that handlers depend on: the per-frame modifier state reflects keys held RIGHT NOW even with
  no event this frame (needed for "hold shift to run", where pressing/releasing shift produces no actionable key event - the original
  polled too), unlike the per-event shift/ctrl flags; and `key_down.repeat` reports SDL's own auto-repeat flag directly, so a handler
  that treats a held key as a decision (the chat line's channel clear, which must never be reached by holding backspace) ignores
  repeats without guessing by timing.

