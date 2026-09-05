## Chat arrives - a faction log you can read and resize, speech above heads, emoji, and a moderation record

### Server (login/world)

**Added**
- `chat_send_request` (0x00EE) handling in `world_runtime`: validates the channel byte, the 192-byte cap against the RAW text, emptiness after trimming, and printable-ASCII-only content (0x20-0x7E) before accepting a line.
- Accepted lines broadcast as `chat_message` (0x00EF) carrying the speaker's real entity id, raw character name, channel and faction byte, with the text unresolved.
- `say` routes to every observer already streamed the speaker's entity plus the speaker itself, reusing `known_contains(observer.known_ids, ...)` - the existing interest-set gate, not a second notion of visibility.
- `faction` routes server-wide to every player of the speaker's side plus every traveler, unbounded by map or sight.
- Per-player chat token bucket, 1 line per 2 s with a burst of 3, seeded full at session start and never persisted.
- `chat_rejected` (0x00F0) is sent to the speaker's session on every refused line, carrying the reason that refused it; never broadcast.
- `world_runtime::reject_chat` pairs the moderation-log write and the speaker notice in one call, so a refusal path added later cannot log a drop without telling the player.
- Chat moderation log: every line, accepted or refused, written as JSONL to `bin/server/logs/chat/chat-YYYY-MM-DD.jsonl`, one file per UTC day, carrying `ts`, `account_id`, `character_id`, `character`, `faction`, `channel`, `map`, `x`, `y`, raw `text`, `accepted`, `reason` and `recipients`.
- `chat_log` block in `worldserver.json`: `enabled` (true), `directory` (`logs/chat`), `retention_days` (90), `compress_rotated` (true).
- Day files roll at UTC midnight, are gzipped on a worker thread, and are deleted past the retention window; a truncated final line after a crash never blocks the next boot from appending.
- `debug_kill_request` (0x00F1) handler kills the requesting player through the existing `kill_player` path, emitting the ordinary `attack_event` (`killed = 1`, no attacker) and `entity_hp` push (`DEF_CLAUDE_TESTING` only, handler and registration both).

**Changed**
- The faction channel is refused to travelers, and chat is refused entirely from a dead session on both channels; the dead gate precedes the traveler gate, so a dead traveler records `dead`.
- `broadcast_chat` returns the recipient count so the moderation record carries the real reach.
- Chat records are written outside `hb::log` on purpose, so no log level or console setting can drop one and chat never floods `worldserver.log`.

**Fixed**
- Corrected the `world_runtime` comments claiming chat refusals deliberately had no reject packet, and the dead-gate comment claiming the client does not mirror that rule.

### Client

**Added**
- `chat_overlay` (`src/client/chat_overlay.{h,cpp}`): the top-left faction log and the input line beneath it, per `design/plans/chat_system.md`.
- Faction log at logical (6,6), 375x104 default, 11px Open Sans on 13px rows, text style D (one colour per channel over the original RGB(5,5,5) three-offset shadow) on a scrim ramped to nothing at the right edge.
- 10px hanging indent on wrapped rows as a spoofing control, so only a message's first row may touch the left edge.
- 4/2/1 scrollbar with an 8px scrubber floor on a transparent gutter, invisible at rest, 140ms hover fade, held visible while scrolled; wheel and scrubber drag both scroll.
- Return-to-current pill with the unseen-line count, square with a white hairline, normal/hover/pressed states, activating on release-inside and playing `play_ui_click()`.
- 200-line retained history; lines fade out of the overlay after 30 s but stay in the store and return at full alpha when scrolled.
- Input line: gold hairline underline plus a boxed uppercase channel chip in the channel's own colour, no panel and no fill; Enter opens, Enter sends, Escape cancels.
- Channel invokers are one `chat_channel_invokers` table consulted by the input line; `!` is consumed the instant it is typed at position zero and never reaches the field or the wire.
- A backslash at position zero escapes an invoker (`\!` sends a literal `!` on say); a backslash anywhere else is ordinary text.
- Clearing the channel takes two consecutive discrete backspaces on an empty field; auto-repeat is ignored, so holding backspace stops dead at the channel.
- `event::repeat` carries SDL's held-key flag through the window layer so a handler can tell auto-repeat from a fresh press.
- Overhead say bubbles: anchored 65px above the speaker's foot (the 1999 `sY - 65`), following the sprite, wrapping at 210 logical px, 6 s per message, one bubble per speaker with a six-message queue dropping the oldest whole message on overflow.
- Emoji substitution across every chat surface via `emoji_text` (split, measure, wrap, draw), with an unauthored shortcode rendering raw.
- Emoji picker on a bare `:`, filtering per keystroke with the matched prefix in gold, six 19px rows with a fixed 16px glyph column, gold always-visible scrubber, Tab/Enter inserting and playing `play_ui_click()`.
- `text_box` emoji-token mode and `set_chromeless`: a `:shortcode:` is one edit unit, and a field can draw with no fill or border.
- The chat overlay rides `ui_scale` about its anchor corner with its own `chat_scale_reference` of 1.0, and a debounced re-resolve of the block's font atlases.
- Hover-only resize grip: width 200 to 60% of `ui_width()`, height three rows to twenty, gold while held, double-click resets, size persisted to `client.json` and clamped on load.
- `chat_resizable` game setting (default on) with a row in Settings -> Game -> Interface; off hides the grip and locks the current size.
- `chat_rejected` renders as a muted speakerless notice line; consecutive notices with the same reason collapse into one carrying a repeat count.
- Bridge commands `mouse_down` / `mouse_up` (so `down -> move -> up` synthesizes a real drag) and `kill_player`, plus `hb_key`'s `repeat` argument; journal events for chat, say, the picker, resize and the say anchor.
- The colour emoji face is a pinned screen-density binding: 12.79 ms, 256 KiB at x2.25.

