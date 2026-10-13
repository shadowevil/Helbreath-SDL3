-- release: 0.3.0-alpha
-- HB-0490 (user decision 2026-10-13): an item that is neither a weapon (item_type 1) nor a shield (item_sub_type 2)
-- trains no mastery, stated as items.mastery_id -1 rather than NULL, so the column stays NOT NULL behind its foreign
-- key. masteries -1 not_applicable is that inert row: start_mastery 0 (no character is ever given a row for it, and
-- character_masteries refuses -1), group 0 / gain_type 0 / no element only because the columns require values, and
-- sort_order -1. No localization: nothing displays it. Weapons keep their 0050 mapping; fist weapons stay 0.
INSERT INTO `masteries` (`id`, `internal_name`, `mastery_group`, `gain_type`, `element`, `start_mastery`, `sort_order`)
VALUES (-1, 'not_applicable', 0, 0, NULL, 0, -1)
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`, `mastery_group` = new.`mastery_group`,
`gain_type` = new.`gain_type`, `element` = new.`element`, `start_mastery` = new.`start_mastery`,
`sort_order` = new.`sort_order`;
UPDATE `items` SET `mastery_id` = -1 WHERE `item_type` <> 1 AND `item_sub_type` <> 2;
