-- release: 0.4.5-alpha
-- A mailbox beside every warehouse (user, 2026-11-02: "I have added some mailboxes next to the warehouse building. Can you add
--   them similarly to all warehouses in the same position?"). The user's dev Object Editor placed display 1031 (catalog type 607,
--   the only type on that display, footprint (0,0)) at elvinecity (95,176) and (205,129). A warehouse is .map art with no spawn row;
--   in data it is the 5-tile door teleport strip into a warehouse map, the same shape on all six (anchor A, A+(1,1), A+(2,1),
--   A+(5,2), A+(6,2)), so no building is mirrored. Both user mailboxes sit at A+(7,2), one tile east of the door; the same offset
--   places the other four. No other map has a warehouse (no teleport into one, no Howard, creature 55).
--   elvinecity A (88,174) and (198,127), aresdencity A (218,132) and (102,183), afarm A (35,88), efarm A (67,195).
--   No spawn footprint, teleport or tile flag sits on any of the six tiles; no mailbox existed anywhere before this.
-- Keyed by (map internal_name, gameobject_id, x, y), never by spawn id; guarded by NOT EXISTS, so a re-run inserts nothing.

INSERT INTO `gameobject_spawns` (`gameobject_id`, `map_id`, `x_pos`, `y_pos`)
SELECT `v`.`gid`, `m`.`id`, `v`.`x`, `v`.`y`
FROM (
	SELECT 607 AS `gid`, 'elvinecity' AS `map`, 95 AS `x`, 176 AS `y`
	UNION ALL SELECT 607, 'elvinecity', 205, 129
	UNION ALL SELECT 607, 'aresdencity', 225, 134
	UNION ALL SELECT 607, 'aresdencity', 109, 185
	UNION ALL SELECT 607, 'afarm', 42, 90
	UNION ALL SELECT 607, 'efarm', 74, 197
) AS `v`
JOIN `maps` AS `m` ON `m`.`internal_name` = `v`.`map`
WHERE NOT EXISTS (
	SELECT 1 FROM `gameobject_spawns` AS `s`
	WHERE `s`.`gameobject_id` = `v`.`gid` AND `s`.`map_id` = `m`.`id` AND `s`.`x_pos` = `v`.`x` AND `s`.`y_pos` = `v`.`y`
);
