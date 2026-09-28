# the tile registry and the single tile_id encoding (2026-06-13)

_Split out of `.claude/design/decisions/tile-registry.md` to keep lookups cheap; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._

- **Tile registry (source of truth), built MAP BY MAP (user directive).** The registry
  (`working/reference/analysis/map_data/tile_registry.json`) is the persisted, **append-only** source of truth,
  grown one map at a time rather than in a single global sweep. Processing a map enumerates
  its distinct ground tiles - a distinct tile = a unique `(original floor_id, frame)` pair -
  and appends any newly-seen pairs as the next free **`tile_id`** (reusing ids for pairs
  already registered, so tiles dedup across maps). Each entry is
  `tile_id -> { floor_id, frame, pak, sprite, category }`; the `pak`/`sprite` (provenance) is
  resolved from the original load order (a clean-tile band table mirroring `MakeTileSpr`).
  Stability comes from the file being persisted - existing `tile_id`s never move; new maps
  only append. This replaces the 1999 client's hardcoded load-order array with explicit,
  ownable data. (Totals across all 79 maps, now converted: 256 distinct floor sprites, 43,245
  distinct `(floor_id, frame)` pairs registered; `default` alone uses 20 floor ids / 2,131 pairs.)
- **32x32 only; non-32x32 ignored (user directive).** Only frames that are exactly 32x32
  are tiles. A floor cell whose source sprite is not a 32x32 tile - a building/object part
  the original chopped into the floor layer (e.g. the `Tile370-381 / 382-387 / 422-429`
  building paks) - is **ignored**, stored as `tile_id` 0 ("no tile"), and revisited when
  objects are tackled. The clean-tile band table excludes the object/tree/shadow ranges and
  those building paks. (The `Tile462-473 / 474-478 / 479-488 / 523-530 / 531-540` bands are kept
  as active clean tiles, per the band table in `map_convert.cpp`.) `default` has zero ignored cells.
- **Single `tile_id` per tile in the `.map`.** The compiled `.map` stores ONE `tile_id`
  (u16) per tile instead of the original two values (`floor_id` u16 + `floor_frame` u16) -
  lossless via the registry, and **2 bytes smaller per tile**. `u16` suffices (43,245 used
  pairs < 65,536). The attributes plane (blocked/farm/water) is unchanged; water is still
  baked from `floor_id == 19` at conversion time (the converter still sees the source
  floor_id before mapping to `tile_id`).
- **`.amd -> .map` conversion table.** The registry is itself the
  `(floor_id, frame) -> tile_id` table the converter uses. Conversion is provably faithful:
  the round-trip test maps every `.map` `tile_id` back through the registry to
  `(floor_id, frame)` and compares to the source `.amd` tile-for-tile (ignored / `tile_id` 0
  cells excepted, by design).
- **Why a single id + a registry: a RUNTIME per-map GPU atlas (user directive).** The GPU
  only ever holds the **active map's** tiles. On map load the client collects that map's
  distinct `tile_id`s, decodes just the source cells they need, **grid-packs** them (trivial
  - every tile is a uniform 32x32) into one RGBA buffer, and uploads it as a SINGLE texture;
  every visible tile then samples that one texture -> one GPU batch (no multi-batching). On
  map change the atlas is freed and rebuilt. No pre-baked global atlas asset; re-skinning is
  picked up at the next map load. The dense `tile_id` is the atlas cell handle. (`default`'s
  2,131 tiles -> ~8.7 MB atlas vs ~179 MB for a global one.)
- **Re-working tile art is then a pure registry/art job.** The 256 underlying tile sprites
  can be re-skinned or reorganized without touching any map: maps key on stable `tile_id`s,
  the registry binds `tile_id -> (sprite, frame)`, and only the art binding (and the atlas)
  changes. Maps never break; `tile_id`s never move.
