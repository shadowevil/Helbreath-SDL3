-- release: 0.4.5-alpha
-- HB-0894: buy-back rows written before item_provenance_id existed hold a WHOLE item (one unit, never a stack) with no
-- provenance, so the buy-back path cannot give the bought-back copy its lineage. They are dropped. Whole = the row is
-- affixed, or its item is a type with max_stack 1. Stackable rows are KEPT: they carry ledger balances.
-- A migration cannot name hb_world, so the max_stack 1 item ids are stated literally: a SNAPSHOT of world.items taken
-- 2026-11-08. The snapshot is safe: an id missing from it is only ever kept, never deleted wrongly, and the list can
-- only matter for rows that still lack provenance, which no new write produces.
-- Re-running converges: no matching row is left.

DELETE FROM `buyback_history`
WHERE `item_provenance_id` IS NULL
  AND (`affix_id` IS NOT NULL OR `item_id` IN (
	2, 3, 4, 5, 6, 8, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26,
	27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 48, 49, 50, 51, 52, 53,
	54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 69, 70, 71, 72, 73, 74,
	75, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94,
	95, 96, 97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114,
	116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 156,
	267, 287, 288, 289, 290, 291, 292, 293, 294, 295, 296, 297, 298, 299, 300, 301, 302, 303, 304
  ));
