# resize grip: draw_resize_grip and resize_drag

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before making any surface resizable (HB-0560)._

**What it is.** The corner notches a resizable surface shows and the drag gesture behind them. The chat log and
every resizable dialog (`dialog.h` `min_size`) draw and drive the same two pieces.

## Use it when / don't

- Any window or overlay the player may resize by its bottom-right corner.
- Don't draw your own diagonal notches and don't recompute a drag's size from the start point by hand.
- A window MOVE is a separate gesture owned by the dialog manager; it also needs a `cancel_press()`.

## API (`ui_resize_grip.h`)

- `resize_grip_rect(right, bottom)`: the 9 px square (`resize_grip_size`) with its bottom-right corner there.
- `draw_resize_grip(target, grip, ink, thickness = resize_grip_notch_thickness)`: three L-shaped notches; fold any
  fade into the ink's alpha.
- `resize_drag`: `begin(pointer_x, pointer_y, start_size)`, `end()`, `active()`, `start_size()`, `size_at(x, y,
  scale = 1.0f)` -> `size_px{width, height}`; pass the surface's draw scale so a scaled window's corner stays under
  the cursor.
- Inks: `ui_colors::resize_grip_ink`, `resize_grip_held`.

## Example

Adapted from `dialog.cpp` (the event handling is simplified):

```cpp
// layout
m_grip = resize_grip_rect(m_area.x + m_area.width, m_area.y + m_area.height);

// render
draw_resize_grip(target, m_grip, m_resize.active() ? ui_colors::resize_grip_held : ui_colors::resize_grip_ink);

// events
if (is_left_press && m_grip.contains(incoming.x, incoming.y))
{
	m_resize.begin(incoming.x, incoming.y, size_px{m_area.width, m_area.height});
	return true;
}
if (m_resize.active() && is_mouse_move)
{
	const size_px wanted = m_resize.size_at(incoming.x, incoming.y, draw_scale);
	resize_to(std::max(wanted.width, min_size.width), std::max(wanted.height, min_size.height));
}
```

## Properties and variants

Thickness and ink are parameters. Minimum sizes belong to the surface (`min_size`), not to the drag.

## Gotchas

- `end()` on release and on a modal opening (no release comes then); the drag ends without a release.
- Sizes are logical px; the scale argument matters on scaled windows.
