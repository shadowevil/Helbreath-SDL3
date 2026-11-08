# Blizzard as impacts (our version, not 1999)

User design, 2026-11-05, drawn on the Blizzard Damage Lab board and settled by four answers. It replaces the
current corridor (a 3x3 per step, centre direct, ring 50%) and the aim 3x3 plus aim-tile hit.

## Terms

- **Impact** - one shard landing on one tile. A target on that tile takes full damage and it counts as one hit.
- **Splash** - residual damage on the 8 tiles around an impact. Never counts as a hit. It comes from a cast
  spell, not a field, so it pays experience (HB-0881).
- **Hit cap** - 3 impact hits per target per cast. Splash is not capped by it.

## Corridor

- One impact per corridor step ("column"), from step 2 to the step before the impact zone (max step 13, as now).
  Step 2 keeps one tile of clearance beside the caster (confirmed by the user, 2026-11-05).
  The walk is the existing `collect_line_tiles` walk.
- Each step's impact lands, at random, on the step tile or on one tile beside it. That makes a band 2 wide.
- The side tile is the perpendicular neighbour that is closer to the target. When both are equally close (a
  straight east / west / north / south cast), the side is picked at random per column.
- So the band is 3 wide on a straight cast (line or either side, one tile chosen per step) and 2 wide on an
  angled cast (line or the side toward the target). Kept as is by the user, 2026-11-05.
- Impacts land in step order, one beat (`beat_step_ms`) per step, as now.

## Impact zone

- A 2x2 square that contains the target tile, picked at random from the four 2x2 squares that hold it.
- Exactly 4 impacts, each on a tile of the 2x2 picked at random. A tile can be picked more than once.
- Every pick on a target's tile is a full impact hit, up to the cap, so a target standing still can take
  several zone hits. A moving target can also add corridor hits on the way; the cap of 3 holds overall.
- The zone is the target (user, 2026-11-05: "the impact zone is the target. The target can take either all
  impacts or a subset of splashes and impacts"). Since the 2x2 always holds the target's tile and every tile of
  a 2x2 touches every other, each of the 4 zone impacts reaches the target: as an impact when it picks the
  target's tile, as splash otherwise.
- Impacts count up to 3 (user, 2026-11-05: "All impacts up to 3"). An impact on a target already hit 3 times
  this cast deals nothing to that target (read as dropped, not turned into splash).
- Splash is extra and never counts toward the 3, so it is never dropped by the cap. Worked example (user,
  2026-11-05): a target standing still in the zone, the 4 impacts landing one on each zone tile, takes 1 direct
  impact and 3 splash. If two picks land on its tile, it takes 2 impacts and 2 splash.

## Caster

- Aim 3 tiles away or closer: the splash can hit the caster.
- Aim more than 3 tiles away: the caster is never hit by their own Blizzard.

## Edge cases (user, 2026-11-05)

- An impact past a target's cap of 3 deals no damage but still freezes: the freeze row is never gated by the hit
  cap. Whether a freeze on an already-chilled target takes is the `chilled` status's own policy (today: refuse while
  chilled, `reapply_policy` 0), unchanged by this work.
- Within the 3-tile caster range the caster is fair game for everything: a zone that holds the caster's tile can
  hit them with a full impact, as well as splash.
- A corridor side tile that falls inside the zone is kept: that zone tile just takes an extra impact.

## Server shape (proposal accepted by the PM, 2026-11-05)

New outcome target `impact_line` (6); behaviour stays `ice_linear` (1), so Earth Shock Wave and Bloody Shock Wave
are untouched. One impact list is rolled per cast at resolution from a dedicated `m_impact_roll`. The damage row
(radius 1, splash 50%) and the freeze row (radius 0) both read that list. Impacts spend
`max_hits_per_target_total` (3); splash never does. The existing `spell_cast_resolved` (0x00BC) carries one beat per
impact (repeats allowed); corridor step s at `s * beat_step_ms`, zone impact i at
`(Chebyshev(caster, aim) + 1 + i) * beat_step_ms`. Blizzard's aim-area and aim-tile rows (o3, o4) retire.

## Client shape (client agent agreed the contract, 2026-11-05)

- No byte change to 0x00BC. Each impact beat keeps `target_id` = the tile's occupant at resolution (the client times
  damage readouts and flinches from it).
- `spells.json` (in `effects.hba`): Blizzard drops `end_burst`, `count`, `jitter_ms` and `spread.path_width`, so each
  shard lands at its server beat time; the `ice_shard_a/b/c` falling layers and the impact stay, one per beat.
- New opt-in per-beat `splash` block in the spell player (`src/client/spell_player.*`): its own falling and impact
  layers, a count per tile, a jitter after the beat lands, the 8 neighbours, silent. Only Blizzard authors it;
  `effects/schema.md` gets a `splash` section (PM).
- Correction: `burst_white` (`effects.hba`, `sprites/effects/burst_white`) is Ice Strike's sheet, not Blizzard's
  (Blizzard falls `ice_shard_a/b/c`). Frames 32-47 (11-16 x 12 px) suit the small shards as they are; any bake goes
  in a new sheet, never into frames 0-48.
- Load: up to ~256 small falling instances per cast; frame cost is measured in Debug and Release before done.

## Settled (user, 2026-11-05)

1. The zone takes exactly 4 impacts.
2. Damage keeps today's values: impact 37-59, splash 19-30, in the corridor and the zone alike.
3. Every impact freezes (2 s), corridor and zone; splash never does.
4. The client shows one falling shard per impact, on its impact tile, so the player sees where damage lands.
   The server sends the impact tiles; this is a client <-> server packet contract, agreed before either side
   is written.
5. Fluff (user, 2026-11-05: "For every impact tile, there should be smaller shards following for each splash
   tile, multiple per splash tile if possible"): each impact's shard is followed by smaller shards falling on
   its 8 splash tiles, several per tile. A look only, client side: the client derives the splash tiles from
   the impact tile, so the packet carries impacts and nothing more. Small shards are drawn smaller (a
   smaller frame or baked art, never render-time scaling unless the user asks), and their count per tile
   and their stagger after the impact are tuned in the client. The user allows it (2026-11-05: "If you want to
   duplicate and scale down the existing blizzard shard frames you may do so"): bake the small shards as
   duplicated, scaled-down copies of the existing Blizzard shard frames, on the asset, with a nearest-neighbour
   or high-sharpness resample (never plain linear), reporting the bake's cost.
   Reuse comes first (user, 2026-11-05: "There appears to already be some smaller shard-like effects, we can
   re-use them as we see fit"): the Blizzard shard sheet the user showed in the Workbench holds frames 0-23
   (tall falling shards), 24-31 (impact bursts) and 32-48 (small shard fragments). Frames 32-48 are the first
   choice for the splash fluff; bake scaled copies only where they do not serve. The entry is `burst_white`
   (user, 2026-11-05); the client agent confirms which archive holds it before use.
   Superseded after the hand test (user, 2026-11-05: "I don't like the smaller shards - can we move it back to
   the bigger shards", then "reduce the splash shards by half"): splash falls the main shot's big shards, 1 per
   splash tile, on 4 of the 8 neighbours picked at random per impact (user choice, 2026-11-05).
