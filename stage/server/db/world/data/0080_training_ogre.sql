-- release: 0.3.1-alpha
-- content sha256: 6193b5afb69fbe82253f356b5bb35262dcd605ff2da0b12e665481b508e8c0d5
-- content sha256 (name form): e5a261f7b3d1af6dbc3a40312184a0290061135a0326bb9c3aef4bf5473aa413
-- HB-0578: a killable Training Ogre beside the Training Dummy on the 'default' map, so the Ogre art
-- (entity_registry 84) can be watched taking hits, dying and coming back. A copy of the Training Dummy
-- (0056 / 0057, creature 101) with three changes: display_id 84, 100 HP flat (hp_min = hp_max) so it DIES,
-- and the ordinary creature regen (3000 / 0.01 / 1000, the passive Dummy's) instead of the dummy's full heal
-- every 2 s, which would undo every hit. Otherwise the dummy's rules: faction 2 so it can be attacked,
-- invulnerable 0, never aggressive, 0-0 damage, wander 0, and no experience or gold (no farm).
-- internal_name is 'training_ogre' because 'ogre' is already creature 23, the wild 1999 Ogre.
-- The spawn is a fixed point (no rectangle) at (143,37): two tiles east of the dummy's spawn rectangle
-- [135-141, 34-40], so the two never share a tile, facing south, one instance, 3 s respawn.
-- Dev/testing content, like 0056. Re-running converges (upsert, guarded insert).

INSERT INTO `creatures` (`id`, `display_id`, `internal_name`, `hp_min`, `hp_max`, `mp_min`, `mp_max`, `damage_min`, `damage_max`, `defense_min`, `defense_max`, `experience_min`, `experience_max`, `gold_min`, `gold_max`, `sight_range`, `attack_range`, `chase_distance`, `wander_distance`, `is_aggressive`, `faction`, `invulnerable`, `interactable`, `modifier_chance_percent`, `move_delay_ms`, `walk_ms`, `attack_delay_ms`, `regen_time`, `regen_percent`, `regen_tick`) VALUES
	(104, 84, 'training_ogre', 100, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 1, 14, 0, 0, 2, 0, 0, 0, 2100, 0, 2100, 3000, 0.01e0, 1000)
AS new ON DUPLICATE KEY UPDATE `display_id` = new.`display_id`, `internal_name` = new.`internal_name`, `hp_min` = new.`hp_min`, `hp_max` = new.`hp_max`, `mp_min` = new.`mp_min`, `mp_max` = new.`mp_max`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense_min` = new.`defense_min`, `defense_max` = new.`defense_max`, `experience_min` = new.`experience_min`, `experience_max` = new.`experience_max`, `gold_min` = new.`gold_min`, `gold_max` = new.`gold_max`, `sight_range` = new.`sight_range`, `attack_range` = new.`attack_range`, `chase_distance` = new.`chase_distance`, `wander_distance` = new.`wander_distance`, `is_aggressive` = new.`is_aggressive`, `faction` = new.`faction`, `invulnerable` = new.`invulnerable`, `interactable` = new.`interactable`, `modifier_chance_percent` = new.`modifier_chance_percent`, `move_delay_ms` = new.`move_delay_ms`, `walk_ms` = new.`walk_ms`, `attack_delay_ms` = new.`attack_delay_ms`, `regen_time` = new.`regen_time`, `regen_percent` = new.`regen_percent`, `regen_tick` = new.`regen_tick`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.training_ogre.name', 'enUS', 'Ogre')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;

INSERT INTO `creature_spawns` (`creature_id`, `map_id`, `point_x`, `point_y`, `range_x`, `range_y`, `range_width`, `range_height`, `spawn_limit`, `respawn_delay_ms`, `facing`, `active`)
	SELECT c.`id`, m.`id`, 143, 37, 0, 0, 0, 0, 1, 3000, 4, 1
	FROM `maps` m, `creatures` c
	WHERE m.`internal_name` = 'default' AND c.`internal_name` = 'training_ogre'
	  AND NOT EXISTS (SELECT 1 FROM `creature_spawns` s
	                  WHERE s.`map_id` = m.`id` AND s.`creature_id` = c.`id`);
