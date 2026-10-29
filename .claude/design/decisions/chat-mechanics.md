# chat mechanics: refusal vocabularies, delivery scope, and Confuse Language (server batch G3b, 2026-09-28)

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Implementation rationale for `world_runtime.cpp`'s `handle_chat`, `reject_chat`, `jumble_chat_text` and
`broadcast_chat`; the design (channels, the dead-player rule, the moderation log, rate limit) is
`.claude/design/plans/completed/chat_system.md`, and Confuse Language's spec is `plans/partial/spells.md` 4.50 item 22.
Moved (condensed) from code comments by the 2026-09-28 short-comments sweep; the code keeps a one-line summary._

## refusals and audiences

- **The moderation log's reason vocabulary and the wire's are deliberately separate.** The log's names are read
  by a human months later and are a contract with whatever parses those files; the wire's are read by the
  client now. The log names the RULE that fired, the wire names what the speaker LACKS - one refusal, two
  audiences, so neither is derived from the other. `reject_chat`'s switch is the only bridge and is written out
  in full with no default, so a reason added on either side shows up as a missing case in review.
- **A refusal goes to the speaker only**: it is not content, and broadcasting one would hand a spammer an
  amplifier. It carries the reason and no text (the client still has what it typed).
- **Say is heard by those who already KNOW the speaker's entity** - a bubble is an on-character overlay, so a
  recipient can only render it if it knows the entity; the same gate `broadcast_equipment_change` uses for the
  other on-character visual. That known set IS the interest radius (reconciled by `stream_to` on every step), so
  it reuses the existing notion of visibility rather than inventing a second one. Faction is irrelevant: say is
  the one channel both sides share. Faction chat is server-wide, never limited by map or sight; the speaker's
  own side hears it, and a traveler reads BOTH sides' channels.

## Confuse Language (#42): `jumble_chat_text` and its delivery

- **The jumble is applied PER RECIPIENT AT DELIVERY** - the one placement that can express the user's spec,
  "jumbles the players incoming and outgoing chat messages" (spells.md 4.50 item 22): OUTGOING is carried by the
  SPEAKER (every listener gets the scrambled line), INCOMING by the LISTENER (every line they receive, whoever
  spoke), and only the delivery loop sees both ends at once. The test is an OR per listener, since only the
  listener half varies. 1999 did it at the SENDER (`HGServer/Game.cpp:9730` rewrites the packet buffer in place
  before routing), which can only implement the outgoing half and corrupts the one copy everybody shares; ours
  leaves the serialized message untouched and builds a second one for the listeners that need it, so an
  unafflicted pair is byte-for-byte unaffected by somebody else's confusion.
- **The speaker's own echo is scrambled too**: a confused speaker satisfies both tests and the client never
  echoes its own line locally (it draws what comes back) - matches 1999, and is the honest read of "impossible
  to see what other players are saying anywhere".
- **One scramble per line, not per listener, built LAZILY**: two confused listeners see the same gibberish (one
  serialize instead of N, indistinguishable to anyone not comparing screenshots) and the overwhelming majority of
  lines are heard by nobody confused, so those pay nothing. It is seeded from the roller ONCE PER LINE, so the
  same sentence said twice does not give the same gibberish twice (it would if the seed came from the text).
- **`jumble_chat_text` is PURE with its own tiny LCG** (Numerical Recipes' 32-bit constants; "it is scrambling
  chat, not generating keys") so a self-test can pin its output - taking `m_roll` would make the result depend
  on every other roll the frame happened to make. It draws from the HIGH bits (`state >> 16`): an LCG's low bit
  alternates every step and would make every other output letter come from half the alphabet.
- **The 26-letter alphabet is not a tunable** (hard rule 10 puts balance numbers in data; this is neither a
  number nor balance). The two things a designer would move are already columns: the duration
  (`spell_outcomes.duration_ms`) and whether a status jumbles at all (`status_effects.jumbles_chat`).
- **`chat_jumble_seed_max` is a constant for the same reason** (hard rule 10): it is the range of a nonce, not a balance number - what a designer would move about the spell (its duration, whether a status jumbles) is already a column. It is named rather than written inline because a bare literal inside a roll range is where a "why that number" question goes unanswered (server batch G4, 2026-09-28).

## the moderation log file (server batch G4, 2026-09-28)

- **The log is deliberately NOT routed through `hb::log`**: a moderation record must never be silently dropped by a diagnostics level filter, so it is the one sanctioned exception besides a CLI's primary output. It is a JSONL file per UTC day, one writer, never read back by the game; buffered, never fsynced, and its failure never affects delivery.
- **A crash can leave the final line truncated**, so on open it reads ONE byte (the file is never parsed) and starts a fresh line when the file did not end cleanly - the truncated record stays a single bad line instead of fusing with this run's first record. Rejected text is whatever the client sent, so anything outside the printable window is escaped, which is what keeps one line one record; the field vocabularies are the moderation contract and are never renamed silently.
