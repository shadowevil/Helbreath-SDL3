# Connected bald spots (HB-0816)

Status: built in the grass painter (`src/tools/grass_painter/sim.js`, `buildConnected`), behind the per-pass look key
`bald_mode` ("noise" default, "connected"). The client (`src/client/grass_bake.cpp`) does not have it yet.

## Why

User, 2026-10-31: "the bald area needs to stem from the connected pixels instead of a blanket noise sheet". The noise
mode thresholds a map-wide noise field, so a bald patch on a raised ridge continues straight down across the cliff edge
into the lower grass and the ridge reads as flat. A connected patch grows from a seed through the grass mask only, so it
stops where the mask breaks (cliff edges, paths, footprint tiles) and never jumps to another grass region.

It only helps where the mask itself breaks: a cliff face painted as grass is one region and a patch crosses it.

## Algorithm

Per pass, in world px, deterministic per map (`S.seed` + the pass seed, salt + 41 as the noise mode):

1. Shape from the look: mean radius `r = bald_size * 0.4`; soft-edge half width `edge = r * (0.04 + 0.35 *
   bald_edge_softness)`; wobble `w = 0.8 * r`.
2. Seeds: a world grid of cell `c`; each cell has one candidate at `(gx + hash71, gy + hash72) * c`, kept when `hash73 <
   keep`, with radius `r * (0.5 + hash74)`. Seed density is Poisson-matched to the coverage:
   `want = -ln(1 - bald_coverage) / (pi * 0.75 * r^2 * 1.0833)` seeds per px, `c = clamp(sqrt(1 / want), 4, r)`,
   `keep = min(1, want * c^2)`. A seed on a pixel that is not passable grows nothing.
3. Passable = the pass's mask (grass, or Dense for a Dense pass) and not a footprint (blocked) tile.
4. One multi-source Dijkstra over passable pixels, 8-neighbour, step costs 1 (x), 1/0.75 (y, the ground slant the mounds
   use) and their hypot (diagonal). A seed starts at `label = -radius`; labels stop at `bound = w + edge`.
   So `label(p) = min over seeds (geodesic distance - radius)`: additively weighted, which ONE Dijkstra computes exactly.
5. Per labelled pixel: `u = label - w * (2 * baldNoise(p, bald_size * 0.35, salt + 75) - 1)`;
   `grow = smoothstep((u + edge) / (2 * edge))`; `near = u < 0 ? max(0, 1 + u / (0.3 * r)) : 1`.
   Unlabelled pixels: grow 1, near 1. `bald_coverage >= 1`: grow 0, near 0 everywhere (as the noise mode).
6. grow and near feed the bake and the ground tint exactly as the noise mode's values do (strays, Dense overrides bald).

## Locality: per chunk with a halo

A pixel's value depends only on seeds and paths within `reach = 1.5 r + w + edge` path length (x px; y px = reach *
0.75). A rebuild of any rect computes the Dijkstra over the rect grown by the reach and writes only inside the rect; it
gives bit-identical values to a whole-area build (verified in the painter: a tile edit's partial rebuild against a whole
rebuild, 0 mismatched pixels of 1,254,400). No global precomputation or component labelling is needed.

Derived at bald_edge_softness 1 (the widest edge):

| bald_size | r (px) | reach x / y (px) | reach (tiles, x) |
|---|---|---|---|
| 96 | 38 | 104 / 78 | 4 |
| 200 | 80 | 216 / 162 | 7 |
| 512 | 205 | 551 / 413 | 18 |

## Cost (painter, measured 2026-10-31, efarm 35 x 35 tiles = 1120 x 1120 px, Chrome)

- Whole-area build, clumps off: 265-1,435 ms depending on coverage and size (the noise mode's whole fill: ~1,150 ms).
- A stroke: the touched cells' bounding box grown by the reach rebuilds, 60-110 ms for one tile; the cells in that box
  rebake and re-tint.
- Per client chunk (8 x 8 tiles = 256 px): the Dijkstra window is `(256 + 2 reach) x (256 + 1.5 reach)`: about
  688 x 580 px at size 200, 1,358 x 1,082 px at size 512 (softness 1). Each window pixel is settled at most once (lazy heap).

## What the client port needs

1. `pass_params.bald_mode` parsed from the look (`grass_tiles.cpp`, missing key = noise), the constants above as named
   `constexpr`, and the same hash salts (71-75 on salt + 41).
2. The bake input's mask region padded by the connected reach (x) and reach * 0.75 (y) instead of `region_pad_px` when a
   pass is connected, plus the blocked-tile (footprint) map over that region, since footprint tiles are walls.
3. A bounded multi-source Dijkstra over that region filling the chunk's grow / near (Float64 labels; heap order does
   not change the result, which is a min over paths). Neighbour chunks must rebake when a mask edit lands within
   the reach of them.
4. Parity check against the painter: the same map, look and clock, compare the chunk's grow field or the frame checksum.
