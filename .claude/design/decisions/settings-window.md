# the in-game Settings window and the settings catalog: what the code comments used to carry (BUILT)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Rationale moved out of `settings_dialog.*` and `settings_catalog.*` comments by the 2026-09-30 wave 3 sweep (batch
w3c2, HB-0168). Why the catalog exists, the front-end Settings screen, the shared control bank, the press-gating bug
and the widget-id rule are [`ui-window-system.md`](ui-window-system.md) and are NOT restated here. This file is what
is particular to the IN-GAME window and to the catalog's binding rules._

_Size assessment (documentation_standards sect. 1): KEPT WHOLE. A reader comes to edit one row or one page, but the
bullets share the catalog vocabulary (row, binding, applies, surface) and the window bullets lean on the catalog ones._

## the window

- **A left category list, not bottom tabs** (user, 2026-10-15, HB-0610: the bottom strip had hit its visible limit).
  System, Graphics, Interface, Gameplay, Sound, then Debug under a "Test build" header in test builds only. The list is
  exactly 25% of the inner content width and never widens: a long label wraps and makes its row taller. The window is a
  FIXED size measured once from the widest release page and at most its first `window_sizing_rows` (12) rows (Debug
  never sizes it). Adding rows never grows the window (user, 2026-10-24, HB-0742: "A scroll bar would have been
  preferred ... We already do this with Hotkeys"): any taller page, Graphics included, scrolls inside its own pane, and
  switching category snaps it to its top. (`settings_dialog::measure`.)
- **Four rows stage behind Apply; nothing else does.** Resolution, refresh rate, window mode and aspect commit TOGETHER
  (a display mode is one size, rate, aspect pick), so all four are written first and the union of their declared side
  effects runs ONCE (`run_applies` fixes the order). UI scale moved to Interface and applies live, as on the front-end
  page (HB-0610); every Sound control live-applies and persists on change too. A wrong volume or scale is trivially
  reversible, a wrong display mode can lock the player out, which is what the keep-or-revert confirm is for. Staging is
  THIS surface's policy, which is why it is not a flag on the catalog row. (`settings_dialog::commit_resolution`,
  `settings_dialog::apply_sound_live`.)
- **Two rows follow the STAGED window-mode pick, not the committed one.** Borderless fullscreen fills the desktop at ITS
  resolution, so the size row does not apply there and is disabled; windowed sizes the window and exclusive fullscreen
  puts the size in the display mode, so both use it. Aspect is the other row (disabled windowed, offered in both
  fullscreen modes). (`settings_dialog`, the
  availability pass in `render_contents`.)
- **The keep-or-revert confirm's callbacks capture `this` and the session-lived `screen_context`, and that is safe only
  because the confirm is modal**: it blocks closing the Settings window beneath it, so the window cannot be destroyed
  while a revert is still pending. The revert restores the previous size, mode, UI scale, rate and aspect and re-runs the
  SAME applies the commit ran, in the same order, so it undoes exactly what was applied. UI scale is no longer part of
  it (it is not staged). (`settings_dialog::commit_resolution`.)
- **The revert leaves the Refresh Rate dropdown showing the reverted-away rate: a latent BUG, HB-0187.** The revert path
  (`settings_dialog::reset_display_controls`) re-seeds the staged dropdowns from the live config so what they show is
  what is committed, and then records that as committed so Apply stops pending. It skips the refresh-rate row. The
  config gets the previous rate back, the dropdown keeps the one that was reverted away, and because the dropdown's pick
  is what gets recorded, Apply does not show pending: the widget silently disagrees with the live setting until the
  window is rebuilt. The skip was carried over unchanged from the hand-written code the catalog binding replaced
  (wave 3 was not allowed to change behaviour), so it is preserved, not designed. Fix: drop the skip, verify over the
  bridge by staging a rate, reverting and reading the dropdown.
- **Some Gameplay / Interface rows and every dev row are flipped from OUTSIDE the window, so they are mirrored in.**
  Ctrl+M, Ctrl+R (the saved run toggle), the drop-confirm modal's "don't ask again" and the sell "Skip" tick all write
  the same fields the pages show, so the page re-reads them from the live config each frame it is drawn. Every Debug row is mirrored the same way because every
  one has a keyboard shortcut. Every other row is only ever changed here, so it is seeded once and not re-read; the
  mirror takes the list of ids to re-seed for that reason. (`settings_dialog::mirror_live`.)
- **The hover hint is a three-stage pipeline because only one stage can know the cursor.** `render_rows` resolves WHICH
  label is under the cursor (only the render pass knows the cursor in this window's own space, so resolving in layout
  would read a stale one); `update` times how long it has been the same label, so a hint appears after the cursor rests
  rather than flashing across the page; `render_cursor_overlay` draws it once the dwell passes, AT the cursor, so it sits
  above the window and above any open dropdown list exactly like an item tooltip. It is suppressed while a dropdown list
  is open: the list is what is being read and a hint over it would cover the options. The hint's face is the DIALOG-density
  one, for the reason recorded under the 1.33x fault in `dialog-base-and-routing.md`.
- **A dropdown left open when the tab changes still owns the event stream**, so the open-list check scans EVERY catalog
  row, not just the active page's, until a click closes it. Only one list is ever open, so the scan order cannot matter.
  (`settings_dialog::route_open_dropdown`.)
