## The game scales up to larger windows and fullscreen with crisp text and adds a zoom-out view, teleporting settles onto the tile and fades across the map change, and maps without a minimap hide the empty corner

**Fixed**
- After teleporting, the scenery on the destination map (trees, buildings, and any other characters in view) now appears right away. Previously the new area looked bare until you walked away from where you arrived and then came back into range.
- Maps that have no minimap no longer show an empty bordered box in the corner. The minimap is hidden entirely on those maps, and that corner behaves like any other part of the view.

**Added**
- The game window can now be larger than before and the picture scales up to fill it, so the world is no longer locked to a small fixed size. It opens at double the original size by default.
- A fullscreen mode you can switch on or off at any time with Alt+Enter.
- A settings file, created automatically on first run, that holds your graphics choices: resolution, windowed or fullscreen, vsync, an optional frame-rate cap, how the picture is scaled, and whether to keep the original shape or stretch to fill a widescreen.
- A choice between keeping the original picture shape (with side bars on a widescreen monitor) and stretching the picture to fill the whole screen, for players who prefer that.
- A wider default view plus a zoom-out control: the game now opens slightly zoomed out (showing a bit more of the world around you), and pressing Z steps the camera out further a notch at a time (up to four times as much visible at once), with the picture staying sharp and your character kept centered. Pressing past the farthest step wraps back to the close-up view; your choice is remembered between sessions.
- A brief fade to black when teleporting: the screen darkens, the new area loads while the screen is fully black, then fades back in. The whole transition takes about half a second.

**Changed**
- On-screen text stays crisp and sharp at any window size, instead of becoming blurred or blocky when the picture is enlarged.
- The world art scales up smoothly so it stays sharp even when the window size is not an exact multiple of the original.
- Teleporting now waits until your character has finished walking fully onto the teleport tile before it happens, instead of switching the instant you touch the tile.
- While a teleport is underway you are held in place until it completes (or is refused), so you cannot keep walking off the tile mid-transition.
- Any planned walking is cancelled the moment a teleport begins, so your character comes to rest instead of trying to keep moving during the change.

Summary: The client now renders its fixed game view scaled up to fill a larger window or fullscreen (double size by default, Alt+Enter for fullscreen), keeping on-screen text crisp and the artwork sharp at any size, with graphics options saved to an editable settings file and a keep-shape-or-stretch choice for widescreen. The view opens slightly zoomed out by default, and pressing Z steps the camera zoom out further a notch at a time (up to four times the visible area) while staying sharp and keeping the character centered (the choice is remembered). Teleporting reads as a deliberate, smooth half-second fade - the character settles onto the tile, the screen fades to black, the map swaps behind the black, and it fades back in with movement locked throughout - and the destination map's scenery is present the moment you arrive; maps without a minimap no longer show an empty box. (2026-06-15)
