# chat system

> **STATUS: BUILT** (moved to `.claude/design/plans/completed/` 2026-09-05). Shipped in commit `2427f2f` - the faction log, say bubbles, emoji and the moderation record.
> This file is the DESIGN RECORD of how that was decided and built - not a live to-do list.
> Anything it marks as deferred or open BELOW is still deferred: shipping the headline work
> did not close those, and they were not re-audited when this banner was added.
> The landed architecture belongs in the decisions ledger (`.claude/design/decisions.md`), not here.

Two channels, two surfaces. Settled from the mockup review on 2026-09-04; every decision below is
the user's call unless marked OPEN. Read this before touching anything chat-related.

The visual reference is the published mockup (17 plates, composited over a real 1919x1080 client
frame). Where this file and the mockup disagree, this file wins - it was written after.

## the two surfaces

| | faction | say / local |
|---|---|---|
| where | top-left overlay | above the speaker's head |
| who sees it | same faction; travelers see BOTH | anyone who can see the speaker, any faction |
| history | 200 lines retained, scrollable | none - ephemeral (OPEN: until the history dialog lands) |
| colour | `#d97a7a`, own lines `#e56c6c` | `#ece7db` |

Neither channel ever appears on the other's surface. That is the whole shape of the feature: one is
a record you scroll, the other is a moment attached to a person.

## the UI logical space

Everything is authored in the client's UI logical view - `ui_width() x 480`, ~853x480 at 16:9,
2.25x device scale at 1080p. Never device pixels, never a hardcoded 640.

## the faction overlay

- Anchored top-left at **(6, 6)**. Default **375 x 104** logical. 11px Open Sans, 13px line height.
- **Text style D**: the 1999 colouring kept whole - one colour per channel, the original three-offset
  RGB(5,5,5) shadow, nothing reweighted - over a dark scrim that fades to nothing on the right.
- **The scrim spans the WHOLE log box, not just the rows that have text** (revised 2026-09-04). It is
  the window's background, so the box is a place that exists whether or not anyone has spoken - which
  is also what tells a player where chat lives and why the newest line sits at the bottom.
  - **Full strength** whenever the pointer is over the chat OR there is live chat to read.
  - **Dimmed** when neither is true - no hover and nothing current. Dimmed, not gone: the box stays
    findable, it just stops competing with the world. The earlier build drew the scrim only behind
    live rows, so a single line put a floating band ~180 logical px below the anchor and an idle log
    left the corner completely empty, which read as "there is no background".
  - It follows the box through a resize and through `ui_scale`, since it IS the box.
- **Hanging indent of 10 logical px on wrapped lines.** This is a security control, not typography: a
  continuation line starting at column zero can be crafted to read as a fresh `[Name]:` line from
  someone else. Only the first line of a message may touch the left edge.
- **Scrollbar** 4 / 2 / 1 logical (track / scrubber / clear each side), scrubber floored at 8 logical.
  Invisible at rest, fades in over 140ms on hover, and stays up the whole time the log is scrolled
  off the bottom.
- **Return to current**: a pill under the last line carrying the count of unseen lines, click to
  return. **It is a BUTTON and must behave like one** (revised 2026-09-04, from testing): the
  mockup's faint `rgba(244,238,222,.22)` hairline was designed before anyone tried to click it, and
  in practice it reads as decoration - no attenuation, no hover response, no sound. This supersedes
  the mockup on this one element.
  - Three visual states, the same normal / hover / pressed the kit's buttons carry
    (`content_box.cpp`, `button_frame_hover_offset`). Hover must be UNMISTAKABLE, not a nudge - it is
    the only cue that the thing is interactive at all.
  - It plays the conventional interface-feedback sound on activation, `play_ui_click`
    (`sound_manager.cpp`, "the conventional interface-feedback id every widget activation plays").
    Every other widget in the game does; this one silently did not.
  - Quiet AT REST is still right - it sits over the world - but quiet at rest and dead on hover are
    different things, and only the first was asked for.
- 8 lines visible at the default height, 200 retained, lines fade out of the overlay after ~30s but
  stay in the history.
- **Resizable**: a hover-only grip in the bottom-right corner, gold while held, double-click to
  reset. Width 200-512 logical (the ceiling is 60% of `ui_width()`), height 39-260 (three lines to
  twenty). Stored in logical px. Gated on the `chat_resizable` game setting, default ON; turning it
  off hides the grip and LOCKS the current size rather than resetting it.
