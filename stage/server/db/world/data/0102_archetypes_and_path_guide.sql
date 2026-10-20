-- release: 0.4.0-alpha
-- content sha256: a22d4a3e14bc3484b12f0bcb1f197563e61d66f069c7a311e0c67e3d00159d3d
-- content sha256 (name form): b5264dd95b3e917e262ec6f15866967678c9a3b1bc1cbfe7de12548d4e421901
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0629 (user, 2026-10-18): character paths. The schema pass adds `archetypes`, `starter_items` and `starter_spells`,
-- widens npc_offerings.kind to 1..8 (8 = path_choice) and adds hb_player characters.archetype_id; this file seeds them.
-- archetypes: 1 all is the creation set (granted_at_creation 1, never offered); 2..7 are the paths the path NPC offers,
-- in sort_order. starter_spells holds each path's spell POOL (PM decision C3), by spell_name from the HB-0632 audit:
-- Support = its 13 support spells, Mage = its 33 damage spells. No utility spell is in either pool (the category
-- column still lumps utility in with support, so it is not used). Mage (3) and Support (4) carry
-- grants_qualifying_spells 1: at confirm grant the pool spells whose requirements are met, else the lowest tier.
-- Names reuse the archetype.<code>.name keys the creation
-- presets already use; archetype.all.name and archetype.traveler.name are new.
-- starter_items, item ids looked up by item_name: the All set (clothing worn, is_equipped 1; 5 small health potions);
-- the path sets go to the bag only (is_equipped 0, user 2026-10-18). "Mana Potion" is small_mana_potion. Arrows 1000
-- is the per-inventory cap.
-- The path NPC is a PLACEHOLDER: creature 109 path_guide, William's sprite (display 15) as a stand-in, a neutral
-- invulnerable keeper with one path_choice offering. Its spawn on 'default' at (108,77), between the two town pads, is
-- a PLACEHOLDER tile proposed by the server agent: the user picks the real spot, name and art.
-- The path dialog's heading, "Choose your destiny", is NPC dialogue (server content): dialogue.path_guide_path.body.
-- Re-running converges: rows upsert by key; the greeting, offering and spawn are guarded inserts.

INSERT INTO `archetypes` (`id`, `internal_name`, `name_key`, `sort_order`, `granted_at_creation`, `grants_qualifying_spells`) VALUES
	(1, 'all', 'archetype.all.name', 0, 1, 0),
	(2, 'warrior', 'archetype.warrior.name', 10, 0, 0),
	(3, 'mage', 'archetype.mage.name', 20, 0, 1),
	(4, 'support', 'archetype.support.name', 30, 0, 1),
	(5, 'archer', 'archetype.archer.name', 40, 0, 0),
	(6, 'battlemage', 'archetype.battlemage.name', 50, 0, 0),
	(7, 'traveler', 'archetype.traveler.name', 60, 0, 0)
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `name_key` = new.`name_key`,
	`sort_order` = new.`sort_order`, `granted_at_creation` = new.`granted_at_creation`,
	`grants_qualifying_spells` = new.`grants_qualifying_spells`;

INSERT INTO `starter_items` (`archetype_id`, `item_id`, `count`, `is_equipped`)
SELECT * FROM (
	SELECT a.`id` AS `archetype_id`, i.`id` AS `item_id`, s.`count` AS `count`, s.`is_equipped` AS `is_equipped`
	FROM (
		SELECT 'all' AS `archetype`, 'shoes' AS `item`, 1 AS `count`, 1 AS `is_equipped`
		UNION ALL SELECT 'all', 'knee_trousers', 1, 1
		UNION ALL SELECT 'all', 'sleeved_shirt', 1, 1
		UNION ALL SELECT 'all', 'small_health_potion', 5, 0
		UNION ALL SELECT 'warrior', 'short_sword', 1, 0
		UNION ALL SELECT 'mage', 'dagger', 1, 0
		UNION ALL SELECT 'mage', 'small_mana_potion', 5, 0
		UNION ALL SELECT 'support', 'dagger', 1, 0
		UNION ALL SELECT 'support', 'small_mana_potion', 5, 0
		UNION ALL SELECT 'archer', 'primitive_short_bow', 1, 0
		UNION ALL SELECT 'archer', 'arrows', 1000, 0
		UNION ALL SELECT 'battlemage', 'primitive_battle_staff', 1, 0
		UNION ALL SELECT 'traveler', 'dagger', 1, 0
		UNION ALL SELECT 'traveler', 'small_mana_potion', 5, 0
	) AS s
	JOIN `archetypes` a ON a.`internal_name` = s.`archetype`
	JOIN `items` i ON i.`item_name` = s.`item`
) AS n
ON DUPLICATE KEY UPDATE `count` = n.`count`, `is_equipped` = n.`is_equipped`;

