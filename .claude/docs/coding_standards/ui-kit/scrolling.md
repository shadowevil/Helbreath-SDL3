# scrolling: scroll_view and scroll_thumb_rect

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before giving anything a scrollbar or scroll behaviour._

**What it is.** `scroll_view` is the kit's vertically scrolling viewport with the baked 9-patch scrollbar in a
right-hand gutter, eased wheel scrolling and edge scrims. `scroll_thumb_rect` is the one thumb-geometry function
every scrollbar uses.

## Use it when / don't

- Any scrolling content (a dialog page, a pane, a text area): own a `scroll_view`; the dialog base already has one
  per page, `two_pane` has one per pane.
- A scrollbar that is NOT a scroll_view (a list popup's gold scrubber, the chat overlay's): still compute the
  thumb with `scroll_thumb_rect`, picking only your colours.
- Don't write a fifth scrollbar (the audit found four) and don't re-derive thumb length maths.

## API (`ui_controls.h`)

- `scroll_view`: `set_viewport`, `set_content_height`, `content_rect()` (the viewport less the scrollbar when
  overflowing), `scroll_offset()` (the EASED offset: render and hit-test both use it), `overflowing()`,
  `scroll_to_end()`, `at_end()`, `scroll_target()`, `shift_scroll(delta)`, `snap_to_top()`, `begin(target)`,
  `end(target, kit)`, `handle_event(event)`, `update(step_seconds)`, `cancel_press()`.
- `scroll_view::scrollbar_width` (8) is the gutter to subtract when you size content yourself.
- `scroll_thumb_rect(track, visible, total, offset, min_length)`: length is the visible share of the track, floored
  at `min_length`, never past the track; any one unit (rows or px).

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
