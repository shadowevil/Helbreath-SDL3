## Footsteps can be heard properly again, and moving between maps is far quicker

**Fixed**
- You can now hear other players' footsteps. Previously a single running character used up the whole allowance for that sound, so everyone else around you ran silently.
- Your own footsteps no longer skip. Running dropped roughly every third footfall, because the sound was cut off before it could overlap the next step.

**Changed**
- Loading into a map is much faster - around twelve times quicker in a development build. The game used to prepare every piece of ground artwork in existence each time you entered a map; now it prepares only the artwork that map actually uses.

Summary: Footsteps play properly for you and the players around you, and entering or changing maps no longer stalls while artwork the map never shows is prepared. (2026-09-03)
