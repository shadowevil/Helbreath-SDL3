# water shader and ambient fish (BUILT: HB-0714 done; plan as written 2026-10-21)

Designed 2026-10-21 with the user in a browser preview (artifact "Helbreath Water Shader",
https://claude.ai/artifact/CrHukF7iYWTSP5WZGCTU4x; its source and bake scripts are in `.claude/scratch/pm/fishing/`,
gitignored). Part of the fishing secondary profession; the profession itself (rod item, use on water, catches) is
not designed here.

## Contents
1. Locked settings
2. Water: mask, ripple, foam
3. Fish: art, schools, depth
4. Client options
5. Open items

## 1. Locked settings (user, 2026-10-21: "the settings I have set, are the ones I want. Lock it in")

Chosen on the Elvine Farm bank patch (elvfarm, origin 216,164).

| setting | value | | setting | value |
|---|---|---|---|---|
| ripple strength | 3.8 px | | ripple speed | 0.25x |
| ripple size | 2.5x | | sparkle | 0.45 |
| light shimmer | 0.40 | | river flow | -0.25 |
| shore foam | 0.20 | | foam reach | 0.75x |
| bubble softness | 2.00 | | wave suds | 0 (off) |
| water mask | per pixel | | pixels | smooth (sub-pixel ripple) |
| fish layer | under the water (rippled with it) | | 1999 fish wriggle | calmer (80 ms) |

Fish blend: additive (user, 2026-10-21). Depth fade 0.85 confirmed (user, 2026-10-22: "It looked good").

**Spawning is one roll, not fixed counts** (user, 2026-10-22: "to avoid cookie cutting, a range is good as well. That
way you can combine the school and loners into a single roll... How many fish to spawn? 1-5 (roll) 1 => loner, does
whatever it wants. 2+ => follows a group"). Each spawn rolls a group size of 1-5: a 1 is a loner (shore cruiser or
open-water roamer), 2-5 is a school of that many. The preview's fixed "schools 5, loners 4" is retired.

**Groups are spaced out** (user, 2026-10-22: "keep it spaced out pretty decently. A roll range of 3-6 tile distance or
more"): each spawn point rolls a minimum distance of 3-6 tiles to every other group's spawn point (or more, never
less), so the number of groups follows from how much open water there is rather than a fixed count.

## 2. Water

- **Which tiles are water**: the `.map` water flag (1999 floor id 19). Of the 192 water tile images, 122 are clean
  water and 70 show rocks (`.claude/scratch/pm/fishing/water_tiles_final.json`); 18 of 79 maps have water.
- **Mask, baked on the asset**: clean water tiles are water edge to edge; rocky shore tiles keep only their
  blue-grey pixels, closed and softened 1.5 px so no tile square shows. A per-pixel mask belongs in the tile art
  (bake rule), not computed at runtime.
- **Signed shore distance, baked**: per pixel, px to the waterline, positive into the water (to 32), negative up the
  bank (to 16), smoothed 2 px. It drives foam placement and keeps fish off the shore.
- **Ripple**: one extra full-window pass on the SDL GPU renderer (the `SDL_GPURenderState` route the walk-behind and
  light shaders use). Each water pixel samples the frame a little to the side; never borrows from land.
- **Foam**: a swash runs up the bank past the water's edge and drains back, leaving a darker wet band; a line clings
  at the waterline and bands lap in. The foam is round bubbles (three sizes, each swells, drifts and pops) with soft
  edges and a froth halo, drawn at output resolution over the crisp tile art.
- **Backend check**: D3D12 has a depth-lit path that creates fine and draws nothing
  (`decisions/renderer-contract.md`); the water pass needs the same end-to-end look on every backend.

## 3. Fish (purely cosmetic)

- **Art**: the user's swim loop (`working/new_fish/new_fish.png` + `fish_swim_loop_frames.json`: 8 directions, 14-frame
  ping-pong of 8 source frames, 100 ms, 192 px cells, body ~142 px). Sizes are baked on the asset (user: "multiple
  size fish to mimic smaller and larger fish in post"); the preview bakes 14, 22, 30, 40 and 54 px bodies at 2x.
- **Variety**: one species per school, members of mixed sizes. The preview's tinted species are stand-ins for
  separately authored fish.
- **Movement**: boids per school (separation, alignment, cohesion, a goal). To break up the flocking (user): a school
  fish now and then strays off alone for a few seconds; loners swim alone, half along the bank, half in open water.
- **Away from shore** (user: "fish need to stay away from the shore as much as possible"): goals and spawns need 20 px
  of open water, fish turn back at 16 px, bank cruisers hold 16 px out. Measured in the preview: closest approach
  12.1 px over 3,960 samples.
- **Depth**: each school rises and sinks; it fades as it sinks (depth fade) and, at its deepest and unseen, moves
  elsewhere. Shallow water near the bank caps the depth, so fish there cannot vanish.
- **Blend: additive** (user, 2026-10-21: "Use the Additive blend for the fish"): the fish is added onto the water at
  40%, so it reads as light from scales under the surface. Depth fade scales that 40% down. Why (user): "it makes the
  fish look more in the water".
- The 1999 dynamic fish (`item-dynamic.pak` sprite 0, 1999 rules in `Client/MapData.cpp:1708`) is kept as a
  reference mode only.

## 4. Client options (user, 2026-10-21)

"In the client, there should be options to disable the Water Ripple shader as well as the fish." Two separate
settings in `client.json`, plain names (both default on): one turns off the water pass entirely (still water, as
today), the other turns off the ambient fish.

## 5. Open items

- Whether a cap on groups per screen is needed on large lakes (spacing alone sets the count today).
- Bake the real per-pixel water mask and signed distance into the tile art (Workbench / bake tooling).
- Authored species art to replace the tints.
- The fishing profession itself: `fishing_profession.md`.
