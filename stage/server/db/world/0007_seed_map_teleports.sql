-- release: 0.0.1-alpha
-- world.db schema v7: seed map_teleports from the original per-map server config
-- (original/Files/MAPDATA/<map>.txt "teleport-loc = sx sy DestMap dx dy dir"). dx/dy = -1
-- means "use the destination map's initial spawn point" (resolved at warp time). Generated
-- by projects/tools/scripts/gen_map_teleports_seed.ps1 - do not hand-edit.

-- 2ndmiddle (22 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 135, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 136, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 137, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 138, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 139, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 140, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 141, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 142, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 143, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 144, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 145, 228, 'arefarm', 120, 25);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 121, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 122, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 123, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 124, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 125, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 126, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 127, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 128, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 129, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 130, 21, 'elvfarm', 160, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('2ndmiddle', 131, 21, 'elvfarm', 160, 227);

-- arebrk11 (9 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 26, 41, 'aresden', 253, 159);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 27, 41, 'aresden', 253, 159);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 26, 42, 'aresden', 253, 159);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 104, 36, 'arebrk12', 34, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 105, 36, 'arebrk12', 34, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 105, 37, 'arebrk12', 34, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 67, 70, 'arebrk21', 66, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 68, 70, 'arebrk21', 66, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk11', 68, 71, 'arebrk21', 66, 72);

-- arebrk12 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk12', 32, 33, 'arebrk11', 102, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk12', 33, 33, 'arebrk11', 102, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk12', 32, 34, 'arebrk11', 102, 39);

-- arebrk21 (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk21', 67, 69, 'arebrk11', 65, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk21', 67, 70, 'arebrk11', 65, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk21', 68, 70, 'arebrk11', 65, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk21', 104, 36, 'arebrk22', 40, 31);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk21', 105, 36, 'arebrk22', 40, 31);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk21', 105, 37, 'arebrk22', 40, 31);

-- arebrk22 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk22', 38, 29, 'arebrk21', 102, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk22', 39, 29, 'arebrk21', 102, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arebrk22', 38, 30, 'arebrk21', 102, 39);

-- arefarm (50 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 22, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 23, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 24, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 25, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 26, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 27, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 28, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 29, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 20, 30, 'aresden', 275, 205);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 44, 101, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 44, 102, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 45, 101, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 45, 102, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 73, 87, 'bsmith_1f', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 74, 87, 'bsmith_1f', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 75, 87, 'bsmith_1f', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 75, 86, 'bsmith_1f', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 63, 92, 'bsmith_1f', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 63, 93, 'bsmith_1f', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 64, 93, 'bsmith_1f', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 34, 88, 'wrhus_1f', 59, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 35, 89, 'wrhus_1f', 59, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 36, 90, 'wrhus_1f', 59, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 40, 90, 'wrhus_1f', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 59, 69, 'gshop_1f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 59, 70, 'gshop_1f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 60, 70, 'gshop_1f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 63, 70, 'gshop_1f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 64, 69, 'gshop_1f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 114, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 115, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 116, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 117, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 118, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 119, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 120, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 121, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 122, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 123, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 124, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 125, 23, '2ndmiddle', 140, 225);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 53, 133, 'arebrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 54, 133, 'arebrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 55, 133, 'arebrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 55, 132, 'arebrk11', 28, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 78, 71, 'middled1n', 181, 124);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 79, 69, 'middled1n', 181, 124);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 78, 70, 'middled1n', 181, 124);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 80, 69, 'middled1n', 181, 124);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arefarm', 79, 70, 'middled1n', 181, 124);

