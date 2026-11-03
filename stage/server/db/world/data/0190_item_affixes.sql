-- release: 0.4.5-alpha
-- HB-0840: item affixes. A weapon, armor piece or shield may carry ONE prefix or suffix, rolled once from its item's affix store at
--   drop or creation (rarest first, the first success wins), or placed by /createitem --affix. Plan: .claude/design/plans/item_affixes.md;
--   contract: .claude/design/plans/item_affixes_contracts.md sect. F and S (seed: S.9). Rows the schema models carry: affixes
--   (effect_id), item_effects.proc_chance, affix_stores, affix_store_entries, items.affix_store_id.
-- Affixes are FIXED (user rule, 2026-11-03: "if we want another affix of the same but with higher or lower values, it would be a new
--   affix") and each points at its own item_effects row (user, 2026-11-03: "Yes, dedicated effect rows"; F.9). The effect holds what
--   the affix does; a copy stores only the affix id; editing the effect row changes every copy at once. The tooltip line is the
--   effect's own description (effect.<kind key>.description), so an affix has a name and no description of its own.
-- Adds: item_effects 99-108, affix_<internal_name>, one per affix and used by no item type; affixes 1-10 (sharp, ancient, poisonous,
--   critical, agile, mana_save, strong, accuracy, evasion, absorption) on them; store 1 weapon_common (ancient 0.01, critical 0.05,
--   agile 0.05, sharp 0.10, poisonous 0.30), on long_sword (4) and dagger (2) (user, 2026-11-03); the enUS affix names; the
--   description of each new item_effect kind 27-31, which every kind carries (check_server_lang_keys.py).
-- The numbers are PLACEHOLDERS for the user to tune on live rows: each is the midpoint, halves rounded up, of the first band the
--   tiered draft gave it. Poisonous: status 6 poison for 7 seconds, 1-3 damage per tick (each tick rolls in it), proc_chance 0.1300
--   per landed hit. The rest carry one fixed value (value_min = value_max): sharp 1 and ancient 4 damage, critical +1 strike, agile
--   7% faster, mana_save 5% less mana (its own row, never mana_save_5), strong 15% durability, accuracy +5 hit ratio, evasion +5
--   dodge, absorption 3%. Names: Poisonous (D1), Critical (D2) and Agile (D3) are the user's; Ancient is a flat damage bonus like
--   Sharp with a higher value. Mana Converting and Righteous wait for their systems.
-- Classes (user, 2026-11-03): Poisonous is melee only (1); every other weapon affix also admits bows (9); Strong and Accuracy add
--   the ranged bit to their armor and shield bits (15, 11). Bow poison is a future arrow effect, not an affix.
-- Tints are existing appearance_colors usage-6 rows: 24 gold, 26 green, 25 red, 28 aqua, 22 indigo, 27 grey; 0 = the affix has none.
-- New magic values: affixes.affix_kind 1 prefix, 2 suffix; affixes.item_classes bits 1 weapon (melee), 2 armor, 4 shield, 8 ranged
--   (bow); item_effects.kind 27 weapon_damage_bonus, 28 poison_on_hit, 29 critical_strike_capacity, 30 attack_speed_percent,
--   31 durability_percent; item_effects.proc_chance a DECIMAL(5,4) fraction 0-1, below 1 only on an on_attack row;
--   affix_store_entries.roll_chance a DECIMAL(5,4) fraction 0-1.
-- Every row upserts by its key: a re-run would put each row back to these values, undoing any tuning. A migration runs once, so
--   it never re-runs. The two items are set only while they carry no store.
INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `status_effect_id`, `lifetime_seconds`, `value_min`, `value_max`, `proc_chance`) VALUES
	(99, 'affix_sharp', 27, 4, NULL, NULL, 1, 1, 1.0000),
	(100, 'affix_ancient', 27, 4, NULL, NULL, 4, 4, 1.0000),
	(101, 'affix_poisonous', 28, 5, 6, 7, 1, 3, 0.1300),
	(102, 'affix_critical', 29, 4, NULL, NULL, 1, 1, 1.0000),
	(103, 'affix_agile', 30, 4, NULL, NULL, 7, 7, 1.0000),
	(104, 'affix_mana_save', 4, 2, NULL, NULL, 5, 5, 1.0000),
	(105, 'affix_strong', 31, 4, NULL, NULL, 15, 15, 1.0000),
	(106, 'affix_accuracy', 15, 4, NULL, NULL, 5, 5, 1.0000),
	(107, 'affix_evasion', 16, 4, NULL, NULL, 5, 5, 1.0000),
	(108, 'affix_absorption', 19, 4, NULL, NULL, 3, 3, 1.0000)
