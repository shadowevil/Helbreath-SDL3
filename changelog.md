## The whole world's maps were converted and switched on with their starting points, a new map editor was built, the world's scenery was moved into the server's database to stream to players, the player and server data were fully separated, and the decision record was audited

**Added**
- All of the game's original maps - the entire set, not just the starting town - were
  converted into the new compact map format, with each conversion automatically checked to
  faithfully reproduce the original ground and its markings. The whole world's maps now exist
  in the new format and together take up a tiny fraction of the space the originals did.
- A one-step tool that converts every original map at once, in a consistent order, growing the
  shared catalogue of ground pieces as it goes, verifying each map, and finally rebuilding the
  runtime ground artwork so it covers every map's tiles (not just the first map's).
- Every map is now switched on and ready for play, each carrying its original starting points -
  read straight from the 1999 game's own map files - so a character can begin on any map exactly
  where the original game placed them. Confirmed by loading a town map and seeing its ground draw.
- A brand-new, polished map editor for viewing and changing the game's maps. You point it at a
  game folder and it lists every map; opening one draws its ground on screen. You can paint with
  any ground piece, keep two pieces ready and swap between them, sample a piece already on the
  map to paint with, erase squares back to how the original map had them, mark or clear which
  squares block movement (a single drag follows whatever the first square you touch needs), and
  copy a rectangle of ground and stamp it down elsewhere. A browser of every available ground piece runs
  along the bottom, an information panel shows the details of whatever square you point at, you
  can zoom and scroll freely, jump from a square on the map straight to its piece in the browser,
  change a square's markings from a right-click menu, and switch on coloured overlays that reveal
  which squares are blocked, water, or farmland. Edited maps can be saved back, and the save was
  verified to reproduce a map exactly.
- The world's scenery - its trees, buildings, and decorations - now lives in the server's world
  database and is sent to each player by the server as they explore, instead of being read from
  separate per-map files. Each object travels as a single compact identifier that the player's
  program draws directly, and the player keeps no scenery-placement data of its own. Confirmed by
  entering the world and seeing the scenery appear with nothing on the player's side describing it.

**Changed**
- The game's files were reorganized so the player's program and the server are completely
  separate, sharing nothing but the program code itself. Each side's run folder is now prepared
  automatically on every build and receives only its own files plus its own copy of the shared
  map layouts - so the player's install no longer carries any server-only data, which it had been
  doing by accident. The working files used only to build the artwork and seed the database were
  moved out of the shipped data into a separate analysis area.

**Removed**
- The earlier experimental tool that tried to stitch separate maps together - which had been set
  aside - was cleared away and replaced by the new editor.

**Docs**
- The project's decision record was checked claim by claim against the actual program and
  corrected wherever it had fallen out of date - stale sizes, counts, and descriptions of how
  things work - and several sections that had been rewritten more than once were folded into a
  single, current description. It now also records that the world's scenery lives in the server's
  database and that the player and server data are kept fully separate.
- Removed a leftover note in the code that still referred to a feature that had been taken out.

Summary: The full set of original maps was converted to the compact format and switched on with
their 1999 starting points; a polished map editor was built to view and edit them; the world's
scenery moved out of per-map files into the server's world database and now streams to each player
as a single identifier while the player keeps no placement data; the game's files were split so the
player and server are fully separate with an automatic per-side deploy, ending an accidental leak of
server data into the player install; and the decision record was audited against the code and
consolidated. (2026-06-14)
