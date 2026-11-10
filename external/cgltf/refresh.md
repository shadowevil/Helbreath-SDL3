# refreshing the vendored cgltf

cgltf is a single-header glTF 2.0 loader (MIT, Johannes Kuhlmann), vendored unmodified.

- Source: https://github.com/jkuhlmann/cgltf, tag `v1.15` (latest release as of 2026-11-10).
- Taken: 2026-11-10, from `https://raw.githubusercontent.com/jkuhlmann/cgltf/v1.15/cgltf.h` and `.../LICENSE`.
- Ships in: client (parses `.glb` player models from memory; plan `.claude/design/plans/player_3d_models.md`).

| file | sha256 |
|---|---|
| `include/cgltf/cgltf.h` | `e378a21c084bf1f288bb799de827bb26906efb024255f1ecf1705ea13f11c6ec` |
| `LICENSE` | `f619925f80ef862497aaf8e8155ef218fa6a2190055129523ca3df9119a9ba95` |

To refresh: download both files for the new tag into an empty scratch folder, inspect, copy over, update the
tag and hashes here, re-run `python src/tools/scripts/gen_third_party_notices.py`. The implementation lives in
`src/client/cgltf_implementation.cpp` (the only `CGLTF_IMPLEMENTATION`).
