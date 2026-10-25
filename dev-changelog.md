## Grass layering fixes

### Client

**Fixed**

- HB-0747: grass blades a body presses no longer draw over that body, on Standard and High.
  - The cause: a body is stamped at its anchor row, but its press reaches up to 12 px toward the viewer, so pressed blades passed the depth test.
  - Prepare now flags a blade as pressed, in bit 7 of red, when trails, fading presses and dropped items press it past the first visible pixel (about 0.069 strength). The x offset narrows to 7 bits (bias 64).
  - Bodies and corpses stamp blue 64 (`grass_body_mark`) in the depth stamp.
  - `grass_blades.hlsl` hides a pressed blade wherever body art lies within the press reach (`press_front_px`, uniform `place.w`) in front of its root.
  - Untouched grass in front still overlaps the feet, by user decision.
- HB-0747: spells, projectiles, impacts, auras, cast rings, arrows and puffs draw above the grass instead of under it. This also removes the white blotches the spells' glow left between blades on High.
- HB-0747: the Dark Knights set's smoke trail (`set_shadow_trail`), its standing shimmer and the dash afterimage (`m_ghost_trail`) draw above the grass.
- HB-0747, user rule "all effects draw on top of the blades": rain streaks and splashes, the teleport and destination-aim ground smoke with its mote blooms, smoke over a large object's art, pets (orb rings, angel, tier glow), tree fireflies and walk-click tap rings without depth-aware light also draw above the grass. Shadows and light pools already shade the blades through the light buffer. An independent audit checked the inventory.

**Changed**

- With grass on, effect art and body trails skip the sprite pass. `draw_effects_after_grass` draws them in the same sorted order, each cut by the depth stamp at its sort row with the walk-behind shader.
  - A status aura or body trail is cut at its owner's live row, so the owner's body still covers it.
  - On High they draw into the late layer, so the light multiply and over-expose still apply.
  - With grass off, the old path runs unchanged.
  - Ground-layer effects (splashes, tap rings, teleport smoke) use a cut that hides them under any stamped art. The teleport smoke shader tests the depth stamp through a new `ground_stamp { occluder, depth }` choice on `ground_depth`.
  - Tree fireflies: the far half of the orbit is cut behind every column the tree stamps, the near half in front of its nearest column.
  - Fills inside a depth cut draw through one shared 1x1 white texture, created once per renderer; a failed texture latches, logs once and falls back to the plain fill. Outside the cut, including every frame with grass off, fills are unchanged.
  - Known approximations, noted in the code: the cut compares stamp rows rather than the tile sort; inside the see-through bubble nearer art only fades an effect; ground-layer effects draw over dropped items, which leave no depth coverage.
- `renderer::begin_depth_cut` binds the walk-behind shader to the depth stamp through a shared `begin_stamp_test`. One `end_stamp_test` replaces `end_walk_behind`.
- Grass sway and gust are clamped at load and baked lean to +/-8 px, with compile-time checks that every blade offset fits its 7-bit encoding.

Summary: Pressed grass stays under the body pressing it, and every effect (spells, auras, armor trails, rain, teleport smoke, pets, fireflies, tap rings) draws above the grass on both qualities. (2026-10-24)
