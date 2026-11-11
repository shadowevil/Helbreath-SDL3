# 3D items on the 3D player models (branch dev-59-3d-player-models)

Goal: worn and held items draw as meshes on the 3D player (world and character-sheet doll, "Player models" mode).
Inventory and ground keep the 1999 sprites (user rule). A worn piece with no mesh keeps its sprite (per-piece
fallback). Builds on `player_3d_models.md` (decision 7 body_under, decision 8 sway bones, "Equipment (design only)").
Legend: [V] = read in code/files on 2026-11-11, [A] = assumed or estimated, to be measured.

User go-ahead 2026-11-11 ("Continue"). The questions at the end run on their recommended answers until the user
rules (all reversible).

## Inputs that exist today

- Offline fitter `working/item_renders/examples/tools/build_outfit.py` (Blender 5.2) [V]. Fit modes:
  hand_r / hand_l / bow_l / shield_l (rigid, weight 1.0 on the hand), head / hat (rigid on Head), torso, wrap
  (conformed + weights transferred from the body), feet (per boot), cape / robe (cloth on a proxy, barycentric bind).
  Weapon hold = per-class IK targets (`weapon_targets`: one_hand_shield, two_hand, bow, wand) switched by
  `rig_state(clip)` (pose / melee / off) [V]. Grip = handle thinned to 3.2 cm plus a per-finger curl
  (1.0 = the doll_pose fist, CURL_MAX 1.5, CURL_OPEN -0.8) [V]. Layer pass: `garment_rank`, `fit_layer_pass` (inner
  pushed 5 mm under the outer, bind rewritten), `hide_covered_layers` (per worn combination) [V].
- Clip check `clipcheck.py` / `clipcheck_report.py`: poke / grip / through, visible-only, 8 dirs + doll cam, both
  sexes, exits 1 over the threshold [V]. Counts after the fixes are still well above 0 (knight 15386 visible
  vertex-frames) [V].
- 102 item meshes in `fixed_meshes/` (+ `regen_v2/` replacements, `elvine_cap/`); the file prefix is the ITEM id,
  not the display id (`reference_art/index.json`: item 2 Dagger -> display_id 1) [V]. `mesh_audit.md`: almost all
  DEFECT (holes, non-manifold) [V].
- Client: `model_draw` has ONE overlay (mesh, submesh, tint), used by hair [V]; `max_model_submeshes` 8, visibility
  a u32 mask [V]; vertex 52 bytes, static_assert [V]; tint is multiply only [V]; `pose_key` = sex, clips, steps,
  facing, 3 tints, visible, hair_piece, lights, linear `find` [V]; palette sharing via `same_pose` [V];
  `prepared_body` carries no worn list [V]; `equipped_visual` = {model, equip_position, display_id, item_color, glow}
  [V]; sprite tint = `item_art::tint_for(display_id, color)` -> `tint_spec` {luminance | add, signed r g b}, whole
  piece [V]; hair checked by `same_skeleton` (1e-4) [V]; no runtime sway code yet [V].

## Decisions

