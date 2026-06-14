## A map-combining tool was trialed then shelved, the compact map format was settled and built, the world's ground now draws on screen around the player - with the first original map converted, its tiles prepared, and the character shown standing on them - and the character now moves smoothly across that ground with the view following

**Added**
- A first working version of the map-combining tool: it lists every zone from
  the original game, lets whole zones be dropped onto an open work surface and
  dragged around with the mouse, and keeps the assembled world's final size
  undecided until the moment it is saved.
- The tool shows real terrain artwork at every zoom level - true tile graphics
  up close for matching ground seams, and a fast generated miniature when
  zoomed out to see the whole world at once.
- The original game's warp network is fully visible: every warp doorway on
  every placed zone gets a marker, color-coded by whether its destination is
  on the work surface, and pointing at a marker names exactly where it leads
  and what arrives there. Connections between placed zones are drawn as
  lines, arrival spots get their own markers, and zones never reachable on
  foot are badged as islands - so deciding what joins the big land and what
  stays separate is visual.
- Tints for blocked, warp and farmable ground, a readout of exactly what the
  cursor is touching, and saving/restoring a whole arrangement to continue
  the layout work another day.
- A well-established interface toolkit was brought in to power the tool's
  panels and controls.
- The tool now learns the original artists' complete tile-pattern language by
  itself on startup, and discovered along the way that the original ground
  artwork is built from three-by-two tile building blocks - only about twelve
  thousand distinct blocks make up the entire world.
- Dragged zones now snap to that building-block grid, and when two zones are
  left resting against each other the tool automatically weaves a connecting
  strip of terrain between them using only tile arrangements the original
  artists themselves used - highlighted in yellow, with any spot it could not
  weave left showing the original ground and reported plainly.
- First successful weave: the town of Aresden joined seamlessly onto the
  south edge of the central wilderness, with natural-looking grass and rock
  where two separate maps used to end.
- A paint-bucket fill now covers all empty space between placed zones with
  natural-looking terrain of a chosen kind, picked straight off any tile.
- A hand brush for touch-up work: enter paint mode and drag to lay
  natural-looking ground of any picked kind piece by piece, with the other
  mouse button erasing. Hand-painted ground sits above all generated content,
  is saved with the arrangement, and the automatic weaving honors it.
- Warp doorways can now be removed by pointing at one and pressing a key;
  the original game data is never altered, and removals are saved with the
  arrangement and restorable in one click.
- The depth of the auto-woven border strip between zones is now adjustable
  with a slider.
- All decorative objects (trees, props) are stripped from the combined world
  by design: the new world is rebuilt from ground tiles only, with any future
  object work to be decided separately.
- The editing tools now work like a familiar image editor: exactly one tool
  is active at a time, chosen from a toolbar or by hotkey - select, eyedropper,
  brush, fill and rectangle fill.
- The brush gained an adjustable size and shape (square or round) and shows a
  live outline of exactly which ground it would affect before you click.
- Filling now works like a paint bucket: pick a ground kind, click any empty
  spot, and the contiguous empty area floods with natural terrain.
- A new rectangle tool generates fitting terrain for any dragged region,
  using the surrounding ground to decide what belongs there.
- The world's final size can now be pinned by hand instead of following the
  placed zones automatically - shown as a visible boundary rectangle - while
  the working surface itself stays unlimited.
- A repeatable picture gallery now exercises the terrain generator against a
  fixed set of merging and filling scenarios, producing screenshots and
  quality numbers so every improvement to the generator can be measured
  against the previous state.
- The generator learned a larger unit of pattern knowledge - two-by-two
  arrangements of ground blocks - preferring layouts the original artists
  actually used, and every generated area now reports how many of its
  arrangements were never seen in the originals.
- Open terrain fills now vary their ground instead of repeating one piece
  endlessly.
- Filling empty space against a map now produces a real shoreline instead of
  a hard line: the deep interior stays the chosen ground, a coastal band of
  genuine transition pieces forms where it meets land, and the map's own edge
  is eaten in at a wandering, uneven depth so the coast is never a straight
  cut. Mismatched ground at the join dropped by about ninety-nine percent.
- All terrain generation now runs in the background: the editor stays fully
  responsive - panning, zooming and switching tools never freeze while seams
  or fills are being worked out, and a change made mid-calculation cancels the
  stale work and restarts automatically. A "solving in background" note shows
  when work is in progress.
- The editor was reorganized to feel like a familiar image editor: a top menu
  bar, a dedicated tool column down the left, a context strip showing the
  active tool's options, and a tabbed panel on the right grouping the map list,
  the layout/generation controls and the help. Text is larger and the spacing
  is roomier, so it is far easier to read and use.
