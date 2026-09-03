# TEST Environment Standards

TEST is the QA, staging, and release-candidate environment.

> **Not stood up in this repo yet.** There is no TEST environment to build for today - the rules
> below are implemented and enforced so they cannot leak into DEV, and a TEST build attempted from
> here stops rather than producing a mislabelled binary. See
> [`implementation.md`](implementation.md).

Shared rules:

- [`release_versioning.md`](release_versioning.md)
- [`build_id.md`](build_id.md)
- [`version_display.md`](version_display.md)

## Canonical Format

```text
Major.Minor.Patch:TEST.<High>+<Low>
```

Pre-release:

```text
Major.Minor.Patch-(alpha|beta):TEST.<High>+<Low>
```

Example:

```text
0.9.0-beta:TEST.41279+37580
```

## Source Requirements

TEST must never build from an existing developer working directory.

The source must be freshly obtained from Git and the tree must be clean.

The Build ID must be derived from the exact checked-out `HEAD`.

## Workflow

```text
Fresh clone / pull from Git
    ↓
Checkout intended release branch or commit
    ↓
Verify branch and HEAD
    ↓
Verify clean working tree
    ↓
Verify Major.Minor.Patch
    ↓
Verify alpha / beta stage if applicable
    ↓
Verify TEST channel
    ↓
Derive Build ID from HEAD
    ↓
Build using release/publish configuration
```

## Required Checks

```text
[ ] Fresh source obtained from Git
[ ] Correct branch / commit checked out
[ ] Working tree is clean
[ ] Major.Minor.Patch is correct
[ ] alpha / beta stage is correct
[ ] TEST channel is active
[ ] Release/publish build configuration is active
[ ] Build ID is derived from current HEAD
```

If any required check fails, the TEST build must stop.

If a defect is found:

```text
Fix
↓
Commit
↓
Push
↓
Fresh TEST checkout
↓
Generate new commit-derived Build ID
↓
Build again
```

The release version does not need to change solely because a pre-release TEST defect was fixed.
