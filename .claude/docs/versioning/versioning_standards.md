# Versioning Standards

This directory defines the project's shared versioning rules and environment-specific build requirements.

## Core Version Format

```text
Pre-release:
Major.Minor.Patch-(alpha|beta):<Channel>.<High>+<Low>

Stable DEV / TEST:
Major.Minor.Patch:<Channel>.<High>+<Low>

Production:
Major.Minor.Patch:<High>+<Low>
```

Examples:

```text
0.0.1-alpha:DEV.41279+37580
0.6.0-beta:TEST.19342+58121
1.5.0:DEV.41279+37580
1.5.0:TEST.41279+37580
1.5.0:41279+37580
```

## Three Components

There is no single project version. **client**, **server** (world + login) and **sql** (the
databases) are versioned independently, each with its own hand-assigned `Major.Minor.Patch` and
its own maturity, because they change apart. The Build ID is shared - one build, one source state.
Which component owns what, and the rules for each: [`release_versioning.md`](release_versioning.md).

## Starting Point

```text
0.0.1-alpha:DEV.<High>+<Low>
```

Typical maturity progression:

```text
0.0.1-alpha
→ 0.x.x-alpha
→ 0.x.x-beta
→ 1.0.0
```

## Shared Standards

These rules apply to every environment:

- [`release_versioning.md`](release_versioning.md) — Major, Minor, Patch, alpha, beta, and stable release rules.
- [`build_id.md`](build_id.md) — Build ID derivation and decoding.
- [`version_display.md`](version_display.md) — Canonical formatting and user-facing presentation.
- [`database_versioning.md`](database_versioning.md) — how the standard reaches the databases: the code-first schema, data-migration release declarations and the frozen legacy chain (its `schema_migrations` table is retired).

## Environment Standards

Environment-specific behavior must be kept separate:

- [`environment_dev.md`](environment_dev.md) — local and active development builds.
- [`environment_test.md`](environment_test.md) — QA, staging, and release-candidate builds.
- [`environment_prod.md`](environment_prod.md) — production publishing and release builds.

Environment files may reference the shared standards rather than redefining them.

## Environment Availability In This Repo

**DEV is the only environment stood up today.** There is no TEST and no PROD environment: no
staging deployment, no publish target, and no build machine that takes a fresh checkout. Their
rules are implemented and enforced anyway, so they cannot quietly drift into DEV, and so that
standing either environment up later is configuration rather than new design.

In practice that means every build produced here is `...:DEV.<High>+<Low>`, and a TEST or PROD
build stops with an explicit error rather than producing a mislabelled binary.

How this repo implements all of the above - the generator, the injected header, the build
properties and where the version is displayed - is in
[`implementation.md`](implementation.md).

## Core Rules

1. `Major.Minor.Patch` is manually assigned, per component - client, server and sql each carry their own.
2. Build IDs are generated automatically.
3. DEV may build from an uncommitted working state.
4. TEST and PROD must build from a clean Git state.
5. TEST and PROD must use the release/publish build path.
6. TEST and PROD must be built from source freshly obtained from Git.
7. Environment-specific rules must not leak between DEV, TEST, and PROD.
8. Production omits the explicit `PROD` channel from the displayed version.

> **Release versions describe the significance of a release, per component. Build IDs identify the source state used to produce them all.**