-- aresden (91 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 135, 129, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 136, 129, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 137, 129, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 137, 128, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 145, 122, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 144, 123, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 145, 123, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 146, 123, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 146, 122, 'cityhall_1', 55, 44);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 185, 93, 'cath_1', 40, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 186, 93, 'cath_1', 40, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 186, 92, 'cath_1', 40, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 187, 92, 'cath_1', 40, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 167, 195, 'bsmith_1', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 168, 195, 'bsmith_1', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 169, 195, 'bsmith_1', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 169, 194, 'bsmith_1', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 157, 200, 'bsmith_1', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 157, 201, 'bsmith_1', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 158, 201, 'bsmith_1', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 101, 183, 'wrhus_1', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 102, 184, 'wrhus_1', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 103, 185, 'wrhus_1', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 107, 185, 'wrhus_1', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 217, 132, 'arewrhus', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 218, 133, 'arewrhus', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 219, 134, 'arewrhus', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 223, 134, 'arewrhus', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 112, 97, 'gldhall_1', 54, 41);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 113, 96, 'gldhall_1', 54, 41);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 113, 97, 'gldhall_1', 54, 41);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 114, 97, 'gldhall_1', 54, 41);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 55, 118, 'wzdtwr_1', 43, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 56, 118, 'wzdtwr_1', 43, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 57, 117, 'wzdtwr_1', 43, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 126, 166, 'gshop_1', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 126, 167, 'gshop_1', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 127, 167, 'gshop_1', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 130, 167, 'gshop_1', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 131, 166, 'gshop_1', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 27, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 28, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 29, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 30, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 31, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 32, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 33, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 34, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 35, 20, 'middleland', 152, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 258, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 259, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 260, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 261, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 262, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 263, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 264, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 265, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 266, 20, 'middleland', 353, 500);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 26, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 27, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 28, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 29, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 30, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 31, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 32, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 33, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 34, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 35, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 36, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 37, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 38, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 39, 279, 'huntzone2', 68, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 78, 210, 'aresdend1', 96, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 78, 211, 'aresdend1', 96, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 79, 209, 'aresdend1', 96, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 79, 210, 'aresdend1', 96, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 80, 209, 'aresdend1', 96, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 279, 203, 'arefarm', 23, 27);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 279, 204, 'arefarm', 23, 27);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 279, 205, 'arefarm', 23, 27);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 279, 206, 'arefarm', 23, 27);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 279, 207, 'arefarm', 23, 27);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 279, 208, 'arefarm', 23, 27);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 279, 209, 'arefarm', 23, 27);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 279, 210, 'arefarm', 23, 27);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 94, 161, 'cmdhall_1', 51, 50);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 95, 161, 'cmdhall_1', 51, 50);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 95, 160, 'cmdhall_1', 51, 50);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 101, 159, 'cmdhall_1', 40, 52);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 102, 159, 'cmdhall_1', 40, 52);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresden', 103, 159, 'cmdhall_1', 40, 52);

-- aresdend1 (11 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 99, 38, 'aresden', 108, 213);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 100, 38, 'aresden', 108, 213);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 100, 39, 'aresden', 108, 213);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 97, 85, 'huntzone2', 102, 105);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 98, 85, 'huntzone2', 102, 105);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 99, 85, 'huntzone2', 102, 105);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 97, 86, 'huntzone2', 102, 105);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 37, 33, 'dglv2', 464, 460);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 38, 33, 'dglv2', 464, 460);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 39, 33, 'dglv2', 464, 460);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('aresdend1', 37, 34, 'dglv2', 464, 460);

-- areuni (18 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 78, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 79, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 80, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 81, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 82, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 83, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 84, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 85, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 86, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 87, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 88, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 89, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 90, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 91, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 92, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 93, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 94, 20, 'huntzone2', 116, 176);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('areuni', 95, 20, 'huntzone2', 116, 176);

-- arewrhus (4 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arewrhus', 54, 33, 'aresden', 222, 136);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arewrhus', 53, 34, 'aresden', 222, 136);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arewrhus', 54, 34, 'aresden', 222, 136);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('arewrhus', 55, 34, 'aresden', 222, 136);

-- bsmith_1 (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1', 33, 34, 'aresden', 168, 197);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1', 32, 35, 'aresden', 168, 197);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1', 33, 35, 'aresden', 168, 197);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1', 43, 30, 'aresden', 156, 202);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1', 44, 29, 'aresden', 156, 202);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1', 44, 30, 'aresden', 156, 202);

-- bsmith_1f (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1f', 33, 34, 'arefarm', 76, 88);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1f', 32, 35, 'arefarm', 76, 88);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1f', 33, 35, 'arefarm', 76, 88);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1f', 43, 30, 'arefarm', 64, 95);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1f', 44, 29, 'arefarm', 64, 95);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_1f', 44, 30, 'arefarm', 64, 95);

-- bsmith_2 (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2', 33, 34, 'elvine', 241, 109);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2', 32, 35, 'elvine', 241, 109);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2', 33, 35, 'elvine', 241, 109);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2', 43, 30, 'elvine', 229, 114);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2', 44, 29, 'elvine', 229, 114);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2', 44, 30, 'elvine', 229, 114);

