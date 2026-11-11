# 3D player models (branch dev-59-3d-player-models, client 1.0.0-alpha)

Goal: the client renders the player character from real 3D models (GPU-skinned) instead of 2D sprite sheets,
with the sprite path kept as the fallback. No tickets for this effort (user, 2026-11-10).

## Decisions (user, 2026-11-10)

1. Camera: per sex, in data (`data/player_models.json`): pitch, px/m, per-direction yaw offsets; default pitch 27,
   33.25 px/m (from `working/player_renders/recreation/motion_match.md`).
2. Stand poses: the Mixamo `stand_peace` / `stand_combat` clips for milestone 1; fitted recreation poses later.
3. `attack_peace` plays `attack_bowing_peace`; `attack_combat` plays `attack_melee`.
4. Milestone 1 draws the body AND underwear in 3D (revised 2026-11-10: "Underwear and player models"); hair stays
   a sprite. Underwear: Tripo3D meshes from plain linen concepts matching the 1999 character-sheet doll (user: "match
   that of the example, don't let it over embellish"), one mesh per piece recoloured at runtime ("only one version,
   and then multiple textures or recoloring"). Female top and bottom are separate meshes so gear can hide each.
   Fitted and skinned to the body skeleton in Blender; stored as extra meshes in `player_<sex>.glb`.
6. Transitions (user, 2026-11-10): "smooth turning, actions crossfading into each other so it looks more natural and
   only crossfading the things that make sense, such as standing to casting. Standing to attacking. walking to
   running". Facing interpolates instead of snapping; a data-driven transition table in `player_models.json`
   (from, to, blend_ms; no entry = hard cut); one-shots blend in from the clip start so hit timing is unchanged.
7. Poke-through (user, 2026-11-10): the body is split into primitives `body` + `body_under_<slot>` (faces fully
   covered by a garment); the renderer hides `body_under_<slot>` while that slot is worn. Same mechanism for armour.
8. Hair (user, 2026-11-10): "Go with 3D meshes and runtime sway". One Tripo mesh per style (7 per sex; style 2 is
   bald) from the equip-doll hair art, built multi-image, greyscale texture tinted by hair colour, skinned to head/neck;
   long styles get a short bone chain swayed at runtime (the same mechanism later serves capes and robes). The art
   need not match 1:1 but must read as hair. Revised 2026-11-10 (user): every style except bald is a FULL head of
   hair - no bare scalp at the back or crown; realistic, clung to the head "almost bonded", so styles swap easily;
   relative to the sprite, not 1:1 (male 3: thicker on top, shorter sides; male 4: widow's peak not so far forward).
   Build: a hair shell conformed to the body's own scalp (full coverage, per-style hairline and thickness), with
   style extras (ponytails, buns, spikes, fringes) attached on top.
9. Render resolution (user, 2026-11-10): bodies render at window resolution, composited after the world upscale and
   cut by the existing depth / occluder stamps; the rest of the world stays native 640x480 upscaled. No sprite fallback
   when the atlas fills ("No fallback for now"): capacity grows.
5. Setting default: Sprite until the wave 9 measurements pass (PM default; the user did not rule).

## Architecture

- Format: glTF 2.0 `.glb` per sex (skinned mesh, 65-bone Mixamo skeleton, all clips as named actions), exported
  offline by `src/tools/scripts/blender/export_player_glb.py` (Blender 5.2 headless) from
  `working/player_renders/maximo_models/<sex>/*.fbx`. Decimated to ~8k tris, max 4 influences per vertex, root XY
  travel stripped from walk/run.
- Loader: vendored `cgltf` (single header, MIT) per `external/readme.md`; parses from memory via
  `asset_archives::read_data`. Files live in a new `models.hba` (`models/player_<sex>.glb`,
  `data/player_models.json`).
- Render: new `sdl_model` (owned by `sdl_renderer`, like the grass GPU path): HLSL vertex skinning (bone palette in
  a storage buffer) + lit fragment shader with per-material tints, D16 depth. Each visible 3D player is drawn into a
  cell of an offscreen atlas in one pre-pass before the world layer; the cell is then drawn as an ordinary sprite at
  the foot anchor, so depth cuts, see-through, status silhouettes, corpse alpha and the light layer keep working.
  Pose cache shares cells between identical poses; atlas overflow falls back to sprites.
- Body seam: `player_model_renderer : entity_renderer` wraps `player_renderer` and forwards per call when the model
  failed to load, the action has no clip, the backend is not Vulkan, or the atlas is full.
- Animation: `entity_action` -> clip; normalised time from `entity::animation_phase()`; one-shots retimed piecewise
  so the clip's impact mark lands at `attack_impact_fraction` (0.45). 100 ms crossfade between loops; facing snaps
  to 8 directions. `pickup` has no clip (sprite fallback).
- Milestone 1 delegates shadow, ground contact and hitmask to the sprite data.
- Equipment (design only): socket bones in the glb; armour = separate skinned meshes on the same skeleton; weapons
  = rigid meshes on sockets; `model_instance` carries an attachment span (empty in milestone 1).
- Test hooks (atlas dump, timings) under `DEF_CLAUDE_TESTING`, through the MCP bridge only.

## Milestone 1 waves

1. Vendor cgltf - client links it, notices list it, build green.
2. Export script - two `.glb` under ~2 MB, re-import with all clips, <= 4 influences, ~8k tris.
3. `models.hba` + loader (`player_model.cpp/.h`) - bones, clips and durations read from the archive.
4. Pose sampler (`model_pose.cpp/.h`) - clip time 0 bones match Blender within 1e-4.
5. Shaders + `sdl_model` (`embed_shaders.py` gains a vs_6_0 profile) - bridge atlas dump shows the figure.
6. `player_model_renderer` wired in `helbreath_game` - in-game players draw in 3D with statuses, alpha, depth cuts.
7. Clip map and timing (`player_models.json`) - every action plays; impact lands at 0.45. FIRST (user, 2026-11-10):
   distance-based timing - walk/run loop by distance travelled (metres per clip loop per clip), idles at their own
   rate on a per-entity clock, one-shots stretched over the action. Today one clip loop = one sprite cycle (jog ~8.4x,
   stand ~11.7x too fast). Then crossfades and smooth facing.
7b. Lighting (after wave 7): tune the key/fill/ambient to sit with the 1999 art and add the over-exposure (highlight)
   layer to the composite; then a greyscale skin albedo + normal map (tinted by skin colour); then directional point
   lights (lamps, spell lights) and an optional rim/spec. Today: fixed key + fill + 0.35 ambient in skinned_mesh.hlsl,
   times the world light layer in the composite. DONE 2026-11-10 (tuning, over-expose, point lights); skin albedo +
   normal map still open (needs Blender work; the model's warmer skin shows under warm lamps).
7c. Shadows (added 2026-11-10, user asked): today the body casts the SPRITE shadow (milestone 1 delegation). Replace it
   with the model's own shadow: the posed mesh flattened onto the ground along the sun/moon direction the sprite
   shadows use (a shear projection rendered dark into the atlas cell, or a second cell), drawn under the body with the
   sprite shadow's alpha and the existing shadow ordering; lamp shadow claims as sprites do. After the Debug pose work
   (same files).
8. Setting + lang keys + Graphics toggle - switches live; sprite mode pixel-identical to before.
9. Measurement - Debug and Release, 1 / 10 / 50 players (`.claude/docs/performance_measurement.md`). Baseline at the
   current 8k-tri body first, then the same scenes with 4k and 2k exports (the export script's decimation target);
   pick the lowest count that still reads right (user, 2026-11-10: "measure performance to see if we need to reduce
   verticies ... always best to get a baseline"). DONE 2026-11-10 (`.claude/metrics/player_models/baseline_2026-11-10.md`):
   triangles are not the cost (4k/2k = 8k within noise) - keep 8k; the cost is the per-body CPU pose pre-pass (Debug
   ~0.3 ms/body, 50 bodies +16.5 ms; Release +1.4 ms) -> next optimisation targets pose sampling in Debug. DONE
   2026-11-10 (`pose_opt_2026-11-10.md`): Debug pre-pass at 50 bodies 18.07 -> 1.86 ms (palette sharing flatters the
   bench; an out-of-step crowd costs ~0.1 ms/body). Release frame time to re-measure on an idle machine.

Parallel: underwear meshes (male, female) from Tripo3D -> fit and skin to the body skeleton in Blender.

## Risks

Custom pipelines need Vulkan (SDL_GPU D3D12 cannot build them); lit 3D next to 1999 art may read differently;
decimation may break fitted silhouettes; 1-2 s Mixamo attacks retimed into 592 ms may look rushed; sprite gear over
a 3D body is misaligned until equipment lands.
