## Item tooltips

### Server
- Each item cache row ends with a signed i8 `mastery_id` from `items.mastery_id` (-1 = not applicable); a value outside -1..127 is sent as -1 with a warning, never clamped. Old readers misparse the blob, so client and server ship together (HB-0493).

### Client
- Item tooltip layout B (HB-0493): header band (name, "sub - slot", one name when they match), label/value grid with a Mastery row from `item_cache_row::mastery_id`, requirements (red only when unmet, never in GM mode), Use/Equip effect lines with bold values, set block with indented ticked pieces and "(n) Set:" steps, material/price footer, italic faint description last; currency is one line; rows and layout cached per item and context.
- Bag items show their tooltip on hover; hover and held tooltips keep a sprite-sized gap from the cursor and flip at the view edges.
- `content_box` rasterises rounded rects, outlines and the say-bubble tail anti-aliased at output resolution through a bounded LRU shape cache; progress-bar fills are their own rounded shape drawn at constant size and clipped, so ends stay round at any percent.
- The chat channel chip and unread pill are full capsules; tooltip separators in lang.json are ASCII (the text fonts carry no middle dot); `text_colors.json` gains `stat_value`, `good_value`, `set_name`; five retired tooltip keys removed.

- Three shared corner radii by role in the UI kit (`ui_corner_radius_tight` 2 / `_tooltip` 4 / `_wide` 8); every rounded caller uses them, per-widget radii removed; a per-corner `rounded_corners` option on the AA fill and stroke.
- The say bubble and its pointer render as one anti-aliased shape (smooth union with a concave fillet).
- The command dropdown hangs flush from the chat input (square top, rounded bottom, uniform 1 px outline); Enter on a listed command inserts it without sending; hover highlights and click inserts (HB-0494).
- The chat scrim shows only while lines are visible, fades with the line fade, and hides during a spell wind-up; the idle 40% dim is removed; hovering, scrolling or opening the input revives faded lines (HB-0494).

### Project
- `.claude/design/decisions/ui-palette.md` marks the 40% chat-scrim dim retired.
- Branch `dev-14-item-tooltips`: client 0.5.1-alpha (server 0.4.0-alpha and sql 0.3.0-alpha unchanged).

Summary: Item tooltips rebuilt, and every rounded box, bar and bubble drawn smooth at screen resolution. (2026-10-13)
