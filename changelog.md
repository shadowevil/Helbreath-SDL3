## The inventory, Character sheet, minimap and a new full-screen big map now share one in-game window system, with item drag-and-drop and the interface rescaled to fit smaller screens, plus guard, unequip and teleport fixes

**Fixed**
- Teleporting between maps no longer flashes the old map's scenery vanishing before the screen fades; the whole transition now reads as one clean fade.
- Aresden town guards now appear as guards instead of the "Tom" townsperson.
- You can take a worn piece off by double-clicking it on the paper-doll figure, not only its equip slot.

**Added**
- Items can be dragged to equip and unequip - drag a piece from the bag onto the Character window, or drag a worn piece off onto the bag - alongside double-clicking.
- A full-screen big map, opened from the minimap, shows the whole map on a parchment scroll with your position marked; drag to pan and the mouse wheel to zoom.

**Changed**
- The inventory, Character, Settings and minimap windows now share one window system: drag any of them by anywhere on the window, right-click an empty part to close, and Escape closes the front-most one.
- The minimap is now a draggable window that snaps to any screen corner, and can be shown or hidden (a "Show minimap" toggle on the Settings Game tab, or Ctrl+M).
- The "Entering the world" message while connecting is now a titled popup panel, which shows the reason if entry fails (Escape still returns to character selection).
- The big map no longer dims the world or blocks play while it is open - you can move around with it up.
- The interface fits the play area better at every resolution: "100%" now renders the windows, action bar and cursor smaller, so the default fits cleanly from 640x480 up (all still adjustable, cursor 70%-200%).

Summary: the inventory, Character, minimap and a new full-screen big map now run on one draggable, layered in-game window system with item drag-and-drop, and the interface was rescaled so the default 100% fits the play area from 640x480 up. Also fixed: the map-teleport flicker, Aresden guards showing as the wrong NPC, and taking gear off the paper-doll. (2026-06-30)
