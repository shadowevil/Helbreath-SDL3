-- hb_player DEV GRANT - one of each of the twelve magic wands into ONE named character's bag. NOT A MIGRATION.
--
-- Lives in stage/server/db/dev/, which hb_schema never scans (see player_test_kit_fixture.sql), so it has no
-- NNNN number and no `-- release:` line. Authored 2026-10-07 against sql_release 0.1.2-alpha (HB-0388), in the
-- pattern of player_grant_bow_and_arrows.sql. Run BY HAND for a character the user asked to have the wands. It
-- ADDS and never resets: nothing else on the character is read or written.
--
-- NEEDS THE WANDS IN hb_world: items 19..30 come from world data migration 0017. Before that has run the grant
-- refuses (the item guard below) and writes nothing.
--
-- ONE STACK PER ITEM (HB-0376): a wand does not stack (max_stack 1), so a character that already holds a wand
-- keeps the one it has and is not given a second; only a wand it does not hold is inserted.
--
-- WHO IT GRANTS: two MySQL user variables set in the same session, before this file's first statement.
--   @grant_account    the account's name     (accounts.name)
--   @grant_character  the character's name   (characters.name)
--
-- WHAT IT WRITES - up to twelve player_items rows, all in the bag (location 0), quantity 1, at full durability
-- (current_durability = hb_world items.max_durability, the mint path's full value):
--   19 Magic Wand MS.0      20 Magic Wand MS.5      21 Magic Wand MS.10     22 Magic Wand MS.20
--   23 Magic Wand MS.35     24 Berserk Wand MS.0    25 Berserk Wand MS.10   26 Berserk Wand MS.20
--   27 Kloness Wand MS.0    28 Kloness Wand MS.10   29 Kloness Wand MS.20   30 Resurrection Wand
-- Placement follows the kit's rule (world_runtime.cpp next_bag_slot): the n-th thing the character holds takes
-- fan slot n, x 157 + ((n % 5) - 2) * 16, y 125 + ((n DIV 5) - 2) * 16, pos_z one above the character's highest.
-- n starts at the number of rows the character already holds, so the new rows land past whatever is there.
--
-- RE-RUNNABLE: a second run finds every wand held and writes nothing.
--
-- FAILS LOUDLY, before any write: ERROR 3819 naming the CHECK when a variable is unset, the account has no
-- character of that name, or hb_world does not hold all twelve wands. THE CHARACTER MUST BE OUT OF THE WORLD (a
-- live session holds its own bag and never sees the rows). hb_world is named in the SQL (items): it is the world
-- schema's name in every channel; a scratch run substitutes its own hb_verify_ name.
--
-- HOW TO RUN IT (PowerShell, from the repo root):
--   . .\src\tools\scripts\db_schemas.ps1
--   Invoke-HbMysql -AllowWrite -Schema hb_player -Query "SET @grant_account = '<account>', @grant_character = '<Character>'" -InputFile stage\server\db\dev\player_grant_wands.sql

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

-- The twelve wands, in mint order.
CREATE TEMPORARY TABLE grant_items (
	slot INTEGER NOT NULL PRIMARY KEY,
	item_id INTEGER NOT NULL UNIQUE,
	held_guid BIGINT NULL
);
INSERT INTO grant_items (slot, item_id) VALUES
	(0, 19),  -- Magic Wand MS.0
	(1, 20),  -- Magic Wand MS.5
	(2, 21),  -- Magic Wand MS.10
	(3, 22),  -- Magic Wand MS.20
	(4, 23),  -- Magic Wand MS.35
	(5, 24),  -- Berserk Wand MS.0
	(6, 25),  -- Berserk Wand MS.10
	(7, 26),  -- Berserk Wand MS.20
	(8, 27),  -- Kloness Wand MS.0
	(9, 28),  -- Kloness Wand MS.10
	(10, 29), -- Kloness Wand MS.20
	(11, 30); -- Resurrection Wand

-- Every wand must exist in hb_world, or nothing is written.
CREATE TEMPORARY TABLE grant_item_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	item_count INTEGER NOT NULL,
	CONSTRAINT grant_wands_missing_from_hb_world_nothing_was_changed CHECK (item_count = 12)
);
INSERT INTO grant_item_guard (id, item_count)
	SELECT 1, count(*) FROM grant_items g JOIN hb_world.items i ON i.id = g.item_id;

-- The row the character already holds of each wand, if any: a held wand is not granted again.
UPDATE grant_items g
	SET g.held_guid = (SELECT MIN(pi.guid) FROM player_items pi
	                   WHERE pi.character_id = @grant_character_id AND pi.item_id = g.item_id);

SET @grant_held = (SELECT count(*) FROM player_items WHERE character_id = @grant_character_id);
SET @grant_top_z = (SELECT IFNULL(MAX(pos_z), 0) FROM player_items WHERE character_id = @grant_character_id);

-- Insert: only a wand with no held row.
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT @grant_account_id, @grant_character_id, g.item_id, 1, 0,
	       157 + (((@grant_held + g.slot) MOD 5) - 2) * 16,
	       125 + (((@grant_held + g.slot) DIV 5) - 2) * 16,
	       @grant_top_z + 1 + g.slot,
	       i.max_durability, UNIX_TIMESTAMP(), UNIX_TIMESTAMP()
	FROM grant_items g
	JOIN hb_world.items i ON i.id = g.item_id
	WHERE g.held_guid IS NULL
	ORDER BY g.slot;

DROP TEMPORARY TABLE grant_items;
DROP TEMPORARY TABLE grant_item_guard;
DROP TEMPORARY TABLE grant_guard;
DROP TEMPORARY TABLE grant_parameter_guard;

COMMIT;
