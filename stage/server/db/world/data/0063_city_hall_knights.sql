-- release: 0.3.0-alpha
-- HB-0520: a knight of each town stands in its city hall. Creatures 102 aresden_knight (display 82, faction 3) and
-- 103 elvine_knight (display 83, faction 4), both modelled on William (60): stationary, not aggressive, invulnerable,
-- interactable. Each has one greeting and one talk node with no choices, and no shop, citizenship or engagement
-- offering. Spawns: cityhall_1 (22) and cityhall_2 (23) share their tile and walkability planes (they differ only in
-- nine attribute cells at x = 80), so both stand at (33, 44), facing 3 south_east, a single fixed point like William.
INSERT INTO `creatures` (`id`, `display_id`, `internal_name`, `hp_min`, `hp_max`, `mp_min`, `mp_max`, `damage_min`, `damage_max`, `defense_min`, `defense_max`, `base_crit_chance`, `base_crit_damage`, `experience_min`, `experience_max`, `gold_min`, `gold_max`, `sight_range`, `attack_range`, `chase_distance`, `wander_distance`, `is_aggressive`, `faction`, `invulnerable`, `interactable`, `modifier_chance_percent`, `move_delay_ms`, `walk_ms`, `attack_delay_ms`, `regen_time`, `regen_percent`, `regen_tick`) VALUES
	(102, 82, 'aresden_knight', 20, 90, 0, 0, 1, 1, 10, 10, 0.0e0, 1.0e0, 29, 62, 1, 1, 1, 1, 8, 0, 0, 3, 1, 1, 0, 5000, 0, 5000, 10000, 0.01e0, 1000),
	(103, 83, 'elvine_knight', 20, 90, 0, 0, 1, 1, 10, 10, 0.0e0, 1.0e0, 29, 62, 1, 1, 1, 1, 8, 0, 0, 4, 1, 1, 0, 5000, 0, 5000, 10000, 0.01e0, 1000)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `display_id` = new.`display_id`, `internal_name` = new.`internal_name`, `hp_min` = new.`hp_min`, `hp_max` = new.`hp_max`, `mp_min` = new.`mp_min`, `mp_max` = new.`mp_max`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense_min` = new.`defense_min`, `defense_max` = new.`defense_max`, `base_crit_chance` = new.`base_crit_chance`, `base_crit_damage` = new.`base_crit_damage`, `experience_min` = new.`experience_min`, `experience_max` = new.`experience_max`, `gold_min` = new.`gold_min`, `gold_max` = new.`gold_max`, `sight_range` = new.`sight_range`, `attack_range` = new.`attack_range`, `chase_distance` = new.`chase_distance`, `wander_distance` = new.`wander_distance`, `is_aggressive` = new.`is_aggressive`, `faction` = new.`faction`, `invulnerable` = new.`invulnerable`, `interactable` = new.`interactable`, `modifier_chance_percent` = new.`modifier_chance_percent`, `move_delay_ms` = new.`move_delay_ms`, `walk_ms` = new.`walk_ms`, `attack_delay_ms` = new.`attack_delay_ms`, `regen_time` = new.`regen_time`, `regen_percent` = new.`regen_percent`, `regen_tick` = new.`regen_tick`;
INSERT INTO `creature_spawns` (`id`, `creature_id`, `map_id`, `point_x`, `point_y`, `range_x`, `range_y`, `range_width`, `range_height`, `spawn_limit`, `respawn_delay_ms`, `facing`, `active`) VALUES
	(285, 102, 22, 33, 44, 33, 44, 1, 1, 1, 30000, 3, 1),
	(286, 103, 23, 33, 44, 33, 44, 1, 1, 1, 30000, 3, 1)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `creature_id` = new.`creature_id`, `map_id` = new.`map_id`, `point_x` = new.`point_x`, `point_y` = new.`point_y`, `range_x` = new.`range_x`, `range_y` = new.`range_y`, `range_width` = new.`range_width`, `range_height` = new.`range_height`, `spawn_limit` = new.`spawn_limit`, `respawn_delay_ms` = new.`respawn_delay_ms`, `facing` = new.`facing`, `active` = new.`active`;
INSERT INTO `npc_greetings` (`id`, `creature_id`, `internal_name`) VALUES
	(3944, 102, 'aresden_knight_greet_1'),
	(3945, 103, 'elvine_knight_greet_1')
AS new ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `internal_name` = new.`internal_name`;
INSERT INTO `npc_talk_nodes` (`id`, `internal_name`) VALUES
	(3955, 'aresden_knight_talk_root'),
	(3956, 'elvine_knight_talk_root')
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`;
INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `sort_order`) VALUES
	(4104, 102, 1, 3955, NULL, NULL, 0),
	(4105, 103, 1, 3956, NULL, NULL, 0)
AS new ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `kind` = new.`kind`, `talk_node_id` = new.`talk_node_id`,
`shop_id` = new.`shop_id`, `spell_shop_id` = new.`spell_shop_id`, `sort_order` = new.`sort_order`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.aresden_knight.name', 'enUS', 'The Aresden Knight'),
	('creature.aresden_knight.role', 'enUS', 'Knight of the City Hall'),
	('creature.elvine_knight.name', 'enUS', 'The Elvine Knight'),
	('creature.elvine_knight.role', 'enUS', 'Knight of the City Hall'),
	('dialogue.aresden_knight_greet_1.body', 'enUS', 'Under the ankh this hall keeps its peace. Mind that you keep it too.'),
	('dialogue.aresden_knight_talk_root.body', 'enUS', 'The officer keeps the ledger. I keep the door, and Aresden''s word with it.'),
	('dialogue.elvine_knight_greet_1.body', 'enUS', 'The eye of Elvine watches every soul who passes these doors.'),
	('dialogue.elvine_knight_talk_root.body', 'enUS', 'Bring your business to the officer. I stand watch so that it is heard in peace.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