-- bsmith_2f (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2f', 33, 34, 'elvfarm', 124, 188);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2f', 32, 35, 'elvfarm', 124, 188);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2f', 33, 35, 'elvfarm', 124, 188);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2f', 43, 30, 'elvfarm', 112, 195);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2f', 44, 29, 'elvfarm', 112, 195);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('bsmith_2f', 44, 30, 'elvfarm', 112, 195);

-- cath_1 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cath_1', 38, 39, 'aresden', 189, 96);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cath_1', 37, 40, 'aresden', 189, 96);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cath_1', 37, 39, 'aresden', 189, 96);

-- cath_2 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cath_2', 38, 39, 'elvine', 135, 80);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cath_2', 37, 40, 'elvine', 135, 80);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cath_2', 37, 39, 'elvine', 135, 80);

-- cityhall_1 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cityhall_1', 60, 43, 'aresden', 149, 127);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cityhall_1', 59, 42, 'aresden', 149, 127);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cityhall_1', 58, 42, 'aresden', 149, 127);

-- cityhall_2 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cityhall_2', 60, 43, 'elvine', 149, 131);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cityhall_2', 59, 42, 'elvine', 149, 131);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cityhall_2', 58, 42, 'elvine', 149, 131);

-- cmdhall_1 (8 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_1', 38, 49, 'aresden', 97, 161);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_1', 39, 49, 'aresden', 98, 161);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_1', 39, 50, 'aresden', 98, 161);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_1', 40, 50, 'aresden', 97, 161);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_1', 49, 48, 'aresden', 98, 161);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_1', 50, 48, 'aresden', 97, 161);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_1', 50, 47, 'aresden', 98, 161);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_1', 51, 47, 'aresden', 97, 161);

-- cmdhall_2 (8 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_2', 38, 49, 'elvine', 216, 89);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_2', 39, 49, 'elvine', 216, 89);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_2', 39, 50, 'elvine', 216, 89);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_2', 40, 50, 'elvine', 216, 89);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_2', 49, 48, 'elvine', 216, 89);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_2', 50, 48, 'elvine', 216, 89);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_2', 50, 47, 'elvine', 216, 89);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('cmdhall_2', 51, 47, 'elvine', 216, 89);

-- default (12 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 127, 78, 'elvfarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 128, 78, 'elvfarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 129, 78, 'elvfarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 127, 79, 'elvfarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 128, 79, 'elvfarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 129, 79, 'elvfarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 80, 75, 'arefarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 81, 75, 'arefarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 82, 75, 'arefarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 80, 76, 'arefarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 81, 76, 'arefarm', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('default', 82, 76, 'arefarm', -1, -1);

-- dglv2 (63 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 465, 458, 'aresdend1', 39, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 466, 458, 'aresdend1', 39, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 466, 459, 'aresdend1', 39, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 31, 37, 'elvined1', 95, 42);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 32, 37, 'elvined1', 95, 42);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 33, 37, 'elvined1', 95, 42);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 31, 38, 'elvined1', 95, 42);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 211, 286, 'dglv2', 209, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 211, 285, 'dglv2', 209, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 212, 285, 'dglv2', 209, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 213, 285, 'dglv2', 209, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 210, 256, 'dglv2', 214, 287);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 211, 256, 'dglv2', 214, 287);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 211, 257, 'dglv2', 214, 287);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 264, 256, 'dglv2', 273, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 265, 256, 'dglv2', 273, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 265, 257, 'dglv2', 273, 227);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 271, 226, 'dglv2', 263, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 271, 225, 'dglv2', 263, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 272, 225, 'dglv2', 263, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 273, 225, 'dglv2', 263, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 157, 85, 'dglv2', 41, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 157, 86, 'dglv2', 41, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 157, 87, 'dglv2', 41, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 157, 88, 'dglv2', 41, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 157, 89, 'dglv2', 41, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 80, 198, 'dglv2', 56, 212);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 80, 197, 'dglv2', 56, 212);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 80, 196, 'dglv2', 56, 212);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 81, 196, 'dglv2', 56, 212);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 81, 195, 'dglv2', 56, 212);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 210, 108, 'dglv2', 40, 175);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 211, 108, 'dglv2', 40, 175);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 211, 109, 'dglv2', 40, 175);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 122, 190, 'dglv2', 83, 179);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 122, 191, 'dglv2', 83, 179);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 122, 192, 'dglv2', 83, 179);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 122, 193, 'dglv2', 83, 179);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 122, 194, 'dglv2', 83, 179);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 37, 173, 'dglv2', 208, 110);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 38, 173, 'dglv2', 208, 110);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 39, 173, 'dglv2', 208, 110);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 37, 174, 'dglv2', 208, 110);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 180, 39, 'dglv2', 212, 469);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 181, 39, 'dglv2', 212, 469);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 181, 38, 'dglv2', 212, 469);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 364, 253, 'dglv2', 437, 339);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 365, 253, 'dglv2', 437, 339);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 366, 253, 'dglv2', 437, 339);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 367, 253, 'dglv2', 437, 339);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 368, 253, 'dglv2', 437, 339);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 369, 253, 'dglv2', 437, 339);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 370, 253, 'dglv2', 437, 339);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 371, 253, 'dglv2', 437, 339);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 438, 342, 'dglv2', 359, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 439, 342, 'dglv2', 359, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 438, 343, 'dglv2', 359, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 234, 399, 'dglv2', 392, 418);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 234, 398, 'dglv2', 392, 418);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 235, 398, 'dglv2', 392, 418);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 228, 256, 'dglv3', 187, 212);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 229, 256, 'dglv3', 187, 212);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv2', 229, 257, 'dglv3', 187, 212);