- **Headings are placed from the layout walk, not from a control's rect**, because a toggle positions itself and exposes
  no bounds. The walk is the same accumulation `layout_rows` ran, from the same origin, so the headings land in the
  bands it reserved. (`settings_dialog::render_rows`.)
- **The System page's clock is UTC.** Server time is extrapolated from the last in-world sync (the world-server probe
  updates the session) and the server's epoch is absolute, so it is shown in UTC rather than dressed as local time; ping
  is the last round trip. The labels come from the catalog like every other page, so both surfaces name these rows the
  same, and only the values are computed here. (`settings_dialog::render_contents`.)
- **The widget report is the FOOTER only, on purpose.** The window's setting rows are the same catalog rows the
  front-end Settings screen reports in full, and they live inside a scroll viewport the base gates presses against, so a
  report of them would have to reproduce that clip to be honest. The footer is what is unique to this window: Apply (a
  staged display change) and the two session exits (Switch Character, Logout), which nothing else in the world can
  reach. **The Apply button EXISTS only while a change is staged**, and is reported when there and absent when not,
  which is exactly what "is my change pending?" looks like from a test. (`settings_dialog::agent_page_widgets`.)

## the catalog's binding rules (`settings_catalog.*`)

- **The table stays `constexpr` because its read/write pairs are CAPTURELESS lambdas.** They convert to plain function
  pointers, so the table has no allocation and no `std::function` anywhere, and a row that reads one field and writes
  another is visible on the same line as its label. The value type is a tagged struct, not a `std::variant`, for the
  same reason (it must stay trivially copyable and usable from the table): a toggle is a bool, a dropdown the index of
  its option, a slider a float, and `none` means a read that cannot resolve a value leaves the control where it is.
- **The three live-settings structs are passed separately, never merged.** Graphics, game and audio each persist to
  their own section of `client.json` and are owned by the application, not by the table, so a surface passes the three
  it already holds (`screen_context`). A merged struct would have made the catalog the owner.
- **The catalog never sees a renderer.** Side effects are declared as flags the SURFACE runs (`run_applies`: window,
  fonts, display, audio, then the persists); the two runtime-option rows (resolution, refresh rate) get their raw display
  lists handed in by the surface, and empty spans are legal for a surface with no display rows in play.
- **Ids and sections are not contract, lang keys are.** A row's `setting_id` is never persisted (settings serialise by
  their own names in `client.json`), so ids may be reordered freely; they exist to bind a row to a control. A section is
  a plain lang id, not an enum, because sections are presentation and adding one should not touch a type. The widget id
  contract is the lang key (`ui-window-system.md`).
- **A dropdown's INDEX is its value, so option lists and decode tables are ordered together.** Option i decodes to the
  i-th enum value or preset, so an option list may never be reordered without moving the preset table beside it.
  window_mode is windowed / borderless fullscreen / EXCLUSIVE fullscreen, and only the last takes the monitor over
  (`display-scaling.md`); its option indices are named because two other rows' availability depends on the pick.
- **Scales are stored as the VALUE, not the option.** A config written by hand, or by an older build with a different
  preset list, still lands on the NEAREST offered choice instead of falling back to the first. The UI-scale presets stop
  at 150%, `max_ui_scale`'s ceiling (`graphics_settings.h`), so a stale 1.75 or 2.0 clamps down and lands on the list's
  last option. The minimap LOD row clamps its stored int into the options it lists, because that int is also driven by
  the +/- keys and the wheel (`map-windows.md`).
- **Rows whose feature reads the flag every frame carry only a persist apply.** Tree sway and the invisible
  body's ripple are read live by the draw, so nothing renderer-side re-applies and the row's apply just saves the choice.
  The ripple switch turns the ripple on and off and nothing else: the translucency is the status's, so an unticked box
  still draws an invisible ally faint and steady (`plans/partial/spells.md` 4.80). The chat log's resize grip works the same way,
  and turning it OFF locks the current size rather than resetting it.
- **A "don't warn me" row is the inverse of what is stored.** Both confirmation rows are phrased as "don't warn me", so
  the CHECKED box means the warning is off, while `client.json` stores both positively (`game.confirm_drop`,
  `game.confirm_sell`, true = ask first; HB-0610 renamed them from `warn_before_dropping` and the inverted
  `shop_skip_sell_confirm`, read once as fallbacks). The inversion lives on the row itself rather than in a handler two
  files away.
- **A renamed `client.json` key reads its old name as a fallback** when the new one is absent or the wrong type, and only
  the new name is written, so a player's saved value carries over (HB-0610: `fps` -> `fps_readout`, and the two
  confirms). Every key is read type-checked, so one bad value never abandons the rest of its section.
- **The Debug page is session-only and MUST STAY LAST.** Every Debug row applies nothing and saves nothing, except the
  shadow row, which is the same real graphics setting the Graphics tab carries: it shares that row's binding, applies and
  option list rather than holding a second copy that could drift. Release drops the whole page by shortening the display
  order span rather than holding a second list, so moving Debug out of last place would silently ship the dev tab.
- **System is read-outs, not settings**: no heading, no hint, no binding; what it shows comes from the session and the
  renderer, not the config.
