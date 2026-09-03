-- release: 0.0.1-alpha
-- world.db schema v17: the barracks should let you back out to the FARM, not dump you in town.
-- arebrk11 / elvbrk11 each have a 3-tile main exit (26-27,41-42) that the original 1999 data points at the
-- town (aresden / elvine). Repoint both to the farm, just outside the barracks entrance door, so the barracks
-- reads as a farm-local annex (you came from the farm; you leave back to it). The destination sits a couple
-- tiles clear of the farm entrance teleport tiles (arefarm 53-55,132-133 / elvfarm 95-97,147-148) so stepping
-- out does not immediately warp back in. The inner room-to-room doors are untouched.
UPDATE map_teleports SET dest_map = 'arefarm', dest_x = 54, dest_y = 134 WHERE source_map = 'arebrk11' AND dest_map = 'aresden';
UPDATE map_teleports SET dest_map = 'elvfarm', dest_x = 97, dest_y = 149 WHERE source_map = 'elvbrk11' AND dest_map = 'elvine';