-- dglv3 (12 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 189, 210, 'dglv2', 226, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 190, 210, 'dglv2', 226, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 190, 211, 'dglv2', 226, 258);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 61, 243, 'dglv4', 63, 241);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 60, 244, 'dglv4', 63, 241);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 61, 244, 'dglv4', 63, 241);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 342, 192, 'dglv4', 337, 232);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 343, 191, 'dglv4', 337, 232);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 343, 192, 'dglv4', 337, 232);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 193, 87, 'dglv4', 206, 97);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 192, 87, 'dglv4', 206, 97);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv3', 193, 88, 'dglv4', 206, 97);

-- dglv4 (9 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 63, 238, 'dglv3', 59, 246);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 64, 238, 'dglv3', 59, 246);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 64, 237, 'dglv3', 59, 246);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 208, 93, 'dglv3', 190, 90);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 207, 94, 'dglv3', 190, 90);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 208, 94, 'dglv3', 190, 90);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 339, 230, 'dglv3', 341, 194);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 340, 229, 'dglv3', 341, 194);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('dglv4', 340, 230, 'dglv3', 341, 194);

-- druncncity (12 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 33, 82, 'inferniaa', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 34, 82, 'inferniaa', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 35, 82, 'inferniaa', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 35, 83, 'inferniaa', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 36, 83, 'inferniaa', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 36, 84, 'inferniaa', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 147, 62, 'inferniab', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 148, 62, 'inferniab', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 149, 62, 'inferniab', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 149, 63, 'inferniab', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 150, 63, 'inferniab', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('druncncity', 150, 64, 'inferniab', -1, -1);

-- elvbrk11 (9 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 26, 41, 'elvine', 73, 98);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 27, 41, 'elvine', 73, 98);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 26, 42, 'elvine', 73, 98);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 104, 36, 'elvbrk12', 34, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 105, 36, 'elvbrk12', 34, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 105, 37, 'elvbrk12', 34, 35);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 67, 70, 'elvbrk21', 66, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 68, 70, 'elvbrk21', 66, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk11', 68, 71, 'elvbrk21', 66, 72);

-- elvbrk12 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk12', 32, 33, 'elvbrk11', 102, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk12', 33, 33, 'elvbrk11', 102, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk12', 32, 34, 'elvbrk11', 102, 39);

-- elvbrk21 (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk21', 67, 69, 'elvbrk11', 65, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk21', 67, 70, 'elvbrk11', 65, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk21', 68, 70, 'elvbrk11', 65, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk21', 104, 36, 'elvbrk22', 40, 31);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk21', 105, 36, 'elvbrk22', 40, 31);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk21', 105, 37, 'elvbrk22', 40, 31);

-- elvbrk22 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk22', 38, 29, 'elvbrk21', 102, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk22', 39, 29, 'elvbrk21', 102, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvbrk22', 38, 30, 'elvbrk21', 102, 39);

