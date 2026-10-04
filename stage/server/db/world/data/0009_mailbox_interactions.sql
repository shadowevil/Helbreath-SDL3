-- release: 0.1.2-alpha
-- content sha256: 19702cc0f1cf387a056e483083ec156a821c1a5137fb1428526afc77f0c51781
-- content sha256 (name form): e7c1207303c631b1127b1250cda2ccc14445b83d9918803513b79f55ebae863f
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh 0008 + 0009)
-- HB-0326: the first usable game object. The two mailbox catalog types - 607 (display 1031, facing sw) and 608
-- (display 1032, facing se) - get use rules (from 3 tiles, no cooldown, level 1, any faction, no item) and open
-- the mailbox dialog (gameobject_dialog_kind::mailbox = 1). A pair is placed on map 1 (default) where the
-- HB-0321 preview stood, beside the start point (134,37); neither tile is a teleport source or a spawn point.
-- The spawn ids skip 53127 and 53128, the preview's, so no id is reused for different content.
INSERT INTO `gameobject_use_rules` (`gameobject_id`, `use_range`, `cooldown_seconds`, `min_level`, `faction`, `required_item_id`) VALUES
	(607, 3, 0, 1, NULL, NULL),
	(608, 3, 0, 1, NULL, NULL);
INSERT INTO `gameobject_dialog` (`gameobject_id`, `dialog_id`) VALUES
	(607, 1),
	(608, 1);
INSERT INTO `gameobject_spawns` (`id`, `gameobject_id`, `map_id`, `x_pos`, `y_pos`) VALUES
	(53129, 607, 1, 132, 38),
	(53130, 608, 1, 136, 38);
