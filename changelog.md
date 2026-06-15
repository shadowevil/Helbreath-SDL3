## Map editing gained layers, reusable patterns, and undo/redo, every map now shows all its ground, and the in-game minimap was rebuilt

**Fixed**
- Several maps had patches of ground that were missing - whole rocky and battlefield areas
  showed as empty gaps. Those tiles are now recognised and drawn, so every map displays its
  complete terrain, both in the game world and on the pre-rendered overview images.

**Added**
- In the map editor, any change you make - painting tiles, erasing back to the original,
  blocking or unblocking squares, or stamping a pattern - can now be undone and redone.
  A whole brush or stamp action steps back as a single undo rather than one square at a time.
  Undo and redo are available from the standard keyboard shortcuts and from a new Edit menu.
- The map editor now works in layers over a locked background. The loaded map is held as a
  read-only backdrop, and every change is made on stackable overlay layers you can show, hide,
  reorder, rename, and lock - so you can build up scenery without ever disturbing the original
  ground. You can outline any irregular shape of tiles (not only a rectangle), save it as a
  named, reusable pattern in a shared library, and stamp it down anywhere. Layer work is kept
  alongside the editor and the game's map is left untouched until you choose to flatten the
  visible layers down into the single map the game actually reads. The tile browser now has two
  tabs - one for individual tiles and one for saved patterns.

**Changed**
- The in-game minimap was rebuilt to draw from pre-made, multi-resolution pictures of each map
  instead of assembling an overview live whenever you enter a map - so entering a map no longer
  pauses. It zooms between a close-up, a medium view, and the whole map with the + and - keys (or the
  mouse wheel), keeping your character centered and only sliding toward the edge at the map's border.

Summary: The map editor gained a layer system over a locked background (stackable overlays you can show/hide/reorder/lock, with edits never touching the original until you flatten them down) and reusable irregular patterns saved to a shared library and browsed in a new Patterns tab; it also gained undo and redo (every edit grouped so a brush or stamp counts as one step, on the keyboard and a new Edit menu); and a gap in the map conversion that left whole rocky and battlefield areas blank was closed so every map now draws its full ground; and the in-game minimap was rebuilt to draw from pre-made multi-resolution map pictures, with +/- zoom across a close-up, a medium view, and the whole map, kept centered on the player. (2026-06-15)