-- elvfarm (38 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 147, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 148, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 149, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 150, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 151, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 152, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 153, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 154, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 20, 155, 'elvine', 274, 196);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 116, 157, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 117, 157, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 116, 158, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 117, 158, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 121, 187, 'bsmith_2f', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 122, 187, 'bsmith_2f', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 123, 187, 'bsmith_2f', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 123, 186, 'bsmith_2f', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 111, 192, 'bsmith_2f', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 111, 193, 'bsmith_2f', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 112, 193, 'bsmith_2f', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 66, 195, 'wrhus_2f', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 67, 196, 'wrhus_2f', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 68, 197, 'wrhus_2f', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 72, 197, 'wrhus_2f', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 88, 178, 'gshop_2f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 88, 179, 'gshop_2f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 89, 179, 'gshop_2f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 92, 179, 'gshop_2f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 93, 178, 'gshop_2f', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 156, 229, '2ndmiddle', 126, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 157, 229, '2ndmiddle', 126, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 158, 229, '2ndmiddle', 126, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 159, 229, '2ndmiddle', 126, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 160, 229, '2ndmiddle', 126, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 161, 229, '2ndmiddle', 126, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 162, 229, '2ndmiddle', 126, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 163, 229, '2ndmiddle', 126, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvfarm', 164, 229, '2ndmiddle', 126, 24);

-- elvine (85 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 135, 133, 'cityhall_2', 57, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 136, 133, 'cityhall_2', 57, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 137, 133, 'cityhall_2', 57, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 137, 132, 'cityhall_2', 57, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 144, 127, 'cityhall_2', 57, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 145, 127, 'cityhall_2', 57, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 145, 126, 'cityhall_2', 57, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 146, 126, 'cityhall_2', 57, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 131, 77, 'cath_2', 40, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 132, 77, 'cath_2', 40, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 132, 76, 'cath_2', 40, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 133, 76, 'cath_2', 40, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 239, 107, 'bsmith_2', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 240, 107, 'bsmith_2', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 241, 107, 'bsmith_2', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 241, 106, 'bsmith_2', 34, 37);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 229, 112, 'bsmith_2', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 229, 113, 'bsmith_2', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 230, 113, 'bsmith_2', 43, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 197, 127, 'wrhus_2', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 198, 128, 'wrhus_2', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 199, 129, 'wrhus_2', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 203, 129, 'wrhus_2', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 87, 174, 'elvwrhus', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 88, 175, 'elvwrhus', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 89, 176, 'elvwrhus', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 93, 176, 'elvwrhus', 56, 36);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 76, 141, 'gldhall_2', 54, 41);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 77, 140, 'gldhall_2', 54, 41);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 77, 141, 'gldhall_2', 54, 41);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 78, 141, 'gldhall_2', 54, 41);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 180, 77, 'wzdtwr_2', 43, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 181, 77, 'wzdtwr_2', 43, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 181, 76, 'wzdtwr_2', 43, 34);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 225, 151, 'gshop_2', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 225, 152, 'gshop_2', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 226, 152, 'gshop_2', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 229, 152, 'gshop_2', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 230, 151, 'gshop_2', 50, 39);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 21, 277, 'middleland', 103, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 22, 277, 'middleland', 103, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 23, 277, 'middleland', 103, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 24, 277, 'middleland', 103, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 25, 277, 'middleland', 103, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 26, 277, 'middleland', 103, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 250, 274, 'middleland', 314, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 251, 274, 'middleland', 314, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 252, 274, 'middleland', 314, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 253, 274, 'middleland', 314, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 254, 274, 'middleland', 314, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 255, 274, 'middleland', 314, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 256, 274, 'middleland', 314, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 257, 274, 'middleland', 314, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 218, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 219, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 220, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 221, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 222, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 223, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 224, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 225, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 226, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 227, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 228, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 229, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 230, 20, 'huntzone1', 53, 174);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 258, 82, 'elvined1', 105, 159);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 258, 83, 'elvined1', 105, 159);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 259, 82, 'elvined1', 105, 159);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 259, 81, 'elvined1', 105, 159);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 260, 81, 'elvined1', 105, 159);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 277, 192, 'elvfarm', 23, 149);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 277, 193, 'elvfarm', 23, 149);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 277, 194, 'elvfarm', 23, 149);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 277, 195, 'elvfarm', 23, 149);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 277, 196, 'elvfarm', 23, 149);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 277, 197, 'elvfarm', 23, 149);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 277, 198, 'elvfarm', 23, 149);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 277, 199, 'elvfarm', 23, 149);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 213, 89, 'cmdhall_2', 51, 50);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 214, 89, 'cmdhall_2', 51, 50);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 214, 88, 'cmdhall_2', 51, 50);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 220, 87, 'cmdhall_2', 40, 52);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 221, 87, 'cmdhall_2', 40, 52);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvine', 222, 87, 'cmdhall_2', 40, 52);

