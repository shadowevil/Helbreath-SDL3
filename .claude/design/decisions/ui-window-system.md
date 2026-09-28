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
release the manager hands the payload to the front-most window under the cursor that opts into drops (an
`item_drop_target` capability, discovered via a virtual `dialog::as_drop_target()` - no RTTI - with the
cursor mapped into that window's space), else a registered world-drop seam, else snap-back. BINDING coord
rule: the broker reads the cursor from `screen_context.mouse_x/mouse_y` (raw UI space) and the icon scales by
`clamp_ui_scale(ctx.graphics.ui_scale)` - NEVER from `handle_page_event`'s event coords, which are already
mapped into a specific window and would double-transform. The inventory is both a source and a target (a
same-bag drop self-guards to a local reposition; an equip-slot drop unequips); the Character window is a drag
source on its equip slots AND the doll figure (a press arms, a small move promotes; the bag's `accept_drop`
issues the unequip via the existing `unequip_request` - no new protocol). A modal appearing mid-drag cancels
cleanly. The world ground-drop is a deliberate FUTURE seam: `in_game_screen::drop_item_on_player_tile` is the
sole edit site for adding the `drop_item_request{guid}` protocol + server handler later.

## rationale filed from code (2026-09-28)

_Moved from source comments by the 2026-09-28 short-comments sweep._

- **Settings rows come from one table (`settings_catalog.h`).** The in-game Settings dialog and the
  front-end Settings screen drifted because each hand-listed its rows: the dialog had `tree_sway`,
  `ground_names`, `dont_warn_drop`, `dont_warn_sell` and seven Debug toggles the screen never grew. The one
  page that stayed in step was Sound - the only one both sides GENERATED from a shared loop. The catalog
  generalises that: it declares what exists (id, control kind, label, order, category) and which field
  each row is (a read/write pair against the live settings structs plus the side effects a change asks its
  surface to run). A new setting is one catalog entry plus its config field, if new.