- **The size PERSISTS to `client.json`** (added 2026-09-04) as two game fields in logical px, so the
  box a player sized is the box they get on the next boot. Absent fields mean the 375 x 104 default.
  - **Clamped on LOAD** to the same 200-512 x 39-260 bounds, so a hand-edited or stale value can
    never produce a box the grip could not have made.
  - Written when a drag ENDS and on the double-click reset - not per frame while dragging, which
    would rewrite the file continuously for the length of a gesture.
  - Independent of `chat_resizable`: turning resizing off locks the size and the stored size still
    applies at boot, so "off" preserves what you chose rather than reverting you to the default.
- The clamps are chosen so the box can never reach the minimap (starts past 663) or the action bar,
  whatever the player does - so its draw order against them never comes up.

## the say bubble

- Anchored above the speaker's head, centred, and it **follows the character** for as long as it
  lives. Never detached, never re-parented to a fixed screen position.
- Max width **210 logical**. **No height cap** - the box grows upward until the message is spent.
  192 bytes wraps to about six lines at this width, and the byte limit is the only ceiling it needs.
- **No segmentation** (reverted 2026-09-04 after the user tested a long message in the world: a
  full-length bubble reads fine, so the problem segmentation solved does not exist). Gone with it:
  the three-line cap, the 3s-per-segment timing, and the trailing `...` continuation mark. A message
  is shown whole, once, for **6 seconds**.
- **Messages still QUEUE, they do not cut in**, and the queue survives the reversal on its own
  merits - two of them:
  - **One bubble per speaker, ever.** Without the queue a second message would draw while the first
    is still up, and two blocks of text over one head either overlap or stack into a column. The
    queue is what guarantees the surface holds exactly one message per character at a time - which
    matters more now that a message can be six lines tall instead of three.
  - **Nothing is said unseen.** Typing a second line while the first is still up would otherwise mean
    nobody ever saw the first, and the speaker has no way to know.
  - Cap at six messages; on overflow drop the oldest WHOLE message. Every message costs the same 6s
    of head time whatever its length, so the queue is measured in messages.
- **No name and no faction in the bubble.** The name above a character is the existing hover
  nameplate (`in_game_screen::draw_entity_overlays` - it already shows a player's name AND side, and
  a creature's kind and faction). Chat must not draw a second one. A reader who wants to know who
  spoke hovers them, or reads the history dialog when it lands.
- **Scale agnostic, and that is a rule rather than an accident.** The bubble belongs to a character
  in the world, not to the interface, so `ui_scale` must never touch it - the same reason the HUD and
  minimap sit outside it. Verified by measurement: bubble cap-height held at ~14-16px across
  `ui_scale` 100% and 200% while the faction log's text went 26px -> 54px. It is drawn outside every
  push-scale scope; keep it that way.
- Known limitation, not currently reachable: `say_bubble_foot_offset` (65) is a FLAT offset above the
  foot anchor, matching the 1999 client's `sY - 65`. The anchor itself is zoom-correct (it comes from
  `entity_render_center`), but the 65 is not scaled by camera zoom - so at a zoom other than 1.0 the
  bubble would sit wrong relative to a larger or smaller sprite. Camera zoom is `DEF_CLAUDE_TESTING`
  only today, so release is unaffected; whoever ships zoom must scale this offset with it.

## draw order

Bottom to top: world, **say bubbles**, chat overlay, action bar / HUD / minimap, **dialog windows**,
cursor and screen fades.

The say bubble is the one chat surface a player can walk underneath the chrome. When that happens it
draws UNDER and is clipped - it is never nudged, never given a gap to sit in, and never allowed over
the top. This is not negotiable for the action bar in particular, whose height is a live 50-200%
`action_bar_scale` about its bottom-centre: any rule that moved the text to dodge it would have to
re-derive the bar's top edge every frame and would still lose at 200%.

## the input line

- Opens on Enter, sends on Enter, cancels on Escape. Sits directly under the log so typing grows the
  block downward and the history never moves.
- **A gold hairline underline plus an uppercase channel chip** in the channel's own colour. No panel
  and no border - the window stays transparent.
- **While the line is OPEN it carries the scrim too** (added 2026-09-04), for contrast against
  whatever is under it. Typing is the one moment the player must be able to read their own text
  exactly, and a bare shadow over pale cobblestone is the case that fails. It is drawn as a
  CONTINUATION of the log box's scrim rather than a second band - open the line and the log and the
  field read as one surface, at full strength, because an open line means the chat is active by
  definition. Closing the line returns the box to its own hover/live-chat rule.
