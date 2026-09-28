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
