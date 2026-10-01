# pixel-perfect hit-testing: entities and items (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. New topic, filed from
`entity_hitmask.cpp/h` and `item_hitmask.cpp/h` by the wave 2 batch 6b short-comments sweep (2026-09-28) -
no existing doc covered cursor hit-testing against actual sprite silhouettes._

The GPU sprite renderer decodes art into textures and discards the source pixels, so a cursor cannot be
tested against a sprite's real shape from the render path alone. `entity_hitmask` and `item_hitmask` keep a
CPU-side alpha mask instead - a "solid?" bit per pixel per frame - built once, lazily, from the same mounted
archive the renderer draws from, so a hit test uses the entity's or item's ACTUAL silhouette (not a bounding
box), with a caller-supplied margin.

## entity hit-testing (`entity_hitmask`)

Covers any drawn entity - creatures/NPCs AND player characters - parallel to the entity_renderer
implementations, kept separate so drawing and hit-testing never entangle.

- **Two art sources, keyed by `is_player`.** A creature's art is the entity pak keyed by its registry
  `display_id`. A PLAYER has no registry entry at all: `display_id()` is 0 for every player
  (`shared/game/entity.h`), and 0 is a REAL creature id rather than a "none" sentinel - keying a player off it
  silently resolved some other creature's art and indexed player action ids into a creature's sheet list.
  Players therefore key off their SEX and load the same `sprites/body_<sex>` group `player_renderer` draws,
  which is what makes a player pickable at all. The cache key space reflects this split: creatures occupy the
  whole u16 `display_id` range (0 included), so player keys start above it and can never collide with a
  creature's.
- **The mask is the BODY alone** (no hair, no worn gear) - the same choice the projected shadow makes. A few
  pixels of hair at the crown fall inside the caller's hit margin, which is an accepted approximation.
- A group that cannot be resolved (an unregistered creature) caches as unusable rather than retrying every
  frame; the archive group this entity's masks decode from is empty in that case.
- The silhouette threshold (alpha above which a pixel counts as solid) matches `item_hitmask`'s, so item and
  entity hit-testing agree on what "solid" means.

## item hit-testing (`item_hitmask`)

The item analog of `entity_hitmask`, for icons within `item_atlases.pak`. One instance covers one atlas
sprite (the pack icons by default, or the equip-doll frames for the character sheet); masks are built lazily
per frame and memoized, so a group is scanned once for the life of the client. A group that cannot be read
caches as unusable (every `hit_test` then misses) rather than retrying.

- The bounding box of a frame's SOLID pixels (draw-origin-relative, pivot already folded in) lets a
  stack-count badge hug the actual art corner instead of the frame box, which may pad far past the
  silhouette.
- `hit_test` compares the cursor RELATIVE to the icon's draw origin against the mask within `margin` pixels
  (Chebyshev), mirroring `entity_hitmask::hit_test`.
