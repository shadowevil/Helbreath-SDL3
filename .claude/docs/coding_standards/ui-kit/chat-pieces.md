# chat pieces: conversation view, chat-log row, return pill

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before drawing a message list, a chat log row, or a "back to newest" control (HB-0560, HB-0561)._

**What it is.** The widgets shared by the chat overlay and the chat dialog so the two cannot drift: bubbles
(`conversation_view`), one log row's placement (`ui_chat_log.h`) and the floating `return_pill`.

## Use it when / don't

- Bubbles, one per message, own lines gold-rimmed at the right, theirs stone at the left (the Messages pane):
  `conversation_view`.
- A plain log line (overlay log, dialog log): `draw_chat_row` / `draw_chat_stamp` place a laid-out row in the
  chat pitch (`chat_row_text_offset` centres a face in it).
- A scrolling log whose reader has left the newest line: `return_pill`. The overlay's "N new messages" and the
  dialog's "Recent Conversations" are this one widget; a style picks the quiet overlay look
  (`subtle_return_pill`) or the prominent dialog one (`prominent_return_pill`).
- Don't format a log line with hand code: it is [rich-text](rich-text.md). Don't write another pill: add a style.

## API

- `ui_conversation.h`: `conversation_line{sender, time_text, text, own}` (`sender` and `text` are data, never
  parsed in the header; `text` parses under the chat syntax: styles and emoji, no colour);
  `conversation_faces{body, name, time, emoji, scale}`; `conversation_view`: `set_lines`, `append`, `line_count`,
  `measure(faces, width)` (a call with nothing changed costs a comparison), `content_height`, `top_in(area,
  scroll_offset)` (a short column rests on its bottom edge), `render(target, faces, area, top_y)`.
- `ui_chat_log.h`: `chat_row_text_offset(body, pitch)`, `draw_chat_stamp(target, body, pitch, stamp, x, row_y, ink,
  shade)`, `draw_chat_row(target, laid, row, faces, body, pitch, x, row_y, ink, shade, alpha)`.
- `ui_return_pill.h`: `return_pill_style{fill..., ink, accent, height, pad_x, icon_gap, border_px}`;
  `return_pill`: `set_style`, `set_text(prefix, accent, suffix)` (the middle run, a count, is gold), `set_icon`,
  `measure(face, icon_face)`, `set_origin`, `render(target, face, icon_face, alpha)`, `update_hover(x, y)`,
  `press(x, y)`, `release(x, y, activated)`, `hide`, `shown`, `clear_pointer`, `cancel_press`.

## Example

A conversation pane (shape of `chat_messages_pane`):

```cpp
// when lines arrive or the width changes
m_view.append(conversation_line{sender, time_text, text, sender == m_self_name});
m_view.measure(conversation_faces{body, name_bold, small, &emoji, window_scale}, area.width);
m_scroll.set_content_height(m_view.content_height());

// render, inside the scroll view's begin/end
m_view.render(target, faces, area, m_view.top_in(area, m_scroll.scroll_offset()));
```

The return pill: `m_pill.set_style(prominent_return_pill); m_pill.set_icon(ui_icons::arrow_down);
m_pill.set_text(prefix, count_text, suffix); m_pill.measure(face, &icon_face);` once per change, then
`render` per frame and `press` / `release` from the events.

## Properties and variants

The pill's look is a `return_pill_style` (two exist; add a third as another constexpr style, not another class).
The bubble's own / theirs is the `own` flag.

## Gotchas

- Bubbles are measured once per change of lines, width or faces; do not re-wrap per frame.
- The pill fires on the release inside (it is a pressable); call `update_hover` every frame in the overlay so a
  pill appearing under a still pointer is hovered, and `cancel_press` when a modal opens.
- `alpha` multiplies every pill colour (the overlay fades it with the block).

## return_pill text (HB-0620)

`return_pill::set_text(lang_template, arguments)` lays the label out through rich text, so the lang entry carries
any colour markup (`[gold]{}[/]`); the style no longer has an accent ink.
