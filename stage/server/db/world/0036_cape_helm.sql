-- release: 0.0.1-alpha
-- world.db schema v36: a Cape (back slot) and a Wizard Hat (head slot) - armor pieces that show on the
-- character AND on the head portrait, so the portrait's helm/cape/chest compositing can be verified. Enum
-- codes (item_type armor, item_sub_type cape/hat, material cloth, equip_position back/head) live in
-- projects/shared/game/item.h.
INSERT INTO items
	(id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack, defense, sex_restriction)
VALUES
	(15, 'cape',       126, 12, 4, 2, 8, 1, 1, 3, 0),  -- back slot (12), cloth, armor, sub_type cape (8)
	(16, 'wizard_hat', 248,  1, 4, 2, 9, 1, 1, 2, 0);  -- head slot (1), cloth, armor, sub_type hat (9)

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('item.cape.name',              'enUS', 'Cape',        strftime('%s', 'now') * 1000),
	('item.cape.description',       'enUS', 'A flowing cloth cape worn across the back.', strftime('%s', 'now') * 1000),
	('item.wizard_hat.name',        'enUS', 'Wizard Hat',  strftime('%s', 'now') * 1000),
	('item.wizard_hat.description', 'enUS', 'A tall pointed hat favored by spellcasters.', strftime('%s', 'now') * 1000);
