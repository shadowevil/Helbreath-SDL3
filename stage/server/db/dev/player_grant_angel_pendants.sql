-- hb_player DEV GRANT - one of each of the thirty angel pendants (items 31..60) into ONE named character's bag, after
-- emptying that bag. NOT A MIGRATION.
--
-- Lives in stage/server/db/dev/, which hb_schema never scans (see player_test_kit_fixture.sql). Authored 2026-10-09 for
-- HB-0435 in the pattern of player_grant_wands.sql. Run BY HAND, DEV only, character OUT OF THE WORLD.
--
-- NEEDS items 31..60 in hb_world (world data migration 0033); otherwise it refuses and writes nothing.
-- WHAT IT DOES, in one transaction: (1) DELETEs the character's BAG rows (location 0) - user-approved ("I'm not worried
-- about items"); equipped (1) and storage (2) rows are untouched; (2) inserts the 30 pendants, quantity 1, bag, on the
-- bag fan (world_runtime.cpp next_bag_slot) past the rows still held. current_durability NULL (the pendants are
-- indestructible, max_durability 0). Slot cap 50: with the 1 equipped row, 31 are held; the 30 fit.
-- UNDO: DELETE FROM player_items WHERE character_id = <id> AND item_id BETWEEN 31 AND 60 (removed bag items return only
-- from a db_snapshot.ps1 dump of hb_player taken before the run).
--
-- HOW TO RUN IT (PowerShell, from the repo root):
--   . .\src	ools\scripts\db_schemas.ps1
--   Invoke-HbMysql -AllowWrite -Schema hb_player -Query "SET @grant_account = '<account>', @grant_character = 'ShadowEvil'" -InputFile stage\server\db\dev\player_grant_angel_pendants.sql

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

-- The thirty pendants, in item-id order (tier 0 row 0..5, tier 1 ...).
CREATE TEMPORARY TABLE grant_items (
	slot INTEGER NOT NULL PRIMARY KEY,
	item_id INTEGER NOT NULL UNIQUE,
	held_guid BIGINT NULL
);
INSERT INTO grant_items (slot, item_id) VALUES
	(0, 31),
	(1, 32),
	(2, 33),
	(3, 34),
	(4, 35),
	(5, 36),
	(6, 37),
	(7, 38),
	(8, 39),
	(9, 40),
	(10, 41),
	(11, 42),
	(12, 43),
	(13, 44),
	(14, 45),
	(15, 46),
	(16, 47),
	(17, 48),
	(18, 49),
	(19, 50),
	(20, 51),
	(21, 52),
	(22, 53),
	(23, 54),
	(24, 55),
	(25, 56),
	(26, 57),
	(27, 58),
	(28, 59),
	(29, 60);

-- Every pendant must exist in hb_world, or nothing is written.
CREATE TEMPORARY TABLE grant_item_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	item_count INTEGER NOT NULL,
	CONSTRAINT grant_pendants_missing_from_hb_world_nothing_was_changed CHECK (item_count = 30)
);
INSERT INTO grant_item_guard (id, item_count)
	SELECT 1, count(*) FROM grant_items g JOIN hb_world.items i ON i.id = g.item_id;

-- Empty the BAG first (location 0 only; equipped and storage rows are left alone), user-approved 2026-10-09.
DELETE FROM player_items WHERE character_id = @grant_character_id AND location = 0;

-- The row the character already holds of each wand, if any: a held pendant is not granted again.
UPDATE grant_items g
	SET g.held_guid = (SELECT MIN(pi.guid) FROM player_items pi
	                   WHERE pi.character_id = @grant_character_id AND pi.item_id = g.item_id);

SET @grant_held = (SELECT count(*) FROM player_items WHERE character_id = @grant_character_id);
SET @grant_top_z = (SELECT IFNULL(MAX(pos_z), 0) FROM player_items WHERE character_id = @grant_character_id);

-- Insert: only a pendant with no held row.
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT @grant_account_id, @grant_character_id, g.item_id, 1, 0,
	       157 + (((@grant_held + g.slot) MOD 5) - 2) * 16,
	       125 + (((@grant_held + g.slot) DIV 5) - 2) * 16,
	       @grant_top_z + 1 + g.slot,
	       IF(i.max_durability = 0, NULL, i.max_durability), UNIX_TIMESTAMP(), UNIX_TIMESTAMP()
	FROM grant_items g
	JOIN hb_world.items i ON i.id = g.item_id
	WHERE g.held_guid IS NULL
	ORDER BY g.slot;

DROP TEMPORARY TABLE grant_items;
DROP TEMPORARY TABLE grant_item_guard;
DROP TEMPORARY TABLE grant_guard;
DROP TEMPORARY TABLE grant_parameter_guard;

COMMIT;
