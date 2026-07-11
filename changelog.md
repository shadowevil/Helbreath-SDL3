## Retire the asset-build tool - the game's asset archives are now the source of truth

**Changed**
- The game's art, sound, and effect archives are now edited directly and kept as the source of truth, instead of being rebuilt from source recipes by a separate build tool. Everyday asset work happens in the archive editor rather than by re-running a packer.

**Removed**
- The asset-build tool (the "asset packer") and its recipes were retired to the project's reference material - kept for the record, not deleted, and no longer part of building the game.
- The reference material tree (the frozen 1999 source and retired tooling) is now kept locally only, no longer version-controlled.

Summary: The separate asset-build tool was retired; the game's asset archives are now edited and versioned directly as the source of truth, with the old build pipeline preserved as reference. (2026-07-10)
