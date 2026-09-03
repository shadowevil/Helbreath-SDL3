-- release: 0.0.1-alpha
-- world.db schema v27: the third item - the Small Health Potion (the first consumable, adds to the
-- items from 0023/0024). display_id 33 = the small-health-potion model (client display catalog). Not
-- worn (equip_position 0), made of glass (material 3), a consumable (item_type 3) of sub-type potion
-- (3); NOT equippable, stacks to 50. On use it runs the heal effect (effect_id 1) for 5-35 HP
-- (effect_value1/2), triggered on_use (effect_type 1), and one drink destroys one unit (max_usage 1).
-- Enum codes live in projects/shared/game/item.h (the single source of truth).
INSERT INTO items
	(id, item_name, display_id, equip_position, material_type, item_type, item_sub_type, is_equippable, max_stack,
	 effect_id, effect_value1, effect_value2, effect_type, max_usage)
VALUES
	(3, 'small_health_potion', 33, 0, 3, 3, 3, 0, 50, 1, 5, 35, 1, 1);

INSERT INTO item_localization (item_id, field, locale, text, date_updated) VALUES
	(3, 0, 'enUS', 'Small Health Potion', strftime('%s', 'now') * 1000),
	(3, 1, 'enUS', 'A small vial of red liquid that restores a little health when drunk.', strftime('%s', 'now') * 1000);
