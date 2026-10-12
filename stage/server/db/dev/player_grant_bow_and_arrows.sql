-- 2026-10-11: item ids remapped to the Item Forge rebuild (world data 0040; old -> new in its header). Prose below
-- that names old ids or items (wizard_hat, slime_jelly, trousers, long_bow) predates it; the VALUES rows are current.
-- hb_player DEV GRANT - one Long Bow and one stack of 1000 Arrows into ONE named character's bag. NOT A MIGRATION.
--
-- Lives in stage/server/db/dev/, which hb_schema never scans (see player_test_kit_fixture.sql), so it has no
-- NNNN number and no `-- release:` line. Authored 2026-10-06 against sql_release 0.1.2-alpha (HB-0375). Run BY
-- HAND, once, for a real character the user asked to have the bow (the pool characters get the same two rows
-- from player_test_kit_fixture.sql instead). Unlike that fixture it ADDS and never resets: nothing else on the
-- character is read or written.
--
-- ONE STACK PER ITEM (HB-0376, user rule 2026-10-06): a stackable item is only ever ONE bag stack per item_id.
-- So a grant never inserts a second row of an item the character already holds: it MERGES into the held row
-- (the lowest guid), raising its quantity by the granted amount but never past the item's max_stack
-- (hb_world items.max_stack), and never lowering a quantity that already exceeds it. With no row held it
-- inserts one.
--
-- WHO IT GRANTS: two MySQL user variables set in the same session, before this file's first statement.
--   @grant_account    the account's name     (accounts.name)
--   @grant_character  the character's name   (characters.name)
--
-- WHAT IT WRITES - two player_items rows, both in the bag (location 0):
--   item 17 long_bow  x1     durability 800 (the definition's max_durability: the mint path's full value)
--   item 18 arrow     x1000  durability 0   (max_durability 0, stored 0 like the potions in the kit)
-- Placement follows the kit's rule (world_runtime.cpp next_bag_slot): the n-th thing the character holds takes
-- fan slot n, x 157 + ((n % 5) - 2) * 16, y 125 + ((n DIV 5) - 2) * 16, pos_z one above the character's highest.
-- n starts at the number of rows the character already holds, so the new rows land past whatever is there. A
-- merge moves nothing: the held row keeps its position.
--
-- RE-RUNNABLE: a held row that is already at max_stack (the arrow stack after a first run) is left byte for byte
-- alone - no quantity change, no last_updated change - so a second run adds nothing; a partial stack is topped
-- up to max_stack at most. The bow (max_stack 1) is therefore granted once and a second grant leaves it as is.
--
-- FAILS LOUDLY, before any write: ERROR 3819 naming the CHECK when a variable is unset or the account
-- has no character of that name. THE CHARACTER MUST BE OUT OF THE WORLD (a live session holds its own bag and
-- never sees the rows; the next world save does not remove them, but the session would not show them). hb_world
-- is named in the SQL (items.max_stack): it is the world schema's name in every channel; a scratch run
-- substitutes its own hb_verify_ name.
--
-- HOW TO RUN IT (PowerShell, from the repo root):
--   . .\src\tools\scripts\db_schemas.ps1
--   Invoke-HbMysql -AllowWrite -Schema hb_player -Query "SET @grant_account = '<account>', @grant_character = '<Character>'" -InputFile stage\server\db\dev\player_grant_bow_and_arrows.sql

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

-- The two rows to add, in mint order.
CREATE TEMPORARY TABLE grant_items (
	slot INTEGER NOT NULL PRIMARY KEY,
	item_id INTEGER NOT NULL UNIQUE,
	quantity INTEGER NOT NULL,
	current_durability INTEGER NOT NULL,
	held_guid BIGINT NULL
);
INSERT INTO grant_items (slot, item_id, quantity, current_durability) VALUES
	(0,  6,    1, 300), -- short_bow
	(1,  7, 1000,   0); -- arrows

-- The row the character already holds of each item, if any (lowest guid): the one a grant merges into.
UPDATE grant_items g
	SET g.held_guid = (SELECT MIN(pi.guid) FROM player_items pi
	                   WHERE pi.character_id = @grant_character_id AND pi.item_id = g.item_id);

SET @grant_held = (SELECT count(*) FROM player_items WHERE character_id = @grant_character_id);
SET @grant_top_z = (SELECT IFNULL(MAX(pos_z), 0) FROM player_items WHERE character_id = @grant_character_id);

-- Merge: raise the held row by the granted quantity, capped at max_stack, and write it only when that changes it.
UPDATE player_items pi
	JOIN grant_items g ON g.held_guid = pi.guid
	JOIN hb_world.items i ON i.id = g.item_id
	SET pi.quantity = GREATEST(pi.quantity, LEAST(i.max_stack, pi.quantity + g.quantity)),
	    pi.last_updated = UNIX_TIMESTAMP()
	WHERE GREATEST(pi.quantity, LEAST(i.max_stack, pi.quantity + g.quantity)) <> pi.quantity;

-- Insert: only an item with no held row.
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT @grant_account_id, @grant_character_id, g.item_id, g.quantity, 0,
	       157 + (((@grant_held + g.slot) MOD 5) - 2) * 16,
	       125 + (((@grant_held + g.slot) DIV 5) - 2) * 16,
	       @grant_top_z + 1 + g.slot,
	       g.current_durability, UNIX_TIMESTAMP(), UNIX_TIMESTAMP()
	FROM grant_items g
	WHERE g.held_guid IS NULL
	ORDER BY g.slot;

DROP TEMPORARY TABLE grant_items;
DROP TEMPORARY TABLE grant_guard;
DROP TEMPORARY TABLE grant_parameter_guard;

COMMIT;
