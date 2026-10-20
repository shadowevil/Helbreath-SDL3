-- release: 0.4.0-alpha
-- content sha256: d45a8269be68b02c924ac3d9cee45c758a68f5ff3521c8f07603b10e9bb6072a
-- content sha256 (name form): fc8ef0793e762cf8ee4238ac11198b1a2263c1f6a0f17d6c6952e4797cb6f7b8
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0643 (user, 2026-10-19): the Staff of Resurrection is the only source of the Resurrection spell. Wielding it
-- grants the spell; taking it off revokes it. New code in shared/game/item.h: item_effect 13
-- grants_spell_while_equipped (trigger 4 on_equip; value_min = value_max = the spells.id granted). The model widens
-- item_effects.kind to 1-13 in the same change (the 1-12 range retired).
-- item_effects 70 grant_resurrection_while_equipped: kind 13, trigger 4, value_min = value_max = Resurrection, looked
-- up by spell_name so the id is never hard-coded here; no cooldown, no mana.
-- Item 134 (Item Forge doc 0134, explicit id per HB-0639): a one-handed (equip 8 right_hand, as the forge states) wood
-- weapon of sub-type 12 (the staff and wand family) training Staff and Wand (mastery 6), damage 4-12, durability
-- 1200, display 286, value 1300, sellable, bind_type 2, unique (no equipped limit), dyable. It is GM-spawn only:
-- no shop, drop or starter row lists it.
-- Resurrection now asks INT 130 / SPI 80 and is no longer learnable. Its spell shop row stays (user: "Keep
-- greyed"): spells.buyable = 0 already shows it greyed as not for sale, and it is restated here. No starter_spells
-- row may grant it. Players who already know it keep it (player data is not touched).
-- Re-running converges: every row upserts by key, the UPDATE and DELETE are idempotent.

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`, `mana_cost`)
SELECT * FROM (
	SELECT 70 AS `id`, 'grant_resurrection_while_equipped' AS `effect_name`, 13 AS `kind`, 4 AS `trigger_type`,
		s.`id` AS `value_min`, s.`id` AS `value_max`, 0 AS `cooldown_ms`, 0 AS `mana_cost`
	FROM `spells` s WHERE s.`spell_name` = 'resurrection'
) AS n
ON DUPLICATE KEY UPDATE `effect_name` = n.`effect_name`, `kind` = n.`kind`, `trigger_type` = n.`trigger_type`,
	`value_min` = n.`value_min`, `value_max` = n.`value_max`, `cooldown_ms` = n.`cooldown_ms`, `mana_cost` = n.`mana_cost`;

INSERT INTO `items` (`id`, `item_name`, `display_id`, `is_dyable`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `ammo_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `effect_id2`, `effect_id3`, `effect_id4`, `max_usage`, `max_durability`, `damage_min`, `damage_max`, `defense`, `mastery_id`, `sex_restriction`, `faction_restriction`, `unique_equipped_limit`, `is_unique`, `bind_type`, `value`, `is_sellable`) VALUES
	(134, 'staff_of_resurrection', 286, 1, 0, 8, 2, 1, 12, 0, 1, 1, 70, 0, 0, 0, 0, 1200, 4, 12, 0, 6, 0, 0, 0, 1, 2, 1300, 1)
AS n ON DUPLICATE KEY UPDATE
	`item_name` = n.`item_name`,
	`display_id` = n.`display_id`,
	`is_dyable` = n.`is_dyable`,
	`color_id` = n.`color_id`,
	`equip_position` = n.`equip_position`,
	`material_type` = n.`material_type`,
	`item_type` = n.`item_type`,
	`item_sub_type` = n.`item_sub_type`,
	`ammo_sub_type` = n.`ammo_sub_type`,
	`is_equippable` = n.`is_equippable`,
	`max_stack` = n.`max_stack`,
	`effect_id1` = n.`effect_id1`,
	`effect_id2` = n.`effect_id2`,
	`effect_id3` = n.`effect_id3`,
	`effect_id4` = n.`effect_id4`,
	`max_usage` = n.`max_usage`,
	`max_durability` = n.`max_durability`,
	`damage_min` = n.`damage_min`,
	`damage_max` = n.`damage_max`,
	`defense` = n.`defense`,
	`mastery_id` = n.`mastery_id`,
	`sex_restriction` = n.`sex_restriction`,
	`faction_restriction` = n.`faction_restriction`,
	`unique_equipped_limit` = n.`unique_equipped_limit`,
	`is_unique` = n.`is_unique`,
	`bind_type` = n.`bind_type`,
	`value` = n.`value`,
	`is_sellable` = n.`is_sellable`;

UPDATE `spells` SET `required_int` = 130, `required_spirit` = 80, `learnable` = 0, `buyable` = 0
	WHERE `spell_name` = 'resurrection';

DELETE ss FROM `starter_spells` ss
	JOIN `spells` s ON s.`id` = ss.`spell_id`
	WHERE s.`spell_name` = 'resurrection';

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.grants_spell_while_equipped.description', 'enUS', 'Grants {spell} while wielded.'),
	('item.staff_of_resurrection.name', 'enUS', 'Staff of Resurrection'),
	('item.staff_of_resurrection.description', 'enUS', 'A staff that lets its wielder call the dead back for as long as it is held.')
AS n ON DUPLICATE KEY UPDATE `text` = n.`text`;
