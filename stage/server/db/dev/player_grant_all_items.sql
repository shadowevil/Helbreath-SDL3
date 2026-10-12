-- hb_player DEV GRANT - one of every hb_world item (ids 1..48) into ONE named character's bag. NOT A MIGRATION.
--
-- Lives in stage/server/db/dev/, which hb_schema never scans (see player_test_kit_fixture.sql), so it has no
-- NNNN number and no `-- release:` line. Authored 2026-10-11 against the Item Forge item ids (world data 0040),
-- modelled on player_grant_bow_and_arrows.sql: same variables, guards, merge rule and bag placement. Run BY HAND
-- for a tester who needs the whole catalogue. It ADDS and never resets: nothing else on the character is touched.
--
-- WHO IT GRANTS: two MySQL user variables set in the same session, before this file's first statement.
--   @grant_account    the account's name     (accounts.name)
--   @grant_character  the character's name   (characters.name)
--
-- WHAT IT WRITES - one bag row (location 0) per item, read from hb_world.items so a renamed item needs no edit:
--   gold (1) x10000, arrows (7) x1000, every other stackable x20 (food, fish, potions), the rest x1; each
--   quantity capped at the item's max_stack (-1 = unlimited). Durability is the item's max_durability (full).
-- ONE STACK PER ITEM (HB-0376): an item the character already holds is MERGED into the held row (lowest guid),
-- raised by the granted amount but never past max_stack and never lowered; otherwise one row is inserted.
-- Placement is the kit's fan (world_runtime.cpp next_bag_slot): the n-th thing held takes x 157 + ((n % 5) - 2)
-- * 16, y 125 + ((n DIV 5) - 2) * 16, pos_z one above the highest; n starts at the rows already held.
--
-- RE-RUNNABLE except gold: a row already at max_stack is left byte for byte alone, so a second run adds nothing
-- to arrows, potions or single items. Gold has no cap, so every run adds another 10000.
--
-- FAILS LOUDLY, before any write: ERROR 3819 naming the CHECK when a variable is unset or the account has no
-- character of that name. THE CHARACTER MUST BE OUT OF THE WORLD (a live session holds its own bag). hb_world is
-- named in the SQL; a scratch run substitutes its own hb_verify_ name.
--
-- HOW TO RUN IT (PowerShell, from the repo root):
--   . .\src\tools\scripts\db_schemas.ps1
--   Invoke-HbMysql -AllowWrite -Schema hb_player -Query "SET @grant_account = '<account>', @grant_character = '<Character>'" -InputFile stage\server\db\dev\player_grant_all_items.sql

START TRANSACTION;

CREATE TEMPORARY TABLE grant_parameter_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	parameters_set INTEGER NOT NULL,
	CONSTRAINT grant_account_and_character_not_set_nothing_was_changed CHECK (parameters_set = 2)
);
INSERT INTO grant_parameter_guard (id, parameters_set)
	VALUES (1, IF(IFNULL(@grant_account, '') = '', 0, 1) + IF(IFNULL(@grant_character, '') = '', 0, 1));

SET @grant_account_id = NULL;
SET @grant_character_id = NULL;
SELECT c.account_id, c.id
	INTO @grant_account_id, @grant_character_id
	FROM characters c
	JOIN accounts a ON a.id = c.account_id
	WHERE a.name = CONVERT(@grant_account USING utf8mb4) COLLATE utf8mb4_0900_as_ci
	  AND c.name = CONVERT(@grant_character USING utf8mb4) COLLATE utf8mb4_0900_as_ci;

CREATE TEMPORARY TABLE grant_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	target_count INTEGER NOT NULL,
	CONSTRAINT grant_character_missing_nothing_was_changed CHECK (target_count = 1)
);
INSERT INTO grant_guard (id, target_count) VALUES (1, IF(@grant_character_id IS NULL, 0, 1));

-- The rows to add, in id order; the wanted quantity before the max_stack cap.
CREATE TEMPORARY TABLE grant_items (
	item_id INTEGER NOT NULL PRIMARY KEY,
	quantity INTEGER NOT NULL,
	current_durability INTEGER NOT NULL,
	slot INTEGER NULL,
	held_guid BIGINT NULL
);
INSERT INTO grant_items (item_id, quantity, current_durability)
	SELECT i.id,
	       CASE WHEN i.id = 1 THEN 10000 WHEN i.id = 7 THEN 1000 WHEN i.max_stack = 1 THEN 1 ELSE 20 END,
	       i.max_durability
	FROM hb_world.items i
	WHERE i.id BETWEEN 1 AND 48;

-- The row the character already holds of each item, if any (lowest guid): the one a grant merges into.
UPDATE grant_items g
	SET g.held_guid = (SELECT MIN(pi.guid) FROM player_items pi
	                   WHERE pi.character_id = @grant_character_id AND pi.item_id = g.item_id);

-- Fan slots go to the inserted rows only, numbered in id order.
SET @grant_slot = -1;
UPDATE grant_items SET slot = (@grant_slot := @grant_slot + 1) WHERE held_guid IS NULL ORDER BY item_id;

SET @grant_held = (SELECT count(*) FROM player_items WHERE character_id = @grant_character_id);
SET @grant_top_z = (SELECT IFNULL(MAX(pos_z), 0) FROM player_items WHERE character_id = @grant_character_id);

-- Merge: raise the held row by the granted quantity, capped at max_stack (-1 none), written only when it changes.
UPDATE player_items pi
	JOIN grant_items g ON g.held_guid = pi.guid
	JOIN hb_world.items i ON i.id = g.item_id
	SET pi.quantity = GREATEST(pi.quantity, IF(i.max_stack < 0, pi.quantity + g.quantity,
	                                           LEAST(i.max_stack, pi.quantity + g.quantity))),
	    pi.last_updated = UNIX_TIMESTAMP()
	WHERE GREATEST(pi.quantity, IF(i.max_stack < 0, pi.quantity + g.quantity,
	                               LEAST(i.max_stack, pi.quantity + g.quantity))) <> pi.quantity;

-- Insert: only an item with no held row, its quantity capped at max_stack.
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT @grant_account_id, @grant_character_id, g.item_id,
	       IF(i.max_stack < 0, g.quantity, LEAST(i.max_stack, g.quantity)), 0,
	       157 + (((@grant_held + g.slot) MOD 5) - 2) * 16,
	       125 + (((@grant_held + g.slot) DIV 5) - 2) * 16,
	       @grant_top_z + 1 + g.slot,
	       g.current_durability, UNIX_TIMESTAMP(), UNIX_TIMESTAMP()
	FROM grant_items g
	JOIN hb_world.items i ON i.id = g.item_id
	WHERE g.held_guid IS NULL
	ORDER BY g.slot;

DROP TEMPORARY TABLE grant_items;
DROP TEMPORARY TABLE grant_guard;
DROP TEMPORARY TABLE grant_parameter_guard;

COMMIT;
