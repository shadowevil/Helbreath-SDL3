-- release: 0.0.1-alpha
-- world.db schema v35: the Gold currency + the first FOOD items (Meat, Bread) and the satiate-hunger use
-- effect they run. Enum codes (item_type currency/food, item_sub_type meat/bread, item_effect satiate_hunger)
-- live in projects/shared/game/item.h - the single source of truth shared by client and server.

-- the satiate-hunger effect (item_effect enum satiate_hunger = 2): restores hunger by a rolled PERCENT in
-- [effect_value1, effect_value2] of the wearer's max hunger. 1000ms cooldown between bites (like the potion).
INSERT INTO item_effects (id, effect_name, cooldown_ms) VALUES (2, 'satiate_hunger', 1000);

-- GOLD (item_type currency = 4): a stacking money item exempt from the bag cap; unlimited stack (-1). Not
-- worn, no material, no effect. The client shows its count with thousands separators (100,000).
INSERT INTO items
	(id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack)
VALUES
	(12, 'gold', 32, 0, 0, 4, 0, 0, -1);

-- FOOD: edible CONSUMABLES (item_type 3) of sub_type food (7), with the specific food carried as the material
-- (meat = 6, bread = 7). They run the satiate-hunger effect on use (effect_id 2, effect_type on_use = 1, one
-- unit consumed per bite = max_usage 1). Not worn, stack to 100. Meat restores 5-15% hunger, Bread 2-12%.
INSERT INTO items
	(id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack,
	 effect_id, effect_value1, effect_value2, effect_type, max_usage)
VALUES
	(13, 'meat',  40, 0, 6, 3, 7, 0, 100, 2, 5, 15, 1, 1),
	(14, 'bread', 39, 0, 7, 3, 7, 0, 100, 2, 2, 12, 1, 1);

-- localized names + descriptions (unified localization table, key 'item.<name>.<field>') + the effect's
-- description template (key 'effect.<name>.description', with {v1}/{v2} the client fills from the item values).
INSERT INTO localization (key, locale, text, date_updated) VALUES
	('item.gold.name',         'enUS', 'Gold',                strftime('%s', 'now') * 1000),
	('item.gold.description',  'enUS', 'Shining gold coins, the coin of the realm.', strftime('%s', 'now') * 1000),
	('item.meat.name',         'enUS', 'Meat',                strftime('%s', 'now') * 1000),
	('item.meat.description',  'enUS', 'A hunk of raw meat.', strftime('%s', 'now') * 1000),
	('item.bread.name',        'enUS', 'Bread',               strftime('%s', 'now') * 1000),
	('item.bread.description', 'enUS', 'A crusty loaf of bread.', strftime('%s', 'now') * 1000),
	('effect.satiate_hunger.description', 'enUS', 'Consuming will satiate hunger for {v1}-{v2}%.', strftime('%s', 'now') * 1000);
