# DEV Environment Standards

DEV is the active development environment.

> **The only environment stood up in this repo.** Every build produced here is a DEV build, and
> `$(HbEnvironment)` defaults to `DEV` so no build command has to say so. See
> [`implementation.md`](implementation.md).

Shared rules:

- [`release_versioning.md`](release_versioning.md)
- [`build_id.md`](build_id.md)
- [`version_display.md`](version_display.md)

## Canonical Format

```text
Major.Minor.Patch:DEV.<High>+<Low>
```

Pre-release:

```text
Major.Minor.Patch-(alpha|beta):DEV.<High>+<Low>
```

Example:

```text
0.4.2-alpha:DEV.18342+55120
```

## Source State

DEV builds may be produced from:

- a clean Git working tree
- tracked uncommitted changes
- relevant untracked source/assets

A clean DEV build derives its Build ID from `HEAD`.

A dirty DEV build derives its Build ID from a deterministic fingerprint of:

```text
Current HEAD
+
tracked modifications
+
relevant untracked source/assets
```

See [`build_id.md`](build_id.md) for derivation requirements.

## Workflow

```text
Work on code/assets
    ↓
Read current manual version
    ↓
Inspect Git working state
    ↓
Clean?
    ├─ Yes → derive Build ID from HEAD
    └─ No  → derive deterministic working-state fingerprint
    ↓
Build using DEV configuration
```

## Requirements

```text
[ ] DEV channel is explicit
[ ] Current release version is readable
[ ] Build ID is generated automatically
[ ] Dirty state fingerprint is deterministic when required
[ ] DEV build configuration is active
```

A DEV build is not required to be exactly reproducible from Git unless its working tree is clean.