-- elvined1 (11 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 103, 157, 'elvine', 257, 80);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 104, 157, 'elvine', 257, 80);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 105, 157, 'elvine', 257, 80);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 103, 158, 'elvine', 257, 80);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 85, 93, 'huntzone1', 114, 113);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 86, 93, 'huntzone1', 114, 113);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 87, 93, 'huntzone1', 114, 113);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 85, 94, 'huntzone1', 114, 113);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 96, 40, 'dglv2', 35, 38);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 97, 40, 'dglv2', 35, 38);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvined1', 97, 41, 'dglv2', 35, 38);

-- elvuni (9 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 20, 'huntzone1', 23, 53);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 21, 'huntzone1', 23, 53);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 22, 'huntzone1', 23, 53);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 23, 'huntzone1', 23, 53);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 24, 'huntzone1', 23, 53);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 25, 'huntzone1', 23, 53);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 26, 'huntzone1', 23, 53);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 27, 'huntzone1', 23, 53);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvuni', 176, 28, 'huntzone1', 23, 53);

-- elvwrhus (4 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvwrhus', 54, 33, 'elvine', 92, 177);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvwrhus', 53, 34, 'elvine', 92, 177);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvwrhus', 54, 34, 'elvine', 92, 177);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('elvwrhus', 55, 34, 'elvine', 92, 177);

-- gldhall_1 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gldhall_1', 59, 41, 'aresden', 114, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gldhall_1', 60, 42, 'aresden', 114, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gldhall_1', 60, 41, 'aresden', 114, 99);

-- gldhall_2 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gldhall_2', 59, 41, 'elvine', 78, 143);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gldhall_2', 60, 42, 'elvine', 78, 143);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gldhall_2', 60, 41, 'elvine', 78, 143);

-- godh (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('godh', 213, 179, 'hrampart', 49, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('godh', 214, 179, 'hrampart', 49, 43);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('godh', 215, 179, 'hrampart', 49, 43);

-- gshop_1 (5 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1', 49, 36, 'aresden', 129, 169);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1', 50, 36, 'aresden', 129, 169);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1', 49, 37, 'aresden', 129, 169);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1', 50, 37, 'aresden', 129, 169);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1', 51, 37, 'aresden', 129, 169);

-- gshop_1f (5 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1f', 49, 36, 'arefarm', 63, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1f', 50, 36, 'arefarm', 63, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1f', 49, 37, 'arefarm', 63, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1f', 50, 37, 'arefarm', 63, 72);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_1f', 51, 37, 'arefarm', 63, 72);

-- gshop_2 (5 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2', 49, 36, 'elvine', 228, 153);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2', 50, 36, 'elvine', 228, 153);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2', 49, 37, 'elvine', 228, 153);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2', 50, 37, 'elvine', 228, 153);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2', 51, 37, 'elvine', 228, 153);

-- gshop_2f (5 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2f', 49, 36, 'elvfarm', 92, 181);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2f', 50, 36, 'elvfarm', 92, 181);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2f', 49, 37, 'elvfarm', 92, 181);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2f', 50, 37, 'elvfarm', 92, 181);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('gshop_2f', 51, 37, 'elvfarm', 92, 181);

