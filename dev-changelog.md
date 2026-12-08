## The 3D player models are set aside and the archive library is updated

### Project
**Changed**
- Vendored hba-lib refreshed to `bc2d251` (`external/hba`: both configs' `hba.lib`, `zstd.lib` and PDBs; `archive.h`, `format.h` and the new `mount_stack.h`), carried over from `dev-59-3d-player-models`. The library adds whiteout entries (`entry_type::whiteout` = 4, `whiteout_meta`, `archive::add_whiteout`), `hb::hba::mount_stack` layered mounting, and exclusive per-save temp files.
  - The layout break needed no source change: nothing in `src/` matches every entry type, and our archives hold no whiteouts, so they stay at format minor 0.

**Removed**
- The 3D player-model system is set aside: `dev-60-hba-lib-refresh` is cut from `dev` without it, and the work stays retrievable on the pushed `dev-59-3d-player-models` branch (GPU skinning, model atlas and composite, model doll, 3D shadows, the item-model pipeline, the "Player models" setting, the exporters under `src/tools/scripts/blender` and `player_models`, and the `self_tests` bridge command).
- `models.hba` deleted from `bin/client/data` (robocopy `/E` never removes it); `stage/` on `dev` never held it. Client release stays at `dev`'s 0.6.5-alpha.

Summary: hba-lib bc2d251 vendored on a branch cut from dev without the 3D player-model system, whose deployed archive was deleted (2026-11-29)
