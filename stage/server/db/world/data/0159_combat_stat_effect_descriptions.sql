-- release: 0.4.5-alpha
-- HB-0770 (combat stats): the eight new item effect kinds 15-22 (hit_ratio_bonus, dodge_bonus, defense_bonus,
--   defense_percent_bonus, physical_absorb, critical_damage_bonus, block_chance_bonus, block_chance_percent_bonus) need their
--   enUS descriptions, keyed effect.<kind>.description like the fourteen before them (0157 is the precedent). Each is a
--   fixed value, so only {value_min} is used.
-- Re-running converges: the rows are merged by their key (key, locale).

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.hit_ratio_bonus.description', 'enUS', 'Hit ratio +{value_min}.'),
	('effect.dodge_bonus.description', 'enUS', 'Dodge +{value_min}.'),
	('effect.defense_bonus.description', 'enUS', 'Defense +{value_min}.'),
	('effect.defense_percent_bonus.description', 'enUS', 'Defense +{value_min}%.'),
	('effect.physical_absorb.description', 'enUS', 'Absorbs {value_min}% of physical damage.'),
	('effect.critical_damage_bonus.description', 'enUS', 'Critical damage +{value_min}%.'),
	('effect.block_chance_bonus.description', 'enUS', 'Block chance +{value_min}.'),
	('effect.block_chance_percent_bonus.description', 'enUS', 'Block chance +{value_min}%.') AS new
ON DUPLICATE KEY UPDATE `text` = new.`text`;