-- hrampart (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('hrampart', 43, 39, 'godh', 455, 204);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('hrampart', 44, 39, 'godh', 455, 204);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('hrampart', 44, 38, 'godh', 455, 204);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('hrampart', 45, 38, 'godh', 455, 204);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('hrampart', 46, 38, 'godh', 455, 204);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('hrampart', 46, 37, 'godh', 455, 204);

-- huntzone1 (33 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 44, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 45, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 46, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 47, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 48, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 49, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 50, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 51, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 52, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 53, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 54, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 55, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 56, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 57, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 58, 179, 'elvine', 223, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 115, 115, 'elvined1', 87, 95);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 116, 115, 'elvined1', 87, 95);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 116, 114, 'elvined1', 87, 95);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 171, 20, 'huntzone3', 50, 166);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 172, 20, 'huntzone3', 50, 166);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 173, 20, 'huntzone3', 50, 166);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 174, 20, 'huntzone3', 50, 166);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 175, 20, 'huntzone3', 50, 166);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 176, 20, 'huntzone3', 50, 166);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 48, 'elvuni', 173, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 49, 'elvuni', 173, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 50, 'elvuni', 173, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 51, 'elvuni', 173, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 52, 'elvuni', 173, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 53, 'elvuni', 173, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 54, 'elvuni', 173, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 55, 'elvuni', 173, 24);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone1', 20, 56, 'elvuni', 173, 24);

-- huntzone2 (31 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 66, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 67, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 68, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 69, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 70, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 71, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 72, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 73, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 74, 20, 'aresden', 32, 274);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 103, 107, 'aresdend1', 97, 87);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 104, 107, 'aresdend1', 97, 87);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 104, 106, 'aresdend1', 97, 87);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 179, 100, 'huntzone4', 23, 93);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 179, 101, 'huntzone4', 23, 93);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 179, 102, 'huntzone4', 23, 93);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 179, 103, 'huntzone4', 23, 93);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 179, 104, 'huntzone4', 23, 93);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 109, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 110, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 111, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 112, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 113, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 114, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 115, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 116, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 117, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 118, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 119, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 120, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 121, 179, 'areuni', 85, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone2', 122, 179, 'areuni', 85, 23);

-- huntzone3 (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone3', 45, 168, 'huntzone1', 174, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone3', 46, 168, 'huntzone1', 174, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone3', 47, 168, 'huntzone1', 174, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone3', 48, 168, 'huntzone1', 174, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone3', 49, 168, 'huntzone1', 174, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone3', 50, 168, 'huntzone1', 174, 23);

-- huntzone4 (9 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 91, 'huntzone2', 176, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 92, 'huntzone2', 176, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 93, 'huntzone2', 176, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 94, 'huntzone2', 176, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 95, 'huntzone2', 176, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 96, 'huntzone2', 176, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 97, 'huntzone2', 176, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 98, 'huntzone2', 176, 99);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('huntzone4', 20, 99, 'huntzone2', 176, 99);

-- icebound (10 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 260, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 261, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 262, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 263, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 264, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 265, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 266, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 267, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 268, 264, 'middleland', 455, 279);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('icebound', 269, 264, 'middleland', 455, 279);

-- inferniaa (1 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('inferniaa', 119, 29, 'inferniab', -1, -1);

-- inferniab (1 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('inferniab', 31, 28, 'inferniaa', -1, -1);

-- maze (1 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('maze', 38, 164, 'procella', -1, -1);

-- middled1n (8 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1n', 31, 34, 'elvine', 56, 118);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1n', 32, 34, 'elvine', 56, 118);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1n', 32, 33, 'elvine', 56, 118);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1n', 33, 33, 'elvine', 56, 118);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1n', 183, 122, 'aresden', 257, 168);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1n', 184, 122, 'aresden', 257, 168);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1n', 184, 123, 'aresden', 257, 168);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1n', 185, 123, 'aresden', 257, 168);

-- middled1x (4 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1x', 67, 106, 'middleland', 198, 233);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1x', 68, 106, 'middleland', 198, 233);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1x', 68, 105, 'middleland', 198, 233);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middled1x', 69, 105, 'middleland', 198, 233);

-- middleland (56 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 147, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 148, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 149, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 150, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 151, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 152, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 153, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 154, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 155, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 156, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 157, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 158, 503, 'aresden', 31, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 344, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 345, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 346, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 347, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 348, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 349, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 350, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 351, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 352, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 353, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 354, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 355, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 356, 503, 'aresden', 259, 23);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 99, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 100, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 101, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 102, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 103, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 104, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 105, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 106, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 107, 20, 'elvine', 27, 271);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 309, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 310, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 311, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 312, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 313, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 314, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 315, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 316, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 317, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 318, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 319, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 320, 20, 'elvine', 254, 267);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 199, 235, 'middled1x', 70, 108);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 200, 235, 'middled1x', 70, 108);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 200, 234, 'middled1x', 70, 108);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 381, 284, 'toh1', 145, 31);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 382, 284, 'toh1', 145, 31);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 383, 284, 'toh1', 145, 31);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 452, 281, 'icebound', 264, 260);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 453, 281, 'icebound', 264, 260);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 452, 282, 'icebound', 264, 260);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('middleland', 453, 282, 'icebound', 264, 260);