- The settled compact map format is now real. The asset tool can convert an
  original game map into the new small self-describing form, and the game can
  read these compiled maps back to know each tile's ground and whether a spot
  is walkable, water or farmable. Decorative objects and warp points are split
  out into the separate server-owned companion files as planned.
- The first map - the central wilderness, 170 by 170 tiles - was converted and
  shrank from about 283 KB to 17 KB, roughly 94 percent smaller, and is loaded
  back to confirm it matches the original tile for tile.
- A repeatable check converts that map and verifies the result reproduces the
  original exactly, so the converter can be trusted as further maps are added
  one at a time.
- Every map now has an entry in the world's developer database with an on/off
  switch and its starting spot(s); the world server loads and will admit players
  only to maps that are switched on. The first converted map is switched on with
  its original entrance, and the server confirms at startup that the entrance is
  a real, walkable spot before anyone could arrive there.
- Characters now remember where they are in the world - which map and the exact
  spot - kept in their own small table rather than crowding the main character
  record. A brand-new character is parked at the starting map's entrance until it
  first sets foot in the world.
- The world server now runs continuously and listens on a private channel just for
  the login server. When the login server asks it to admit a character, the world
  server looks up where that character is, confirms the spot is a real walkable
  place on the map, and holds a slot for them with a one-time pass - which is
  automatically released if the player never shows up.
- A player can now ask to enter the world with a chosen character. The login server
  confirms the account actually owns that character, has the world server check and
  hold a place, and then hands the player a one-time pass plus the world's address -
  or, if anything is wrong, a clear reason it could not enter.
- The world server now accepts the player's own connection, checks the one-time pass,
  places the character at its confirmed spot on the map, and sends back everything
  needed to show it - so the full hand-off from logging in to standing in the world
  works end to end (proven by an automated test that creates an account and a
  character and walks the whole path through to being placed in the world).
- The game client's Start button now actually enters the world. It asks to enter, and
  on success disconnects from the login server, connects to the world server, claims its
  one-time pass, and shows the player's own character standing at its spawn point on a
  simple in-world screen - with a clear, plain message for every reason entry might be
  refused. (This proves the whole journey from the menu to standing in the world, confirmed
  by an automated run that ends with a screenshot of the character in the world.)
- Prepared the actual ground-tile artwork the map view draws. Every catalogued tile for the
  first map was packed into a single compact art file - each tile a solid 32-by-32 square,
  exactly as the original drew them - holding only the tiles the catalog lists and nothing
  else. The file ends up smaller than the raw pixels it contains, and an automated check
  confirms every tile comes back out identical to its source.
- The world now draws its ground. On entering, the client loads the map and assembles a
  single block of tile art on the graphics card holding only that map's tiles, then paints
  the ground in a circle around the player every frame - the player sits at the center with
  the world stepping outward, reaching far enough past the screen edges that the drawn area's
  boundary is never visible (leaving room for larger structures and smooth scrolling later).
  The same enter-the-world run now ends with the character standing on the town ground of the
  first map instead of a blank fill.
- The world now has a minimap in the top-right corner, with three zoom modes cycled by the mouse
  wheel: a close view, a wider view, and the whole map. Zoomed in, the player stays centered and the
  world slides under the marker (drawn sharply from the live map tiles); zoomed out, the whole map is
  shown at once and the marker moves to the player's real position. Entering a map never stalls for
  it - the whole-map picture is drawn gradually in the background over a couple of seconds while the
  close view is usable immediately.
- Characters now move smoothly between tiles instead of jumping square to square, gliding to each
  destination at the original game's pace while the walk animation plays and the view scrolls to keep
  the character centered. Clicking the ground sends the character walking there: it works out a route
  on its own, threading around obstacles and water and stopping at the closest spot it can reach if the
  target is walled off; holding the button keeps it heading toward the cursor. The right button works
  the authentic way: while walking, holding it stops the character at the next tile rather than turning
  it; only once stopped does the right button turn the character to face where you point. (A debug
  overlay can show the planned route.)
- Characters can now run, with the original's controls: hold Shift to run, or press Ctrl+R to toggle
  running on and off without holding anything. Either way the change takes effect at the next whole
  tile - the character never speeds up or slows down partway across a square.
- Where your character is now sticks. The world server saves each character's map and exact position
  when they log out (and every few minutes as a safety net, and on a clean shutdown), so logging back
  in puts you right where you left off instead of back at the starting point.
- Developer convenience: the local login and world servers now stay running on their own and restart
  themselves if either stops, so the game can be played without launching the servers by hand.
- Movement is now governed by the server. The character still moves the instant you click (no waiting
  on the network), but every step is reported to the server, which independently checks it is a legal,
  unblocked move at an honest speed and confirms it - or, if something is wrong, sends the character's
  true position back and the client snaps to it. This is the anti-cheat foundation: the server, not the
  player's computer, has the final say on where a character actually is.