1. Offline pipeline: one exporter, fit per sex, one glb per item per sex, in models.hba.
   - `models/items/<key>_<sex>.glb` + `data/item_models.json`, loaded lazily (one big glb would load ~100 MB RGBA at
     boot [A]; "items.hba" already exists for item data [V]). `<key>` = snake_case look name.
   - Exporter `src/tools/scripts/blender/export_item_glb.py` + `item_fit/` library, promoted from build_outfit.py (fit
     and check only; the sheet renderer stays in working/). Runs on both sexes' exported `player_<sex>.glb`: the
     item skeleton is the body's joints in body order, bit-exact inverse binds, plus appended tail joints.
   - Classification per item (`item_sources.json` in the tooling): `kind` = rigid | soft | hybrid | cloth.
     Hybrid (user, 2026-11-11): per-face segmentation into rigid ISLANDS (cuisses, greaves, pauldrons, breastplate
     panels) and the SOFT carrier (fabric, leather, mail); seeded automatically (curvature/planarity + texture region
     + connectivity), stored as a correctable face-group override. The carrier conforms (8-10 mm band); each island is
     placed and scaled as a whole ("formed, not molded"), never wrapped.
   - Island rides the carrier: one tail joint per island, weight 1.0; runtime transform = the carrier's surface frame
     at the island's attach patch (weighted quaternion average of the patch's bone influences + skinned pivot).
     Single dominant bone = degenerate case (helms, gauntlets).
   - Standoff BANDS replace pairwise fitting (any combination must work at runtime): rank -> [min, max] mm off the
     skin in `item_models.json`: underwear 0-3 < legwear / boots / helm 6-12 < body armour / robe 14-22 < cape 24+ <
     shield [A: tune].
   - Hidden skin and inner layers = COVER ZONES: ~28 body zones as a per-face id (faces split at zone borders); items
     and underwear carry the same ids. Per item the exporter writes `covers` (zones FULLY covered in every checked
     frame) and `covers_doll`. Partly covered zones are not hidden (bands + depth bias handle them).
   - Weapons fitted in the bind pose with grip placement baked, weight 1.0 on the hand; metadata `hold` class and
     per-finger `curl[5]` per hand.
   - Display id -> mesh via `reference_art/index.json`; Aresden/Elvine pairs sharing a mesh list both display ids with
     a texture `variant` (the hero cap [V]).
   - `data/item_models.json`: `{version, zones[], bands, hold_classes, items{key:{display_ids[], slot, rank, kind,
     glb{male,female}, covers[], covers_doll[], hold, curl{right[5],left[5]}, islands[], chains[], tint_materials[],
     variants{}, tris}}}`.
2. Cloth at runtime: BAKED BONE CHAINS (decision 8's sway bones). The Blender proxy sim is decomposed into 8-24 chain
   joints per item, written as ordinary clip channels on tail joints. Runtime = the existing sampler on ~12-24 more
   joints, ~+0.02-0.04 ms/body Debug [A]; palette sharing and crossfades kept. Rejected: per-clip vertex animation
   (~70 MB, poor crossfades); runtime sim (breaks palette sharing). A turn-lag spring on chain roots may come later,
   gated by measurement.
3. Rendering.
   - Items are extra skinned draws into the body's atlas cell: `model_draw::overlays` = span of {mesh, submesh mask,
     tint_spec, palette_tail_base}; hair becomes one entry. Body + items share ONE palette (body joints then tails).
   - Cover zones on the GPU: vertex gains `cover_zone` (52 -> 56 B); the vertex shader clips a vertex whose zone is in
     `hidden_zones` (= OR of `covers` of every worn item of a higher rank). body_under_<slot> stays for the underwear.
   - Depth bias per rank (extends the 15 mm cloth bias [V]) so residual pokes draw behind the outer layer.
   - Hold layers: exporter bakes the IK per (hold class, clip) into masked arm/hand clips `<clip>@<class>`; grip curl
     per finger = slerp(clip, doll-fist, curl). Hold class from `hold_classes` data.
   - Islands computed after the body globals; chains sampled from item clip channels.
   - `pose_key` gains hold_class, grip id and per worn slot {item key, packed tint, variant}; `same_pose` gains the
     same. Silhouette `stamp_worn` stamps only fallback pieces.
   - Cell extent checked per item per clip by the exporter gate. Doll gains the worn span, `covers_doll`, grip curls.
4. Data flow: `prepared_body` gains `std::span<const equipped_visual> worn`; a new `item_model_library` (owned by
   player_model_library, `unique_ptr`) resolves display_id -> key -> per-sex model, lazily, checked by
   `same_skeleton`; pieces without a ready mesh fall back to sprites per piece.
5. Tinting: fragment cbuffer `tint_offset` (signed rgb / 255, mode none | add | luminance); Add applied to albedo
   before lighting [A: compare on the bridge]; Luminance = HLSL port of `tint_recolor::recolor_pixel` [V].
