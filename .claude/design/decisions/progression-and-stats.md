# progression & stat system (2026-07-01, user-approved)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Full design in `working/reference/historical/docs/plans/progression-and-stats.md`; this records the landed architecture. SEVEN primary
stats replace the 1999 six: Strength, Vitality, Dexterity, Intelligence, Magic, Spirit, Agility (canonical
wire/DB order). Charisma was dropped as a dump stat - but its `characters.charisma` column is NOT NULL with
no default and SQLite cannot cheaply add one, so migration 0010 leaves the column ORPHANED (never read/shown)
and the login-server insert writes the base floor into it to satisfy the constraint. Spirit + Agility are new
columns (default = base). Classless: five EMERGENT archetypes (Warrior/Mage/Archer/Support/Battlemage) are
just starting stat spreads, not classes.

TUNABLES are server config, streamed to the client at world-enter so tuning needs no client rebuild: base 10
per stat, 10 creation points, 200 per-stat cap (combat_config `stat_caps`), 160 level cap + 3 points/level
(leveling_config `max_level`/`points_per_level`). Creation is validated by RULE (each stat in
[base, base+creation_points], the seven sum to base*7 + creation_points = 80), never against a preset.

WIRE (protocol.h): `world_enter_response` gained the 7 stats + unspent pool + the four limits. New messages:
`allocate_stats_request` (0x00B3) carries SIGNED per-stat deltas (a whole batch, staged client-side then
submitted with Apply; negatives reserved for a future respec, rejected today) and `stats_updated` (0x00B4)
is the authoritative push after a level-up or an allocate (accepted -> new stats; rejected -> unchanged, so
the client re-syncs). VITALS recompute SERVER-ONLY (`combat_config` pool formulas); the client is only ever
told the resulting current/max numbers, and current is preserved across a recompute (a bigger max never tops
you up).

POINT RECONCILIATION at world-enter enforces `base + allocated + unspent == earned`, where earned =
creation_points + points_per_level*(level-1). This makes the migration self-correcting: a character created
under the old 6-stat model (or leveled before points existed) picks up the right pool on next login, and the
dropped charisma is refunded into it. Over-allocation (a tuning-down / hacked save) clamps the pool to 0 and
leaves stats intact (no forced respec). The reconciled pool + any allocation persist through the normal save.

ARCHETYPE PRESETS live in `world.db` (`archetype_presets`, migration 0028, five seeded rows: code, lang_id,
seven stat columns summing to 80). The creation screen currently MIRRORS these as a hardcoded client table
(an archetype `< >` selector that fills the steppers); delivering them from world.db (so a designer re-tunes
without a client rebuild) is a deferred step - the login server would open world.db read-only and serve them.

OUT OF SCOPE for this slice (wire/DB left ready where noted): respec of committed points, spells/battlestaffs,
concave anti-dump combat curves, gear stat-requirements, mastery, professions. FUTURE (needs the cache):
per-stat descriptions as a subscript line under each stat in the allocate panel + Character sheet, delivered
as server-authored cache content (not lang.json) so designers re-word without a client rebuild (see the plan).

## rationale filed from server code (2026-09-28, server batch G2)

_Moved verbatim (condensed) from `world_runtime.cpp` comments by the 2026-09-28 short-comments sweep._

### world-enter: the point-economy reconcile and the charisma refund

`handle_world_enter` re-derives `unspent = earned - allocated` on every entry, where `earned` is the
creation grant plus `points_per_level` for each level gained. This makes the migration off the old
6-stat model self-correcting: a character created before points existed, or leveled before the point
system landed, picks up the right pool on its next login - and the charisma column dropped in migration
0010 (orphaned, never read) is refunded into the pool through the same arithmetic rather than a special
case. An OVER-allocated character (a tuning-down, or a hacked save) has its pool clamped to 0 with stats
left intact - no forced respec; the correction is banked on the next ordinary save.

### world-enter: `criminal_count` was `is_criminal`, and it always held a count

The column read `is_criminal` until the 2026-09-28 standards wave; it always held a COUNT, never a flag
(the column refuses a negative and `set_criminal_count` floors at 0). Renamed for what it is.

