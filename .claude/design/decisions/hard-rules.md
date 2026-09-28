# hard rules

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


1. **No magic numbers.** Every constant is named and labeled.
2. **Client+server shared logic lives in `shared/`.** Never duplicated.
3. **Localization splits by ORIGIN** (refined 2026-06-30, the client-localization audit) â€” **client-
   authored** UI strings and shared **enum-code labels** (item.type.*, faction.*, ...) live in
   `stage/client/data/lang.json` (one universal file: string-ID map, per-locale variants inline
   `"enUS"`/`"enGB"`/...; `enUS` = default/fallback, only locale for now; baked-in literals only for
   pre-asset-load fatals). **Server-authored content** (item / map / NPC names + descriptions,
   authored in the server DBs) is a **client-cache deliverable** â€” never in lang.json, never
   pre-resolved on the wire. Interim until the cache lands: the wire carries the INTERNAL name and the
   client shows it RAW (no display transform) - a deliberate choice so un-localized server content stays
   visibly obvious (snake_case on screen) instead of being cosmetically hidden. See *item systems
   roadmap* (`item-systems.md`).
   UNIFIED LOCALIZATION TABLE (LANDED 2026-07-02, migrations 0029 + 0030): the per-system localization tables
   (`item_localization`, `effect_localization`) were folded into ONE world.db `localization` table - a FLAT
   `(key, locale, text)` key->text store (no field column/enum). The key is a dotted, fully-qualified
   `<identifier>.<entity>.<field>`: the IDENTIFIER is the content kind (`item`, `effect`, `archetype`, `map`),
   the ENTITY the row's raw internal name (`dagger`, `heal`, `warrior`, `aresden`), the FIELD which text of it
   (`name`, `description`) - e.g. `item.dagger.name`, `effect.heal.description`, `map.aresden.name`. Internal
   names are snake_case (no dots), so the key parses unambiguously; a new text kind is just a new field token,
   a new content kind a new namespace - neither needs a schema/code change. The grammar + the key builder live
   in `shared/game/localization.h` (the single source of truth: namespace + field tokens + `key()` helper);
   the old `localization_field` enum is gone. Map display names moved OFF the interim lang.json path into this
   table (0030, `map.<name>.name`; names from the Helbreath wiki + descriptive fallbacks). Creatures were the
   last holdout: 0031 renamed `creatures.display_name` -> `internal_name` (snake_case, like `item_name`) and
   seeded `creature.<name>.name` from the Helbreath Nemesis monster list; the server streams the raw internal
   name until the cache localizes it. The old per-system
   tables are DROPPED; `item_service` routes `item.*`/`effect.*` rows to their definitions by entity name.
   Nothing on the wire changed - it still carries only the raw internal names (an item's `item_name`, an
   effect's `effect_name`, an archetype's / map's name), which ARE the join keys - and everything still shows
   RAW today per this rule. REMAINING (the cache system, still deferred): the server delivers this whole table
   to the client ONCE as a bulk cache (not per-message) that the client loads + refreshes reliably; the client
   then builds a key from the raw name it already holds and looks it up, falling back to the raw internal name
   when a key is missing/stale.
   **Strings have one owner** (user rule, 2026-09-28): "Avoid duplicating strings on the server and the
   client where possible. If the server must own it, it should be sent via cache. If the client must own
   it. It should be in a localization file."
4. **All directories and file names lowercase** (Linux/Windows compat). `working/reference/original/` interior is
   exempt (frozen). Vendored upstream files keep upstream names.
5. **Asset paths resolve from a runtime variable**, default = executing directory + relative
   path. No compile-time absolute roots. Solution-relative pathing in all build files.
6. **Dependencies are opt-in per project** via explicit props import; nothing globally visible.
7. **All runtime output via the shared logger `hb::log`** (`src/shared/util/log.*`) â€”
   deliberately the **first shared client/server component**. Console sink: short timestamp +
   color-coded level; file sink: `<app>.log` with full date+time in the working directory;
   crashes always forced to `runtime_error.log` (entry-point catch + terminate handler).
   `log::initialize("<app>")` opens every `main()`. Full spec: `coding_standards.md` Â§13.
8. **Coding standards: `.claude/docs/coding_standards.md`** (summary in `CLAUDE.md`) â€” snake_case for all identifiers (no Hungarian/PascalCase/`k` prefixes), tabs + Allman braces, `m_` members, `hb::shared|client|server|tools::` namespaces, `unique_ptr`-only ownership, exceptions-for-fatal / bool-for-recoverable, `//` comments only. Sole exception: packed wire-protocol structs keep Hungarian field names to mirror the 1999 byte layout. JSON keys we author are snake_case.
9. **INVALID AUTHORED DATA IS LOGGED AND DISABLED, NEVER SILENTLY ACCEPTED** (user, 2026-09-07) -
   *"The C++ should log any SQL discrepancies not just allow it. Invalid configuration is real and
   should be logged as an error or warning, effectively disabling that specific thing."* A row the
   code cannot honour is a CONFIGURATION FAULT and must behave like one: **name it in the log, disable
   that one thing, and keep running.** Three parts, all required:
   - **Log at `warning` or `error`, naming the ROW and the OFFENDING VALUE** - not a count. A "dropped
     N rows" line tells nobody which ward stopped working.
   - **Disable the specific thing**, not the system. One bad outcome drops that outcome; it does not
     refuse the spell, and it never takes the server down.
   - **Validate against the C++ MEANING, not merely the column's range.** A value inside a CHECK can
     still be one the code has no case for, and only the enum knows which integers are named.

   **The rule exists because the silent path shipped a real bug.** Migration 0078 seeded Magic
   Protection's modifier on `damage_type 2`; a PM ruling then renumbered the enum so 2 became `air` and
   `magic` became 6. The loader validated only `aspect > none`, so the row loaded cleanly, attached to
   the ward, and waited for a pass no code can produce - **the ward mitigated nothing in combat and
   displayed 0%, with no warning anywhere.** Fixed by world.db 0080.

   **The reusable half:** an enum lives in C++ and the rows live in SQL, so **neither language can
   notice the disagreement** - which is why the check must be written deliberately and cannot be left
   to a constraint. A `CHECK` cannot do this job: a ceiling makes every new enum member a full table
   rebuild, and it would not have caught this bug anyway, since 2 is inside any range that admits 12.
   And note what no automatic check can catch: a **wrong-but-named** value (a row on `fire` for a ward
   that meant `magic`) is legal to both sides. What the rule buys is that a renumbering can never again
   strand a row silently.

   **A decision that renumbers an enum invalidates every row already seeded against it** - including
   rows in migrations written but not yet applied. Whoever makes that ruling owns re-checking the seeds.

---

## 10. A TUNABLE NUMBER LIVES IN DATA, NEVER IN A C++ CONSTANT

**User, 2026-09-08, twice in two minutes:**

> "Berserk should be modifiable via data not hard-coded. Hope that was accounted for"
>
> "We do not like hard coded data if we might want to modify it"

**THE TEST, in the user's own sharpening of it the same day:**

> "Hard coding is fine for specific things, but real thought needs to be put into it. **Is it something
> that might be a balance tuning in the future?**"

So the rule is NOT "no constants" and it is NOT a mechanical sweep. **Hard-coding is legitimate**, and the
obligation the rule creates is a moment of thought at the point of writing the number, answering one
question: *could this ever be a balance dial?* If yes it belongs in `world.db` (content) or
`worldserver.json` via `combat_config` (behaviour), both of which already carry precedent - spell
magnitudes, `criminal.brand_per_kill`, the regen weight maps. If no, a `constexpr` is the right answer and
nobody should be moved by the rule to change it.

**What stays a constant, and stays without apology:** a protocol id, an enum value, a buffer size, a bit
width, an array bound, anything the wire depends on. Nobody balances those, and making them configurable
makes them breakable. A number that exists so something CANNOT go wrong is an invariant, not a dial.

**The failure this rule guards against is the ABSENT decision, not the constant.** A tunable number that
became a literal because nobody paused to ask is the fault; a literal chosen deliberately, with the reason
stated, is correct even if someone later disagrees with it. That is why every application of this rule must
report BOTH lists - what moved to data, and what deliberately did not, each with its one-line reason.

**Why it earns a hard rule rather than a preference.** A hard-coded balance number is invisible twice
over: it does not appear in any migration, so the acceptance diffs that guard our content cannot see it,
and it cannot be changed by the person who owns the balance without a build. Every tuning pass this
project has run - eight of them on the damage catalogue alone - was possible only because the numbers were
rows. The moment one is a literal, it stops being tunable and starts being an engineering task.

**The trap that produced this rule.** A number can be data and still LOOK hard-coded, which is how it was
raised: Berserk's factor is authored on `status_effect_damage_modifiers` and read at
`world_runtime.cpp:4824`, but a SELF-TEST fixture nearby held `constexpr double berserk = 1.5` as a
literal. It read no row, so it could never fail, and it survived the row moving to 2.0 while asserting the
old value in a comment. **A test that restates a data value instead of reading it is a second source of
truth**, and it drifts silently by construction. Tests read the row.

**Applied retroactively the same night** to the summon cap, the summon lifetime fallback, the resurrection
revive fraction and the offer expiry - all authored hours earlier as constants, all genuinely tunable.
