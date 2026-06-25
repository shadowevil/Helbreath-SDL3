## A full-screen Settings page is added to the main menu, the HP and mana bars can show their values, the FPS read-out and developer view toggles fold into Settings drop-downs and a new Debug tab, and the Settings window's chrome is tidied up at every interface scale

**Fixed**
- The Settings window's header no longer shows a gap between its centre title plate and the side trim at reduced interface scales; the title plate's border now sits flush all the way round with no stray light edge.
- Drop-down menus in the Settings window now reliably register a click on the open list, instead of the click occasionally falling through to whatever control sits behind the menu.

**Added**
- A full-screen Settings page, reached from a new "Settings" button on the main menu (between New Account and Exit), holding every setting the in-game Settings window carries - Graphics, Game, System read-outs, and a dev-only Debug group - over the castle-wall backdrop with torch glows. A left category list picks which group fills the wide panel, and changes apply and save the same as in-game. The action-bar-size and UI-scale rows each get a "Preview" button that opens a full-screen view of the action bar and a sample window at their chosen sizes, with a track bar for each, so the scale can be gauged at its true on-screen size before committing.
- The health and mana bars can now show their current value as text, switched on by a new "Show values" toggle on the Settings window's Game tab. A drop-down beside it chooses how the value reads: the number on its own, current over maximum, or a percentage. The numbers glow softly over the bar and stay pinned at its right end, holding position while the bar itself fills and drains.
- The Settings window's developer Debug tab now collects every diagnostic and view control in one place - the performance overlay, the tile grid, the path overlay, the tile tints, the whole-map overview, the free camera, the run latch, the shadow style, the camera zoom, and the minimap zoom. Their keyboard shortcuts still work alongside it.

**Changed**
- The on-screen FPS read-out is now chosen from one drop-down offering every combination of the live framerate, the running average, and the 1% low, in place of a master switch plus separate checkboxes.
- The health, mana, stamina, and hunger bars all shift one pixel to the left to seat cleanly in their frame grooves.
- The Settings window is a little taller so the Debug tab's controls all fit.

**Removed**
- The pop-out "Hotkeys" list that slid down under the minimap on hover - its toggles now live on the Settings Debug tab.
- An unused legacy title-plate graphic was dropped from the interface art kit (the current high-resolution plate replaces it).

Summary: a new full-screen Settings page (main-menu button) presents every existing setting over the front-end backdrop with a left-sidebar category list; HP/MP bars gained optional additively-blended value text (toggle plus a numeric / current-max / percentage format); the FPS read-out collapsed into one eight-option drop-down; the vital bars nudged a pixel left; the in-game hotkey drawer's nine toggles moved into a consolidated Settings Debug tab; and the dialog chrome was fixed at fractional interface scales (header gap, title-plate border, drop-down click handling) with the superseded 3-slice label art removed from the kit. (2026-06-24)