- **The channel is the first character, consumed the INSTANT it is typed** (revised 2026-09-04,
  replacing an earlier rule that waited for a second character). A `!` typed at position zero flips
  the chip to FACTION immediately and never appears in the field - there is no moment where a stray
  bang is visible and no wait to see which channel you are on.
- **This is a GENERAL rule, not a rule about `!`.** Every channel invoker, present and future, is
  consumed the moment it is typed at position zero and never remains in the message. Build it as one
  table of `invoker character -> channel` that the input line consults, not as a special case for the
  bang: `!` is simply the only entry today, and guild / party / whisper will be more. Adding a channel
  must mean adding a row, never re-deciding this interaction.
- **Clearing the channel takes TWO discrete backspace presses on an empty field, and key repeat does
  not count.** Holding backspace to erase a message stops dead at the channel: auto-repeat must never
  run past the end of the text and silently drop you to say, because the next thing you type would
  then go to the whole street instead of your faction. Two deliberate presses, or nothing.
- **A backslash escapes an invoker**, so a say line CAN begin with one when that is what you meant:
  `\!` at position zero sends a literal `!` on say. Being explicit beats losing the character.
  - The escape is special **at position zero only**, and only before an invoker or another backslash.
    A backslash anywhere else in a message is ordinary text and is never touched - people type
    backslashes, and a message body is not a programming language.
  - `\` + invoker -> the backslash is consumed, the invoker is inserted literally, the channel stays
    say. `\` -> one literal backslash. `\` + anything else -> both characters stay exactly as typed,
    because nothing was being escaped.
  - On screen the backslash behaves like a dead key: it is visible for the one keystroke it takes to
    decide, then disappears when the invoker lands. No hidden state, nothing to remember.
- This keeps the invoker table cheap to extend. Without the escape, every character promoted to an
  invoker would be one more that a say line could never start with - a cost that grows with the table.
  With it, the only character that can never be typed alone at position zero is the backslash itself,
  and it can be typed as `\`.
- **192 bytes**, the input simply stops accepting past it. The counter counts the SHORTCODE, not the
  glyph (see emoji), because that is what is actually sent.
- Local 2s send cooldown so the server's rate limit is rarely reached.
- **A dead player cannot speak on either channel** (user's call, 2026-09-04). The SERVER is the
  authority and refuses it outright, recording `dead` in the moderation log. The client must say so
  rather than let the line vanish: today a dead player types, presses Enter, sees nothing happen and
  even starts the 2s cooldown. Mirror the traveler treatment that already exists - the line opens,
  the chip reads a muted refused state, and Enter is refused locally - so the two "you may not send
  this" cases look and behave the same instead of one being explained and the other silent.

## emoji

The set already ships: `general.hba: data/emoji.json`, 60 shortcodes in six sections (14/6/8/14/12/6), read by
`emoji_store` at boot. `emoji_store.h` names the chat parser as the consumer it was written for.

- `:shortcode:` converts **in the field as you type**, the moment the closing colon lands. The glyph
  is a single unit: one backspace removes the whole thing, never half a shortcode.
- **A bare `:` opens the picker** under the input line, six rows of 19 logical px, scrolling for the
  rest; every keystroke filters and the matched prefix is picked out in gold. The panel shrinks to
  fit its matches. Arrow keys move, Tab or Enter inserts, Escape closes it without cancelling the
  line. Its scrollbar is the log's 4 / 2 / 1 geometry with a GOLD scrubber, and unlike the log's it
  is always visible - the panel is transient.
- **The wire carries the shortcode, not the glyph.** The server stores and broadcasts `:smile:` and
  never sees a codepoint, which keeps the whole path ASCII and means an emoji costs the packet what
  its shortcode costs. Substitution is a client render step.
- An unauthored shortcode renders raw, per the project's show-server-content-raw rule.
- **Inserting from the picker plays the interface-feedback sound** (`play_ui_click`), because a
  commit is a widget activation and the codebase says every one of those makes the sound. Scoped to
  the COMMIT only: opening the picker, filtering as you type, moving the selection and an insert
  refused for breaking the 192-byte budget are all silent.
- `emoji_face_height` is 12 logical px, sized for a 14px body line; chat is 11px, so a glyph reads
  about a pixel proud of the text. Accepted - a second atlas at a chat height would double the bake.
- The colour face is minted lazily by whoever draws first. Chat will be first, so **it needs
  pinning** (`screen.h` already carries a note to that effect).
- The emoji carries its own colours: `font::draw_emoji` does not tint, and the text shadow does not
  apply to it.

## ui scale

The chat overlay - log, input line and picker - rides the existing `ui_scale` slider (0.5-2.0 in
0.25 steps), scaled about the ANCHOR corner: `push_scale_about(scale, 6, 6)`, so the box grows down
and right and the corner never moves.

**Chat takes its own reference of 1.0**, not the dialogs' 0.75. The 0.75 exists so baked dialog ART
reads right at a 100% default; chat has no baked art, and borrowing it would make the default a
quarter smaller than everything specified here. This is the same precedent the action bar set with
its own 0.95 - add `chat_scale_reference` beside the others in `graphics_settings.h`.

**`ui_scale` is capped at 150%** (user's call, 2026-09-04), down from 200%: `max_ui_scale` 2.0 -> 1.5
and the preset list loses `1.75` and `2.0`, leaving 0.5 / 0.75 / 1.0 / 1.25 / 1.5. At 200% with the
picker open the chat block ran ~16 logical px past the 480-tall view, which falls straight out of
"scale about the anchor corner so it grows down and right" - flipping the picker above the input
would contradict the pivot rule, so the ceiling moves instead. This is a GLOBAL setting: it scales
every dialog window, not just chat, so anything that only broke above 150% is now unreachable.

Two ends need clamping rather than trusting the multiply: a whole-pixel floor on the scrollbar (at
50% the 1px clear border is half a pixel), and the column capped as a fraction of `ui_width()`.

The emoji atlas is re-baked whenever the effective scale changes, so the slider wants a debounce.

## tags, and who sees what

Faction is carried by the TAG TEXT, never by colour - Aresden and Elvine share one red, the same
rule the building art follows.

| channel | speaker | Elvine sees | Aresden sees | Traveler sees |
|---|---|---|---|---|
| faction | Corwin (Elvine) | `[Corwin]: ...` | nothing | `[Elvine] [Corwin]: ...` |
| faction | Sigrun (Aresden) | nothing | `[Sigrun]: ...` | `[Aresden] [Sigrun]: ...` |
| say | Isolde (Elvine) | bubble | bubble | bubble |
| say | Botfighter (Traveler) | bubble | bubble | bubble |

These are the real dev fixture characters, all on the `botprobe` account: `Corwin` and `Isolde`
Elvine, `Sigrun` Aresden, `Botfighter` traveler. `characters.faction` has NO writer anywhere in the
codebase - it is read once at world-enter and never persisted - so the values were placed by hand
(`stage/server/db/dev/player_chat_faction_fixture.sql`). Whoever builds faction selection adds the
first write path.

- A **Traveler reads both faction channels and cannot speak on either.** The channel prefix does
  nothing for them and the input line says so.
- Say carries no faction tag for anyone: say is about who is in front of you, the tag is about a
  channel you are borrowing.
- Player names are RAW - server-authored content, never localized. Nothing the server authors is
  localized and nothing crosses the wire pre-resolved: `chat_message` carries the speaker name and
  the message text as raw bytes, and `chat_rejected` carries an enum, not a sentence. Only
  client-authored UI - the channel words, the bracket punctuation, the pill, the hint, the rejection
  wording - comes from `lang.json`.
- **The faction names live in the shared `world.faction.*` namespace**, not a chat-private
  `chat.side.*` pair. Two keys for one word is two places to translate and one more thing that can
  drift - the traveler's `[Aresden]` tag disagreeing with the nameplate over the same character's
  side. Faction labels are shared enum-code labels and belong to the shared block.
  - Correction of record: the bare `world.faction.aresden` / `world.faction.elvine` ids did NOT
    already exist when this was written. `faction_label` in `in_game_screen.cpp` carries only the
    COMPOUND strings (`world.faction.aresden_civilian` / `_combatant` / `_criminal`) plus `traveler`,
    `neutral` and `enemy`. The bare pair was ADDED to that block for chat, and the compound labels
    were deliberately left alone - recomposing them from fragments would break word order in other
    languages, which is a worse localization shape than the duplication it would save.

## the wire

Two messages, ids `0x00EE` and `0x00EF` (next free after `shop_state = 0x00ED`).

Everything goes to the server and comes back to everyone at once, **the speaker included**, so there
is one authority on what a message says and one code path that renders it. The client never echoes
its own line locally.

Filtering is entirely SERVER-side. The client renders whatever arrives.

- `chat_send_request` (client -> server): `channel` (u8: 0 say, 1 faction), `text` (<= 192, ASCII).
- `chat_message` (server -> client): `speaker_id` (u32 entity id, so a say bubble can anchor and
  follow; 0 when the speaker is not a visible entity), `speaker_name` (<= `character_name_size`),
  `channel` (u8), `speaker_side` (u8 faction enum, for the traveler's tag), `text` (<= 192).

**Rate limit: a server-side token bucket, 1 message per 2s with a burst of 3.** A message over the
limit is dropped and logged.

**Every refusal sends `chat_rejected` (0x00F0) to the speaker alone** - never broadcast, since a
refusal is not content. This REVERSES the original design, which had no reject packet on the
reasoning that the client mirrors every rule locally so a legitimate player never reaches the
server's gates. The dead-player rule disproved it: a rule that exists on ONE side only fails
invisibly and the player watches their words vanish with nothing said. The notice exists so that
client/server drift stops being unobservable - which is why a reason is sent even for the refusals
the client already prevents. Those are exactly the ones whose arrival proves drift.

The server pairs the moderation-log write and the notice in one `reject_chat` call, so a refusal path
added later cannot record the drop and forget to tell the player.

Consecutive notices carrying the SAME reason collapse into one line with a repeat count
(`chat.rejected.repeat`, `" (x{})"`), so a throttled burst reads `You are speaking too quickly. (x3)`
rather than three identical lines. The test is deliberately narrow - the line immediately before,
already a notice, same reason byte - so a rate-limit notice can never absorb a `dead`, and ordinary
chat never dedupes: two people saying "hi" are two lines.

## channels are server data (phase 9)

**The client is the renderer; the server is the composer.** That is the principle, and it decides the
schema: a channel's presentation SEMANTICS are the server's to state, and the client's job is turning
them into pixels. Not "the client knows what faction chat looks like and the server picks a letter".

`world.db`:

    id                INTEGER PRIMARY KEY AUTOINCREMENT
    invoker           TEXT    UNIQUE      -- exactly ONE character; empty for the default channel
    internal_name     TEXT    NOT NULL UNIQUE  -- 'say', 'faction' - cache key and raw fallback
    surface           TEXT    NOT NULL    -- 'overhead' | 'log'   : WHERE the client draws it
    ink               INTEGER NOT NULL    -- packed RGB: the channel's colour
    own_ink           INTEGER             -- your own line in it; NULL = same as ink
    scope             TEXT    NOT NULL    -- 'sight' | 'faction'  : HOW the server routes it
    requires_faction  INTEGER NOT NULL    -- 1 = a traveler may not send on it

Delivered as a new `cache_resource` at the world-enter phase, like items and creatures.

- The client reads `surface` to choose the bubble or the log, `ink` / `own_ink` to colour the text,
  and `invoker` to build its input table. It decides none of those; it obeys all of them.
- The server reads `scope` and `requires_faction` to route and to refuse. Those never reach the
  client - it is told who receives a line by receiving it, which is already true.
- `ui_colors.h` keeps `chat_say` / `chat_faction` / `chat_faction_own` only as the DEFAULTS a fresh
  seed writes into the table, not as what the renderer consults.

**Localization follows ORIGIN, so the display name moves OUT of `lang.json`**: a `loc_chat_channel`
resource keyed `chat.channel.<internal_name>.name`, raw internal name until delivered, exactly like
item and creature names. `chat.chip.say` / `chat.chip.faction` are deleted. `NO SIDE` STAYS in
`lang.json` - it is client-authored UI about a refusal, not a channel name.

**The wire changes**: `chat_send_request.channel` and `chat_message.channel` carry the table's `id`,
and the `chat_channel` enum goes away. Both sides land together.

### the boundary that remains

`surface` and `scope` are enums of IMPLEMENTED behaviours, not free-form. A new ROW using existing
values is pure data - adding `guild` as a faction-scoped, log-drawn channel on `#` is a row and a
cache push, nothing else. A new VALUE - a scope nobody has written, a surface nobody draws - needs
code on the side that owns it. That is the honest floor: the server composes from a vocabulary both
sides implement, and the vocabulary grows deliberately.