### world-enter: `restore_pool` reads NULL, not a -1 sentinel

The persisted current HP/MP/SP columns used a `-1` sentinel for "never saved"; they are now nullable and
refuse a negative, and NULL means "start at full" for a fresh character. The freshly-derived max/mp/sp
locals stay the clamp ceiling for the restored value either way.

### creature_experience_award: an authored zero grants nothing (`.claude/design/bugs/0018`)

Zero in `creatures.experience_max` is a STATEMENT, not a small number: the function returns before the
band arithmetic and, crucially, before the floor-of-1 that exists for every creature that DOES grant
experience (so a genuinely small computed award never rounds away to nothing). Overriding a declared
zero and flooring a real-but-small award are different jobs, and conflating them used to pay 1 gold per
kill on a creature authored to pay nothing.

Within one creature template, damage and crit are fixed at load - only HP and defense roll per spawned
instance - so an instance's difficulty (and its share of the experience band) is read as its EFFECTIVE
HP: raw HP lifted by how much its defense blunts each incoming hit. The instance is positioned in
`[0,1]` on that scale (a zero-width band floors to the band's own floor), mapped into the authored
`[experience_min, experience_max]`, then scaled by the per-kill reward multiplier - the worst roll lands
at `experience_min`, the best at `experience_max`, and every kill is worth at least 1.

### grant_experience: level-up full-heals and pushes stats

`bracket(level)` returns the requirement to leave `level` and returns 0 at/after the level cap, which
both stops the level-advance loop and marks "no further progress to bank". The pool formulas carry a
level term, so a new level raises HP/MP/SP maxima; a level-up ALSO full-heals every pool to the new max
(the 1999 behaviour). Because the exp message carries no unspent-pool or stat-max field, a level-up
separately pushes the authoritative stat state so the Character sheet's stats and unspent count stay
live without a re-enter.

### handle_allocate_stats: all-or-nothing, current preserved

The whole batch of signed per-stat deltas is validated before anything is touched (atomic): any negative
delta (refund/respec is reserved wire, not enabled), a total spend past the unspent pool, or any stat
pushed over its per-stat cap rejects the WHOLE request and re-sends the unchanged truth so the client's
staged UI reverts. A validated batch is applied, the pool drawn down, then the max pools are recomputed
from the new stats; `current` is PRESERVED (a bigger max never tops a player up) and is clamped down only
if a max ever shrank - which a spend never causes, but the clamp keeps the invariant regardless.

## the Level-Up window, client side (2026-09-30 wave 3, batch w3c1)

_Moved from `stat_allocate_dialog.cpp` / `.h` comments (HB-0168). The server half is `handle_allocate_stats` above._

- **The window stages, the server decides.** The Level-Up window (opened from the Character sheet's button; a movable,
  closable, NORMAL-tier window) stages spends locally: `+` adds a point from the unspent pool onto a stat, `-` refunds a
  point staged THIS session, never one already committed. Only the whole batch crosses the wire (`allocate_stats_request`),
  and the server's authoritative stats come back through `set_state`, so a rejected batch simply re-syncs.
- **No respec in the UI.** `-` only unwinds staged points. The wire carries signed deltas for the future, and the UI does
  not offer it yet, so `-` is enabled only while a point is staged on that stat; `+` while points remain and the stat is
  below the cap.
- **Staging is independent of the authoritative state.** The owner feeds the seven attributes, the pool and the per-stat
  cap every frame; a live level-up or a post-Apply re-sync updates the numbers without disturbing a stage in progress. Any
  staged spend that no longer fits the authoritative pool (a partly rejected batch, a moved cap) is dropped, so the UI can
  never submit more than the server would accept.
- **Click amounts come from the held modifiers**: none = 1, Shift = 10, Ctrl = 5, Ctrl+Shift = all (the whole remaining
  pool for `+`, every staged point on that stat for `-`). A left click stages that amount at once. The middle button
  stages 1 immediately and auto-repeats +1 every 100 ms while held (`update`), ignoring modifiers.
