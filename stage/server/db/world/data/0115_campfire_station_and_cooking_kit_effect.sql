-- release: 0.4.0-alpha
-- content sha256: PENDING
-- content sha256 (name form): PENDING
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one; PENDING because the model gains a category, a table and an item-effect kind,
-- which changes the hash and the file cannot know it before a server builds the model - a later no-op migration
-- states it, the 0028 / 0100 / 0113 precedent)
-- HB-0660 (user, 2026-10-19): a reusable Cooking Kit places a campfire, the first placeable game object. The tables
-- are the model's (world_model.cpp: gameobjects.category 6 station, gameobject_stations, item_effects kind 14
-- places_gameobject); this seeds them:
--   gameobjects 1038 campfire: category 6 station, display_id 1038 (the first of the campfire's eight animation frames,
--     1038-1045 on sprites/objects/04; a catalog id equals its display id, as for the rocks in 0112), no_see_through 1
--     (a fire is too low to hide a player, as the rocks of 0113).
--   gameobject_footprints: the campfire BLOCKS its own tile (PM ruling 2026-10-19: it blocks movement like other objects).
--   gameobject_use_rules: usable by anyone (no faction, no level, no item) from an adjacent tile (range 1). No
--     gameobject_dialog row: a station window comes from its station_type (gameobject_dialog_kind::cooking_station),
--     it is not stored.
--   gameobject_stations: station_type 1 cooking.
--   item_effects 71 places_campfire: kind 14 places_gameobject, trigger 1 on_item_use, gameobject_id = the campfire (1038),
--     lifetime_seconds = 300 (5 minutes, user 2026-10-19); value_min / value_max 0 (HB-0665 named columns).
-- The cooking_kit ITEM is seeded by 0117_cooking_items.sql: it names item_effects 71 through effect_id1. Re-running converges: every row is merged by its key.

INSERT INTO `gameobjects` (`id`, `display_id`, `no_see_through`, `category`) VALUES
	(1038, 1038, 1, 6) AS new
ON DUPLICATE KEY UPDATE `display_id` = new.`display_id`, `no_see_through` = new.`no_see_through`,
	`category` = new.`category`;

INSERT IGNORE INTO `gameobject_footprints` (`gameobject_id`, `dx`, `dy`) VALUES
	(1038, 0, 0);

INSERT INTO `gameobject_use_rules` (`gameobject_id`, `use_range`, `cooldown_seconds`, `min_level`, `faction`, `required_item_id`) VALUES
	(1038, 1, 0, 1, NULL, NULL) AS new
ON DUPLICATE KEY UPDATE `use_range` = new.`use_range`, `cooldown_seconds` = new.`cooldown_seconds`,
	`min_level` = new.`min_level`, `faction` = new.`faction`, `required_item_id` = new.`required_item_id`;

INSERT INTO `gameobject_stations` (`gameobject_id`, `station_type`) VALUES
	(1038, 1) AS new
ON DUPLICATE KEY UPDATE `station_type` = new.`station_type`;

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `gameobject_id`, `lifetime_seconds`, `value_min`, `value_max`, `cooldown_ms`, `mana_cost`) VALUES
	(71, 'places_campfire', 14, 1, 1038, 300, 0, 0, 1000, 0) AS new
ON DUPLICATE KEY UPDATE `effect_name` = new.`effect_name`, `kind` = new.`kind`, `trigger_type` = new.`trigger_type`,
	`gameobject_id` = new.`gameobject_id`, `lifetime_seconds` = new.`lifetime_seconds`,
	`value_min` = new.`value_min`, `value_max` = new.`value_max`, `cooldown_ms` = new.`cooldown_ms`,
	`mana_cost` = new.`mana_cost`;
