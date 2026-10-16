-- release: 0.4.0-alpha
-- content sha256: 1b32068dd2bdd84a34136dcc3b6b7f4162c7ab39627c6fc0cacbe07d3a5cbc75
-- content sha256 (name form): 5a4e6b2181ed38ba2c97353c96c63101b3e030254c1b258cb76497791b5e3e7a
-- HB-0616: the Dark Mage Master Wand (item 99) was meant to be a 15-25% upgrade of the Dark Mage Magic Wand "applied to
-- magic damage" (HB-0585), but 0084 gave it only a price rise and mana save 34. User ruling 2026-10-15: it should be
-- 20% spell damage and MS30. Same ticket, user ruling 2026-10-15: "Dark Mage Magic Wand should have
-- Wizard Damage 10% and MS.20" (the MS is implied in the Dark Mage wand names, which stay). Same shape as 0095, which put
-- +5 / +10 / +15 on the Advanced wands from rows 67 / 9 / 10.
--   item_effects 68 magic_damage_bonus_20: kind 3, on_cast (2), value 20..20, no cooldown (rows 67, 9 and 10's shape).
--   items 99: effect_id1 50 mana_save_34 -> 7 mana_save_30; effect_id2 0 -> 68 (+20). Dice, price and the rest stay.
--   items 98: effect_id1 49 mana_save_28 -> 6 mana_save_20; effect_id2 0 -> 9 magic_damage_bonus_10 (+10). Rest stays.
--   Rows 49 and 50 stay (append-only), now used by nothing.
-- Re-running converges: the row upsert and the UPDATEs restate fixed values.

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`) VALUES
	(68, 'magic_damage_bonus_20', 3, 2, 20, 20, 0)
AS n ON DUPLICATE KEY UPDATE
	`effect_name` = n.`effect_name`,
	`kind` = n.`kind`,
	`trigger_type` = n.`trigger_type`,
	`value_min` = n.`value_min`,
	`value_max` = n.`value_max`,
	`cooldown_ms` = n.`cooldown_ms`;

UPDATE `items` SET `effect_id1` = 7, `effect_id2` = 68 WHERE `id` = 99;
UPDATE `items` SET `effect_id1` = 6, `effect_id2` = 9 WHERE `id` = 98;
