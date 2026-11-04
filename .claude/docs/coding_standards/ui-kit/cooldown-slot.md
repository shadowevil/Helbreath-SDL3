# cooldown slot: draw_cooldown_slot

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before drawing an item with a use timer (an ability, a quick-use slot)._

**What it is.** An item well (`draw_item_slot`) holding the item's icon (`draw_item_row_icon`), with the item's timer on it:
a `fill_pie_sweep` veil over the share of the wait still to run while it cools, a lit well rim when it is ready, and a
draining `draw_progress_bar` along the foot while its effect is on.

## Use it when / don't

- Any single item whose use is gated by a timer. Don't hand-draw a well plus a veil.
- Not for a list of statuses: that is `status_icon_bar`.

## API (`ui_cooldown_slot.h`)

- `cooldown_slot_size` (36 logical px), the square the owner places.
- `draw_cooldown_slot(target, ctx, box, item, wearer_sex, phase, remaining_fraction)`; `phase` is `cooling | ready | active`;
  `remaining_fraction` is 0..1 of the wait or window still to run (ready ignores it). The veil uses
  `ui_colors::status_pie_veil`, the bar `mastery_bar_palette`.

## Example

`special_ability_indicator::render` centres the slot in `renderer::ui_width()` above the action bar's top edge.

## Gotchas

- The pie veils the REMAINING share and shrinks to nothing; the status row's pie grows with time spent. Pick by meaning.
- The owner supplies a `panel_item` with at least `display_id` set.
