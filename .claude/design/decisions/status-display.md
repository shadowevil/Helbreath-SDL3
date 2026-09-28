# status display - the icon bar and the body tints (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Spec: `plans/spells.md` 4.43, 4.47,
4.50, 4.53, 4.76, 4.80. Moved from `status_icon_bar.*` and `status_overlays.h` comments by the 2026-09-28
short-comments sweep (the icon-table history recovered from the pre-sweep backup)._

## the icon bar (`status_icon_bar`)

- **Layout, as the user corrected it against the running client (2026-09-07).** Positives are anchored
  to the bar's LEFT edge and pack rightward, negatives to its RIGHT edge and pack leftward, each side
  taking up to HALF the bar. An earlier reading centred a half-width strip and gave each side a quarter;
  the user, looking at that on screen, said the positioning was doing "some math wrong" - the halves are
  the two halves of the WHOLE bar.
- **Countdowns are deadlines, not accumulated frame deltas.** `application.cpp` runs a fixed 60 Hz
  accumulator capped at 5 updates per rendered frame and ZEROES the leftover when it saturates, so a
  frame that took 5 s hands the game 83 ms of simulated time and throws 4.9 s away. An accumulating
  countdown loses exactly that; a deadline does not, because the wall clock ran regardless. The same
  immunity covers alt-tab, a debugger breakpoint, and the pauses the bridge tooling causes.

## the status -> symbol table (`icon_bindings`)

An authored table on purpose: a status's internal name and its art file's name often differ, and no
string rule turns one into the other. A deliberate gap (a bare backing plate) is the designed behaviour
for an unbound status - a wrong symbol is read as fact where a gap is read as a gap. The boot-time audit
(`bound_status_names`, called from `in_game_screen`) checks every key against the status cache, so a
server-side rename reports instead of silently unbinding.

- **absolute_magic_protection** (world.db migration 0095, status id 8): the symbol (the barred disc with
  fire, ice, lightning and void plumes turned away, frame 1) was always on the sheet; only the binding was
  missing. The user named the frame on 2026-09-08 ("it's not using it's status icon which is 1 in the
  status_icons, 00 in general.hba"). It is NOT magic_protection's symbol: the two wards share one AURA
  sheet told apart by hue, so the icon is where their difference is stated outright.
- **chilled** - one key, once two. Migration 0077 renamed status id 1 from `freeze` to `chilled` (it only
  slows; it never immobilised). While that migration was authored but not deployed, both spellings were
  bound - scaffolding with a stated removal condition. Met once world.db reached migration 103; the
  `freeze` row was removed.
- **berserk**: the symbol existed from the start; the binding waited for a `berserk` status row, because a
  guessed internal name is worse than a visible gap. The body treatment (4.50 item 18) uses the same name,
  so both halves of 4.53 (an icon for the owner, a body visual for everyone else) agree. If the server ever
  seeds it under another name, this row and the `statuses.json` record change together.
- **immobile / paralyzed share one symbol** (migration 0097 seeds two rows). They differ only in duration
  and whether damage breaks them; what they do to you is the same, and the icon says what is happening,
  not which spell caused it. The pie timer separates them (30 s vs 15 s). Unlike freeze/chilled, these are
  two permanent statuses, with no removal condition.
- **invisible** (not `invisibility`, the art file's name). The last time this pair drifted, the body
  treatment in `statuses.json` was keyed on the file name and did nothing at all. The symbol (a translucent
  figure dissolving into water and air, frame 9) was authored and baked on 2026-09-08; until then the
  status drew its plate alone.
- **inhibited** (migration 0097, id 12; art file `inhibition_casting`). Until 2026-09-08 its symbol was
  withheld ON PURPOSE: the only stand-ins were the two WARD frames, which would have told a player they were
  PROTECTED from magic at the moment they were cut off from casting it - the exact inverse. The new symbol:
  a hand whose arcane charge is breaking apart.
- **burn** on the `burning` frame. Held back until 2026-09-08: a fire glyph and a `burn` row resembling
  each other is not a statement that they mean one thing. Answered, not assumed: there is one burning
  status (Mass Fire Strike, Meteor Strike) and one fire glyph.
- **electrocuted**: held back for the opposite reason - the art existed and the status did not. Migration
  0105 seeds it as id 18.
- **babbling, confused, illusion, illusion_movement**: the four symbols authored on 2026-09-08. Two follow
  the art/status split - the file is named for the spell that inflicts it, the status for what the victim is
  doing.
- **Complete as of 2026-09-08**: all eighteen status_effects rows are bound and the sheet has no unauthored
  symbol. A statement of fact, not a property - a nineteenth status makes it incomplete, and the audit says so.

## body tints (`status_overlays`)

- **1999 has four mechanisms, not one** (`working/reference/original/Client/Game.cpp`): :8622-8634 is ONE
  body draw with three branches - `PutTransSprite` when invisible, `PutSpriteRGB` with per-channel offsets
  when frozen, plain `PutSpriteFast` otherwise; :9669 is Berserk's `PutTransSpriteRGB(..., 0, -5, -5)`;
  :8615 skips the shadow entirely while invisible; :42148 (status bit 0x80) is an effect SPRITE over the
  head, not a body treatment.
- **The magnitudes are ours, the directions are 1999's.** User, 2026-09-08: "all status tints were very
  light instead of being more prominent - we need them to stick out more. Same goes with berserk." The
  original's numbers are genuinely faint - Berserk moves green 8% and blue 16%, Frozen gentler still.
- **Frozen's own numbers**: the original passes `m_wR[10] - m_wR[0]/2` per channel, with entry 10
  `RGB(0, 35, 60)` and entry 0 `RGB(100, 100, 100)` (Game.cpp:711-724; entry 10 is assigned a gold first
  and immediately overwritten - the comment there calls it "buggy"). That is (-50, -15, +10) out of 255: red
  pulled down hard, green a little, blue nudged up.
- **Keys must match the server's status names** (`authored_keys`): `statuses.json` once authored
  invisibility's translucency under `invisibility` while world.db calls the status `invisible`, so the model
  was correct and nothing ever looked it up - a shipped bug.