The client must tolerate a row carrying a `surface` it does not know: accept the channel, show its
raw name, refuse to send on it, and log once - never crash, never guess a surface.

## still open

1. **Queue depth.** Every message costs 6s of head time whatever its length, so the queue is measured
   in messages. Proposed: cap at six, and on overflow drop the oldest whole message.
2. **Say retention.** Settled as ephemeral for now - a say line exists for its seconds and is gone.
   When the history dialog lands it will need the store added underneath it then.
3. **Clip or suppress** a say bubble that a player has walked under the action bar. Proposed: clip. A
   partial line still tells you someone spoke; suppression would make the bottom of the screen a
   silent zone nobody would ever be told about.
4. **Whether your own SAY lines get a tint** the way your own faction lines do. Proposed: not yet.

## phases

Each phase is one dispatch. Client and server land the wire in the SAME change set.

1. **Contract** (PM). `protocol.h/.cpp`: the two messages, `chat_message_size`, the channel and side
   enums. Nothing else may be written until this compiles.
2. **Server**. Receive, validate, rate-limit, route (say by sight, faction by faction + travelers),
   broadcast including the speaker.
3. **Client - the faction log**. Overlay, style D, scroll, return-to-current, tags, retention.
4. **Client - the input line**. Underline + chip, the `!` rule, 192-byte cap, send.
5. **Client - say bubbles**. Overhead, follow, queue, draw order.
6. **Client - emoji, scale, resize**. Substitution, the picker, `ui_scale`, the grip + its setting.
7. **Verify** (test). Two clients, both factions and a traveler, end to end.
8. **Server - the chat log.** Moderation history to disk. Never served back to players.