- Players can now see each other. The server streams in the other characters near you and keeps the
  list up to date as people walk in and out of range, and each nearby character glides between tiles
  just as smoothly as your own. Crucially, the server only ever tells you about characters genuinely
  near you - a client cannot ask to peek at a distant part of the world - and two characters can no
  longer stand on the same tile: if two try to step onto one square, the first wins and the other is
  turned back.
- The groundwork for living creatures is in place. Computer-controlled characters can roam near where
  they were placed, find their own way around obstacles, notice and chase a nearby player along a route
  they work out, and leash back home when left behind - all run by the server and streamed in and out of
  view like other players. They are currently turned off while single-player movement is refined, and
  will switch back on (with proper creature types, artwork, and combat) later.

**Changed**
- The game's databases now build themselves from versioned database scripts kept
  as plain files and applied in order, instead of from definitions baked into the
  program. Schema changes are now edited as scripts, which is also how a published
  build will seed its databases.
- Map files now identify each ground square by a single stable tile number from a new
  tile catalog - the one source of truth for what every tile is - instead of two raw
  values tied to the original game's fixed loading order. The catalog is grown one map
  at a time, so the tile artwork can be reworked freely later without touching or
  breaking any map, and each map's tiles can be handed to the graphics card in a single
  batch. Pieces that are not true ground tiles (chopped-up building art) are set aside
  for the upcoming object work. The first map was re-converted this way and shrank by a
  further fifth (to about a twentieth of the original file size).

**Docs**
- Studied how the original game stores its world maps, tile by tile across all
  79 of them, and found that a tenth of every map file is leftover garbage the
  game never reads, while the rest can be packed about twenty-five times
  smaller.
- Settled a new storage design for maps: far smaller files that load in a
  fraction of the time, identify themselves by an internal name (so file names
  no longer matter), carry a tamper-detection fingerprint, and record exactly
  which original data every tile came from.
- Mapped out how every zone in the original world connects to every other, and
  confirmed the old world is a patchwork of separate rooms joined by warp
  points rather than one continuous landscape.
- Recorded an experiment to try, explicitly not a final decision: combining
  the outdoor zones into one large connected land assembled by hand, while
  dungeons, building interiors and event arenas stay separate self-contained
  areas.
- Examined every neighbouring pair of ground tiles across all 79 maps -
  including which ground players can walk on - and proved the original
  artwork follows a tight, repeating pattern language, so the border strips
  between combined zones can be generated convincingly from the discovered
  patterns instead of being drawn tile by tile by hand.
- The map-combining tool and the one-connected-world experiment were set
  aside for a later update. Everything about them - how the tool works, what
  was proven, and the list of remaining improvements - was written up in full
  so the work can be picked up cleanly when it resumes.
- The compact new map storage format was settled as the way forward and
  simplified to hold only the ground tiles and what each tile is (walkable,
  farmable, water). Decorative objects and warp points are split out of the
  map into separate companion files that the server owns, so that changing
  them later is a server-side change rather than a client update.
- Planned how a player will enter the world: the login and world servers hand
  a chosen character off to one another and the world server checks the spawn
  spot against the map before the player is let in. Recorded which database
  holds what (lasting player and developer data versus the live, regenerable
  game state), that every map is registered in the world's developer database
  with an on/off switch and its own spawn points, that a player's position is
  stored in its own small table, and that all database changes are kept as
  versioned database scripts.

Summary: the map-combining tool and seamless-world idea were shelved with a full
write-up; the settled compact map format was built and proven (the first map
converts, loads back tile-for-tile, and shrinks ~94 percent); and the full
enter-game path was then built end to end - a player logs in, picks a character,
and the login and world servers hand that character off so it spawns at a
validated spot, with the client landing on a simple in-world screen showing the
character standing at its spawn; the first map's tiles were prepared
and the world's ground now renders in a circle around the player, who is shown
standing on the town floor of the first map; and movement became interactive -
clicking the ground walks the character there along a route it finds for itself
(threading around obstacles and water), sliding smoothly tile to tile at the
authentic pace with the view following; and that movement is now server-governed -
the character moves instantly on click but every step is validated by the server,
which has the final say on position (the anti-cheat foundation); players now
see each other - the server streams in nearby characters (and only nearby ones),
each gliding smoothly, with two characters never able to share a tile; and the
groundwork for server-run creatures that roam, chase and leash landed (built and
verified, but currently turned off while single-player movement feel is refined -
including authentic right-click, which stops a walking character rather than turning
it mid-step, and running on the original's hold-Shift / Ctrl+R controls); and
characters now keep their world position across logout (saved on disconnect,
periodically, and on shutdown). (2026-06-14)
