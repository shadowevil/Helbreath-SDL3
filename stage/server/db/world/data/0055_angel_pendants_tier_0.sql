-- release: 0.3.0-alpha
-- HB-0499 (user, 2026-10-13): the six angel pendants back, TIER 0 ONLY. 0040's forge rebuild removed items 31..60
-- that 0033 added; the base six return at new ids 62..67 (display 341..346), neck (equip 6), item_type 2, no mastery
-- (-1), not for sale (-1). effect_id1 is each pendant's summon_pet t0 item_effects row as 0034 mapped it: Geburiel 12,
-- Agiliel 13, Raziel 14, Jophiel 15, Raphael 16, Ruhiel 17 (still in the 0051 baseline). Texts as 0033 wrote them.
INSERT INTO `items` (`id`, `item_name`, `display_id`, `recolor`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `sell_price`, `buy_price`) VALUES
	(62, 'pendant_of_geburiel', 341, 0, 0, 6, 0, 2, 0, 0, 1, 1, 12, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 100, -1),
	(63, 'phylactery_of_agiliel', 342, 0, 0, 6, 0, 2, 0, 0, 1, 1, 13, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 100, -1),
	(64, 'kamea_of_raziel', 343, 0, 0, 6, 0, 2, 0, 0, 1, 1, 14, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 100, -1),
	(65, 'icon_of_jophiel', 344, 0, 0, 6, 0, 2, 0, 0, 1, 1, 15, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 100, -1),
	(66, 'talisman_of_raphael', 345, 0, 0, 6, 0, 2, 0, 0, 1, 1, 16, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 100, -1),
	(67, 'amulet_of_ruhiel', 346, 0, 0, 6, 0, 2, 0, 0, 1, 1, 17, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 100, -1)
AS new ON DUPLICATE KEY UPDATE `item_name` = new.`item_name`, `display_id` = new.`display_id`, `recolor` = new.`recolor`, `color_id` = new.`color_id`, `equip_position` = new.`equip_position`, `material_type` = new.`material_type`, `item_type` = new.`item_type`, `item_sub_type` = new.`item_sub_type`, `ammo_sub_type` = new.`ammo_sub_type`, `is_equippable` = new.`is_equippable`, `max_stack` = new.`max_stack`, `effect_id1` = new.`effect_id1`, `effect_id2` = new.`effect_id2`, `effect_id3` = new.`effect_id3`, `effect_id4` = new.`effect_id4`, `max_usage` = new.`max_usage`, `max_durability` = new.`max_durability`, `damage_min` = new.`damage_min`, `damage_max` = new.`damage_max`, `defense` = new.`defense`, `mastery_id` = new.`mastery_id`, `sex_restriction` = new.`sex_restriction`, `faction_restriction` = new.`faction_restriction`, `sell_price` = new.`sell_price`, `buy_price` = new.`buy_price`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.pendant_of_geburiel.name', 'enUS', 'Pendant of Geburiel'),
	('item.pendant_of_geburiel.description', 'enUS', 'A heavy, unyielding iron disc engraved with a square sigil. It radiates a warm, pulsing weight, making the wearer''s muscles feel dense and tireless.'),
	('item.phylactery_of_agiliel.name', 'enUS', 'Phylactery of Agiliel'),
	('item.phylactery_of_agiliel.description', 'enUS', 'A slender silver locket containing a feather that never settles. It shifts gravity slightly around the wearer''s hands, making reflexes blindingly fast.'),
	('item.kamea_of_raziel.name', 'enUS', 'Kamea of Raziel'),
	('item.kamea_of_raziel.description', 'enUS', 'A flawless obsidian prism etched with shifting, luminescent glyphs. It hums with cosmic resonance, granting deeper insight into the fabric of raw ether.'),
	('item.icon_of_jophiel.name', 'enUS', 'Icon of Jophiel'),
	('item.icon_of_jophiel.description', 'enUS', 'A golden cameo featuring a blindfolded face of absolute peace. Wearing it clears all mental fog, allowing the mind to calculate complex patterns instantly.'),
	('item.talisman_of_raphael.name', 'enUS', 'Talisman of Raphael'),
	('item.talisman_of_raphael.description', 'enUS', 'A teardrop amulet of polished amber with a preserved green leaf frozen inside. It continuously channels a soothing life force, accelerating cellular mending.'),
	('item.amulet_of_ruhiel.name', 'enUS', 'Amulet of Ruhiel'),
	('item.amulet_of_ruhiel.description', 'enUS', 'A translucent moonstone pendant that shimmers with an internal, aurora-like mist. It stabilizes the wearer''s inner essence, amplifying willpower and psychic fortitude.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
