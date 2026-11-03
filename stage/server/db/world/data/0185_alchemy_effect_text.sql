-- release: 0.4.5-alpha
-- HB-0834: the tooltip text of the four item effect kinds 0184 added (23 rejuvenate, 24 remove_status, 25 learn_recipe, 26 opens_alchemy).
--   The client builds an effect tooltip from the cached key 'effect.<kind name>.description'; without these rows the tooltip showed the raw key.
--   {value_min} is the one fixed percent of rejuvenate (value_min = value_max). Rows upsert by key + locale, so a re-run changes nothing.
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.rejuvenate.description', 'enUS', 'Restores {value_min}% of your health and mana.'),
	('effect.remove_status.description', 'enUS', 'Ends a lingering status effect.'),
	('effect.learn_recipe.description', 'enUS', 'Teaches an alchemy recipe.'),
	('effect.opens_alchemy.description', 'enUS', 'Opens the alchemy cauldron.')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
