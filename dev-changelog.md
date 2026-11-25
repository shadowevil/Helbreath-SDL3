## Player characters can be drawn from real 3D models

### Client

**Added**

- Vendored cgltf v1.15 (`external/cgltf`, MIT, `src/client/cgltf_implementation.cpp`) to load glTF 2.0 `.glb` from memory via `asset_archives::read_data`.
- New `stage/client/data/models.hba` with exactly three entries:
  - `models/player_male.glb` and `models/player_female.glb`: one textured `body` mesh, 53 `mixamorig:` joints, a 2048 base colour, a normal map and a tint mask, and 12 clips (stand_peace, stand_combat, walk_peace, walk_combat, run, attack_peace, attack_combat, bow_attack, spell_charge, pickup, hit, dying).
  - `data/player_models.json`, per sex: camera pitch (30), `px_per_metre` (male 36.5, female 33.375), `direction_yaw_offsets_degrees`, clip map, `loop_metres`, `loop_strides`, `footfall_phases`, transitions table, `turn_degrees_per_second` and the `doll` block.
  - 3D hair and 3D item meshes are not shipped.
- `player_model.cpp/.h` loader (skinned mesh nodes only, <= 8 submeshes, RGBA textures deduplicated, 256-joint cap) and `model_pose.cpp/.h` pose sampler with shortest-arc crossfades, checked by `player_model_self_test.cpp`.
- Textured body recolour:
  - `body` carries a tint mask (`materials[0].extras.tint_mask_texture`, R = skin, G = underwear), read into a third fragment sampler (1x1 black stand-in).
  - The region means come from `extras.tint_region_mean_rgb` {skin, underwear}. If those are missing or malformed, the loader measures them from the mask and warns once.
  - `skinned_mesh.hlsl` applies a Lab shift per mask channel, with the shifts computed on the CPU by `player_model_library::recolor_for`.
  - `model_lab.h` mirrors the shader's Lab maths. The skin target is the declared mean times the skin tint (white = identity); the underwear target is the absolute colour, and hidden underwear takes the skin target.
  - Checked by `check_tint_mask` and `check_recolor_maths`.
- GPU skinning path `sdl_model.cpp/.h` (Vulkan only): `skinned_mesh.hlsl` vertex skinning with a storage-buffer bone palette, fixed key/fill/ambient lighting and the tint-mask recolour in the fragment shader; `embed_shaders.py` gains a `vs_6_0` profile and the `model_shaders.h` entry.
- Atlas pre-pass:
  - Renders each visible body's pose into cells on 2048-square pages, added on demand: no cap, a trailing page unused for 10 s is released, and a refused page latches.
  - 4x MSAA per row strip, resolved and straightened (`model_straighten.hlsl`) into straight-alpha pages sampled LINEAR.
  - The edge bleed stays inside each cell, and a failed straighten pass cancels that frame's pre-pass.
- Window-resolution bodies:
  - Cells are sized `ceil(128 x s)` from the world upscale.
  - A modelled player's body and its over-body layers are held during the sprite pass and replayed after the upscale through `model_composite.hlsl`, lit by the light layer.
  - The composite is cut by an order stamp (`model_order.hlsl`: draw index + opacity + bubble fade, see-through drawers stamped first) and by the occluder stamp, exactly as the sprite walk-behind cut it.
  - Effects and grass go to the late layer while models are on.
- `player_model_library` / `player_model_renderer : entity_renderer` wrap `player_renderer`. The sprite fallback is used when a model fails to load, the backend is not Vulkan, the action has no clip, or the composite latches (`renderer::output_composite_available`).
- Distance-based timing:
  - Walk and run advance by tile-step progress along the facing, the move divided by the facing's tile length, so a diagonal step keeps the straight cadence. `loop_metres` is one tile per loop: 32 px / `px_per_metre`, male 0.877 m, female 0.959 m.
  - Idles run on a per-entity clock, and one-shots are stretched over the action.
  - A 96 px teleport guard and a 0.25 s dt clamp.
- Crossfades come from a per-sex from/to/blend_ms transitions table (`*` wildcards):
  - Lookup is exact `from -> to`, then `* -> to`, then `from -> *`, then a hard cut, so an attack interrupted into hit, dying or pickup keeps that row's short blend. Checked by `check_transition_order`.
  - A crossfade sources from the dominant clip mid-blend, and walk<->run carries gait phase via `loop_strides`.
  - Facing turns along the shortest arc at 720 deg/s.
