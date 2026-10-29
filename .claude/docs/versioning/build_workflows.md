# Build Workflow Overview

Build behavior is environment-specific. Do not use one generalized workflow for DEV, TEST, and PROD.

The shared standards and the environment list are in [`versioning_standards.md`](versioning_standards.md) ("Shared
Standards", "Environment Standards"); the per-environment rules are [`environment_dev.md`](environment_dev.md),
[`environment_test.md`](environment_test.md) and [`environment_prod.md`](environment_prod.md).

The environment determines:

- whether a dirty working tree is allowed
- how the Build ID is derived
- which build configuration is allowed
- whether a fresh Git checkout is required
- which validation checks must pass
- how the resulting version is displayed
