-- release: 0.3.1-alpha
-- content sha256: 64f794ce5ce80d937c58e3033224403c646c247e7aceebc594677f5c37607d3a
-- content sha256 (name form): a031aacdd1015a4b2b4c246453d89ba178952a72fc738180a51c51066346a6c5
-- HB-0586: four new creatures on the art packed at display_ids 84-87, spawned only by the GM /spawn command (no
-- creature_spawns rows). Fresh ids 106-109: 104 and 105 (0080/0081's test creatures, deleted by 0082) are not reused.
-- Each copies every stat and behaviour field of its 1999 tier creature's existing row; only id, display_id and
-- internal_name differ:
--   106 black_bear          display 84  <- 15 hellhound (the middle of the golem / cyclops / hellhound tier the user named)
--   107 black_cat           display 85  <- 3 cat (the 1999 Cat; creature 3 itself is unchanged)
--   108 black_widow_spider  display 86  <- 11 skeleton
--   109 dire_wolf           display 87  <- 15 hellhound (the bear's tier)
-- HB-0587: the /spawn command. Command id 3 'spawn' (the server's chat_command_id), an admin command (category 1)
-- gated at role level 50, the Game Master: a creature (value_kind 7 creature_ref), an amount (2 unsigned_integer)
-- and optional modifiers (9 boolean). chatcmd.creature_spawn.ok takes {0} the amount and {1} the creature's name.
-- Re-running converges: every row upserts.

INSERT INTO `creatures` (`id`, `display_id`, `internal_name`, `hp_min`, `hp_max`, `mp_min`, `mp_max`, `damage_min`, `damage_max`, `defense_min`, `defense_max`, `experience_min`, `experience_max`, `gold_min`, `gold_max`, `sight_range`, `attack_range`, `chase_distance`, `wander_distance`, `is_aggressive`, `faction`, `invulnerable`, `interactable`, `modifier_chance_percent`, `move_delay_ms`, `walk_ms`, `attack_delay_ms`, `regen_time`, `regen_percent`, `regen_tick`) VALUES
	(106, 84, 'black_bear', 70, 315, 250, 250, 7, 35, 90, 90, 84, 178, 5000, 5500, 7, 1, 14, 7, 1, 2, 0, 0, 25, 900, 400, 900, 10000, 0.01, 1000),
	(107, 85, 'black_cat', 8, 36, 0, 0, 2, 8, 20, 20, 20, 43, 200, 260, 5, 1, 10, 5, 0, 1, 0, 0, 0, 1500, 480, 1500, 5000, 0.01, 1000),
	(108, 86, 'black_widow_spider', 16, 72, 0, 0, 5, 20, 40, 40, 32, 68, 1500, 1600, 5, 2, 10, 5, 1, 2, 0, 0, 35, 800, 560, 800, 5000, 0.01, 1000),
	(109, 87, 'dire_wolf', 70, 315, 250, 250, 7, 35, 90, 90, 84, 178, 5000, 5500, 7, 1, 14, 7, 1, 2, 0, 0, 25, 900, 400, 900, 10000, 0.01, 1000)
AS new ON DUPLICATE KEY UPDATE `display_id` = new.`display_id`, `internal_name` = new.`internal_name`, `hp_min` = new.`hp_min`, `hp_max` = new.`hp_max`, `mp_min` = new.`mp_min`, `mp_max` = new.`mp_max`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense_min` = new.`defense_min`, `defense_max` = new.`defense_max`, `experience_min` = new.`experience_min`, `experience_max` = new.`experience_max`, `gold_min` = new.`gold_min`, `gold_max` = new.`gold_max`, `sight_range` = new.`sight_range`, `attack_range` = new.`attack_range`, `chase_distance` = new.`chase_distance`, `wander_distance` = new.`wander_distance`, `is_aggressive` = new.`is_aggressive`, `faction` = new.`faction`, `invulnerable` = new.`invulnerable`, `interactable` = new.`interactable`, `modifier_chance_percent` = new.`modifier_chance_percent`, `move_delay_ms` = new.`move_delay_ms`, `walk_ms` = new.`walk_ms`, `attack_delay_ms` = new.`attack_delay_ms`, `regen_time` = new.`regen_time`, `regen_percent` = new.`regen_percent`, `regen_tick` = new.`regen_tick`;

INSERT INTO `chat_commands` (`id`, `invoker`, `role_level`, `description_key`, `category`) VALUES
	(3, 'spawn', 50, 'chatcmd.creature_spawn.desc', 1)
AS new ON DUPLICATE KEY UPDATE `invoker` = new.`invoker`, `role_level` = new.`role_level`, `description_key` = new.`description_key`, `category` = new.`category`;

INSERT INTO `chat_command_parameters` (`command_id`, `position`, `value_kind`, `is_optional`, `role_level`, `name_key`, `description_key`) VALUES
	(3, 0, 7, 0, 50, 'chatcmd.creature_spawn.param.creature', 'chatcmd.creature_spawn.param.creature.desc'),
	(3, 1, 2, 0, 50, 'chatcmd.creature_spawn.param.amount', 'chatcmd.creature_spawn.param.amount.desc'),
	(3, 2, 9, 1, 50, 'chatcmd.creature_spawn.param.modifiers', 'chatcmd.creature_spawn.param.modifiers.desc')
AS new ON DUPLICATE KEY UPDATE `value_kind` = new.`value_kind`, `is_optional` = new.`is_optional`, `role_level` = new.`role_level`, `name_key` = new.`name_key`, `description_key` = new.`description_key`;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.black_bear.name', 'enUS', 'Black Bear'),
	('creature.black_cat.name', 'enUS', 'Black Cat'),
	('creature.black_widow_spider.name', 'enUS', 'Black Widow Spider'),
	('creature.dire_wolf.name', 'enUS', 'Dire Wolf'),
	('chatcmd.creature_spawn.desc', 'enUS', 'Spawn creatures beside you. They never respawn.'),
	('chatcmd.creature_spawn.param.creature', 'enUS', 'creature'),
	('chatcmd.creature_spawn.param.creature.desc', 'enUS', 'A creature''s id or internal name.'),
	('chatcmd.creature_spawn.param.amount', 'enUS', 'amount'),
	('chatcmd.creature_spawn.param.amount.desc', 'enUS', 'How many, 1 to 50.'),
	('chatcmd.creature_spawn.param.modifiers', 'enUS', 'modifiers'),
	('chatcmd.creature_spawn.param.modifiers.desc', 'enUS', 'on lets each roll a modifier; off by default.'),
	('chatcmd.creature_spawn.ok', 'enUS', 'Spawned {0} {1}.'),
	('chatcmd.creature_spawn.fail.creature', 'enUS', 'No creature has that id or name.'),
	('chatcmd.creature_spawn.fail.room', 'enUS', 'No free tile near you, or the map is full.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
