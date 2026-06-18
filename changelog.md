## Scenery and characters cast switchable shadows, the map editor opens game folders again, and monsters spawn into the world, roam it, show names and floating damage numbers, can be fought in melee, and read as friend or foe with colour-coded names, a matching cursor, and slow health regeneration

**Fixed**
- Holding the mouse to walk re-routes toward the cursor twice as often, so your character follows more responsively, and click-to-move now routes around other characters and monsters instead of bouncing off them.
- Monsters face the direction they actually move (each creature reads its own true frame counts from its artwork), walk with an unbroken stride that still pauses on each tile, spread out around their own spawn point instead of clumping, and every monster type now appears even when its area falls on impassable ground.
- Harmless animals (rabbits, cats) no longer chase the player; they only wander.
- The wizard-tower mage and any keeper whose exact spot is blocked now appear at the nearest open tile.
- The map editor opens game folders again now that tile artwork ships as several files, showing every tile correctly on the map and in the picker.
- Melee no longer stutters mid-swing; every paced swing now lands (a server grace fixed the once-or-twice race), monsters only strike once you have fully arrived on a tile, and damage numbers appear exactly when a swing connects.
- The critical now reaches two tiles and the dash works as a true two-tile lunge that arrives as the strike lands and holds a beat for impact, with a collapsing additive afterimage trailing it.
- Combat stance no longer drops to peace when you turn or stop, and you walk in the combat posture while in it.
- The practice dummy is now unarmored so basic (1-5), dash (~6-10), and critical (~11-15) damage all read correctly.
- Monsters respawn after death (dummy ~1s, others 2-5s), swing at their natural attack speed with a slightly varied 1-2s delay, and slain bodies can no longer be targeted or struck.
- Town guards wear guard armor (not clerk clothes), judge friend from foe instead of being switched off, and impossible-stat characters are turned away at entry.
- Text no longer wobbles: every letter on a line shares one exact pixel baseline, reading clean and a touch crisper.
- On death you return to your map's proper spawn point (travelers to the starting map); debug overlays (grid, path tint, tile hints) are off by default but still toggleable.
- Small damage numbers (under 12) use a smaller, plainer font so light hits no longer shout.

**Added**
- Standing scenery and every character cast a 1999-style ground shadow, always joined at the caster's feet, in three switchable styles (hard/soft/in-between) plus off, cycled live with O and remembered between sessions; shadows darken the ground rather than painting a flat shape.
- The whole world is populated from the original 1999 per-map spawn data - thousands of creatures in their original areas and population sizes - with "random" dungeon and hunting areas drawing a weighted, level-appropriate mix; a full creature roster (health, damage, defence, sight, rewards, pacing) was translated from the original data and the population persists across restarts.
- Monsters live in the world: they roam their home area, chase intelligently around obstacles, rest between deliberate tile-to-tile hops, move at their own original pace, and close only to their own attack reach (melee press in, ranged hang back).
- Town keepers stand at their original posts (shopkeepers, clerks, wizard-tower mage and others), reappearing if missing; Elvine is patrolled by armored guards.
- Colored HP/MP/SP/hunger bars stack in the bottom-left, each with current/max values and a drop-shadow look, sized from your stats.
- Point at a monster to see its name beneath it; damage pops above the target as a golden-yellow number that springs up, drifts, and fades (switchable number font); targeting reads a creature's actual silhouette so you can pick one out of a crowd.
- Full melee combat: click an adjacent monster to swing (server resolves the hit) or click farther to walk up and strike; aggressive monsters strike back on their own rhythm and drain your health, and a death returns you to your starting point at full health.
- Dash (Shift) and critical (Alt) attacks, a Tab-toggled peace/combat stance (peace deals no damage, switchable mid-step), hold-to-swing (one click = one swing), and a right-click stationary attack; a practice dummy stands by the starting spawn.
- A landed blow staggers its target: monster or player plays the being-hit flinch and is locked from moving or swinging until it recovers.
- Every entity belongs to a side, with a two-line nameplate (white/red name over a Traveler/Neutral/Enemy/Civilian/Combatant side line) coloured 1:1 with the 1999 game and a matching cursor (sword over a true enemy, friendly over shopkeepers, hourglass while loading).
- Health slowly recovers on its own when hurt; groundwork (inert) was laid for ground-item pickup and no-fighting safe zones.
- A behind-the-scenes creature preview tool (animations, eight facings, shadow, tile-to-tile walk) and a debug overlay marking each spawn's home tile and roam area.

**Changed**
- Vital bars refined: labels removed, each shows just its value over a soft glow, and they glide smoothly instead of snapping; the health bar tracks combat in real time.
- Clicking your own character plays the pick-up motion (either button) instead of walking you off.
- You can no longer hit something you are at peace with without holding Ctrl (force-attack); a peace-stance dash uses the gentle motion and deals no damage; neutral creatures fight back (just the one struck) while the dummy stays a punching bag.
- Vitals (health/mana/stamina) carry over between sessions; on death you return to your side's home town with a safe fallback.
- The character system was rebuilt so the player is one of many character kinds, each with its own appearance, animations, and behaviour while sharing the same smooth tile movement.
- Only standing objects cast shadows (flat ground details, wall/roof/floor blocks, and bridges stay shadowless), shadows always meet the caster's foot, and the settings file remembers shadow style and damage-number font.
- The "leave the world" hint moved to the top-center to clear the bottom-left for the vital bars; slain bodies linger then gently fade; the preview/test views hide the mouse pointer during snapshots.
- Fixed a restart regression where creatures came back as "Traveler" with no side (so monsters stopped attacking); guards now show their city's allegiance and defend their post.
- Every neutral creature and NPC (including shopkeepers) reads as a brighter, more readable blue instead of friendly green.

Summary: Objects and characters now cast switchable 1999-style ground shadows (hard/soft/off, toggled with O and saved); the map editor loads tile artwork now that it ships as several files; the character system was rebuilt so the player is one of many character kinds; and monsters came to life - spawned from a roster translated from the original game data across the whole world, roaming and chasing with deliberate tile-by-tile movement and persisting across restarts. A full combat slice landed: point at a monster for its name, damage pops above targets in the original golden-yellow before fading, and melee works end to end (click to swing, server resolves the hit, slain monsters play their death and vanish, aggressive monsters strike back and drain your health, death returns you home at full health). Combat was tuned to the original and given feel - dash (Shift), critical (Alt), Tab peace/combat stance, hold-to-swing, right-click stationary attack, server-authoritative swing speed the animation matches exactly, hit-timing fixes, stagger-on-hit, respawns, and a collapsing dash afterimage. Finally the slice was rounded out: every entity has a side driving a colour-coded nameplate and matching cursor, slain creatures cannot be targeted, health slowly regenerates, town guards judge friend from foe, impossible-stat characters are rejected at entry, and inert scaffolding for ground-item pickup and safe zones is in place. (2026-06-17)
