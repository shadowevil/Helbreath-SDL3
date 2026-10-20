-- release: 0.4.0-alpha
-- content sha256: a4c2db89a4ad1563e3eb268091a29b18b436897a90d233ad91bc22000deaa473
-- content sha256 (name form): 015e0ffafd48fe76518f40fe69ef80a45a361e96a29c9f7f5b3964a3038f2709
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0638 (user, 2026-10-18): NPC1, a smoke test of new WoW-maker art under our camera. Its art is entities.hba
-- display 87 (internal name npc1; the id was freed when 0090 retired dire_wolf). It has stand (slot 00) and walk
-- (slot 01) art only - no attack, hit or death art - so it is made a town keeper the way path_guide (0102) is:
-- invulnerable 1 (takes no damage, never dies) and interactable 1 (a click opens the dialogue interaction, never a
-- swing), neutral faction 1, not aggressive, wander 0 (stationary). No greeting or offering is authored, so a click
-- shows nothing. Creature id 110 is the next free id after 109 path_guide.
-- internal_name 'npc1' is lowercase like every internal name; the user-facing name "NPC1" is the
-- creature.npc1.name localization row, the way every creature is named.
-- Fixed spawn on 'default' at (101,61), facing 1 (north_east; 0-7 clockwise from north), one instance.
-- Re-running converges: the creature upserts by id; the spawn is a guarded insert.

INSERT INTO `creatures` (`id`, `display_id`, `internal_name`, `hp_min`, `hp_max`, `mp_min`, `mp_max`, `damage_min`, `damage_max`, `defense_min`, `defense_max`, `experience_min`, `experience_max`, `gold_min`, `gold_max`, `sight_range`, `attack_range`, `chase_distance`, `wander_distance`, `is_aggressive`, `faction`, `invulnerable`, `interactable`, `modifier_chance_percent`, `move_delay_ms`, `walk_ms`, `attack_delay_ms`, `regen_time`, `regen_percent`, `regen_tick`) VALUES
	(110, 87, 'npc1', 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 5000, 0, 5000, 10000, 0.01e0, 1000)
AS new ON DUPLICATE KEY UPDATE `display_id` = new.`display_id`, `internal_name` = new.`internal_name`, `hp_min` = new.`hp_min`, `hp_max` = new.`hp_max`, `mp_min` = new.`mp_min`, `mp_max` = new.`mp_max`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense_min` = new.`defense_min`, `defense_max` = new.`defense_max`, `experience_min` = new.`experience_min`, `experience_max` = new.`experience_max`, `gold_min` = new.`gold_min`, `gold_max` = new.`gold_max`, `sight_range` = new.`sight_range`, `attack_range` = new.`attack_range`, `chase_distance` = new.`chase_distance`, `wander_distance` = new.`wander_distance`, `is_aggressive` = new.`is_aggressive`, `faction` = new.`faction`, `invulnerable` = new.`invulnerable`, `interactable` = new.`interactable`, `modifier_chance_percent` = new.`modifier_chance_percent`, `move_delay_ms` = new.`move_delay_ms`, `walk_ms` = new.`walk_ms`, `attack_delay_ms` = new.`attack_delay_ms`, `regen_time` = new.`regen_time`, `regen_percent` = new.`regen_percent`, `regen_tick` = new.`regen_tick`;

INSERT INTO `creature_spawns` (`creature_id`, `map_id`, `point_x`, `point_y`, `range_x`, `range_y`, `range_width`, `range_height`, `spawn_limit`, `respawn_delay_ms`, `facing`, `active`)
	SELECT c.`id`, m.`id`, 101, 61, 0, 0, 0, 0, 1, 5000, 1, 1
	FROM `maps` m, `creatures` c
	WHERE m.`internal_name` = 'default' AND c.`internal_name` = 'npc1'
	  AND NOT EXISTS (SELECT 1 FROM `creature_spawns` s WHERE s.`map_id` = m.`id` AND s.`creature_id` = c.`id`);

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.npc1.name', 'enUS', 'NPC1')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
