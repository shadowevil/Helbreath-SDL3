# popups: buttons, waiting Cancel, dead-centre placement, yes_no_dialog

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before writing or changing any popup, confirm, notice or error dialog._

**What it is.** The rules every popup (confirmation, notice, error, the disconnect and login-failure messages,
"waiting for..." screens) follows, and `yes_no_dialog`, the kit's ready-made Yes / No confirm.

## Every popup has a button (user rule, 2026-10-03)

> "all popup dialogs need to have an OK or some kind of button, not "esc to do action" type of thing. Escape should
> be an option, and any action button requested by the user should be boldened to represent an action the user should
> take. But when disconnected or unable to login, a button would be nice along side the ESC key"

- Every popup (confirmations, notices, errors, the disconnect and login-failure messages) carries at least one
  clickable kit button (`draw_kit_button`; the overload taking `screen_context::general_button_faces()` / `dialog_button_faces()` and a `kit_button_role` picks the bold face for the primary action). A "press Esc to ..." prompt is never the only way out. In new code use `kit_button` ([buttons](buttons.md)).
- Esc stays as a keyboard alternative: it does what the dismiss / cancel button does.
- The button for the action the popup asks the user to take (OK, Confirm, Buy, Reconnect) has a **bold** label;
  secondary buttons (Cancel, Close) keep the regular label face.
- **Waiting popups get their Cancel late** (user rule, 2026-10-03: "The button should only show when N seconds have
  passed and allows the player to cancel, returning to the character screen or login screen. Further more, any
  "waiting for..." screen should only have a button after N seconds, as a standard rule."). A busy / "waiting for" /
  "entering" popup shows no button at first; after one shared, named delay it shows a Cancel that returns to the
  screen the wait started from (character select or login). The delay is one constant (5 s, user 2026-10-03), never per-popup literals. The constant is `waiting_popup_cancel_delay_seconds` in `screen.h`; the reference is `entering_dialog`.
- **Popups sit dead centre of the window** (user rule, 2026-10-05: "all popup/alert dialogs should sit in the exact
  center of the width and height of the window, regardless of UI content unless with reason, which no popups
  currently do today."). Centre on the whole window's width AND height, never on the view above the HUD band or
  the 640x480 classic view; the HUD, action bar and open windows do not shift it. An exception needs a stated reason
  in a comment at the placement call (none exists today). Placement goes through `dialog::center_in_window`; a popup
  says so with `is_popup()` and the dialog manager keeps it centred.

## Use it when / don't

- A modal that asks a yes/no question, optionally with "Don't ask again": use `yes_no_dialog` with a
  `yes_no_spec` (lang ids for title and buttons). Don't write a new confirm class.
- Any other popup: derive from the dialog base (`notification_dialog` for a modal notice), place kit buttons,
  keep `is_popup()` true (the modal default), and lay the message and the button row out with `message_popup_body`
  (never a popup's own message band, top pad or bottom gap). Don't make a "popup" that is a movable window: windows the player
  moves or docks are not popups and are not force-centred.

## API

- `yes_no_dialog.h`: `yes_no_spec{id, title_id, yes_id, no_id, dont_ask_id}`;
  `yes_no_dialog(spec, std::function<void(bool confirmed, bool dont_ask_again)>)`;
  `set_message(template, arguments, argument_inks = {})` (a lang.json template, arguments inserted as data, each
  optionally in its own ink: HB-0840's tinted item name in the drop prompt); `shows_close_button()`
  is false (Yes / No / Escape are the way out). Escape does what No does.
- `ui_message_popup.h` (HB-0772): `message_popup_body`, the one message popup layout - `yes_no_dialog`, connection
  lost, entering, revive and the resurrect offer all use it. From the top: `top_pad` (6), the message band (the
  wrapped message centred in it, never under `min_lines` (2) lines; `line_gap` 2), whatever the popup stacks under
  it (a countdown, the don't-ask row), `body_gap` (8), the button row, `bottom_pad` (4). `fit(text, arguments, face,
  width, floor_lines = min_lines, inks = {})` lays the message out (once per change) and returns the band height; a popup whose
  message changes while open floors the band at its longest (entering: 3 lines) so the panel never resizes.
  `content_height(stacked_h, button_h)` sizes the content; `button_row_y(area, button_h)` places the buttons;
  `draw(target, text, arguments, face, area, ink = panel_body, inks = {})` draws the message (the same argument
  inks as `fit`) and returns the y under the band.
  `message_width` (260) is a one-button notice's content width; a pair popup takes `kit_button::pair_width`.
- `dialog.h`: `center_in_window(screen_context&)`, `is_popup()`, `cancel_page_press()`.
- `screen.h`: `waiting_popup_cancel_delay_seconds`.
- `content_box.h`: `kit_button_role::primary` / `secondary`.

## Example

Opening a confirm (the shape the in-game screen uses for drop and citizenship confirms; ids illustrative):

```cpp
const yes_no_spec spec{dialog_id::drop_confirm, "dialog.drop.title", "dialog.drop.yes", "dialog.drop.no",
                       "dialog.drop.dont_ask"};
auto confirm = std::make_unique<yes_no_dialog>(
	spec,
	[this](bool confirmed, bool dont_ask_again)
	{
		if (confirmed)
		{
			drop_held_item();
		}
		m_drop_confirm_disabled = dont_ask_again;
	});
confirm->set_message("dialog.drop.message", {item_name}); // item_name is server content: data, never parsed
```

A waiting popup shows no button until the shared delay has passed (see `entering_dialog`): count the time in
`update`, and only then place and draw the Cancel kit button.

## Properties and variants

A new popup kind is a new `yes_no_spec` or a new dialog on the base, not a new button style. A different primary
action only changes the lang ids; the bold label comes from `kit_button_role::primary`.

## Gotchas

- Centre on the WINDOW, not the HUD-trimmed view, and not by hand: `center_in_window`. Header art above the panel
  and tabs below it count towards the box that is centred.
- Strings are lang.json ids, resolved with `lang::get`; the item name is server content and goes in as an
  argument.
- Timing literals are never per-popup: one named constant.
- The popup's own buttons need their `cancel_press()` and the dialog's `cancel_page_press()` ([buttons](buttons.md)).