-- procella (1 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('procella', 119, 29, 'inferniab', -1, -1);

-- resurr1 (16 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 38, 33, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 39, 33, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 38, 34, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 39, 34, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 158, 33, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 159, 33, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 158, 34, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 159, 34, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 38, 113, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 39, 113, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 38, 114, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 39, 114, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 158, 113, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 159, 113, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 158, 114, 'aresden', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr1', 159, 114, 'aresden', -1, -1);

-- resurr2 (16 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 38, 33, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 39, 33, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 38, 34, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 39, 34, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 158, 33, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 159, 33, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 158, 34, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 159, 34, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 38, 113, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 39, 113, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 38, 114, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 39, 114, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 158, 113, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 159, 113, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 158, 114, 'elvine', -1, -1);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('resurr2', 159, 114, 'elvine', -1, -1);

-- toh1 (9 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 146, 29, 'middleland', 382, 286);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 147, 29, 'middleland', 382, 286);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 147, 30, 'middleland', 382, 286);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 37, 218, 'toh2', 39, 38);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 37, 219, 'toh2', 39, 38);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 38, 219, 'toh2', 39, 38);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 218, 213, 'toh2', 272, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 219, 213, 'toh2', 272, 28);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh1', 219, 214, 'toh2', 272, 28);

-- toh2 (12 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 40, 36, 'toh1', 35, 220);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 41, 36, 'toh1', 35, 220);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 41, 37, 'toh1', 35, 220);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 273, 26, 'toh1', 217, 215);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 274, 26, 'toh1', 217, 215);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 274, 27, 'toh1', 217, 215);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 102, 268, 'toh3', 93, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 103, 268, 'toh3', 93, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 103, 269, 'toh3', 93, 40);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 252, 240, 'toh3', 147, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 253, 240, 'toh3', 147, 32);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh2', 253, 241, 'toh3', 147, 32);

-- toh3 (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh3', 93, 38, 'toh2', 101, 270);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh3', 94, 38, 'toh2', 101, 270);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh3', 94, 39, 'toh2', 101, 270);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh3', 147, 30, 'toh2', 251, 240);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh3', 148, 30, 'toh2', 251, 240);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('toh3', 148, 31, 'toh2', 251, 240);

-- wrhus_1 (4 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1', 54, 33, 'aresden', 107, 186);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1', 53, 34, 'aresden', 107, 186);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1', 54, 34, 'aresden', 107, 186);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1', 55, 34, 'aresden', 107, 186);

-- wrhus_1f (6 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1f', 54, 33, 'arefarm', 38, 92);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1f', 53, 34, 'arefarm', 38, 92);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1f', 54, 34, 'arefarm', 38, 92);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1f', 55, 34, 'arefarm', 38, 92);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1f', 61, 35, 'arefarm', 34, 90);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_1f', 61, 34, 'arefarm', 34, 90);

-- wrhus_2 (4 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_2', 54, 33, 'elvine', 203, 130);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_2', 53, 34, 'elvine', 203, 130);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_2', 54, 34, 'elvine', 203, 130);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_2', 55, 34, 'elvine', 203, 130);

-- wrhus_2f (4 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_2f', 54, 33, 'elvfarm', 71, 199);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_2f', 53, 34, 'elvfarm', 71, 199);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_2f', 54, 34, 'elvfarm', 71, 199);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wrhus_2f', 55, 34, 'elvfarm', 71, 199);

-- wzdtwr_1 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wzdtwr_1', 41, 32, 'aresden', 58, 119);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wzdtwr_1', 40, 32, 'aresden', 58, 119);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wzdtwr_1', 40, 33, 'aresden', 58, 119);

-- wzdtwr_2 (3 teleport(s))
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wzdtwr_2', 41, 32, 'elvine', 181, 78);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wzdtwr_2', 40, 32, 'elvine', 181, 78);
INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('wzdtwr_2', 40, 33, 'elvine', 181, 78);

