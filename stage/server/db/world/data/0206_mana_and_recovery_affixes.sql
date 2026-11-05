-- release: 0.4.5-alpha
-- HB-0846: Mana Converting and HP / MP / SP recovery (item_affixes_contracts_h.md H.2, H.3.3, H.9). Four attributes, sixteen
--   effect rows (kinds 43..46) and sixteen affixes. Mana Converting (prefix, 1999's own name, armour, shield and boots) returns v% of a
--   surviving blow as MP, v1-7. Health / Mana / Stamina Recovery (suffix) add 7v% to the pool's regen tick, v1-3; v1 also fits
--   boots, v2 and v3 only armour and shield (affixes.item_classes 6 = armor | shield; NULL inherits the attribute's 22).
-- Prices follow H.2.3. NO store entries (the user ruled store rows are hand-authored later); the new affixes come from
--   /createitem --affix until then.
-- Needs the model change (kinds up to 46, item_classes up to 31, affixes.item_classes) and the boots class, same boot.
-- Ids measured free on 2026-11-04: affix_attributes 10-13, item_effects 227-242, affixes 105-120.
-- Insert order: attributes, effects, affixes, localization.

INSERT INTO `affix_attributes` (`id`, `internal_name`, `affix_kind`, `item_classes`, `color_id`) VALUES
	(10, 'mana_converting', 1, 22, 0),
	(11, 'health_recovery', 2, 22, 0),
	(12, 'mana_recovery', 2, 22, 0),
	(13, 'stamina_recovery', 2, 22, 0);

INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `proc_chance`) VALUES
	(227, 'affix_mana_converting_v1', 43, 4, 1, 1, 1.0000),
	(228, 'affix_mana_converting_v2', 43, 4, 2, 2, 1.0000),
	(229, 'affix_mana_converting_v3', 43, 4, 3, 3, 1.0000),
	(230, 'affix_mana_converting_v4', 43, 4, 4, 4, 1.0000),
	(231, 'affix_mana_converting_v5', 43, 4, 5, 5, 1.0000),
	(232, 'affix_mana_converting_v6', 43, 4, 6, 6, 1.0000),
	(233, 'affix_mana_converting_v7', 43, 4, 7, 7, 1.0000),
	(234, 'affix_health_recovery_v1', 44, 4, 7, 7, 1.0000),
	(235, 'affix_health_recovery_v2', 44, 4, 14, 14, 1.0000),
	(236, 'affix_health_recovery_v3', 44, 4, 21, 21, 1.0000),
	(237, 'affix_mana_recovery_v1', 45, 4, 7, 7, 1.0000),
	(238, 'affix_mana_recovery_v2', 45, 4, 14, 14, 1.0000),
	(239, 'affix_mana_recovery_v3', 45, 4, 21, 21, 1.0000),
	(240, 'affix_stamina_recovery_v1', 46, 4, 7, 7, 1.0000),
	(241, 'affix_stamina_recovery_v2', 46, 4, 14, 14, 1.0000),
	(242, 'affix_stamina_recovery_v3', 46, 4, 21, 21, 1.0000);

INSERT INTO `affixes` (`id`, `internal_name`, `attribute_id`, `version`, `effect_id1`, `item_classes`, `price_flat`, `price_multiplier_pct`) VALUES
	(105, 'mana_converting_v1', 10, 1, 227, NULL, 0, 173),
	(106, 'mana_converting_v2', 10, 2, 228, NULL, 0, 180),
	(107, 'mana_converting_v3', 10, 3, 229, NULL, 0, 187),
	(108, 'mana_converting_v4', 10, 4, 230, NULL, 0, 190),
	(109, 'mana_converting_v5', 10, 5, 231, NULL, 0, 193),
	(110, 'mana_converting_v6', 10, 6, 232, NULL, 0, 200),
	(111, 'mana_converting_v7', 10, 7, 233, NULL, 0, 233),
	(112, 'health_recovery_v1', 11, 1, 234, NULL, 0, 393),
	(113, 'health_recovery_v2', 11, 2, 235, 6, 0, 420),
	(114, 'health_recovery_v3', 11, 3, 236, 6, 0, 447),
	(115, 'mana_recovery_v1', 12, 1, 237, NULL, 0, 393),
	(116, 'mana_recovery_v2', 12, 2, 238, 6, 0, 420),
	(117, 'mana_recovery_v3', 12, 3, 239, 6, 0, 447),
	(118, 'stamina_recovery_v1', 13, 1, 240, NULL, 0, 393),
	(119, 'stamina_recovery_v2', 13, 2, 241, 6, 0, 420),
	(120, 'stamina_recovery_v3', 13, 3, 242, 6, 0, 447);

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('affix.mana_converting.name', 'enUS', 'Mana Converting'),
	('affix.health_recovery.name', 'enUS', 'of Health Recovery'),
	('affix.mana_recovery.name', 'enUS', 'of Mana Recovery'),
	('affix.stamina_recovery.name', 'enUS', 'of Stamina Recovery'),
	('effect.damage_to_mana.description', 'enUS', 'Converts {value_min}% of damage taken into mana.'),
	('effect.health_recovery_percent.description', 'enUS', 'Health recovery +{value_min}%.'),
	('effect.mana_recovery_percent.description', 'enUS', 'Mana recovery +{value_min}%.'),
	('effect.stamina_recovery_percent.description', 'enUS', 'Stamina recovery +{value_min}%.');
