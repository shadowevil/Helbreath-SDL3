# buttons: kit_button, icon_button, press_state

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before placing, drawing or handling any button or other press-and-release control._

**What it is.** The kit's pressables: `kit_button` (text button on the baked kit art), `icon_button` (one Material
glyph in a small well), and `press_state`, the pointer core both share.

## Use it when / don't

- Use `kit_button` for every text button: screens, dialogs, popups. It sizes itself from its frame, picks the
  frame by state, centres the label, plays the click and fires on release-inside.
- Use `icon_button` for an icon-only square (send, message, remove, refresh).
- Use `press_state` directly for any new pressable that is neither (a chip, a pill, a close X): it is the one
  hover / armed / fire convention. Never hand-write hover booleans.
- Don't use a button for a choice: a tab, a segmented option or a list row picks on the PRESS, not the release
  (see `toggles-sliders-and-choices.md` and `layout-pieces.md`). Don't use `draw_kit_button` straight from a
  screen for a new control: wrap it in a `kit_button` so the activation rule comes with it.
- In Debug builds (`DEF_CLAUDE_TESTING`) a `kit_button` registers itself with the agent bridge as it draws: one
  no window lists in `agent_page_widgets` still reaches `hb_widgets` as `<window>.auto.<label>` (HB-0625). Give a
  real control a stable id anyway; `auto.` follows the localized label.

## API (`content_box.h`, `ui_icon_button.h`, `ui_press_state.h`)

- `kit_button(button_width | button_size, role = kit_button_role::secondary)`; `set_width` (a preset), `set_size` (any size,
  clamped up to `ui_widgets::button_min_size`), `set_role`, `set_enabled`. The five `button_width` presets are named sizes
  (`button_preset_size`) the layouts were built on; a new layout may pass any `button_size`.
- `press_kit_button(button, incoming, audio, owner, &owner_type::action)` (HB-0823, lifted from the Object Editor): feeds
  one kit button an event and runs the owner's action on activation; true when the button took the event. Chain them
  with `||` in a handler. The owner type comes from the action, so a base-class action (`request_close`) binds too.
- `kit_button::frame_size(button_width)` (static), `frame_size()` and `place(x, y)`: the rect is the button's size (a
  preset's or the one set). `unplace()` takes a hidden button off screen.
- `kit_button::place_centred_pair(first, second, area, y, gap = pair_gap)` and `pair_width(first, second, gap)`: a
  modal's answer row, centred, and its width (the row sizes the panel).
