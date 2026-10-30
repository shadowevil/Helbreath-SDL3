-- release: 0.4.5-alpha
-- HB-0799: sixteen statue props of the two gods, Aresien (Aresden) and Eldiniel (Elvine), eight facings each.
--   gameobjects 1063-1070: aresien_statue s, se, e, ne, n, nw, w, sw -> display ids 1281-1288 (client sheet sprites/objects/05).
--   gameobjects 1071-1078: eldiniel_statue, the same facing order -> display ids 1289-1296.
--   Category 3 (prop) like the 1999 statues (types 303, 311, 324); each blocks its own tile, footprint (0,0).
--   Display ids 1046-1280 stay unused on purpose (the client maps them to sheet 04, 21 frames).
--   Object types carry no name column and no localization key: the name is the facing/art, not data.
-- INSERT IGNORE on the key, so re-running converges.

INSERT IGNORE INTO `gameobjects` (`id`, `display_id`, `color_id`, `no_see_through`, `category`) VALUES
	(1063, 1281, NULL, 0, 3),
	(1064, 1282, NULL, 0, 3),
	(1065, 1283, NULL, 0, 3),
	(1066, 1284, NULL, 0, 3),
	(1067, 1285, NULL, 0, 3),
	(1068, 1286, NULL, 0, 3),
	(1069, 1287, NULL, 0, 3),
	(1070, 1288, NULL, 0, 3),
	(1071, 1289, NULL, 0, 3),
	(1072, 1290, NULL, 0, 3),
	(1073, 1291, NULL, 0, 3),
	(1074, 1292, NULL, 0, 3),
	(1075, 1293, NULL, 0, 3),
	(1076, 1294, NULL, 0, 3),
	(1077, 1295, NULL, 0, 3),
	(1078, 1296, NULL, 0, 3);

INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) VALUES
	(1063, 0, 0), (1064, 0, 0), (1065, 0, 0), (1066, 0, 0), (1067, 0, 0), (1068, 0, 0), (1069, 0, 0), (1070, 0, 0),
	(1071, 0, 0), (1072, 0, 0), (1073, 0, 0), (1074, 0, 0), (1075, 0, 0), (1076, 0, 0), (1077, 0, 0), (1078, 0, 0);
