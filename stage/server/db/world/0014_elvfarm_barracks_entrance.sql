-- release: 0.0.1-alpha
-- world.db schema v14: restore the missing Elvine barracks entrance.
-- The original 1999 data is asymmetric: arefarm.txt has a farm->barracks teleport (arefarm 53-55,132-133 ->
-- arebrk11 28,43) but elvfarm.txt has NO barracks teleport at all - so on the Elvine side the barracks door
-- in the map art leads nowhere. arebrk11 and elvbrk11 are identical layouts (same exits at 26-27,41-42 and
-- the same inner doors), so we mirror the Aresden entrance: the elvfarm doorway tiles (around the building
-- archway at ~96,148) warp into elvbrk11 at 28,43, the same arrival tile the Aresden side uses.
-- (The barracks->town exit is a separate concern, handled later.)
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 95, 147, 'elvbrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 96, 147, 'elvbrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 97, 147, 'elvbrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 95, 148, 'elvbrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 96, 148, 'elvbrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 97, 148, 'elvbrk11', 28, 43);