6. Tests.
   - Export gate (non-zero exit): mesh integrity (flipped faces, self-intersection, spikes, degenerate, non-manifold,
     fragments, <= 4 weights); island rigidity (edge lengths constant within 0.1 mm); soft stretch (area ratio
     0.5-2); the clip check against a fixed neighbour matrix, both sexes, 8 dirs + doll; cell extent; chain error
     <= 3 mm [A].
   - Counts are not 0 today [V], so the gate is a RATCHET (`item_gate_baseline.json`, fail on any rise), with hard 0
     for visible pokes in stand / walk / run at the game camera and cloth-inside-body below 5 mm.
   - Client self-test: every entry loads per sex, skeleton prefix matches, tails resolve, islands orthonormal, zone
     ids < 32, tint maths matches `recolor_pixel`.
   - Bridge (DEF_CLAUDE_TESTING): `model_items_probe`, `model_equip_override`, grip probe, frame_stats item counts.

## Waves (owner; done-when)

1. Exporter first slice (PM tooling): `export_item_glb.py` + `item_fit/`; body re-export with `cover_zone`; long
   sword (rigid, one_hand) and hauberk 0054 (soft, sleeved), both sexes; `item_models.json`; gate + baseline. Done:
   gate exit 0; body joints byte-equal on re-import; sleeve cover >= 60%.
2. Client load (client agent): vertex 56 B + hlsl, `item_model_library`, self-test. Done: self-test ok for both items
   x sexes; sprite mode pixel-identical; body unchanged.
3. Client draw (client agent): overlays, palette tail, hidden_zones, tint_offset, `prepared_body.worn`, pose_key,
   per-piece fallback. Done: bridge shows sword + hauberk meshes, skin hidden, tints match the sprite swatch; Debug
   pre-pass at 50 bodies re-measured against 1.86 ms.
4. Hold layers + grip curls. Done: hand closes on the grip in stand / walk / run / melee; palette sharing holds.
5. Doll. Done: character sheet shows the slice in 3D, gate-checked at the doll camera.
6. Hybrid + rigid armour: plate 0051, plate leggings 0052, helm 0057, boots 0037. Done: rigidity 0 failures; knight
   gate <= baseline.
7. Cloth chains: cape 0020, robe 0027. Done: chain error in limit; cloth-inside < 5 mm; cape sways in walk/run.
8. Scale out by class, each batch gated; Aresden/Elvine variants. Done: all 102 exported or listed as sprite
   fallback with a reason.
9. Measurement: Debug and Release, 1 / 10 / 50 bodies, full kits, mixed and in-step crowds. Done: report in
   `.claude/metrics/player_models/`.

## Risks

- Partly covered zones (hauberk hem mid-thigh) rely on bands + depth bias; deep bends may still poke.
- Hold layers are off in attacks / dying / doll, so shield and two-hand pokes remain there (knight 9073 shield pokes).
- Sprite pieces on a 3D body are misaligned during rollout (per-piece fallback makes it visible).
- Lazy loading may hitch on first equip.
- More tail joints and a bigger pose_key reduce palette and cell sharing in varied crowds.
- Most Tripo meshes are mesh_audit DEFECT; the integrity gate will stop many until repaired.
- Add tint before lighting may read differently from the 1999 add-on-lit-art.

## Questions for the user (recommended answer first; running on the recommendation until ruled)

1. Fallback when a worn piece has no mesh: per piece (sprite over the 3D body) during rollout, with a data switch
   `fallback: piece | body`.
2. Cloth: baked sway (no reaction to turning or wind) for v1; a turn-lag spring later if wanted.
3. Other Aresden/Elvine pairs: share one mesh + recolour like the caps for any pair the user confirms; otherwise keep
   both meshes.
4. Gate: ratchet on today's counts with hard zero only for stand / walk / run at the game camera.
