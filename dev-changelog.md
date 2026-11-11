## Player characters can be drawn from real 3D models

### Client

**Added**

- Vendored cgltf v1.15 (`external/cgltf`, MIT, `src/client/cgltf_implementation.cpp`) to load glTF 2.0 `.glb` from memory via `asset_archives::read_data`.
- New `stage/client/data/models.hba` holding `models/player_male.glb`, `models/player_female.glb` (65-bone Mixamo skeleton, 11 clips, ~8k-tri body split into `body` + `body_under_<slot>`, Tripo underwear pieces) and `data/player_models.json` (per-sex camera pitch, `px_per_metre` male 36.95 / female 35.4 matched to the 1999 stand sprites, `skin_base_color`, clip map, `loop_metres`, `loop_strides`, transitions table, `turn_degrees_per_second`).
- `player_model.cpp/.h` loader (skinned mesh nodes only, <= 8 submeshes, RGBA textures deduplicated, 256-joint cap) and `model_pose.cpp/.h` pose sampler with shortest-arc crossfades, checked by `player_model_self_test.cpp` against the Blender export.
- GPU skinning path `sdl_model.cpp/.h` (Vulkan only): `skinned_mesh.hlsl` vertex skinning with a storage-buffer bone palette, fixed key/fill/ambient lighting and per-submesh tints; `embed_shaders.py` gains a `vs_6_0` profile and the `model_shaders.h` entry.
- Atlas pre-pass renders each visible body's pose into cells on 2048-square pages added on demand (no cap; a trailing page unused for 10 s is released; a refused page latches), 4x MSAA per row strip, resolved and straightened (`model_straighten.hlsl`) into straight-alpha pages sampled LINEAR; the edge bleed stays inside each cell and a failed straighten pass cancels that frame's pre-pass.
- Window-resolution bodies: cells sized `ceil(128 x s)` from the world upscale; a modelled player's body and its over-body layers are held during the sprite pass and replayed after the upscale through `model_composite.hlsl`, lit by the light layer, cut by an order stamp (`model_order.hlsl`, draw index + opacity + bubble fade, see-through drawers stamped first) and by the occluder stamp exactly as the sprite walk-behind cut it; effects and grass go to the late layer while models are on.
- `player_model_library` / `player_model_renderer : entity_renderer` wrap `player_renderer`, with sprite fallback when a model fails to load, the backend is not Vulkan, the action has no clip or the composite latches (`renderer::output_composite_available`).
- Distance-based timing: walk and run advance by ground covered along the facing (`loop_metres` measured from the clips), idles on a per-entity clock, one-shots stretched over the action, a 96 px teleport guard and a 0.25 s dt clamp.
- Crossfades from a per-sex from/to/blend_ms transitions table (`*` wildcards, no entry = hard cut) sourcing from the dominant clip mid-blend, walk<->run carrying gait phase via `loop_strides`, and facing turning along the shortest arc at 720 deg/s.
- Pose sampled at 240 Hz and each body placed at its sub-pixel world position in every pass (composite, depth stamp, player mask, footprint); with the output composite off, cells draw at whole px alongside the sprite hair and gear.
- Underwear and body skin tinted from the character's appearance: body tint = `skin_base_color` x skin row / 255; garments recoloured by the underwear colour; `body_under_<slot>` hidden while that slot is worn; cloth depth bias 1.5 cm.
- Sprite hair over a 3D body anchored per draw to the skull cap's highest projected point, fractional in the composite; a `hair` material seam (tinted by hair colour, replaces the sprite hair) and hair colour in the pose key for the coming 3D hair meshes.
- Graphics setting "Player models" (Quality section, both settings surfaces; `client.json` graphics.player_models: sprite | model, default sprite; lang keys `settings.row_player_models`, `settings.hint_player_models`, `settings.opt_player_models_sprite`, `settings.opt_player_models_model`) switches bodies live via a per-frame sync in `helbreath_game::render`; greyed and shown as Sprites where `renderer::models_available()` is false, keeping the saved choice.
- The run uses the original Mixamo `running` clip (the `running2` jog was tried and reverted as stiff), stride re-measured (male 2.114 m, female 2.175 m per loop, one gait cycle); the self-test checks clip presence and cross-sex agreement instead of fixed durations.
- Lighting (wave 7b): fixed lights retuned against the 1999 sprite body (ambient 0.15, key 0.85, fill 0.15; torso mean noon 84 vs 81, night 42 vs 37); up to 4 nearby lamp/spell lights (`body_lights_at`, same depth rule as sprites) move their share of the light layer to the side facing them, quantized into the pose-cache key (a light whose quantized share is 0 is skipped, so unlit bodies still share cells); light emitters gain `directional` (false for the focus light and a body's own status glow); the composite adds the over-expose layer only when it lies under the bodies; `pool_shape_at` shared with the lamp shadow claim.
- Pre-pass speed: the pose sampler finds keys from a per-track key rate (exact; spans under `min_key_span_seconds` keep the search), reads never-changing tracks once, and runs its loops and `mat4` multiply over raw floats; `player_model_library::resolve` shares one palette among bodies with the same sex, clips, times and crossfade weight (facing, tints and lights stay per draw); head-top crown over raw floats. Debug pre-pass at 50 bodies 18.07 -> 1.86 ms, Release 0.64 ms; palettes and head tops value-identical on every clip of both sexes (`.claude/metrics/player_models/pose_opt_2026-11-10.{md,json}`). Self-test: seven new checks (key-rate guess, never-changing track, five on palette sharing), 246 in total.
- DEF_CLAUDE_TESTING bridge command `model_bench {count, mode, seconds}`: client-only dummy players (`remote_entity::client_only`, skipped by every pick, target, interact, occupancy and name path) of mixed looks and actions on free in-bounds tiles; reports frame/pre-pass/atlas/composite ms (nearest-rank percentiles), atlas use and modelled/fallback counts; overrides the Player models sync for the run only and fails cleanly if the world is left.
- DEF_CLAUDE_TESTING bridge commands `set_player_models {on}` (live toggle, default off; reports atlas pages/cell size/texels per pixel, composite draws and per-body hair numbers) and `model_atlas {path}` (showcase rendered into its own target and saved as PNG).

**Changed**

- `sprite.cpp` tinted-blend paths and `player_renderer` (`draw_hair`, `stamp_worn`, `sprite_crown`) split so the model path can reuse them; sprite mode is behaviour-identical.

### Project

**Added**

- `src/tools/scripts/blender/export_player_glb.py` (Blender 5.2 headless): Mixamo FBX -> glb per sex with unit fix, ~8k-tri decimate, <= 4 influences, root travel stripped, dying hips pinned, Tripo underwear shrinkwrapped and weight-transferred, body split by covered faces, `CLIP_FILE_OVERRIDES` (empty after the jog revert), `--target-tris` / `--out-dir` for measurement exports, and per-sex reports and previews.
- Wave 9 baseline `.claude/metrics/player_models/baseline_2026-11-10.{md,json}`: Debug and Release, 1/10/50 bodies, 8k/4k/2k bodies - triangle count is not the cost; the per-body CPU pose pre-pass is (Debug ~0.3 ms/body).
- `.claude/design/plans/player_3d_models.md`: decisions (camera, clips, underwear, transitions, poke-through, hair as 3D meshes with runtime sway, window-resolution compositing, lighting wave 7b) and waves 1-9.
- cgltf added to `gen_third_party_notices.py`, the THIRD-PARTY-NOTICES files and `external/readme.md`.

**Changed**

- Client release set to 1.0.0-alpha for this branch.

Summary: New 3D player-model pipeline - glTF loader, GPU skinning, MSAA atlas, window-resolution composite ordered against the sprite pass, distance-based animation timing and crossfades - plus the Blender export tooling and models.hba; sprite mode unchanged and the default. (2026-11-10)
