## Creatures keep acting after you walk away, arriving players get a moment of safety, and the world saves creatures in small steps

**Fixed**
- A creature you disturbed no longer freezes in place the moment you walk out of its range; it finishes what it was doing and settles about a minute later.
- When game content such as an item, spell, creature or shop price is adjusted while the server is running, the game and what you are shown now change together instead of disagreeing until the next restart.

**Added**
- Summoned creatures now follow you when you travel to another map.
- When you enter the world or arrive on a new map, nothing can attack or harm you for ten seconds or until you first act, so you are no longer killed while the map is still loading.

**Changed**
- Creatures are already moving when they come into view, because they wake from farther away.
- The world server does far less work each moment when few players are near creatures, and saves creature state in small steps instead of one large burst.
- Game art and maps load about a tenth faster.
- The server saves each map's weather in one small step, and only for maps where the weather actually changed.

Summary: Creatures behave more naturally around players, arriving players are safe while their map loads, and the server spends much less effort on creatures nobody is near. (2026-10-01)
