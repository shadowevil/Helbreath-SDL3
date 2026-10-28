# map data & .map format (go-forward 2026-06-13; world-composition trial shelved)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


**The seamless-world composition experiment and the in-repo `mapedit` editor are RETIRED** (2026-08-01).
Map editing is done in the standalone **hb-mapworkshop** repo, which finished and superseded them; the
trial's full state, tile-pattern generation engine and resume backlog are archived at
`working/reference/historical/design/world-composition-trial.md`. The one piece promoted to a firm
decision is the compiled **`.map` map format** below. Detailed `.amd` byte analysis:
`working/reference/analysis/refined/asset-formats.md` §1.

**Why a new format:** the original `.amd` is bloated — ~10% of every file is an
uninitialised editor byte neither side reads, the attribute byte encodes one of only four
states, and the object layer is 98.3% empty. Across all 79 maps (3.12M tiles, 31.2MB) a
planar split + deflate is ~96% smaller (~1.1MB).

- **Compiled `.map` format** (`stage/shared/maps/<name>.map`, produced by assetc; one shared
  reader in `shared/`). Fixed little-endian header: magic `HBM1`, format version, internal
  name, width/height `u16`, content hash, section table `{id, flags, offset, stored size,
  raw size}`; then per-section deflate (compress via stb_image_write zlib, decompress via
  stb_image zlib — zero new dependencies).
- **Tiles and tile attributes only (user directive 2026-06-13).** Planar sections: a single
  `tile_id` (`u16`) per tile (a stable tile-registry id replacing the original floor_id/frame
  pair — see `tile-registry.md`), `attributes` (`u8`, named flag
  bits), and `provenance` (JSON: source file, FNV-1a-64 source hash, generator). **No object
  plane, no region plane, and no teleport flag** — the `.amd` object id/frame data is read only
  for provenance during conversion, never emitted into the `.map`.
- **Format v3 (HB-0757, user directive 2026-10-28):** the attribute plane holds ONLY `0x01 blocked` and
  `0x04 water`; a v3 file with any other bit is corrupt. Farm (was `0x02`) and no-damage (was `0x08`) are
  server data in `hb_world.map_tile_flags` (kinds 1 no_damage, 2 farm), sent to the client as a cache; object
  footprint blocking is a runtime plane, never a tile bit. All maps were converted by
  `src/tools/map_footprint_strip/convert_v3.py` (the 8,079 farm tiles moved by world migration 0150). Several
  maps may share one file through `hb_world.maps.layout_map_id` (HB-0752). The paragraph below is the v2
  history.
- **Attributes:** blocked / farm bits, plus **water baked at compile time** from
  `floor_id == 19` into an explicit flag (kills the 1999 magic number). The **teleport flag
  is removed from the `.map`** (extracted to a sidecar, below). Non-square maps are
  first-class (the original server's `x + y*sizeY` stride aliasing is quirk #1). Extensibility
  = new section ids, never header changes; unknown sections are skipped with a warning.
- **Object + teleport sidecars → server, in `world.db` (user directive 2026-06-13).** The
  `.amd → .map` conversion splits two concerns out of the binary into JSON the server owns:
  `<name>.mapobj.json` (the object layer: per object tile `{object_id, frame, x, y}`) and
  `<name>.maptele.json` (the teleport tiles: the positions that carried the teleport
  attribute, `{x, y}`). Both are imported into `world.db`. **Rationale:** objects and
  teleports are world/gameplay setup the server owns — if we change them, that change belongs
  at the server, not in a re-shipped client map. (JSON keys snake_case per the hard rules.)
- **Identity = internal name, in-file** (lowercase snake_case, ≤31 chars, charset
  `[a-z0-9_]`): a map repository scans fixed headers at boot and indexes name → file; file
  names never matter; duplicate names = fatal. The sidecars key off the same internal name.
  Display names are server-authored content -> the client cache (superseding the earlier
  `lang.json` `map.<name>` plan, per the 2026-06-30 localization audit); until the cache lands the
  client shows the raw internal name (no display transform). Numeric map ids are authored in the `world.db`
  map registry (id ↔ name ↔ content hash; see below) and reach the client via the cache-data
  system, never in map files — mirrors the item-system pattern.
- **Other gameplay config is not in the `.map`.** The remaining per-map `.txt` content
  (spawns, mob gen, limits, BGM zone / location name, day-night) is static game content →
  `gamedata.db` (see `server-data.md`), keyed by internal name. (The teleport-loc
  *destinations* pair with the `maptele.json` tiles server-side, so the whole teleport system
  lives server-side.)
- **Rendering needs the tile-sprite registry** (floor id → pak/sprite); assetc emits it as
  data — an asset-pipeline follow-on consumed by the client map renderer, not part of the
  format. Only the floor-id subset is emitted for the renderer; the original registry's
  object/tree/shadow classes (analysis doc §1.3) are dropped with the objects.
- **First implementation slice when this resumes:** assetc `.amd → .map` conversion with a
  round-trip verification against all 79 originals, then the shared reader + map repository.
  The shelved editor and the future client map renderer both consume `.map`.
