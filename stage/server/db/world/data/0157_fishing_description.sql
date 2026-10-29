-- release: 0.4.5-alpha
-- HB-0762: 0131 seeded only profession.fishing.name; the server lang-key checker reports profession.fishing.description
--   missing (the 0122 precedent for mining and cooking). This adds the enUS row, written as the sibling descriptions are.
-- Re-running converges: the row is merged by its key (key, locale).

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('profession.fishing.description', 'enUS', 'Cast a line with a fishing pole into water to catch fish.') AS new
ON DUPLICATE KEY UPDATE `text` = new.`text`;
