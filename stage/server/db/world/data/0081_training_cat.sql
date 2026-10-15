-- release: 0.3.1-alpha
-- content sha256: 26ba14a6175f5331e39a96732df3343d850cd36f64278dca201deb5ed4697fc7
-- content sha256 (name form): 38699ab3fa53ab385787d74d4c4d1d6e43bc4c25d30c6040ff786fdbe5638fe0
-- HB-0580: a killable Training Cat, so the Cat art (entity_registry 85) can be watched taking hits, dying and
-- coming back. A copy of 0080's Training Ogre (creature 104) with display_id 85: 100 HP flat, faction 2, never
-- aggressive, 0-0 damage, wander 0, ordinary regen, no experience or gold. Creature 105 is the first free id
-- (0079 ends at 103, 0080 adds 104). internal_name is 'training_cat' because 'cat' is already the wild creature
-- 3 (display 46). It has no spawn here: test spawns live in the server's DEV-only spawns file.
-- HB-0582: for that reason the Training Dummy's and the Training Ogre's spawns leave the world content. They
-- are matched by creature, not by spawn id; the dev file recreates them.
-- HB-0581: every placed mailbox is removed, on every map. A mailbox is a game object whose type opens the
-- mailbox dialog (gameobject_dialog.dialog_id = 1). The mailbox types themselves, their use rules, dialog
-- rows and footprints stay, so the mail feature stays and a mailbox can be placed again.
-- Re-running converges (upserts and deletes).

INSERT INTO `creatures` (`id`, `display_id`, `internal_name`, `hp_min`, `hp_max`, `mp_min`, `mp_max`, `damage_min`, `damage_max`, `defense_min`, `defense_max`, `experience_min`, `experience_max`, `gold_min`, `gold_max`, `sight_range`, `attack_range`, `chase_distance`, `wander_distance`, `is_aggressive`, `faction`, `invulnerable`, `interactable`, `modifier_chance_percent`, `move_delay_ms`, `walk_ms`, `attack_delay_ms`, `regen_time`, `regen_percent`, `regen_tick`) VALUES
	(105, 85, 'training_cat', 100, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 1, 14, 0, 0, 2, 0, 0, 0, 2100, 0, 2100, 3000, 0.01e0, 1000)
AS new ON DUPLICATE KEY UPDATE `display_id` = new.`display_id`, `internal_name` = new.`internal_name`, `hp_min` = new.`hp_min`, `hp_max` = new.`hp_max`, `mp_min` = new.`mp_min`, `mp_max` = new.`mp_max`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense_min` = new.`defense_min`, `defense_max` = new.`defense_max`, `experience_min` = new.`experience_min`, `experience_max` = new.`experience_max`, `gold_min` = new.`gold_min`, `gold_max` = new.`gold_max`, `sight_range` = new.`sight_range`, `attack_range` = new.`attack_range`, `chase_distance` = new.`chase_distance`, `wander_distance` = new.`wander_distance`, `is_aggressive` = new.`is_aggressive`, `faction` = new.`faction`, `invulnerable` = new.`invulnerable`, `interactable` = new.`interactable`, `modifier_chance_percent` = new.`modifier_chance_percent`, `move_delay_ms` = new.`move_delay_ms`, `walk_ms` = new.`walk_ms`, `attack_delay_ms` = new.`attack_delay_ms`, `regen_time` = new.`regen_time`, `regen_percent` = new.`regen_percent`, `regen_tick` = new.`regen_tick`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.training_cat.name', 'enUS', 'Cat')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;

DELETE s FROM `creature_spawns` s
	JOIN `creatures` c ON c.`id` = s.`creature_id`
	WHERE c.`internal_name` IN ('training_dummy', 'training_ogre');

DELETE s FROM `gameobject_spawns` s
	JOIN `gameobject_dialog` d ON d.`gameobject_id` = s.`gameobject_id`
	WHERE d.`dialog_id` = 1;