## the chat log (phase 8)

A 90-day moderation record, written by the world server to disk. **It is never read by the game and
never sent to a player** - no packet, no client change, no query path. The client-side history dialog
is a different, deferred feature that happens to hold the same text.

A log file rather than a database, deliberately. Nothing here is served at runtime, joined against
game state, or transactional, and there is one writer - so a database would buy nothing and would put
chat inserts in contention with position and inventory saves for SQLite's single writer. Retention
becomes deleting a file instead of a mass `DELETE` plus a `VACUUM` that rewrites the database under a
lock.

**Format: JSONL**, one object per line, one file per UTC day:
`bin/server/logs/chat/chat-YYYY-MM-DD.jsonl` (already covered by `.gitignore`'s `bin/**/logs/`).
JSONL over a delimited format so a field can be added later without breaking whatever reads it.

Fields, per line:

- `ts` - ISO 8601 UTC with milliseconds.
- `account_id` and `character_id`, plus `character` (the name) and `faction`. **The account id is the
  one that matters for moderation** - bans are per account, and a name is the thing a bad actor
  changes.
- `channel` - `say` or `faction`.
- `map`, `x`, `y` - where it was said.
- `text` - RAW, exactly as it crossed the wire, shortcodes unresolved.
- `accepted` - bool.
- `reason` - only when rejected: `rate_limited`, `too_long`, `not_printable`, `empty`,
  `traveler_faction`, `bad_channel`, `dead` (a dead player speaks on neither channel).
- `recipients` - how many players it reached (0 when rejected).

**Rejected lines are logged too.** A spam or abuse investigation wants to see what was throttled, and
it is the cheapest signal available.

Implementation notes that are not optional:

- **Buffered, batched writes.** Never one fsync per message. Flush on a timer (~1s) or after N lines,
  whichever comes first, and flush on shutdown. Losing a second of chat to a crash is acceptable; an
  fsync on the chat path is not.
- **Not through `hb::log`.** This is data, not diagnostics - a separate writer, so a log level or a
  console setting can never drop a moderation record, and chat never floods the server log.
- **Escape to ASCII on the way out.** JSON's native shorthand where one exists (\t, \n, \"
  and \) and a \uXXXX escape for every other byte outside 0x20-0x7E. Either way the file stays
  pure ASCII and the escape is unambiguous, which is the property that matters. Accepted text
  is already guaranteed printable ASCII by the input validation, so it cannot contain a tab or a
  newline and cannot forge a record boundary - but **rejected text carries whatever the client sent**,
  which is exactly where a hostile byte would appear. The guarantee covers the accepted path only.
- **Rotation and retention.** Roll at UTC midnight, gzip the file just closed (chat compresses ~6-8x),
  and delete files older than the retention window. Retention is a CONFIG VALUE defaulting to 90 days,
  not a constant: retention is the privacy control and an operator must be able to move it without a
  rebuild. A disable switch too.
- A truncated final line after a crash is acceptable and must not stop the next boot from appending.
