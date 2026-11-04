# status feed: status_feed::push

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before showing any notice, refusal, pickup, progress, cooldown or system line to the player (HB-0480)._

**What it is.** The standard surface for general status messages: lines appear at the bottom of the top-centre
quarter of the window, push older ones up, and fade out after a configurable life.

## Status messages

- **General status messages go to the status feed** (user rule, 2026-10-12): every notice, refusal, pickup,
  progress, cooldown or system status line the client shows is pushed through `status_feed::push(kind, text)`
  (top-centre, flowing upward, coloured by kind). The chat log carries only chat and chat-command error
  replies, and no screen draws its own one-off notice line (HB-0480).

## Use it when / don't

- Anything the player should be told that is not chat: "that item is not ready", "you picked up 12 gold", "you
  are hungry", a level gained, a line from the world.
- Don't push these to the chat log, and don't draw a screen-local notice line.
- A modal that needs an answer is a popup ([popups](popups.md)), not a status line.

## API (`status_feed.h`)

- `status_kind`: `info`, `loot`, `warning`, `alert`, `progress`, `world`; the kind picks the ink
  (`ui_colors::status_feed_*`).
- `push(kind, lang_id, arguments = {})`: a lang.json line by id, its `{}` filled with `arguments` (inserted as text,
  never markup). `push_plain(kind, text)`: server-authored text that must never be read as markup.
- `push_inked(kind, lang_id, arguments, inked_argument, ink)` (HB-0840): `push()` with one argument drawn in its
  own colour (the rich-text parse's argument inks); an empty `ink` reads as plain `push()`. The pickup and "not ready" lines pass the
  item name's ink from `item_text::tint_name_ink`.
- `clear`, `update(step)`, `render(target)` are the screen's. The in-game screen owns one (`m_status_feed`).

## Example

From `in_game_screen.cpp`:

```cpp
m_status_feed.push(status_kind::warning, "feed.item_not_ready", {name});
m_status_feed.push(status_kind::progress, "world.notice.enlisted_combatant");
```

## Properties and variants

A new kind of line is a new `status_kind` with its ink in `ui_colors.h`, not a second feed. The life of a line is a
setting (`status_feed_seconds`, floored so every line lives through its fades).

## Gotchas

- Lines are parsed once at push and wrapped once (and again only on a resize): `push` is cheap, but don't push
  per frame.
- `push` takes an id, not text; text from the server goes through `push_plain`.
- At most 32 entries are kept; an overflow fades the oldest early.
- The player-seen text assumes the feature is implemented (never "not yet" wording).
