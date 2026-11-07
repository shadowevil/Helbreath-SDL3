-- release: 0.4.5-alpha
-- HB-0887 (stackable ledger): stack_balances and stack_ledger_types arrive from the model (player_model.cpp, new and
--   empty). Every stackable unit a player already holds gets its opening balance, so its first posting finds one:
--   bags (holder_kind 1, location 0 and 1, by character), storage (2, location 2, by account) and letters (3, the
--   attachments plus mail_letters.gold, by letter, summed into one row so a letter carrying gold both ways is counted
--   once). Then every type held gets its stack_ledger_types row (opened_at NULL, stamped by the world's first ledger
--   boot, which also adds the stackable types nobody holds), and the world source "opening" (holder_kind 7, reason 1)
--   is their sum per item. Stackable = no affix and world items.max_stack <> 1 (-1 is unlimited: gold, item 1, is
--   stackable), the complement of 0008's whole test. The 162 ids are stated rather than read from the world
--   schema, whose name differs per channel and verify run (as 0003, 0006, 0008): hb_world on 2026-11-07. Types are
--   taken from the balances, never from the stated list, so a stated id the world has since retired cannot break the
--   world key. updated_at stays NULL: an opening, never posted. ground_items, buyback_history and town_treasuries live
--   in hb_gamedata and open at world boot.
-- Re-running converges: a row that already exists is skipped, and the opening total is written last.

INSERT INTO `stack_balances` (`holder_kind`, `holder_id`, `item_id`, `quantity`)
SELECT 1, pi.`character_id`, pi.`item_id`, SUM(pi.`quantity`)
FROM `player_items` pi
WHERE pi.`location` IN (0, 1) AND pi.`character_id` IS NOT NULL AND pi.`affix_id` IS NULL AND pi.`item_id` IN (
	1, 7, 9, 10, 41, 42, 43, 44, 45, 46, 47, 68, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148,
	149, 150, 151, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172,
	173, 174, 175, 176, 177, 178, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194, 195,
	196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218,
	219, 220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 240, 241,
	242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255, 256, 257, 258, 259, 260, 261, 262, 263, 264,
	265, 266, 268, 269, 270, 271, 272, 273, 274, 275, 276, 277, 278, 279, 280, 281, 282, 283, 284, 285, 286)
	AND NOT EXISTS (SELECT 1 FROM `stack_balances` b
		WHERE b.`holder_kind` = 1 AND b.`holder_id` = pi.`character_id` AND b.`item_id` = pi.`item_id`)
GROUP BY pi.`character_id`, pi.`item_id`
HAVING SUM(pi.`quantity`) > 0;

INSERT INTO `stack_balances` (`holder_kind`, `holder_id`, `item_id`, `quantity`)
SELECT 2, pi.`account_id`, pi.`item_id`, SUM(pi.`quantity`)
FROM `player_items` pi
WHERE pi.`location` = 2 AND pi.`affix_id` IS NULL AND pi.`item_id` IN (
	1, 7, 9, 10, 41, 42, 43, 44, 45, 46, 47, 68, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148,
	149, 150, 151, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172,
	173, 174, 175, 176, 177, 178, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194, 195,
	196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218,
	219, 220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 240, 241,
	242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255, 256, 257, 258, 259, 260, 261, 262, 263, 264,
	265, 266, 268, 269, 270, 271, 272, 273, 274, 275, 276, 277, 278, 279, 280, 281, 282, 283, 284, 285, 286)
	AND NOT EXISTS (SELECT 1 FROM `stack_balances` b
		WHERE b.`holder_kind` = 2 AND b.`holder_id` = pi.`account_id` AND b.`item_id` = pi.`item_id`)
GROUP BY pi.`account_id`, pi.`item_id`
HAVING SUM(pi.`quantity`) > 0;

INSERT INTO `stack_balances` (`holder_kind`, `holder_id`, `item_id`, `quantity`)
SELECT 3, held.`letter_id`, held.`item_id`, SUM(held.`quantity`)
FROM (
	SELECT pi.`mail_letter_id` AS `letter_id`, pi.`item_id`, pi.`quantity`
	FROM `player_items` pi
	WHERE pi.`location` = 3 AND pi.`affix_id` IS NULL AND pi.`item_id` IN (
	1, 7, 9, 10, 41, 42, 43, 44, 45, 46, 47, 68, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148,
	149, 150, 151, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172,
	173, 174, 175, 176, 177, 178, 179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194, 195,
	196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218,
	219, 220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 240, 241,
	242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255, 256, 257, 258, 259, 260, 261, 262, 263, 264,
	265, 266, 268, 269, 270, 271, 272, 273, 274, 275, 276, 277, 278, 279, 280, 281, 282, 283, 284, 285, 286)
	UNION ALL
	SELECT ml.`id`, 1, ml.`gold` FROM `mail_letters` ml WHERE ml.`gold` > 0
) held
WHERE NOT EXISTS (SELECT 1 FROM `stack_balances` b
	WHERE b.`holder_kind` = 3 AND b.`holder_id` = held.`letter_id` AND b.`item_id` = held.`item_id`)
GROUP BY held.`letter_id`, held.`item_id`
HAVING SUM(held.`quantity`) > 0;

INSERT INTO `stack_ledger_types` (`item_id`)
SELECT DISTINCT b.`item_id`
FROM `stack_balances` b
WHERE b.`holder_kind` IN (1, 2, 3)
	AND NOT EXISTS (SELECT 1 FROM `stack_ledger_types` t WHERE t.`item_id` = b.`item_id`);

INSERT INTO `stack_balances` (`holder_kind`, `holder_id`, `item_id`, `quantity`)
SELECT 7, 1, b.`item_id`, SUM(b.`quantity`)
FROM `stack_balances` b
WHERE b.`holder_kind` IN (1, 2, 3)
	AND NOT EXISTS (SELECT 1 FROM `stack_balances` o
		WHERE o.`holder_kind` = 7 AND o.`holder_id` = 1 AND o.`item_id` = b.`item_id`)
GROUP BY b.`item_id`;