INSERT INTO `starter_spells` (`archetype_id`, `spell_id`)
SELECT * FROM (
	SELECT a.`id` AS `archetype_id`, s.`id` AS `spell_id`
	FROM `archetypes` a
	JOIN `spells` s ON (a.`internal_name` = 'support' AND s.`spell_name` IN ('heal', 'create_food', 'stamina_recovery',
			'defense_shield', 'arrow_protection', 'great_heal', 'great_stamina_recovery', 'cure', 'magic_protection',
			'greater_defense_shield', 'berserk', 'resurrection', 'absolute_magic_protection'))
		OR (a.`internal_name` = 'mage' AND s.`spell_name` IN ('magic_missile', 'stamina_drain', 'energy_bolt', 'fire_ball',
			'poison', 'tremor', 'fire_strike', 'lightning_arrow', 'triple_energy_bolt', 'fire_wall', 'lightning',
			'chill_wind', 'fire_field', 'poison_cloud', 'lightning_bolt', 'mass_poison', 'spike_field', 'ice_storm',
			'ice_strike', 'mass_lightning_arrow', 'energy_strike', 'mass_fire_strike', 'mass_chill_wind',
			'earthworm_strike', 'armor_break', 'bloody_shock_wave', 'mass_ice_strike', 'cloud_kill', 'lightning_strike',
			'meteor_strike', 'mass_magic_missile', 'blizzard', 'earth_shock_wave'))
) AS n
ON DUPLICATE KEY UPDATE `spell_id` = n.`spell_id`;

INSERT INTO `creatures` (`id`, `display_id`, `internal_name`, `hp_min`, `hp_max`, `mp_min`, `mp_max`, `damage_min`, `damage_max`, `defense_min`, `defense_max`, `experience_min`, `experience_max`, `gold_min`, `gold_max`, `sight_range`, `attack_range`, `chase_distance`, `wander_distance`, `is_aggressive`, `faction`, `invulnerable`, `interactable`, `modifier_chance_percent`, `move_delay_ms`, `walk_ms`, `attack_delay_ms`, `regen_time`, `regen_percent`, `regen_tick`) VALUES
	(109, 15, 'path_guide', 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 5000, 0, 5000, 10000, 0.01e0, 1000)
AS new ON DUPLICATE KEY UPDATE `display_id` = new.`display_id`, `internal_name` = new.`internal_name`, `hp_min` = new.`hp_min`, `hp_max` = new.`hp_max`, `mp_min` = new.`mp_min`, `mp_max` = new.`mp_max`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense_min` = new.`defense_min`, `defense_max` = new.`defense_max`, `experience_min` = new.`experience_min`, `experience_max` = new.`experience_max`, `gold_min` = new.`gold_min`, `gold_max` = new.`gold_max`, `sight_range` = new.`sight_range`, `attack_range` = new.`attack_range`, `chase_distance` = new.`chase_distance`, `wander_distance` = new.`wander_distance`, `is_aggressive` = new.`is_aggressive`, `faction` = new.`faction`, `invulnerable` = new.`invulnerable`, `interactable` = new.`interactable`, `modifier_chance_percent` = new.`modifier_chance_percent`, `move_delay_ms` = new.`move_delay_ms`, `walk_ms` = new.`walk_ms`, `attack_delay_ms` = new.`attack_delay_ms`, `regen_time` = new.`regen_time`, `regen_percent` = new.`regen_percent`, `regen_tick` = new.`regen_tick`;

INSERT INTO `npc_greetings` (`creature_id`, `internal_name`)
	SELECT c.`id`, 'path_guide_greet_1' FROM `creatures` c WHERE c.`internal_name` = 'path_guide'
	  AND NOT EXISTS (SELECT 1 FROM `npc_greetings` g WHERE g.`internal_name` = 'path_guide_greet_1');

INSERT INTO `npc_offerings` (`creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `sort_order`)
	SELECT c.`id`, 8, NULL, NULL, NULL, 0 FROM `creatures` c WHERE c.`internal_name` = 'path_guide'
	  AND NOT EXISTS (SELECT 1 FROM `npc_offerings` o WHERE o.`creature_id` = c.`id` AND o.`kind` = 8);

INSERT INTO `creature_spawns` (`creature_id`, `map_id`, `point_x`, `point_y`, `range_x`, `range_y`, `range_width`, `range_height`, `spawn_limit`, `respawn_delay_ms`, `facing`, `active`)
	SELECT c.`id`, m.`id`, 108, 77, 0, 0, 0, 0, 1, 5000, 4, 1
	FROM `maps` m, `creatures` c
	WHERE m.`internal_name` = 'default' AND c.`internal_name` = 'path_guide'
	  AND NOT EXISTS (SELECT 1 FROM `creature_spawns` s WHERE s.`map_id` = m.`id` AND s.`creature_id` = c.`id`);

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('archetype.all.name', 'enUS', 'All'),
	('archetype.traveler.name', 'enUS', 'Traveler'),
	('creature.path_guide.name', 'enUS', 'Path Guide'),
	('creature.path_guide.role', 'enUS', 'Guide of Paths'),
	('dialogue.path_guide_greet_1.body', 'enUS', 'Every traveler walks a path. Choose yours, and I will see you equipped for the road.'),
	('dialogue.path_guide_path.body', 'enUS', 'Choose your destiny')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
