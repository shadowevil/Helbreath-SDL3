# 0008 - internal-name columns drift from the convention, and half of them are not UNIQUE

> **Status (2026-10-29, HB-0773 sweep): UNKNOWN - models now carry a lowercase check on `internal_name` and validate unique columns (HB-0226, done); whether the three drifted columns were renamed was not re-audited.**

Logged 2026-09-04 from an audit of every name-shaped column across `world.db`, `gamedata.db` and
`player.db`, prompted by the spell table's naming question. Deferred by the user to its own pass, so
it is filed here rather than in `plans/` - nothing is in flight.

Two problems: three columns drifted from the `internal_name` convention, and half the cache-key
columns are not `UNIQUE`. The second one can actually bite; the first is why it was noticed.

## what the audit found

`internal_name` is the established convention - `maps`, `npc_greetings`, `npc_talk_nodes`,
`npc_talk_choices` and `shops` all use it. Three tables do not, and by their own comments they should:

| table | column today | evidence it IS an internal name |
|---|---|---|
| `items` | `item_name` | its comment: "canonical internal name (at-a-glance / logs)" |
| `item_effects` | `effect_name` | its comment: "canonical internal name (at-a-glance / logs)" |
| `creatures` | `display_name` | the cache resource is documented as "creature templates (display_id + **internal_name**)", and the wire resolves `creature.<internal_name>.name` |

`creatures.display_name` is the worst: `display_name` and `display_id` sit in one table meaning
different things - a localization key and an art handle - and read as a matched pair.

**Correctly different, leave alone.** `accounts.name` / `characters.name` are player-authored, not
internal names. `character_position.map_name` is a cross-database reference to `maps.internal_name`,
and its comment explains why it is a name and not a numeric FK (it cannot be enforced across separate
database files).

### the part that can bite

These columns are CACHE KEYS, and only four of eight are `UNIQUE`:

    maps.internal_name              UNIQUE NOCASE NOT NULL
    npc_greetings.internal_name     UNIQUE NOT NULL
    npc_talk_nodes.internal_name    UNIQUE NOT NULL
    npc_talk_choices.internal_name  UNIQUE NOT NULL
    shops.internal_name             NOT NULL          <- no UNIQUE
    items.item_name                 NOT NULL          <- no UNIQUE
    item_effects.effect_name        NOT NULL          <- no UNIQUE
    creatures.display_name          NOT NULL          <- no UNIQUE

A duplicate `item_name` means two items resolving `item.<name>.name` to one string: the wrong name in
a player's bag, with nothing in any log. Nothing stops a designer adding one today.

**Collation is inconsistent too** - only `maps` uses `COLLATE NOCASE`, so `Bread` and `bread` are two
rows in `items` but one in `maps`. Whichever answer is right, it wants to be the same answer
everywhere.

## decisions a fix must take BEFORE any code

1. **`NOCASE` or not, and everywhere or nowhere.** These names are typed by hand by designers, which
   argues for `NOCASE`; but it changes what counts as a duplicate, so it must be settled before the
   uniqueness constraints go on, not after.
2. **What to do if the live dev data already holds a duplicate.** Check first. The migration failing
   at apply time is the RIGHT outcome, but it should be discovered deliberately rather than during a
   deploy.
3. Whether `character_position.map_name` becomes `map_internal_name` for clarity. Cosmetic; the
   comment already explains it. Recommend leaving it.

## what a fix involves

The SQL and server halves are a **coordinated pair** and land in ONE change set: the columns and types
are agreed first, SQL writes the migration, and the server states the migration number its code then
requires. A rename with no matching server change is a broken server.

- **Contract first.** Settle the three decisions above and write the exact column list, so neither
  side is guessing.
- **SQL.** One append-only migration: `ALTER TABLE ... RENAME COLUMN` for the three, plus uniqueness
   for the four that lack it - a `CREATE UNIQUE INDEX` rather than a table rebuild, which gets the
   same guarantee far more cheaply. Guard it: verify no duplicates exist before the constraint goes
   on. Declares its release in a `-- release:` header like every other migration.
- **Server.** Update every read of `item_name`, `effect_name` and `display_name`, and state the
  migration number the code now requires.
- **Verify.** Boot the world server against a migrated database, confirm item, creature and shop
  names still resolve through the cache, and confirm a deliberately duplicated internal name is now
  rejected rather than silently collapsing two rows onto one string.

## the missing standards document

The audit's real lesson is that the convention was never written down, so drift was invisible until
someone went looking. The document should cover, at minimum:

- **Naming**: `internal_name` for a canonical, cache-key name; `display_id` for an art handle;
  `<thing>_name` reserved for a REFERENCE to another table's internal name (as
  `character_position.map_name` is); plain `name` only for player-authored values.
- **The localization key belongs in the column comment**, as the dialogue tables already do:
  `internal_name TEXT NOT NULL UNIQUE, -- localization 'spell.<internal_name>.name'`. A reader should
  never have to hunt for the cache key.
- **A cache key is `UNIQUE`, always**, and the collation rule is the same in every table.
- Which database owns what, and why a cross-database reference is by name rather than by id.
- The append-only migration rule and the `-- release:` header, cross-referenced to
  `.claude/docs/versioning/`.

It belongs in `.claude/docs/`, alongside the versioning docs it will reference.

## what is NOT known

- Whether any duplicate values exist in the live databases today. Not checked.
- Whether `gamedata.db` has name-shaped columns worth auditing. The scan found none, but it holds
  runtime state rather than authored content, so that is expected rather than confirmed.
