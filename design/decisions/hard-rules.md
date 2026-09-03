# hard rules

_Split out of `design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `design/decisions.md`._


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
4. **All directories and file names lowercase** (Linux/Windows compat). `reference/original/` interior is
   exempt (frozen). Vendored upstream files keep upstream names.
5. **Asset paths resolve from a runtime variable**, default = executing directory + relative
   path. No compile-time absolute roots. Solution-relative pathing in all build files.
6. **Dependencies are opt-in per project** via explicit props import; nothing globally visible.
7. **All runtime output via the shared logger `hb::log`** (`src/shared/util/log.*`) â€”
   deliberately the **first shared client/server component**. Console sink: short timestamp +
   color-coded level; file sink: `<app>.log` with full date+time in the working directory;
   crashes always forced to `runtime_error.log` (entry-point catch + terminate handler).
   `log::initialize("<app>")` opens every `main()`. Full spec: `coding_standards.md` Â§13.
8. **Coding standards: `claude_docs/coding_standards.md`** (summary in `CLAUDE.md`) â€” snake_case for all identifiers (no Hungarian/PascalCase/`k` prefixes), tabs + Allman braces, `m_` members, `hb::shared|client|server|tools::` namespaces, `unique_ptr`-only ownership, exceptions-for-fatal / bool-for-recoverable, `//` comments only. Sole exception: packed wire-protocol structs keep Hungarian field names to mirror the 1999 byte layout. JSON keys we author are snake_case.
