-- release: 0.4.5-alpha
-- HB-0885 (item fingerprints): item_provenance arrives from the model (player_model.cpp, new and empty). Every whole item
--   already held (a bag, worn, storage or a letter: all player_items rows) gets its row now, so its first hand-off finds
--   one: item_uid = guid, holder_kind 1 (player_items), origin unknown (every origin column NULL) and never handed off
--   (both touch columns NULL). Whole = world items.max_stack 1, or the copy carries an affix (it never stacks). The ids
--   are stated rather than read from the world schema, whose name differs per channel and verify run (as 0003, 0006):
--   the 139 items with max_stack 1 in hb_world on 2026-11-06. An item made whole later is adopted by the world server.
-- Re-running converges: a guid that already has its row is skipped.

INSERT INTO `item_provenance` (`item_uid`, `item_id`, `holder_kind`)
SELECT pi.`guid`, pi.`item_id`, 1
FROM `player_items` pi
WHERE (pi.`affix_id` IS NOT NULL OR pi.`item_id` IN (
	2, 3, 4, 5, 6, 8, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37,
	38, 39, 40, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 69, 70, 71, 72, 73, 74, 75,
	76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100, 101, 102, 103,
	104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128,
	129, 130, 131, 132, 133, 134, 156, 267, 287, 288, 289, 290, 291, 292, 293, 294, 295, 296, 297, 298, 299, 300, 301, 302,
	303, 304))
	AND NOT EXISTS (SELECT 1 FROM `item_provenance` p WHERE p.`item_uid` = pi.`guid`);
