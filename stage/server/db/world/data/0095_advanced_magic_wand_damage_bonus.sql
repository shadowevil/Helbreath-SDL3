-- release: 0.4.0-alpha
-- content sha256: dc56128f61c8690fecc87685c9b28d3470f75d938fa5a1465b66bbf2a88cd949
-- content sha256 (name form): fe5ed976addd988d4eae543ffc20a426f9b28e124af35ef92a83fe3c5f8887b4
-- HB-0615: the Advanced Magic Wands were meant to add 5, 10 and 15% spell damage (HB-0585 ruling). 0084 put that into
-- the wands' hit dice (2-9 / 2-10 / 2-11) and gave them only mana save, so no tooltip listed it and spells never got it.
-- The game already has the effect: item_effects kind 3 magic_damage_bonus (on_cast), rows 9 (+10) and 10 (+15), which
-- no item used. This adds the missing +5 beside them and puts the three in each wand's second effect slot.
--   item_effects 67 magic_damage_bonus_5: kind 3, on_cast (2), value 5..5, no cooldown (rows 9 and 10's shape).
--   items.effect_id2: 97 advanced_magic_wand (MS10) -> 67 (+5); 112 advanced_magic_wand_ms20 -> 9 (+10);
--     113 advanced_magic_wand_ms30 -> 10 (+15). effect_id1 (mana save 5/6/7 as 0084 set) and the dice stay.
-- Re-running converges: the row upserts and the UPDATEs restate fixed values.

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`) VALUES
	(67, 'magic_damage_bonus_5', 3, 2, 5, 5, 0)
AS n ON DUPLICATE KEY UPDATE
	`effect_name` = n.`effect_name`,
	`kind` = n.`kind`,
	`trigger_type` = n.`trigger_type`,
	`value_min` = n.`value_min`,
	`value_max` = n.`value_max`,
	`cooldown_ms` = n.`cooldown_ms`;

UPDATE `items` SET `effect_id2` = 67 WHERE `id` = 97;
UPDATE `items` SET `effect_id2` = 9 WHERE `id` = 112;
UPDATE `items` SET `effect_id2` = 10 WHERE `id` = 113;
