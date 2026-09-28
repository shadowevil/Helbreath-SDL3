# map tile registry + single tile_id encoding (2026-06-13)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


Map tile storage is decoupled from the original sprite load order via a stable **tile
registry** (the same indirection the item system uses for `"full_helm"`-style ids). User
directive: 1:1 faithful `.amd -> .map`, a registry that is the single source of truth, and
a conversion table so converted maps stay true to the source.

**This file is the INDEX for the tile-registry decision** and for the two topics that were written
into it. The parts follow the author's own H1/H2/H3 build stages, so each is one read.

- **the tile registry and the single tile_id encoding** - SETTLED 2026-06-13 - the registry as
  source of truth built map by map, 32x32-only frames, one `tile_id` per tile in the `.map`, the
  `.amd -> .map` conversion table, and why a single id plus a registry enables the runtime per-map
  GPU atlas. Read before changing tile identity or the `.map` tile plane.
  -> [`tile-registry/registry-and-encoding.md`](tile-registry/registry-and-encoding.md)
- **H1: the module, the 79-map conversion, world.db registration** - BUILT 2026-06-14 - the shared
  `tile_registry` module, all 79 maps converted and round-trip verified, the tile pak rebuilt as part
  of the pipeline, and every map registered ACTIVE with its spawn points. Read before re-running the
  conversion or adding a map.
  -> [`tile-registry/conversion-and-registration.md`](tile-registry/conversion-and-registration.md)
- **H2/H3: the runtime tile pak, the per-map GPU atlas, debug aids** - BUILT 2026-06-13 - the compact
  tile pak built from the registry, the client `tile_atlas` and its draw path, and the
  `DEF_CLAUDE_TESTING` ground diagnostics. Read before touching ground rendering.
  -> [`tile-registry/runtime-tile-art.md`](tile-registry/runtime-tile-art.md)
- **the minimap** - REBUILT 2026-06-15 - the per-map pyramid pak and the thin runtime LOD viewer.
  -> [`tile-registry/minimap.md`](tile-registry/minimap.md)
- **map objects: registry, art pak, in-world render and streaming** - BUILT 2026-06-14 - the shared
  object registry and translation table, the object art pak, the 1.5x object render radius, and the
  server-streamed `object_appeared` path. The world.db side of objects is
  [`world-objects.md`](world-objects.md).
  -> [`tile-registry/object-art-and-streaming.md`](tile-registry/object-art-and-streaming.md)
