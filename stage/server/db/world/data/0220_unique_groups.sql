-- release: 0.4.5-alpha
-- content sha256: 114c06c3b62174b64ffd3543df713eeb31b929a22d7b42aa6c5eb8128535a08f
-- HB-0843: item uniqueness groups. A group caps how many copies a character may hold (scope 1 owned: bag + worn) or wear
--   (scope 2 equipped) at once; items, item_effects and affixes point at a group through unique_group_id, and a copy joins
--   every group its type, its type's effects, its affix and its affix's effects reach. The table and columns come from the
--   model; this file carries the rows.
-- Group 1 special_ability (equipped, 1): the one-special-ability rule (E.2), now data. item_effects 216-220 are the four
--   ability kinds 34-37 (216 half-health strike, 217-218 paralyze / chill on hit, 219 break attacker weapon, 220 untouchable), so wearing
--   a second ability item is refused whatever the item.
-- Group 2 staff_of_resurrection (owned, 1): items 134, which HB-0502 marked is_unique. The retired columns
--   items.is_unique and items.unique_equipped_limit (the baselines 0162 / 0201 still write them, so the model keeps them
--   until the next baseline) are zeroed here; 134 was the only row that used either (measured on DEV, 2026-11-09).
-- Insert order: groups, links, retired columns, localization (item.unique_group.<internal_name>.name, like item.set.*).

INSERT INTO `unique_groups` (`id`, `internal_name`, `scope`, `max_count`) VALUES
	(1, 'special_ability', 2, 1),
	(2, 'staff_of_resurrection', 1, 1);

UPDATE `item_effects` SET `unique_group_id` = 1 WHERE `id` IN (216, 217, 218, 219, 220);
UPDATE `items` SET `unique_group_id` = 2 WHERE `id` = 134;
UPDATE `items` SET `is_unique` = 0, `unique_equipped_limit` = 0 WHERE `is_unique` <> 0 OR `unique_equipped_limit` <> 0;

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.unique_group.special_ability.name', 'enUS', 'Special ability'),
	('item.unique_group.staff_of_resurrection.name', 'enUS', 'Staff of Resurrection');
