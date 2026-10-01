# Build ID

## Purpose

The Build ID identifies the source state used to produce a build.

It is not a manually incremented counter.

Display format:

```text
<High>+<Low>
```

Example:

```text
41279+37580
```

## Clean Builds

For clean DEV, TEST, and Production builds, derive the Build ID from the current Git commit.

Get the current commit:

```bash
git rev-parse HEAD
```

Example:

```text
A13F92CC8F214B0A...
```

Take the first 8 hexadecimal characters:

```text
A13F92CC
```

Interpret them as a 32-bit unsigned integer:

```text
value = uint32(hex("A13F92CC"))
```

Split into two 16-bit values:

```text
High = value >> 16
Low  = value & 0xFFFF
```

Each value is within:

```text
0–65535
```

Final Build ID:

```text
<High>+<Low>
```

## Decoding a Clean Build ID

Reconstruct the 32-bit value:

```text
value = (High << 16) | Low
```

Equivalent:

```text
value = (High * 65536) + Low
```

Convert the value back to 8-character hexadecimal form.

Example:

```text
41279+37580
→ A13F92CC
```

The resulting prefix can be used with Git:

```bash
git show A13F92CC
```

The full Git SHA remains authoritative.

## Dirty DEV Builds

A DEV working tree may contain uncommitted changes.

In that case, the Build ID must be a deterministic fingerprint of:

```text
Current HEAD
+
tracked modifications
+
relevant untracked source/assets
```

Conceptually:

```text
HEAD
+
working state
    ↓
deterministic state hash
    ↓
32-bit value
    ↓
High + Low
```

Requirements:

- the same exact working state must produce the same Build ID
- changing the working state must change the Build ID
- reverting exactly to a previous state must restore the previous Build ID

A dirty DEV Build ID is reproducible, but it is not reversible into the uncommitted files.

## Build-Time Injection

The Build ID must be generated after the commit/state exists and injected during the build.

Do not write the generated Build ID into tracked source before committing.

Valid injection methods include:

- compiler definitions
- generated build metadata
- generated source/header files excluded from Git
- executable/version-resource metadata
- engine-specific build configuration values