**Changed**
- `in_game_screen` routes `chat_message` and `chat_rejected` into the overlay, sends through `chat_send_request`, seeds the viewer from `apply_spawn`, and draws the overlay above the world and below the HUD and dialogs.
- Chat input runs before every world hotkey, so an open line owns the keyboard and Escape closes it rather than recalling.
- The world-to-overlay anchor is one `entity_overlay_anchor`; the say bubble and the hover nameplate both resolve through it instead of each holding the same expression.
- `font`'s word-wrap is a measurer-parameterised template shared by the face's own wrap and the emoji-aware one; `text_box` gained `set_font`, `get_caret` and `replace_range`.
- `max_ui_scale` 2.0 -> 1.5 and the preset list drops 175% / 200%, so the block can no longer overflow the 480-tall view with the picker open.
- The chat traveler tag reads `world.faction.aresden` / `world.faction.elvine` rather than a private `chat.side.*` pair.
- `general.hba: data/lang.json` gains the `chat.*` and `settings.*_chat_resizable` ids and the two bare faction names.

**Fixed**
- `font::wrap_text_hanging` never force-broke a word wider than the column unless it was the first on its line, letting one long word emit a row several times the column width.
- The scrim covers the whole log box at its live size rather than a rect derived from the rows carrying text, so an idle or single-line log no longer leaves the anchor corner empty.
- `chat_send_request`, `chat_message` and `chat_rejected` were missing from the journal's packet-name table, so all chat traffic logged as `unknown`.

**Removed**
- Say-bubble segmentation - the three-line cap, the splitter, the per-segment timer and the trailing continuation mark - after testing showed a full-length bubble reads fine.
- The log scrollbar's painted track; the bar is a scrubber on a transparent gutter.

### Project

**Added**
- `design/plans/chat_system.md` - the settled spec for both channels, both surfaces, the wire, the input rules and the moderation log.
- `design/plans/spells.md` plus three evidence documents (`spell_system.md`, `spell_effects.md`, `spell_rendering.md`) - the spell system designed but not started.
- `design/bugs/0004`-`0008`: duplicate character sessions, the undismissable lost-connection dialog, UI chrome off-screen at high scale, players invisible to the cursor, and internal-name columns drifting and not being unique.
- `stage/server/db/dev/player_chat_faction_fixture.sql` - `Corwin` and `Isolde` Elvine, `Sigrun` Aresden, unblocking the faction matrix; `Botfighter` stays traveler so its kit and recall home are unaffected.
- Shared label namespaces documented in `coding_standards/wire-data-logging.md`, with the test for what belongs in a shared `lang.json` namespace.

**Changed**
- `design/effects/schema.md` section 6 rewritten: it described `fx.<name>` recipes, `phases` and six motion primitives that were never built, while `CLAUDE.md` named it the only spec for the schema.
- `agent_bridge_playbook.md`: the 20 MB screenshot cap has no shot-heavy exemption, plus the drag recipe, the character-select slot order, the one-socket-per-client rule, and the trap that a multi-character `hb_text` never triggers per-keystroke logic.
- `.claude/agents/test.md` and the playbook list the four fixture characters and note that faction is hand-placed because `characters.faction` has no writer anywhere.

Summary: chat lands end to end across `world_runtime`, `chat_log`, `chat_overlay`, `say_bubbles` and `emoji_text` on four new messages (0x00EE-0x00F1), with a JSONL moderation record, a `DEF_CLAUDE_TESTING` kill hook, and the spell system designed but unstarted. (2026-09-04)
