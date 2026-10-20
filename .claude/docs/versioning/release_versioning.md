# Release Versioning

## Manual Version Format

```text
Major.Minor.Patch
```

The release version is never incremented automatically, and **never without the user's explicit
decision** (binding user rule, 2026-09-03). **A version branch keeps its version, period** (binding
user rule, 2026-09-11): once the branch is cut, no component's release moves on it - not per change,
not per push. Version changes are decided deliberately, per component, when a NEW version branch is
cut; agents do not propose bumps mid-branch, and no release moves as a side effect of shipping a
change.

## Three Components, Three Versions

There is **no single project version**. The project ships three parts that change independently,
and each carries its own hand-assigned release:

| Component | Covers | Owned by |
| --- | --- | --- |
| **client** | the game client and its assets | the `client` agent |
| **server** | the world server and the login server, versioned together as one | the `server` agent |
| **sql** | the databases: schema, migrations and seed data | the `sql` agent |

They are assigned in one place - `client_release`, `server_release` and `sql_release` in
`src/shared/util/version.h` - and moving one never moves another. When a new version branch moves
the client release, server and sql stay exactly where they were unless the user moves them too.

The rules below (Major / Minor / Patch / maturity) apply to each component **separately**, read
against that component's own scope: a "new feature" for the client is a rendering or UI feature,
for the server a simulation feature, for sql a schema capability. The three may sit at different
numbers and at different maturities indefinitely - that is the point of splitting them.

The **Build ID is not split**. One build produces every component from one source state, so all
three report the same `<High>+<Low>` and differ only in the release half
([`build_id.md`](build_id.md)).

**Bumps happen only when a new branch is cut, and only for the components it works on** (user rule, 2026-10-07:
"we only do version bumps per new branch"; "if no work was done in the project i.e. server/client - then no version
bump"). The user decides each touched component's number when the branch is cut; sql is the PM's judgement.

Ownership and who may bump what: [`../team_workflow/5-versioning.md`](../team_workflow/5-versioning.md).

## Major

```text
1.4.2 → 2.0.0
```

Use for:

- major gameplay overhauls
- major feature additions
- fundamental gameplay changes
- large system redesigns
- expansion-level changes
- changes that significantly alter the game

Incrementing Major resets Minor and Patch to `0`.

## Minor

```text
1.4.2 → 1.5.0
```

Use for meaningful additions such as:

- new features
- new items
- new creatures
- new buildings
- new quests
- new maps or areas
- new mechanics
- moderate gameplay additions

Incrementing Minor resets Patch to `0`.

## Patch

```text
1.4.2 → 1.4.3
```

Use for:

- hotfixes
- bug fixes
- performance improvements
- UI adjustments
- small balance changes
- maintenance
- generalized changes with very minor or no gameplay impact

## Development Maturity

### Alpha

Use while major systems are still changing or incomplete.

```text
0.0.1-alpha
```

### Beta

Use once major systems are substantially established and development is focused on testing, balance, polish, and fixes.

```text
0.6.0-beta
```

### Stable

The first stable production release removes the maturity suffix.

```text
1.0.0
```

Typical progression:

```text
0.0.1-alpha
→ 0.x.x-alpha
→ 0.x.x-beta
→ 1.0.0
```
