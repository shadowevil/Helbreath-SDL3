# scrolling: scroll_view and scroll_thumb_rect

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before giving anything a scrollbar or scroll behaviour._

**What it is.** `scroll_view` is the kit's vertically scrolling viewport with the baked 9-patch scrollbar in a
right-hand gutter, eased wheel scrolling and edge scrims. `scroll_thumb_rect` is the one thumb-geometry function
every scrollbar uses.

## Use it when / don't

- Any scrolling content (a dialog page, a pane, a text area): own a `scroll_view`; the dialog base already has one
  per page, `two_pane` has one per pane.
- A thin flat scrubber that is NOT a scroll_view (a list popup's gold one, the chat overlay's): `draw_scrubber`
  with a `scrubber_geometry`, picking only your ink (HB-0560). Any other scrollbar still computes its thumb with
  `scroll_thumb_rect`.
- A soft edge that fades to clear (a scrim, an edge shade): `fill_fade` (HB-0560). The scroll view's edge scrims
  and the chat overlay's scrim both use it.
- Don't write a fifth scrollbar (the audit found four) and don't re-derive thumb length maths.

## API (`ui_controls.h`)

- `scroll_view`: `set_viewport`, `set_content_height`, `content_rect()` (the viewport less the scrollbar when
  overflowing), `scroll_offset()` (the EASED offset: render and hit-test both use it), `overflowing()`,
  `scroll_to_end()`, `at_end()`, `scroll_target()`, `shift_scroll(delta)`, `snap_to_top()`, `begin(target)`,
  `end(target, scrollbar_sheet)` (the scrollbar family sheet, `ui_widgets::scrollbar`), `handle_event(event)`, `update(step_seconds)`, `cancel_press()`.
- `scroll_view::scrollbar_width` (8) is the gutter to subtract when you size content yourself.
- `scroll_thumb_rect(track, visible, total, offset, min_length)`: length is the visible share of the track, floored
  at `min_length`, never past the track; any one unit (rows or px).
- `scrubber_geometry{clear, width, min_length}` (1, 2, 8 by default) and `draw_scrubber(target, track, geometry,
  visible, total, offset, ink)`: the flat bar `clear` px in from the track's left; the track itself is not painted
  (a surface that wants a track fills it first, as the list popup does).
- `fill_fade(target, area, ink, peak_alpha, strength, toward, steps, sample)`: strongest on one edge, clear at the
  `fade_toward` edge, in `steps` flat bands (fill_rect has no gradient). Each band's alpha is `peak_alpha` x its
  falloff x `strength`, rounded once; `fade_sample::band_start` (the chat scrim) or `band_centre` (the edge
  scrims) picks where a band samples its falloff.
- `scrubber_clear`, `scrubber_width`, `scrubber_min_length` (1, 2, 8): the `scrubber_geometry` defaults.

## Example

Content drawn between `begin` / `end`, shifted by the eased offset (the layout/render/update/event shape every
scrolling surface follows):

```cpp
// layout (when the content or the viewport changes)
m_scroll.set_viewport(viewport);
m_scroll.set_content_height(m_rows.content_height());
m_rows.layout(m_scroll.content_rect(), m_scroll.viewport().y - m_scroll.scroll_offset());

// render
m_scroll.begin(target);
draw_rows(target);
m_scroll.end(target, ctx.ui_widgets[ui_widgets::content_box]);

// per frame / events
m_scroll.update(step_seconds);
if (m_scroll.handle_event(incoming))
{
	return true;
}
```

A log that follows its newest line: `scroll_to_end()` when `at_end()` was true before the append.

## Properties and variants

Behaviour differences are methods (`scroll_to_end`, `shift_scroll`, `snap_to_top`), not subclasses. A surface that
needs a different look of thumb passes colours to its own draw but keeps `scroll_thumb_rect`.

## Gotchas

- The wheel and thumb drag scroll only when the cursor is over the viewport; a thumb drag tracks instantly, wheel
  and paging ease.
- `end()` draws edge scrims (14 px, gentle) only where more content lies beyond that edge.
- Hit-testing must use `scroll_offset()` (displayed), not `scroll_target()`, or clicks land on the wrong row
  mid-ease.
- A held thumb needs `cancel_press()` when a modal opens (`two_pane` forwards it to both panes).

## Rail reserve (HB-0772)

`scroll_view::rail_reserve` (`scrollbar_width` + `scrollbar_content_gap`, 10) is what an overflowing viewport gives up
on its right. Content that must line up with a list's cards while the list does not scroll (the shop's cards and its
buy-back slot) insets by it; never mirror the number in a dialog.
