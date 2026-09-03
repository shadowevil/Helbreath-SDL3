-- release: 0.0.1-alpha
-- world.db schema v24: the second item - the Wooden Shield (adds to the items defined in 0023).
-- display_id 22 = the 'woodshield' model (client display catalog). A left-hand (equip_position 7, the
-- off-hand / shield slot) wood (material 2) armor (item_type 2) of sub-type shield (2); equippable,
-- non-stacking. Enum codes live in projects/shared/game/item.h (the single source of truth).
INSERT INTO items (id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack)
VALUES (2, 'wooden_shield', 22, 7, 2, 2, 2, 1, 1);

INSERT INTO item_localization (item_id, field, locale, text, date_updated) VALUES
	(2, 0, 'enUS', 'Wooden Shield', strftime('%s', 'now') * 1000),
	(2, 1, 'enUS', 'A basic wooden shield.', strftime('%s', 'now') * 1000);