- `kit_button::place_centred_row(span<kit_button* const>, area, y, gap)` and `row_width(span, gap)`:
  the same for a row of any length (the cooking window's Cook / Cancel / Despawn); the pair functions stay for two.
- `kit_button::place_in_footer(footer, footer_edge, offset = 0)` (HB-0772): a button pinned to the `left` or `right`
  end of a window's footer band, `footer_band_pad` in from it plus `offset` (a second button beside the first),
  centred top to bottom. The footer band itself (`footer_band_pad`, `footer_band_height`, `draw_footer_text`) is in
  [layout-pieces](layout-pieces.md#footer-band-hb-0772). Users: Settings (Apply right; Switch / Logout left), the
  hotkeys Reset, the profession Unlearn, the shop's Repair All / Repair One. Never hand-compute a footer edge.
- `handle_event(event, sound_manager&, bool& activated)`: true = consumed; `activated` is set on the firing
  release, and the click has already played. `cancel_press()` lets go of an armed press. `clear_hover()`.
- `render(target, buttons, kit_button_faces, label)`: a popup button, the role picks the regular or bold face.
  `render(target, buttons, font&, label)`: one face.
- `kit_button_role`: `secondary` (regular label: Cancel, No, Close) and `primary` (bold: OK, Yes, Buy).
  `kit_button_faces{regular, bold}` come from `screen_context::general_button_faces()` /
  `dialog_button_faces()`.
- Underneath: `draw_kit_button(target, buttons, font, area, label, hovered, pressed)` (+ a faces/role overload and
  `draw_kit_button_disabled`). `area` IS the drawn size. The art is a nine-slice per state in `ui_widgets::buttons`
  (`sprites/ui/buttons/00`: 36 frames, `widget_state` x `nine_slice`, `ui_widgets::button_frame(state, part)` /
  `button_nine(state)`; 31x15 corners, 6 px and 1 px tiled middles). It is built whole and drawn in ONE call through
  `draw_nine_slice_batched` (`nine_slice_batch.h`, generic: any nine-slice sheet at its bake density) and
  `renderer::draw_pixel_quads`: pieces snap to output pixels, sample the sheet with the pixel-art filter, no texture
  is baked per size. Disabled draws the sheet's own disabled frame. `widget_state` is the shared enum; a future family
  sheet orders its frames the same way.
- `icon_button`: `set_icon(codepoint)` (a `ui_icons.h` constant), `set_bounds`, `set_enabled`, `cancel_press`,
  `render(target, icon_face)`, `handle_event(event, audio, activated)`; `icon_button_font(fonts, draw_scale)`,
  `icon_button_size` (18), `icon_button_em`.
- `press_state`: `hot()`, `armed()`, `pressed()` (the held look), `handle(event, inside, enabled, fired)`,
  `disarm()`, `clear()`; `track` / `press` / `release` are the pieces `handle` is built from.

## Example

Adapted from `yes_no_dialog.cpp` (place in layout, render, route events, cancel on modal):

```cpp
// header: kit_button m_yes{answer_width, kit_button_role::primary};
//         kit_button m_no{answer_width, kit_button_role::secondary};

void my_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& ctx)
{
	const rect button = m_yes.frame_size();
	const int by = area.y + area.height - button.height - btn_bottom_pad;
	kit_button::place_centred_pair(m_yes, m_no, area, by);
}

void my_dialog::render_contents(renderer& target, int /*page*/, const rect& /*area*/, screen_context& ctx)
{
	sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
	m_yes.render(target, buttons, ctx.dialog_button_faces(), lang::get(m_yes_id));
	m_no.render(target, buttons, ctx.dialog_button_faces(), lang::get(m_no_id));
}

bool my_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
{
	bool activated = false;
	if (m_yes.handle_event(incoming, ctx.audio, activated))
	{
		if (activated)
		{
			answer(true);
		}
		return true;
	}
	return false;
}

void my_dialog::cancel_page_press()
{
	m_yes.cancel_press();
	m_no.cancel_press();
}
```

Other references: `main_menu_screen::button_rect`, `login_screen::button_rect` (a row of buttons sized from the
frame); `ui_message_input.cpp` (an `icon_button` send seated in a field); `chat_social_pane.cpp` (icon buttons in
list rows).

## Properties and variants (extend, don't fork)

Differences between kit buttons are PROPERTIES of `kit_button`: the size (a `button_width` preset or a `button_size`), the `role`, and
`enabled`. A new look (a danger button, a round one) is a new property with its own render path inside
`kit_button`, never a `button_round` or `button_yellow` sibling (user, 2026-10-16). Same for `icon_button`: another
glyph is `set_icon`, another look is a property.

## Gotchas

- **Size is the rect.** The button draws at the rect you pass (at least `button_min_size`); place it through
  `kit_button::place` so the rect and the draw agree.
- **Activation is release-inside** (section "The activation rule" below): fires on a left release inside a press that began
  inside; dragging off cancels. A disabled button still takes (and swallows) the press so it never reaches what is
  behind it.
- **A held press needs a `cancel_press()`** and its owner's call (a dialog forwards in `cancel_page_press()`).
- **Every popup has a button** and the primary label is bold: `popups.md`.
- Colours: `ui_colors::button_label`, `button_label_shadow`, `button_label_disabled`; icon
  button inks `ui_colors::icon_button_*`. Never a literal.

## The activation rule: release-inside (HB-0618)

- **The kit's one activation rule is release-inside** (HB-0618, 2026-10-16). A pressable that runs an action fires on
  a left RELEASE inside a press that began inside it, and draws its pressed frame while held. That covers the kit
  button, the icon button, the toggle (every checkbox row), the chip, the return pill and the window close X.
  Dragging off before the release cancels. The pointer state is `press_state`, never hand-written hover booleans.
  Selectors (a tab, a segmented choice, a list row, opening a dropdown) still pick on the press, because a pick is
  not an action. Every release reaches every window and, in a dialog, its header, footer and body controls
  wherever it lands; only the control that took the press fires or consumes it, so nothing stays armed.
  `press_state::handle` is the one pointer core (kit_button, icon_button), and the button plays its own click.
  A modal opening cancels what is held beneath it without a release: every held control (pressables, slider
  and scrollbar thumbs, text drag-selects, a window move or resize) has a `cancel_press()`, a dialog forwards its
  own in `cancel_page_press()`, and the in-game screen's chat block and NPC bar let go through the manager's
  `set_on_modal_opened`. A new held control gets its `cancel_press()` and its owner's call in the same change.

## Latched and focused looks (HB-0620)

`kit_button::set_latched(true)` draws the pressed frame while a state is on (the spell book's lit blend button);
`set_focused(true)` draws the hover frame for keyboard focus (the main menu's sticky focus). Neither changes firing.

## kit_stepper (HB-0620)

`kit_stepper` (`ui_stepper.h`) is the one -/+ (or arrow) pair: `place(dec, inc[, dec_hit, inc_hit])`, `set_enabled`,
`handle_event(event, stepper_step&)` fires a single step on a left release inside the press (a stud placed with an
empty rect is not drawn and takes no pointer, so an owner hides one by placing it empty: the tab strip's overflow arrows), and
`kit_stepper{glyphs, true}` adds the middle-hold repeat (`update(dt)` returns the signed repeat steps; `holding()`).
`cancel_press` / `clear_hover` for modals. Users: quantity, cooking, stat allocate, character create, shop cards.
`kit_stepper::flank(field, size, gap)` / `place_around(field, size, gap)` seat the two studs either side of a field,
square and centred on its height (the one -/+ box layout: quantity, cooking, shop cards).
Step by modifier (HB-0784): `handle_event(event, step, input_modifiers)` fills `step.amount` from
`kit_stepper::click_amount` (1, Ctrl 5, Shift 10, Ctrl+Shift 100; the hold is always 1). The optional Max button:
`enable_max(true)`, `place_max()` after `place`, `handle_max(event, audio, activated)`, `render_max(target, buttons_sheet,
faces)`, `set_max_enabled`, `max_bounds()`; the owner decides what Max fills (label `world.quantity_max`).
`count_stepper` carries both: `handle_event(event, modifiers, audio)`, `enable_max()`, `set_max_target(n)` (default: the
top of the range), `render_max`, `group_width_with_max`. Attribute page keeps Ctrl+Shift = all.

## count_stepper: a number field between -/+ studs (HB-0672)

`count_stepper` (`ui_count_stepper.h`) is the editable count: a digits-only `text_box` between a `kit_stepper` pair,
one number in `[low, high]`. It owns the box, the group and the studs, so a window holds ONE member instead of
`text_box` + `text_box_group` + `kit_stepper` + the clamping and the pointer routing (quantity picker, cooking
count).

- Make: `count_stepper(font)`. `set_range(low, high)` (also sizes the field to `text_box::digit_capacity(high)`; it does
  not re-clamp the typed value), `set_value(v)` (clamps), `value()` (empty reads as `low`), `commit()` (Enter), `set_locked`
  (studs inert, field still editable: a craft in hand).
- Lay out: `place(field_rect)` (the studs flank it at `stud_size` / `stud_gap`); `count_stepper::group_width(field_w)`
  is the whole group's width for centring or sizing. `place_centred(area, y, field_w)` seats the group (Max included)
  centred across `area`; `place_group(group_x, y, field_w)` seats it from a left edge. Both use the one
  `count_stepper::field_height` (HB-0836); a window never repeats the stud arithmetic.
- Events: `handle_event(event, modifiers, audio)` routes the studs (release-inside step) and the field's pointer (press focuses, move
  extends a drag-select); `handle_key(event)` forwards a key / typed character; `update(dt)` blinks the caret.
- Focus: `focus()`, `release_focus()`, `focused()`; a window that lets go of a press elsewhere also overrides
  `dialog::on_press_outside` ([text-fields](text-fields.md#focus-released-by-a-press-outside-hb-0672)).
- Draw: `render(target, steppers_sheet)`; forward `cancel_press()` / `clear_hover()`; the agent bridge reads
  `field()`, `field_bounds()`, `decrement_bounds()`, `increment_bounds()`.
- `draw_count_readout(target, face, box, value)`: the same box as a READ-ONLY number (a shop card between its studs;
  inks `ui_colors::count_readout_*`).

```cpp
// cooking_dialog: one member, the Max button beside it
m_count.place_centred(footer, row_y, field_w); // studs and Max included
const int amount = m_count.value();
```

`kit_button::track_pointer(x, y)` sets the hover from a known pointer, for buttons minted under a resting cursor
(the npc dialogue bar's re-list).

## A preset that fits a runtime label (HB-0772)

`fit_button_width(label_width)` (`content_box.h`): the smallest kit preset (m -> l -> xl) that holds the label with
`button_label_air` (8) either side; a label wider than xl takes xl. Measure the label once (at layout), never per
frame. User: the NPC dialogue bar's offering and choice buttons.

## A button that carries a price (HB-0896)

`kit_button` has a cost property: `kit_button_cost{currency_item_id, amount, affordable}` and
`render_with_cost(target, ctx, buttons, label_font, label, cost)` draw the label at the left of the frame and the price
- the currency item's icon and the amount, through `gold_price::draw_currency`, in `ui_colors::gold_label` (red when
not `affordable`) - right-aligned inside the same frame. `kit_button::costed_width(ctx, label_font, label, cost)` answers
the smallest preset that holds both (set it with `set_width` when the price changes, as the warehouse's Expand does).
Disabled, the button draws through the plain `render`: the greyed label, no price. Hit-testing, the click and
`cancel_press` are the button's own and unchanged. The first user is the warehouse's Expand; a shop Buy or a repair
button would pass its price the same way (user, 2026-11-08: the price belongs inside the button, as a kit feature).
