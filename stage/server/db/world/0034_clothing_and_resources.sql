-- release: 0.0.1-alpha
-- world.db schema v34: the first CLOTHING garments + the first RESOURCE drops, plus the per-item sex
-- restriction that gates gender-locked garments (the Skirt is female-only). Enum codes (item_type
-- clothing/resource, item_sub_type feet/shirt/leggings, material_type cloth/leather, sex_requirement)
-- live in projects/shared/game/item.h - the single source of truth shared by client and server.

-- sex restriction: sex_requirement enum (0 = any, 1 = male-only, 2 = female-only). Every existing item is
-- unisex (0). The server rejects a wrong-sex equip and the client blocks it up front (the flag rides the
-- item cache). Numbered (appearance sex + 1) so the wearable check is a simple compare.
ALTER TABLE items ADD COLUMN sex_restriction INTEGER NOT NULL DEFAULT 0;

-- CLOTHING (item_type 5): worn garments that, like armor, may carry a small defense value. Footwear anchors
-- to the leggings/boots slot (equip_position 5), the shirt to the arms/shirt slot (3), leg garments to the
-- pants/leggings slot (4). Made of leather (5, footwear) or cloth (4). Unisex except the female-only Skirt.
INSERT INTO items
	(id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack, defense, sex_restriction)
VALUES
	(4, 'shoes',         142, 5, 5, 5, 4, 1, 1, 1, 0),
	(5, 'longboots',     143, 5, 5, 5, 4, 1, 1, 2, 0),
	(6, 'shirt',         144, 3, 4, 5, 5, 1, 1, 1, 0),
	(7, 'trousers',      150, 4, 4, 5, 6, 1, 1, 2, 0),
	(8, 'knee_trousers', 151, 4, 4, 5, 6, 1, 1, 1, 0),
	(9, 'skirt',         157, 4, 4, 5, 6, 1, 1, 1, 2);

-- RESOURCE (item_type 6): crafting / loot materials - not worn (equip_position 0), no material or sub-type
-- yet (0), stackable to 100. Slime Jelly is the first slime drop; Mushrooms the first forage drop.
INSERT INTO items
	(id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack, defense, sex_restriction)
VALUES
	(10, 'slime_jelly', 79,  0, 0, 6, 0, 0, 100, 0, 0),
	(11, 'mushrooms',   268, 0, 0, 6, 0, 0, 100, 0, 0);

-- localized names + descriptions, authored into the unified localization table (key 'item.<name>.<field>').
INSERT INTO localization (key, locale, text, date_updated) VALUES
	('item.shoes.name',                'enUS', 'Shoes',           strftime('%s', 'now') * 1000),
	('item.shoes.description',         'enUS', 'A simple pair of leather shoes.', strftime('%s', 'now') * 1000),
	('item.longboots.name',            'enUS', 'Longboots',       strftime('%s', 'now') * 1000),
	('item.longboots.description',     'enUS', 'Sturdy leather boots that reach the knee.', strftime('%s', 'now') * 1000),
	('item.shirt.name',                'enUS', 'Shirt',           strftime('%s', 'now') * 1000),
	('item.shirt.description',         'enUS', 'A plain cloth shirt.', strftime('%s', 'now') * 1000),
	('item.trousers.name',             'enUS', 'Trousers',        strftime('%s', 'now') * 1000),
	('item.trousers.description',      'enUS', 'A pair of cloth trousers.', strftime('%s', 'now') * 1000),
	('item.knee_trousers.name',        'enUS', 'Knee Trousers',   strftime('%s', 'now') * 1000),
	('item.knee_trousers.description', 'enUS', 'Short cloth trousers cut at the knee.', strftime('%s', 'now') * 1000),
	('item.skirt.name',                'enUS', 'Skirt',           strftime('%s', 'now') * 1000),
	('item.skirt.description',         'enUS', 'A light cloth skirt worn by women.', strftime('%s', 'now') * 1000),
	('item.slime_jelly.name',          'enUS', 'Slime Jelly',     strftime('%s', 'now') * 1000),
	('item.slime_jelly.description',   'enUS', 'A blob of translucent jelly left behind by a slain slime.', strftime('%s', 'now') * 1000),
	('item.mushrooms.name',            'enUS', 'Mushrooms',       strftime('%s', 'now') * 1000),
	('item.mushrooms.description',     'enUS', 'A cluster of edible wild mushrooms.', strftime('%s', 'now') * 1000);
