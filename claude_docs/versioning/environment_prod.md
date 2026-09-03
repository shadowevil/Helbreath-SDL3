# PROD Environment Standards

PROD is the production publishing and release environment.

> **Not stood up in this repo yet.** There is nothing to publish to today - the rules below are
> implemented and enforced so they cannot leak into DEV, and a PROD build attempted from here stops
> rather than producing a mislabelled binary. See [`implementation.md`](implementation.md).

Shared rules:

- [`release_versioning.md`](release_versioning.md)
- [`build_id.md`](build_id.md)
- [`version_display.md`](version_display.md)

## Canonical Format

Production intentionally omits an explicit `PROD` label:

```text
Major.Minor.Patch:<High>+<Low>
```

Example:

```text
1.5.0:41279+37580
```

A pre-release production-distributed build may retain its maturity suffix:

```text
0.9.0-beta:41279+37580
```

## Source Requirements

PROD must never build from an existing developer working directory.

Production source must be freshly obtained from Git.

The exact approved release commit must be checked out.

The working tree must be clean.

The Build ID must be derived from that exact `HEAD`.

## Workflow

```text
Fresh clone / pull from Git
    ↓
Checkout exact approved release commit
    ↓
Verify HEAD matches approved TEST commit
    ↓
Verify clean working tree
    ↓
Verify Major.Minor.Patch
    ↓
Verify alpha / beta stage is correct or absent
    ↓
Verify Production environment
    ↓
Derive Build ID from HEAD
    ↓
Build using release/publish configuration
    ↓
Publish
```

## Required Checks

```text
[ ] Fresh source obtained from Git
[ ] Exact approved release commit checked out
[ ] HEAD matches approved TEST commit
[ ] Working tree is clean
[ ] Major.Minor.Patch is correct
[ ] alpha / beta stage is correct or absent
[ ] Production environment is active
[ ] Release/publish build configuration is active
[ ] Build ID is derived from current HEAD
```

If any required check fails, the Production build must stop.

## Promotion Principle

Ideally, TEST and Production use the exact same committed source state:

```text
1.5.0:TEST.41279+37580
        ↓
1.5.0:41279+37580
```

Only the environment presentation changes; the source-state Build ID remains identical.
