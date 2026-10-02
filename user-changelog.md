## Creatures keep acting after you walk away, arriving players get a moment of safety, and the world saves creatures in small steps

**Fixed**
- A creature you disturbed no longer freezes in place the moment you walk out of its range; it finishes what it was doing and settles about a minute later.
- When game content such as an item, spell, creature or shop price is adjusted while the server is running, the game and what you are shown now change together instead of disagreeing until the next restart.
- Creatures no longer make the same sequence of random choices after every server restart.

**Added**
- Summoned creatures now follow you when you travel to another map.
- When you enter the world or arrive on a new map, nothing can attack or harm you for ten seconds or until you first act, so you are no longer killed while the map is still loading.
- A creature can be set to chase its target anywhere on its map with no limit (not used by any creature yet).

**Changed**
- Creatures are already moving when they come into view, because they wake from farther away.
- The world server does far less work each moment when few players are near creatures, and saves creature state in small steps instead of one large burst.
- Game art and maps load about a tenth faster.
- The server saves each map's weather in one small step, and only for maps where the weather actually changed.
- Hostile creatures notice you from at least 4 tiles away, and turn toward you even while they are walking somewhere else.
- A creature chases only so far from where it first noticed you, then gives up and heads back to its own area, ignoring everyone until it gets there.
- A creature heading back shrugs off attacks from far away, showing "Evade" above it; attack it from close to its home and it turns and fights.
- The server finds nearby targets and plans creature routes with far less work, so crowded maps cost less.
- A creature attacked from far away now comes after its attacker instead of standing there taking hits.
- A creature picks the closest target it is actually allowed to attack, rather than giving up when the closest one is off limits.
- A guard whose post is taken waits beside it and steps back onto it once it is free.
- The minimap scrolls smoothly as you walk instead of jumping a tile at a time.
- The "Evade", "Immune" and "Resisted" words over a target are drawn in the smaller text.
- A creature that cannot reach its target because of walls or water gives up after a short while, heads home, and leaves that target alone for a bit; one held back only by other creatures keeps coming.
- After a server restart, creatures reappear at fresh spots within their own area instead of exactly where they stood.

Summary: Creatures behave more naturally around players, arriving players are safe while their map loads, and the server spends much less effort on creatures nobody is near. (2026-10-01)
