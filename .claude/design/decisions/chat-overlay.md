# chat overlay (client): why the log, input line and picker are built the way they are (BUILT)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Implementation rationale for `src/client/chat_overlay.cpp` / `.h`, moved out of the code comments by the
2026-09-28 short-comments sweep (wave 2, batch c12; filed 2026-09-29). The design record (surfaces, channels,
the wire, the dead-player rule) is `.claude/design/plans/completed/chat_system.md`; the colours are
`ui-palette.md`; the server half is `chat-mechanics.md`. Only what those do not already say is here._

## what the log deliberately does not do

- **Illusion does not reach the chat log, and that is a decided boundary, not an oversight**
  (`plans/partial/spells.md` 4.50 item 25). The nameplate lies to a victim carrying `disguises_factions`
  (`in_game_screen::viewed_identity_of`); the log line does not, because it reads the side the MESSAGE ITSELF
  carries, not the entity's identity. A deceived player who checks the faction log and catches the lie is
  counterplay worth having, and extending the lie here would also mean lying about a speaker who may not be on
  screen.
- **A refusal is rendered whatever the reason**, including one the client mirrors locally and believes it
  already prevented. Those are the arrivals worth seeing: a rule that exists on one side only fails silently,
  which is how a dead player came to type a line, watch it vanish and start a cooldown for it. The unknown
  byte renders too (`id_reject_unknown`). The reason-to-line switch has NO default, so a reason added to the
  protocol fails to compile here instead of quietly rendering nothing.
- **A collapsed notice holds the reader's position** if the count pushed it onto another row, and does NOT bump
  the unseen count: it is the same line updated, not a new one arriving.
- **A malformed lang.json pattern must not throw out of the packet handler**, so every one-substitution format
  goes through one guarded helper that falls back to the raw pattern (visible and harmless).
- **The pill's line is split from the PATTERN at its placeholder**, not assumed to be "<n> word": only the count
  draws in gold, and a translation may put the number anywhere in the sentence or leave it out (then the whole
  line is the muted prefix).

## the input line

- **The channel is LATCHED state, not derived from the text.** The selecting invoker is eaten on the keystroke
  and never reaches the field, so nothing in the value could say which channel it is; the field holds exactly
  what goes on the wire. Reset to say every time the line opens.
- **Is the viewer dead is a predicate, not a pushed flag**: death and revive are set in several places in the
  world screen, and a chip that missed one of them would be worse than no chip. Unset means alive (menus,
  tests). Same reason the dead case is refused up front: otherwise Enter swallows the line and starts a
  cooldown for a message nobody received.
- **The backslash escape is armed by letting the backslash through, not by swallowing it**: it is on screen for
  exactly one keystroke, so there is no invisible mode. Any other input (a key that is not the guarded
  character, a click, closing the line) ends its one-keystroke life and the backslash stays as ordinary text. A
  refused insert (line already full) arms nothing.
- **The two-press channel clear needs CONSECUTIVE presses**: any other keystroke in between restarts the count,
  so a clear can never fire long after the first press out of nowhere. A held key (auto-repeat) is not a
  decision; it is recorded so a test can prove the refusal, and the drain coalesces the run into one counted
  row.
- **The armed-clear hint is one muted line in the empty field**, gone the moment anything is typed. Deliberately
  not a panel and not a colour change on the chip: the state lasts one keystroke, and nothing else would tell a
  player that the channel is what is left to clear.
- **Chip and field**: the chip is a BOXED word (1px square outline in the channel's own colour, 3 logical px
  padding each side, on a face two px smaller than the body) - the outline is what makes it a chip rather than
  the first word of the message, and it is square like the pill; the picker panel is the only rounded thing in
  the block. The chip column reserves the WIDEST channel word's whole box (all four are measured: say, faction,
  the traveler's blocked chip, the dead one), so switching channels never shifts the field under the caret.
  The field's own ink follows the channel, and the gold hairline dims while the send cooldown runs, so the
  wait is visible rather than an Enter that silently does nothing.
- **The grip overlaps the bottom of the scrollbar track on purpose**: it is tested first, so the corner belongs
  to the resize rather than to a scrubber drag nobody aims there. A press that actually MOVED the box is not
  half of a double-click, or resizing then clicking the grip again inside the window would throw the new size
  away.
- **`set_bounds` resets the field's horizontal scroll**, so it is called only when the box actually moves;
  calling it per frame snaps a long line back to its start every frame.

## the emoji picker

- **A completed token ending at the caret is the CONVERSION moment**: the closing colon has landed, the span is
  now one glyph and one edit unit, and its own colon must not be read as a fresh opening.
- **The closing-colon bug**: a colon that CLOSES a ":word:" run is not an opening one even when the word turned
  out to be unauthored. Without that, typing an unauthored shortcode left the whole 60-entry list up behind the
  caret and the next Enter inserted an emoji instead of sending the line.