- Pose sampled at 240 Hz, and each body placed at its sub-pixel world position in every pass (composite, depth stamp, player mask, footprint). With the output composite off, cells draw at whole px.
- Lighting:
  - The 1999 bake's one camera-fixed Lambert key over a flat floor: view-space key (0.527, 0.616, 0.586) from screen right, strength 1.0, ambient 0.21, no fill. Passed as `model_gpu.h` constants in `model_fragment_params` `rig_key` / `rig_ambient`.
  - The model vertex carries glTF TANGENT, `normal_texture` is read per submesh with a 1x1 flat-normal default, and a TBN in `skinned_mesh.hlsl` leaves the normal unbent when a mesh has no usable tangent.
  - Up to 4 nearby lamp/spell lights (`body_lights_at`, same depth rule as sprites) move their share of the light layer to the side facing them. The shares are quantized into the pose-cache key, and a light whose quantized share is 0 is skipped, so unlit bodies still share cells.
  - Light emitters gain `directional` (false for the focus light and a body's own status glow).
  - The composite adds the over-expose layer only when it lies under the bodies, and `pool_shape_at` is shared with the lamp shadow claim.
- Character sheet doll in model mode (`player_model_doll`):
  - The `stand_peace` clip (per-sex `doll` block) is shown through its fit camera (orthographic, front, 15 deg pitch).
  - It is rendered each frame into a doll target and drawn 1:1 under the unchanged worn-item sprites.
  - 4 s breath and 6.5 s arm sway layers.
  - Bridge `doll_probe` (DEF_CLAUDE_TESTING).
- 3D shadows: the pose's footprint cell slanted along the light's projection like a sprite band (`player_model_renderer::draw_cell_shadow`), at the sprite shadow's darkness and draw order for sun, moon and lamp claims; soft modes spread the tip in three layers; a body with no cell keeps the sprite shadow. `shadow_caster::tip_blur_for` is public.
- Pre-pass speed:
  - The pose sampler finds keys from a per-track key rate (exact; spans under `min_key_span_seconds` keep the search), reads never-changing tracks once, and runs its loops and `mat4` multiply over raw floats.
  - `player_model_library::resolve` shares one palette among bodies with the same sex, clips, times and crossfade weight. Facing, tints and lights stay per draw.
  - Measured on the previous body: Debug pre-pass at 50 bodies 18.07 -> 1.86 ms, Release 0.64 ms (`.claude/metrics/player_models/pose_opt_2026-11-10.{md,json}`).
- Footfalls follow the animation in both modes:
  - In model mode, touchdowns are derived at load from each walk/run clip's foot bones. `footfall_phases` overrides them where the clip's own motion hides them (walk and run, both sexes: 0.125 / 0.625).
  - The footstep sound and the local player's run dust fire together on the model's touchdowns, via `entity_renderer::drives_footfalls` / `take_footfall`.
  - In sprite mode, the run dust fires with the footstep sound on sprite steps 1 and 5.
- Herb picks: while a pick's frame hold is open, a modelled body loops the optional gather clip on its own clock (else the pickup clip). On release it rises through the pickup clip from its lowest point (hips minimum, derived at load).
- 3D item pipeline (plan `.claude/design/plans/player_3d_items.md`), dormant: no item meshes ship, so every worn piece draws as a sprite.
  - `item_model_library` parses `data/item_models.json` and loads `models/items/<key>_<sex>.glb` lazily, fit-checked against the body skeleton.
  - Overlays draw one per equip slot, with cover zones, item tints and per-rank depth bias.
- DEF_CLAUDE_TESTING bridge commands:
  - `model_bench {count, mode, seconds}`: client-only dummy players of mixed looks and actions; reports frame / pre-pass / atlas / composite ms, atlas use and modelled/fallback counts.
  - `set_player_models {on}`: live toggle; reports atlas pages, cell size and composite draws.
  - `model_atlas {path}`: saves the showcase render as a PNG.
- DEF_CLAUDE_TESTING bridge command `self_tests`:
  - Runs the content-cache, item-affix and player-model suites on demand, and returns per suite passed / total / ok plus each FAIL line. It refuses before the archives and the cache are loaded.
  - The three suites no longer run at world entry, which saves about 5 s entering the world in Debug.
  - `self_test_checks` records its FAIL lines (`take_failures()`), and the once-per-process guards are gone.
- Graphics setting "Player models":
  - In the Quality section of both settings surfaces; `client.json` graphics.player_models: sprite | model, default sprite.
  - Lang keys: `settings.row_player_models`, `settings.hint_player_models`, `settings.opt_player_models_sprite`, `settings.opt_player_models_model`.
  - Switches bodies live via a per-frame sync in `helbreath_game::render`.
  - Greyed out and shown as Sprites where `renderer::models_available()` is false, keeping the saved choice.

**Changed**

- `sprite.cpp` tinted-blend paths and `player_renderer` (`stamp_worn`) split so the model path can reuse them; sprite mode is behaviour-identical.

**Removed**

- The 3D hair path (`hair_<sex>.glb`, hair material, sprite hair over a 3D body and its skull-cap anchor), the doll morph (`doll_groin`), the hidden-underwear body pieces (`body_under_<slot>`) and `skin_base_color`.

### Project

**Added**

- `src/tools/scripts/player_models/export_new_player.py`: a GLB exporter with no Blender dependency, built on numpy and Pillow.
  - Builds from `working/new_models` (source GLBs, textures, masks and the animation JSON authored in its viewer).
  - Poses as the viewer does: Catmull-Rom sampling, loop and one-shot clamping, the foot lock baked into the tracks.
  - Writes metres, +Y up, facing +Z, soles at y=0 (male 1.78 m, female 1.85 m), with the source inverse binds kept.
  - Output: TANGENT, a 2048 base colour JPEG and normal map, an edge-padded tint mask PNG with `tint_region_mean_rgb`, and clip `extras` (`loop`, `duration_s`, `key_times_s`).
  - `check_export.py` checks the result: 471 checks; worst joint error about 0.25 mm, orientation 0.115 deg, vertex 0.0006 mm.
- `working/new_models/exported/` (gitignored, for hand-out):
  - `models/`, `game/<sex>/` (basecolor, normal, tint mask) and `game/config/player_models.json` (the shipped config).
  - `source/<sex>/` (8192 masters and masks), `animations/<sex>/` (12 JSON each), `reports/` and `README.md`.
- MCP tool `hb_self_tests` in `src/tools/agent_mcp/agent_mcp.py`: a 60 s deadline, and allowed in `hb_batch`. Documented in its README and in playbook sect. 3.
- `.claude/metrics/advisor_usage.md`: the advisor-tool measurement log.
- `src/tools/scripts/blender/` keeps the earlier export, body-normal, item-fit and hair-packing scripts used for the previous model set.
- `.claude/design/plans/player_3d_models.md`: the decisions and waves 1-9.
- cgltf added to `gen_third_party_notices.py`, the THIRD-PARTY-NOTICES files and `external/readme.md`.

**Changed**

- Client release set to 1.0.0-alpha for this branch.
- Vendored hba-lib refreshed to `bc2d251` (`external/hba`: both configs' `hba.lib`, `zstd.lib` and PDBs; `archive.h`, `format.h` and the new `mount_stack.h`). The library adds whiteout entries (`entry_type::whiteout` = 4, `whiteout_meta`, `archive::add_whiteout`), `hb::hba::mount_stack` layered mounting, and exclusive per-save temp files.
  - The layout break needed no source change: nothing in `src/` matches every entry type, and our archives hold no whiteouts, so they stay at format minor 0.
  - `client`, `map_timing` and `grass_timing` were fully rebuilt in Debug and Release with 0 errors and 0 LNK4099.
  - `hbacli verify` passes on all 8 archives in `bin/` and `stage/` (3942 entries each), and the Debug client mounts all 8 and reaches `assets_ready`.
  - `map_timing` before/after shows no speed change (ratios 0.99-1.03, ranges overlapping). Record and figures: `external/hba/refresh.md`.

Summary: New 3D player-model pipeline - glTF loader, GPU skinning, MSAA atlas, window-resolution composite ordered against the sprite pass, tile-step animation timing and crossfades - now driven by the new textured player models with mask-based skin and underwear colour, exported by a Python tool; sprite mode unchanged and the default. (2026-11-22)
