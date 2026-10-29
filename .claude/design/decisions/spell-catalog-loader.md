# spell catalog loader and columns: what the boot validator tolerates, repairs or drops, and why

_Part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`.
Moved (condensed) from `spell_service.h` and `spell_service.cpp` comments by the 2026-09-28 short-comments
sweep (server batch G4); the code keeps a one-line summary. The design is `plans/partial/spells.md` (the item numbers
below are its); resolution behaviour is `spell-resolution-mechanics.md`, status behaviour is
`status-effect-mechanics.md`, and the per-column hit-cap and stagger rulings are in `server-tuning.md`._

## the loader's stance

`spell_service` loads the spell catalog, its outcome sets and the shared status catalog from `world.db` and is
read-only afterwards. **The boot validator is the third of three gates the schema cannot express** (the other
two are the CHECK constraints and the seed generator). SQLite deliberately carries no upper-bound CHECK on the
enum columns - relaxing one would need a table rebuild - so SEMANTICS are checked here: a row whose kind
requires a reference it does not carry is DROPPED and logged rather than resolving something wrong at cast
time. An `unimplemented` behaviour is KEPT, not dropped: it is a legitimate seeded state that the cast gate
refuses and the spell book greys.

- **Every read is `SELECT *`, never named columns**, because naming a column a not-yet-migrated `world.db` lacks
  would fail the whole statement. The price is that an absent column reads as 0, so PRESENCE is checked
  explicitly and named in a boot warning (bug 0018's silent-nothing shape: "every shield grants +0 defence").
  Each missing column is named separately because its symptom differs and one message would be diagnosed as one
  fault; the check runs on the first row only.
- **A factor's safe value is 1.0 but an absent column reads 0.0** (infinite action time for speed, "deals
  nothing" for damage), so presence is tested and a missing column repairs to normal rather than being trusted.
- **A missing child table degrades to the safe direction:** a pre-0078 `world.db` yields no
  `status_effect_damage_modifiers` rows, so every status keeps "no protection", never "everything is immune".
- **Warn versus error is a decision.** `persists_through_death` (0116, 4.79) is an ERROR: its absence degrades
  to the ruling itself (death clears every status), so nothing breaks, but a server newer than its data should
  not run. `disguises_factions` / `masks_identity` ARE presence-checked though only the client acts on them
  (through the status cache row), because this is the only check that would catch a `world.db` missing that
  migration. `cast_success_modifier_pct` is deliberately NOT checked - 0106 removed its last consumer, and a
  warning about it would train the eye to skip real warnings. `protection` is not in the list either; it moved to
  `status_effect_damage_modifiers`, checked where that table is read.
- **Outcome rows are sorted by (ordinal, id)** so the apply ORDER is deterministic and matches what a reader of
  the table sees; the ordinal is not unique (rows in one `roll_group` deliberately share one), so id breaks ties.

## repairs, clamps and drops, one line each

- **Beat mode:** an absent `emits_beats` reads as drawn per tile (the noisy side of the fault, 0063/0069, 4.42);
  an unknown value is repaired to `per_tile`, because the mode set is closed and falling through would make the
  outcome invisible, the one failure 4.42 exists to avoid. `beat_mode` is named for the mode, not the column, so a
  stale `if (outcome.emits_beats)` boolean read fails to compile instead of silently misreading a new mode; it
  is presentation only in every mode and must never gate application.
- **Multi-strike (0072, 4.48):** `strike_count` floors at 1 (0 strikes is not a resolver behaviour) and its
  ceiling is said out loud - the schema's CHECK is a lower bound only, so an authored 10000 is legal SQL but
  would schedule far more than the wire's `max_strike_count` can draw (derived from `max_spell_beats`; a
  `static_assert` keeps the two numbers equal). `scatter_radius` has NO upper clamp, deliberately: it multiplies
  no list and its strikes are bounds-checked like any tile, so it degrades to "most strikes fell off the map" and
  not to a runaway cost. `is_multi_strike()` is the one predicate for the question: either field alone is enough
  (count 1 with scatter above 0 is a legitimate "one strike somewhere random"; count above 1 with scatter 0 is N
  strikes stacked on the anchor). The defaults (count 1, scatter 0) make every row written before the columns
  existed UNCHANGED BY CONSTRUCTION - the resolver does not enter the multi-strike path for them.
- **`strike_step_ms`** is clamped to the wire ceiling like `beat_step_ms`, and the resolver also clamps the SUM,
  since a legal step multiplied by a legal roll index can overflow a u16.
- **Corridor radius is clamped, not dropped.** A radius costs (2r+1)^2 tiles once on an area row but at EVERY
  step of a corridor, and the schema's only bound is `radius >= 0`, so an extra digit would become a world loop
  that never returns.
- **`splash_damage_pct` is presence-tested (0084) because 0 is a legitimate authored value** ("impact tile
  only"): trusting `cell_int` on an unmigrated `world.db` would silently strip every splash. The fallback is 100
  (the identity) and the result is clamped to 0..100, since a percentage outside it either inverts the splash
  rule or heals. Splash is applied to the ROLL, never to the band (one roll per application, then scaled; a
  separate draw would narrow the variance).
- **Ground fields (0093):** width and height are read unclamped and floored at 0 - the bound that matters is on
  the cell PRODUCT, enforced at placement where a truncation can be described (`max_field_cells` is a bound on the
  WIRE, since every cell is its own `ground_field_appeared`; the loader still warns when width x height exceeds
  it). `field_shape` is NOT repaired - guessing a shape lays real hazard cells nobody authored, so an unknown one
  is dropped. `field_width`/`field_height` are full tile counts, the only place in the schema that is not a
  half-extent (4.49 explains why the strike spells were refused this). `max_field_cells` stays a `constexpr`
  under the balance-dial test (`hard-rules.md`): it bounds the wire, not play, and the size a field covers is
  already authored per spell. The numbering of `ground_field_shape` is INVERTED against Magic.cfg's `Value11`
  (1 = RECT, 2 = WALL, where 1999 has 1 = wall, 2 = field); `plans/completed/ground_fields.md` 7 claimed otherwise and was
  corrected in world.db 0093's header - do not name the enum off `Value11`.
- **The field gate has two halves.** The row-only half (hard rule 9: invalid data is logged and disabled) runs in
  `outcome_fault`; the cross-set half - does each `place_field` row's payload set exist and use targets a field
  can honour - is a SECOND pass because it cannot be judged until every set is read. The placement row is
  dropped, not the payload (the payload rows may be a legal set elsewhere), and the pass reads first and erases
  after: a `place_field` naming its own set would otherwise have the predicate reading the very vector
  `remove_if` is shuffling. All four row checks are mandatory - each alone leaves a field that looks authored but
  does nothing. A field payload row cannot use every cast-row shape (no caster or named target to anchor
  against, and `create_item`/`place_field` would run on every tick rather than once per cast).
- **A `roll_group` with every member at weight 0** can never pick a winner; the rows are KEPT and the fault named
  at boot, since dropping them would not make the spell work either. A group is judged as a group because the
  row-at-a-time validator cannot see it.
- **Duration 0 means indefinite** (user, 2026-09-08, Invisibility; 4.62); only a negative duration is refused.
  The validator cannot check that something else (a break column, a `remove_status`, a logout) will end an
  indefinite status - it refuses the shape, never the meaning.
- **`hp` is restore-only** (4.50 item 5): a `restore_pool` on hp is a deliberate redundancy with `heal`, but a
  `drain_pool` on hp IS damage and belongs on that path (mitigation, the brand, experience, the kill), so it is
  refused rather than repaired. The pair is pinned in all four directions so a symmetric over-tightening cannot
  delete the legal restore-hp authoring.
- **`beat_step_ms`** absent falls back to the 1999 cadence rather than 0 (0 means "no ramp" here); a present
  value is clamped, since the schema carries no upper-bound CHECK. `spells.duration_ms` is retired by 0093 and
  NOT read: a field's lifetime belongs on the placement outcome, `spell_outcomes.duration_ms`. The column still
  exists (SQLite cannot drop it without a table rebuild) and reads 0 on every row; do not re-add the read.
- **Cast range is floored at load to at least view range** (`plans/partial/spells.md` 822: seeded 9, floored to
  `spell_view_range_tiles` 13); `cache_service.cpp` floors the client's copy with the same constant so the gate
  and the book cannot disagree.
- **`castable_in_no_damage_zone` (0081)** is read here, and this read is why the column is no longer bug 0018's
  pattern: it was migrated, seeded on eleven rows and shipped to nothing (the whole tree held one mention, a
  comment). An absent column reads 0 = REFUSED, which is both the column's DEFAULT and the safe direction. The
  flag can disagree with its outcomes; the loader says so and disables nothing, since the author may have meant
  it ("damaging" covers a damage outcome and an `apply_status` rider ticking on an afflicting status).
- **A `none` outcome may still draw.** An unconditionally-illegal `none` made Celebrating Light's firework
  unshippable (4.50 item 4): the client's whole visual and one-shot sound live inside the per-outcome beat loop,
  so a purely cosmetic spell needs a `none` outcome that emits a beat. Do not re-tighten it; the row it would
  delete is a firework.

## the damage-type forest (0112, 4.73b)

- The forest is nine rows: `physical` and `elemental` the roots, `melee` and `arrow` under the first, the five
  elements under the second. The parent is the only column with any mechanism behind it - 0111 stores a DECLARED
  aspect, not a closure, so duplicating the parent relation into every spell row cannot drift from it. The
  closure is computed once at load (a hit's set never walks a parent on the damage path) and is depth-bounded at
  `max_aspect_parent_depth`, since a CHECK cannot express "no cycles" on `parent_id`; a dangling parent stops the
  walk. `cache_service` uses the same closure, so the catalog and the client cache cannot disagree on a spell's
  displayed element.
- **The forest is trusted only if it IS the 4.73b forest** - gated on data (does `aspects` hold the hidden
  `elemental` group), not a schema number. **Below 0112 it is not read at all:** on an 0111 database it would
  close Lightning Bolt to {electric, air} with no `magic` in it (the retired cast floor used to add it), leaving
  every spell unprotected with no symptom until a ward was measured. Every spell then carries
  `magic_pass_aspects()`, which a ward keyed on either `magic` or `elemental` still catches. It is an error, not a
  warning: the server is newer than its data and every element-keyed rule is inert.
- `magic_pass_aspects()` and `melee_pass_aspects()` are CODE, used where no row is consulted (the status tick, the
  three melee sites), so the loader checks the seeded forest still has the shape they assume - a forest that
  re-parented `melee` or `elemental` would split data from what those hits carry.
- Each declaration is judged on its own closure, so one bad row cannot poison a good one. A non-element
  declaration (`melee`/`arrow`/`physical`) is refused: a spell never carries Physical (4.73b), and `physical` or
  `arrow` would misfire a melee-only ward. A retired type is kept and named rather than dropped - no hit carries
  it, so the row is inert, but 0112 refuses to migrate while one exists, so this fires only on a hand-edited
  database.
- **`display_element_of` replaces the legacy `spells.element` column in the LOADER, not in the migration**: the
  client gates its damage number on that value, so re-pointing it in SQL would have been a client change shipped
  from the wrong side. Every `spell_hit`, field and cache row follow it; `spells.element` is consulted only when
  the damage model is not seeded.

- **What `damage.h` carried (filed 2026-09-30).** The model is `plans/partial/spells.md` 4.73b; these are the code-level reasons
  that header held and the comments cut from it no longer do.
  - **Codes are stable and never reissued**: they are stored in `hb_world` (`aspects.id`, `spell_aspects`,
    `status_effect_damage_modifiers.damage_type`) and 1-4 ride the wire as `damage_element`. A new type takes the next
    free number, 20, and is APPENDED. There is deliberately no upper-bound CHECK on the column, so a ceiling in the enum
    would turn every new type into a schema change; the seed is the authority for the numbers (an enum that disagreed
    would be a database read through the wrong names, which is why the seeded self-test asks the forest for each code BY
    NAME). Codes 7-17 are never reissued either (16 `stone` and 17 `force` were reserved by 4.63 and never declared).
    The retired eight stay declared as `retired_*` (0112 deletes their rows, but 0111 persisted them and old logs name
    them; the prefix also freed `ice` for code 4). Nothing produces them and nothing may key on them; a boot warning names
    a modifier row that does.
  - **Codes are never displayed raw**: the client turns one into a label through `damage.type.*` in lang.json, like item
    types and factions - except `elemental`, which has no label because nothing shows it. The four displayed codes are
    shared with `damage_element` and pinned by a `static_assert`, since at runtime both sides would still be valid enum
    values if they drifted.
  - **A hit's set is a fixed-capacity inline set** (`aspect_set`, 8 entries) so it is built on the damage path without an
    allocation and copied into a snapshot (a pending cast, a placed field) by assignment. NOT a bitmask: that would cap
    the type code space, which the no-CHECK rule keeps open, to save an AND a two-entry scan already wins. The capacity
    bounds the HIT, not the vocabulary; every set built today has two entries. Order is insertion order and means
    nothing (membership is the only question), so `same_members` is the only honest equality. `add` is idempotent and
    returns false only when the set was FULL and the type dropped, which a loader must say aloud (a silently truncated
    set is a protection that stops working for no visible reason); `add_all` is the union, and is the double-dip guard as
    a set operation (several declared elements accumulate their closures without counting `elemental` twice).
  - **The parent walk is bounded by shape** (`max_aspect_parent_depth`, 4): not a tunable and not in `combat_config`,
    because its only job is to stop a loop a CHECK cannot prevent (MySQL cannot express "no cycles" on `parent_id`), so
    one bad row cannot hang the boot. Growth is loud: boot names, by type, any chain that reaches it. It stays under the
    set capacity so one declared type's chain cannot fill a hit's set by itself and silently drop a second element. `add`
    de-duplicates, so a cycle adds nothing after its first lap; a chain deeper than the bound loses only the ancestors past
    it; a code missing from the forest still carries ITSELF and has no ancestors (`parent_of` is empty for an unknown
    code, 0 for a root; NULL `parent_id` reads 0). One template walk serves the catalog and the cache projection.
  - **`is_elemental_pass` has three terms and the third is not redundant**: `elemental` proves the closure went through
    the group, no `physical` is the one-direction rule, and one of the five elements is what stops a row declaring the
    hidden group by itself ({elemental} alone would pass the first two, match Magic Protection, and display as nothing a
    player could name). A future sub-element under `fire` still passes, because its closure carries `fire`.
  - **Three things carry exactly {magic, elemental}** - the judgement "this is Magic, the default element": a spell that
    declares no element; every spell on a world below 0112, where the forest is not read (an 0111 database keys the ward
    on `magic`, a 0112 one on `elemental`, and this set carries both, so the fallback cannot unprotect anybody); and a
    PERIODIC STATUS TICK, which has no type of its own (`status_effects` has no type column, so a poison tick is still
    halved by Magic Protection). When a status gains a type, only the value handed to that line moves. A melee swing
    carries the SET {melee, physical}, never a bare `melee`: Berserk's row is on `physical`, so a bare `melee` would match
    no row and the swing would silently stop doubling; there is no one-type form of either walk. Both are code constants
    because the fallback must exist precisely when the data does not.
  - **A spell declaring several elements displays its LOWEST code**: arbitrary, and said to be (nothing seeds two, a
    display value has room for one, and boot warns about a spell whose display is lossy). Magic loses to any other
    element, because Magic is what a spell is when it names no other.
  - **Where a spell's set is read** (computed ONCE at boot into `spell_definition::aspects`, every declared element plus
    its ancestors, with no floor): the beat resolver's damage arithmetic and its status-rider gate, and the ground field
    tick's two equivalents - a field holds a SNAPSHOT of the set it was placed with.
  - **Still unreached** (per the header, 2026-09-10, re-checked against `spell_service.cpp`): `arrow` is produced by
    nothing (no ranged path; Arrow Protection's 50% is authored and catches nothing); `melee` is produced and keyed on by
    nothing yet (carrying it makes a future melee-only rule one seed row); a SECOND HIT (an enchanted weapon's {fire,
    elemental} after its {melee, physical}) is not built; retired codes are produced by nothing.

## column notes that are not obvious from the name

- **`spells.id` is an ARBITRARY key, not the 1999 magic number** (4.40): world.db 0060 reseeded the table onto
  auto-increment (Blizzard's 91 became 7 and nothing joins on either), so nothing in the server may hardcode one.
  It is stable only between a reseed and the next; the durable key is `spell_name`, which is what `player.db`
  `character_spells` stores.
- **`required_spirit`** (0096, 4.50 item 8) is the first requirement that is neither INT nor level; 0 = none. At
  the time of writing it was not on the spell CACHE row - a KNOWN gap: a spirit-only gate would still display as
  castable, and closing it is a wire change for the client agent. Verify before relying on either state.
- **`inverts_movement`** (Illusion Movement #77/#95) is loaded and exposed but read by nothing: the server cannot
  enforce an input transform, since a `move_request` already carries the chosen tile.
- **`speed_modifier_factor`** (0078) replaced `speed_scale_pct` - an action-time percentage - so both the unit and
  the direction inverted; `status_gates` converts it back to an action-time multiplier for the cadences.
- **`persists_through_death`** is read once, in `world_runtime::status_survives_death`; a survivor stays in the
  death broadcast's set and is what a revive stands up with, but never survives a logout. No row sets it today.
- **`status_of_name`** (a boot-time linear scan) exists so a self-test can read the shipped row instead of
  restating its number as a literal - world.db 0099 moved Berserk's factor and a literal copy went stale
  silently (`world-runtime-self-tests.md`).
- **`m_aspects`** is kept past load only for the boot line and the self-test to read back; nothing on the damage
  path touches it.
