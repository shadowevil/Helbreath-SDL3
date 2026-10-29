# Schemata report - the fingerprint covers other dialects' lines

From: Helbreath (PM), 2026-09-30. Schemata `v0.1.0-rc.11` (`fed066f9`), MySQL 8.4.8, Windows x64, MSVC. Status: SENT
2026-09-30 as a ticket to the Schemata session, filed there as `SCH-0002`. Follows `2026-09-29-read-schema-cost.md` (R43).

We removed SQLite from the project (our MySQL plan, phase P6). The models had two lines only SQLite used:
`Table::strict` and a `Dialect::sqlite` NOCASE collation mapping. Removing them changes no MySQL DDL, yet it changed
the fingerprint of every schema we keep.

## Requirement

**R44 - `Model::fingerprint()` hashes lines the target dialect never emits (low, correctness of an identity).**
Schemata's own documentation (`model/model.h`) says the fingerprint "excludes anything that does not reach the
database", but on MySQL it includes `Table::strict` (documented as "Nothing on the MySQL family") and collation
mappings declared for other dialects (`Dialect::sqlite`). Measured on `v0.1.0-rc.11` in our P6 (2026-09-30), from
the live world fingerprint `71341c2d1ca4adf8`: removing `strict` alone gave `a78f6c7c...`, and removing the SQLite
collation mapping alone gave `ec0c49c5...`. Either removal changed all three schemas' fingerprints (world, gamedata,
player), although each emits 0 DDL on MySQL; this was proven on copies of the live schemas, 0 statements each. Cost
per affected schema on the next boot: one full live-schema read plus a `__schemata_meta` rewrite, about 0.3 s extra
on world here (0.64 s against 0.35 s to world ready). Only the documentation was read, not the source.
Ask: the fingerprint covers only what the target dialect emits, so adding or removing a line that affects only
another dialect leaves it unchanged. Acceptance: a model differing only in `strict` or in another dialect's
collation mapping fingerprints identically on MySQL, and any change that alters MySQL DDL still changes it.
Our side: nothing to change; we took the one-time re-record in P6 (new fingerprints world `a78f6c7cac4c4756`,
gamedata `4118225ac8e985d9`, player `0d1e87134921bacb`).

## How it was measured

- **Copies of the live schemas:** `mysqldump --single-transaction` of each schema, restored into scratch schemas
  with every schema name rewritten (cross-schema keys and the `__schemata_meta` bindings).
- **Control:** the original model booted on one copy and reported "fingerprint unchanged" for all three, so the
  copies are faithful.
- **New model:** on a fresh copy, default policy, 0 statements per schema, no warnings, and new fingerprints recorded.
- **Second boot:** "fingerprint unchanged" for all three.
