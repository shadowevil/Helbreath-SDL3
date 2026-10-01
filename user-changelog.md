## Creatures keep acting after you walk away, and the world saves them in small steps

**Fixed**
- A creature you disturbed no longer freezes in place the moment you walk out of its range; it finishes what it was doing and settles about a minute later.

**Added**
- Summoned creatures now follow you when you travel to another map.

**Changed**
- Creatures are already moving when they come into view, because they wake from farther away.
- The world server does far less work each moment when few players are near creatures, and saves creature state in small steps instead of one large burst.

Summary: Creatures behave more naturally around players and the server spends much less effort on the ones nobody is near. (2026-09-30)
