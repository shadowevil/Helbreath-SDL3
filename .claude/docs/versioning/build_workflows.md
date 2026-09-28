# Build Workflow Overview

Build behavior is environment-specific.

Do not use one generalized workflow for DEV, TEST, and PROD.

## Shared Dependencies

All environments follow:

- [`release_versioning.md`](release_versioning.md)
- [`build_id.md`](build_id.md)
- [`version_display.md`](version_display.md)

## Environment Workflows

Use the appropriate environment file:

```text
DEV  → environment_dev.md
TEST → environment_test.md
PROD → environment_prod.md
```

- [`environment_dev.md`](environment_dev.md)
- [`environment_test.md`](environment_test.md)
- [`environment_prod.md`](environment_prod.md)

The environment determines:

- whether a dirty working tree is allowed
- how the Build ID is derived
- which build configuration is allowed
- whether a fresh Git checkout is required
- which validation checks must pass
- how the resulting version is displayed