AS new ON DUPLICATE KEY UPDATE `effect_name` = new.`effect_name`, `kind` = new.`kind`, `trigger_type` = new.`trigger_type`,
	`status_effect_id` = new.`status_effect_id`, `lifetime_seconds` = new.`lifetime_seconds`, `value_min` = new.`value_min`,
	`value_max` = new.`value_max`, `proc_chance` = new.`proc_chance`;
INSERT INTO `affixes` (`id`, `internal_name`, `affix_kind`, `item_classes`, `effect_id`, `color_id`, `price_flat`, `price_multiplier_pct`) VALUES
	(1, 'sharp', 1, 9, 99, 0, 0, 120),
	(2, 'ancient', 1, 9, 100, 24, 0, 200),
	(3, 'poisonous', 1, 1, 101, 26, 0, 150),
	(4, 'critical', 1, 9, 102, 25, 0, 150),
	(5, 'agile', 1, 9, 103, 28, 0, 150),
	(6, 'mana_save', 2, 9, 104, 22, 0, 130),
	(7, 'strong', 1, 15, 105, 27, 0, 120),
	(8, 'accuracy', 2, 11, 106, 0, 0, 115),
	(9, 'evasion', 2, 2, 107, 0, 0, 115),
	(10, 'absorption', 2, 6, 108, 0, 0, 125)
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `affix_kind` = new.`affix_kind`, `item_classes` = new.`item_classes`,
	`effect_id` = new.`effect_id`, `color_id` = new.`color_id`, `price_flat` = new.`price_flat`,
	`price_multiplier_pct` = new.`price_multiplier_pct`;
INSERT INTO `affix_stores` (`id`, `internal_name`) VALUES
	(1, 'weapon_common')
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`;
INSERT INTO `affix_store_entries` (`store_id`, `affix_id`, `roll_chance`) VALUES
	(1, 2, 0.0100),
	(1, 4, 0.0500),
	(1, 5, 0.0500),
	(1, 1, 0.1000),
	(1, 3, 0.3000)
AS new ON DUPLICATE KEY UPDATE `roll_chance` = new.`roll_chance`;
UPDATE `items` SET `affix_store_id` = 1 WHERE `id` IN (2, 4) AND `item_name` IN ('dagger', 'long_sword') AND `affix_store_id` IS NULL;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('affix.sharp.name', 'enUS', 'Sharp'),
	('affix.ancient.name', 'enUS', 'Ancient'),
	('affix.poisonous.name', 'enUS', 'Poisonous'),
	('affix.critical.name', 'enUS', 'Critical'),
	('affix.agile.name', 'enUS', 'Agile'),
	('affix.mana_save.name', 'enUS', 'of Mana Save'),
	('affix.strong.name', 'enUS', 'Strong'),
	('affix.accuracy.name', 'enUS', 'of Accuracy'),
	('affix.evasion.name', 'enUS', 'of Evasion'),
	('affix.absorption.name', 'enUS', 'of Absorption'),
	('effect.weapon_damage_bonus.description', 'enUS', 'Adds {value_min} damage.'),
	('effect.poison_on_hit.description', 'enUS', '{chance}% chance on hit to inflict {status} for {seconds} seconds, dealing {value_min}-{value_max} damage per tick.'),
	('effect.critical_strike_capacity.description', 'enUS', 'Critical strike capacity +{value_min}.'),
	('effect.attack_speed_percent.description', 'enUS', 'Attacks {value_min}% faster.'),
	('effect.durability_percent.description', 'enUS', 'Maximum durability +{value_min}%.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