- **The glyph is centred in a FIXED column**, so every ":shortcode:" starts at the same x. Laying each at its
  own measured width left the labels ragged (emoji are variable-width), and a list you read down while typing
  is exactly where that shows.
- **A row's padding is asymmetric on purpose**: 8 on the left, 12 on the right so the label clears the panel's
  own scrollbar rather than running under it.
- **Insert from the picker takes the keys it needs first**: while a list is up, Enter inserts the selection
  instead of sending, and Escape closes the picker without cancelling the line (the second Escape does).

## sizing, scale and fonts

- **The stored width is clamped to an ABSOLUTE ceiling (512) on load; `ensure_layout` narrows it per frame to
  the window's fraction (60% of `ui_width()`) without writing that back.** So a stored 512 survives a spell in a
  4:3 window instead of being permanently cut down to it, and a window wide enough to push the fraction past 512
  cannot turn that into a legal size. The fraction (not a pixel number) is what keeps the ceiling meaningful at
  4K and keeps the box clear of the minimap and action bar at every window size. The height bounds are
  authored in ROWS (3 to 20 = 39 to 260 logical) off the row pitch, so "three lines" cannot drift from it; the
  8 visible rows are only what the DEFAULT height gives.
- **Fonts are re-resolved at every entry point and never stored**: the cache may re-bake or evict a lazy size
  between frames (`font_cache.h`), so a held pointer would dangle; the block warms first, then binds, the way
  `tooltip_style::bind_fonts` does. The field re-seats its measuring faces the same way before caret and
  scroll maths.
- **The atlases are debounced, the metrics are not**: a COLOUR emoji atlas is expensive to bake, so the block
  keeps drawing at the size it has until the scale has held still (`chat_scale_settle_seconds`) - a slider
  swept through its presets must not bake at every step. Metrics are reported in logical units whichever atlas
  backs a face, so nothing moves meanwhile, only sharpness. At scale 1 the body and emoji faces resolve to the
  pinned screen-density entries rather than minting a second copy; the chip's smaller size is lazy at every
  scale and is a plain monochrome atlas, a fraction of the emoji bake's cost. The old size is dropped after the
  re-resolve so the cache does not accumulate them.

## drawing details

- **The scrim is drawn last-measured-first**: the pill and input row are measured and seated BEFORE the draw
  because the scrim must know where the block ends before it can cover it (an open input line extends the same
  wash down to its hairline as ONE rect, so the log and the field read as a single surface). Its strength
  eases on the same ~140 ms cadence as the scrollbar and grip (no third timing) and starts dimmed, which is what
  an empty log is. Only the band the log actually shows counts as "chat to read": a line that has aged out is
  not, though it stays retained and reachable by scrolling. The right-edge fade is stepped because `fill_rect`
  has no gradient and a texture for a wash this small is not worth a bake.
- **The scrubber's colours add no new shade and no baked art**: gold while held, the scrollbar's own stone tone
  otherwise. The grip is three short L-shaped notches, each inset one pitch further and shorter by the same,
  reading as the mockup's diagonal hatch; the length runs to the corner because at 9 logical px stopping a
  pitch short left the innermost notch nothing to draw.
- **The "return to current" pill is armed on press and activated on release inside.** Returning to current clears
  the unseen count and the pill vanishes with it, so activating on the press meant the held look was never on
  screen for a single frame - which is why it never had a pressed state. It is also what a button does (press,
  drag off, release cancels). The pill sits BELOW the log box, outside the log's hover, so its hover is tracked
  separately every frame (correct even when it appears or moves under a pointer that has not travelled) and
  gated on whether it has been placed yet. It is square: at 14 logical px a radius reads as a smudge.
- **Clip bleed on a tight row**: a 13 px row on an 11 px face is deliberately tight; the glyph box is centred in
  it, and when the box is TALLER than the row the clip bleeds by the difference or the top row loses a pixel.
- **A notice is not chat**: no channel colour (a refusal in faction red would read as something somebody said)
  and no speaker to attribute it to; it shares the store only so it ages, scrolls and is retained like a line.

## testing surface

- The input line's decisions that do NOT move the channel are journalled onto the same `chat_channel` event:
  where a backspace on the empty faction line landed (`armed`, `repeat_ignored`) and what a leading backslash
  turned out to mean (`escape_armed`, `escaped`, `escape_literal`), so both rules are assertable from the
  journal instead of by pixel-hunting. The `reason` that moved a channel (`open`, `invoker`, `backspace`) is
  journalled, never shown. No-ops outside a testing build.

## known drift (noted 2026-09-29)

- The invoker table (`chat_channel_invokers`, one `!` row) is a `static constexpr` in `chat_overlay.h`, while
  `plans/completed/chat_system.md` phase 9 ("channels are server data") says the client builds this table from
  the delivered channel resource. Phase 9 is not built; the plan sits in `completed/` because the rest shipped.
- The retained log's `message` store is the unit the deferred history dialog is meant to read (one store, never
  a second); say lines never enter it today (ephemeral), so say is dropped in the overlay and handed to `on_say`.
