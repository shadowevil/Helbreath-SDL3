-- release: 0.4.5-alpha
-- HB-0776: the six angel pendants (items 62..67) add +5 to a stat while worn (user ruling 2026-11-09): Geburiel strength,
--   Agiliel dexterity, Raziel magic, Jophiel intelligence, Raphael agility, Ruhiel spirit. Six on_equip item_effects
--   (kinds 52 strength, 54 dexterity, 56 magic, 55 intelligence, 58 agility, 57 spirit; no vitality pendant), each fixed
--   5..5, and each item's effect_id2 points at its own; effect_id1 keeps the summon_pet row (12..17).
--   Raphael's text spoke of a soothing life force; it now describes agility.
-- HB-0488: kinds 47..51 (element absorb) are admitted by the same model change (item_effects.kind CHECK widens to 1..58);
--   no absorb rows are seeded here, they are authored later as item or affix effects.
-- Needs the model change (kinds up to 58), same boot.
-- Ids measured free on 2026-11-09: item_effects 243-248 (DEV max 242); items 62..67 carry effect_id2 = 0.
-- Insert order: effects, then the item updates, then the text.

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `proc_chance`) VALUES
	(243, 'pendant_stat_strength', 52, 4, 5, 5, 1.0000),
	(244, 'pendant_stat_dexterity', 54, 4, 5, 5, 1.0000),
	(245, 'pendant_stat_magic', 56, 4, 5, 5, 1.0000),
	(246, 'pendant_stat_intelligence', 55, 4, 5, 5, 1.0000),
	(247, 'pendant_stat_agility', 58, 4, 5, 5, 1.0000),
	(248, 'pendant_stat_spirit', 57, 4, 5, 5, 1.0000);

UPDATE `items` SET `effect_id2` = 243 WHERE `id` = 62 AND `item_name` = 'pendant_of_geburiel' AND `effect_id1` = 12;
UPDATE `items` SET `effect_id2` = 244 WHERE `id` = 63 AND `item_name` = 'phylactery_of_agiliel' AND `effect_id1` = 13;
UPDATE `items` SET `effect_id2` = 245 WHERE `id` = 64 AND `item_name` = 'kamea_of_raziel' AND `effect_id1` = 14;
UPDATE `items` SET `effect_id2` = 246 WHERE `id` = 65 AND `item_name` = 'icon_of_jophiel' AND `effect_id1` = 15;
UPDATE `items` SET `effect_id2` = 247 WHERE `id` = 66 AND `item_name` = 'talisman_of_raphael' AND `effect_id1` = 16;
UPDATE `items` SET `effect_id2` = 248 WHERE `id` = 67 AND `item_name` = 'amulet_of_ruhiel' AND `effect_id1` = 17;

UPDATE `localization` SET `text` = 'A teardrop amulet of polished amber with a preserved green leaf frozen inside. It hums with a light, restless energy, lending the wearer''s body a graceful, darting nimbleness.' WHERE `key` = 'item.talisman_of_raphael.description' AND `locale` = 'enUS' AND `text` = 'A teardrop amulet of polished amber with a preserved green leaf frozen inside. It continuously channels a soothing life force, accelerating cellular mending.';

-- Tooltip text for kinds 47..58 (absorb kinds too, so a later absorb row never shows a raw key).
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.magic_absorb.description', 'enUS', 'Absorbs {value_min}% of magic damage.'),
	('effect.earth_absorb.description', 'enUS', 'Absorbs {value_min}% of earth damage.'),
	('effect.lightning_absorb.description', 'enUS', 'Absorbs {value_min}% of lightning damage.'),
	('effect.fire_absorb.description', 'enUS', 'Absorbs {value_min}% of fire damage.'),
	('effect.ice_absorb.description', 'enUS', 'Absorbs {value_min}% of ice damage.'),
	('effect.strength_bonus.description', 'enUS', 'Strength +{value_min}.'),
	('effect.vitality_bonus.description', 'enUS', 'Vitality +{value_min}.'),
	('effect.dexterity_bonus.description', 'enUS', 'Dexterity +{value_min}.'),
	('effect.intelligence_bonus.description', 'enUS', 'Intelligence +{value_min}.'),
	('effect.magic_bonus.description', 'enUS', 'Magic +{value_min}.'),
	('effect.spirit_bonus.description', 'enUS', 'Spirit +{value_min}.'),
	('effect.agility_bonus.description', 'enUS', 'Agility +{value_min}.');
