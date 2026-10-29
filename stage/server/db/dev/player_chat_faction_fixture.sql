-- hb_player DEV FIXTURE - chat faction matrix. NOT A MIGRATION.
--
-- This file lives in stage/server/db/dev/, which is not a data-migration directory. hb_schema runs only
-- <assets_dir>/db/<database>/data/ (src/schema/data_migrations.h, migrations_dir), so db/dev/ is never
-- scanned, never checksummed and never recorded. It has no NNNN number and takes no `-- release:`
-- header for the same reason. Authored against sql_release 0.1.2-alpha, to the 2026-09-16 schema
-- standards (NULL for unset, Unix-second timestamps, criminal_count), and rewritten for MySQL in plan
-- phase P6 (2026-09-30). It is run BY HAND; the command is at the bottom of this header.
--
-- WHY IT IS NOT A MIGRATION
-- Faction selection is not implemented: nothing in either server ever WRITES characters.faction, so
-- every character is faction 0 (traveler). The chat system refuses the FACTION channel to travelers by
-- design, which makes the whole faction log - own-line colour, hanging indent, scrollbar, cross-faction
-- filtering, the traveler's [Aresden]/[Elvine] tags - unreachable, because no factioned character
-- exists to produce a line.
--
-- The fix for the TEST is not a schema change, so a migration is the wrong instrument three times
-- over. Migrations are append-only and ship to every environment: one that hard-coded these names
-- would do nothing at all on a fresh schema - so it would not even deliver the fixture on another
-- machine, which is the entire point - and in a real environment it would silently faction any
-- player who happened to claim one of the names. hb_player also has no seed path to extend: its
-- schema is code (src/schema/models/player_model.cpp), it ships no rows, and its data is disposable
-- (user rule 2026-09-16). The account is not minted here either: the login server owns password
-- hashing (a per-account salt plus a server-side pepper from config), which a fixture must never
-- reimplement. So: a documented, repeatable, hand-run one-off onto an EXISTING login.
--
-- WHAT IT DOES
-- Adds three characters to the test account 'wave2test' (password wavetest1 - the documented login,
-- .claude/docs/agent_bridge_playbook.md sect. 8), which must already hold its first character,
-- 'Wave2Test'. It FAILS LOUDLY when it cannot run. Together with Wave2Test, the account covers every
-- cell of the chat matrix from credentials the harness already has:
--
--   slot 0  Wave2Test  faction 0  Traveler  UNTOUCHED - kits were retired (HB-0732); formerly (kit,
--                                           stats, spell book, which includes Recall; a traveler's
--                                           Recall lands on 'travelerzone', where the training dummy is).
--                                           Reads both faction channels, speaks on neither, and is
--                                           the only character that sees the [Aresden] / [Elvine]
--                                           tags.
--   slot 1  Corwin     faction 4  Elvine    new
--   slot 2  Isolde     faction 4  Elvine    new - the SECOND Elvine. One is not enough: with a
--                                           single member of a side, a line can only ever be seen
--                                           by its own speaker, which exercises the echo path and
--                                           not the routing. Two also separate own-line #e56c6c
--                                           from other-line #d97a7a.
--   slot 3  Sigrun     faction 3  Aresden   new - the cross-faction filter (must see neither Elvine)
--                                           and the [Aresden] tag on the traveler's side.
--
-- Two of one side, one of the other, and the kitted character stays a traveler. Corwin and Sigrun
-- are the names .claude/design/plans/completed/chat_system.md already uses in its "who sees what"
-- table; Isolde is new, and the plan's other example name (Halvard, a traveler) is not used, because
-- Wave2Test fills that role and re-using the name for an Elvine would contradict the plan.
--
-- THE SLOT ORDER IS THE ORDER OF characters.id, IN PRACTICE. account_service::characters_of selects
-- the account's characters with no ORDER BY, InnoDB answers it through idx_characters_account, whose
-- entries carry the primary key after account_id, and the client draws slot i from row i unsorted. So
-- the slots are the ids ascending: Wave2Test, created first, then the three in the order the single
-- insert below writes them. Nothing GUARANTEES that order, and a character deleted and re-created
-- moves to the last slot. Confirm the name on screen before entering - a wrong pick silently changes
-- the faction.
--
-- Faction values are hb::shared::game::faction (src/shared/game/entity.h): 0 traveler, 1 neutral,
-- 2 enemy, 3 aresden, 4 elvine. 1 and 2 are creature-only and are never written to a player row.
--
-- NO KIT. The three are chat speakers, not fighters or casters: level 1, empty bag, empty spell book,
-- civilians (engagement 0). None knows Recall.
--
-- New characters are minted exactly as the login server mints them (accounts.cpp
-- create_character_verdict): the stat block is the Warrior preset (16/12/12/10/10/10/10), which sums
-- to character_stat_creation_sum (80) at level 1 with an empty point pool, so the world-enter
-- stat-cap check and the point reconcile both pass without correcting anything; charisma is the
-- orphaned column from legacy migration 0010, still NOT NULL, so it takes the base floor (10) and is
-- never read; cur_hp / cur_mp / cur_sp are NULL, "not stored yet", so the server derives full pools;
-- and the position row is the starting map with the (-1,-1) use-initial-point sentinel and direction
-- 4 - the identical row create-character writes. All three enter on 'travelerzone' at its single spawn
-- point (134,37), beside Wave2Test's Recall destination. Death re-homes a factioned character for good
-- (revive_destination: Aresden -> 'aresdencity', Elvine -> 'elvinecity', persisted), and this file does NOT
-- move them back - its position insert is guarded. To re-park them, with the three OUT of the world:
--   UPDATE character_position
--     SET map_id = (SELECT id FROM hb_world.maps WHERE internal_name = 'travelerzone'), x = -1, y = -1, direction = 4
--     WHERE character_id IN (SELECT c.id FROM characters c JOIN accounts a ON a.id = c.account_id
--                            WHERE a.name = 'wave2test' AND c.name IN ('Corwin', 'Isolde', 'Sigrun'));
--
-- SAFE TO RUN WITH THE SERVERS UP, AND NO RESTART IS NEEDED. Neither server writes
-- characters.faction - the world server selects it once at world-enter and its save path
-- (save_player, persist_stats) never includes it - so a periodic save cannot clobber it, and the
-- login server reads the character list fresh per request rather than caching it. Wave2Test may even
-- be in the world while this runs: nothing here touches its rows. A character already in the world
-- keeps the faction its session loaded; log it out and back in to pick up a re-asserted value.
--
-- RE-RUNNABLE. Every insert is guarded by NOT EXISTS on the row it would create, and the factions are
-- re-asserted only where they differ, so a second run writes no row at all and a run after a
-- hand-edited faction repairs the drift.
--
-- FAILS LOUDLY, BEFORE ANY hb_player ROW IS WRITTEN. The guard is a TEMPORARY table whose named CHECKs
-- are the error message: MySQL refuses its row with ERROR 3819 "Check constraint '<name>' is
-- violated", mysql.exe stops, and the open transaction is rolled back with the session.
--   wave2test_login_missing_nothing_was_changed      account 'wave2test' or its 'Wave2Test' is absent -
--                                                    create them through the client first
--                                                    (.claude/docs/agent_bridge_playbook.md), then run.
--   faction_name_taken_elsewhere_nothing_was_changed Corwin, Isolde or Sigrun already belongs to a
--                                                    DIFFERENT account (names are unique,
--                                                    case-insensitively).
--   wave2test_slots_full_nothing_was_changed         the account would pass net::character_slot_count
--                                                    (4); characters_of would silently drop the extra.
--   starting_map_missing_from_world_nothing_was_changed
--                                                    hb_world has no map 'travelerzone' to start them on.
--
-- COST: this takes wave2test to 4 of its 4 slots. A further test character needs a new account,
-- created through the client the usual way.
--
-- TO REMOVE THEM AGAIN (Wave2Test and the account stay; character_position, character_spells and
-- player_items hang off characters ON DELETE CASCADE and go with them):
--   DELETE FROM characters WHERE name IN ('Corwin', 'Isolde', 'Sigrun')
--     AND account_id = (SELECT id FROM accounts WHERE name = 'wave2test');
--
-- HOW TO RUN IT (PowerShell, from the repo root; the servers may stay up):
--   python src/tools/scripts/db_schemas.py --allow-write --schema hb_player --input-file stage\server\db\dev\player_chat_faction_fixture.sql
-- The file is its own transaction (START TRANSACTION ... COMMIT): a character and its position row
-- land together, the same rule accounts.cpp follows. db_schemas.py takes the credentials from
-- bin/server/worldserver.json and throws with mysql.exe's error text, which names the refusing CHECK.
-- The position row stores the starting map's hb_world maps(id), looked up by name and never written
-- as a literal; hb_world is the world schema's name in every channel (a scratch run substitutes its own
-- hb_verify_ name), and it is only read.
--
-- AND VERIFY IT. Expect four rows in slot order: Wave2Test 0, Corwin 4, Isolde 4, Sigrun 3, the three
-- new ones on default/-1/-1 until they first enter:
--   python src/tools/scripts/db_schemas.py --schema hb_player --query "SELECT c.id, c.name, c.faction, c.engagement, c.level, m.internal_name, p.x, p.y FROM characters c JOIN accounts a ON a.id = c.account_id LEFT JOIN character_position p ON p.character_id = c.id LEFT JOIN hb_world.maps m ON m.id = p.map_id WHERE a.name = 'wave2test' ORDER BY c.id"

START TRANSACTION;

-- 1. The roster, named once, in slot order. A TEMPORARY table lives in this session only. Its name
--    column takes characters.name's collation, so every comparison below is case-insensitive and
--    compares like with like.
CREATE TEMPORARY TABLE faction_roster (
	character_name VARCHAR(10) COLLATE utf8mb4_0900_as_ci NOT NULL PRIMARY KEY,
	slot_order INTEGER NOT NULL UNIQUE,
	faction INTEGER NOT NULL CHECK (faction IN (3, 4))
);
INSERT INTO faction_roster (character_name, slot_order, faction) VALUES
	('Corwin', 1, 4),  -- Elvine
	('Isolde', 2, 4),  -- Elvine, the second member of a side
	('Sigrun', 3, 3);  -- Aresden

-- 2. The login, looked up by account AND its traveler (both columns are case-insensitive). NULL when
--    either is missing; the guard below refuses that.
SET @faction_account_id = NULL;
SELECT a.id
	INTO @faction_account_id
	FROM accounts a
	JOIN characters c ON c.account_id = a.id
	WHERE a.name = 'wave2test'
	  AND c.name = 'Wave2Test';
SET @faction_start_map_id = (SELECT id FROM hb_world.maps WHERE internal_name = 'travelerzone');

-- 3. Fail loudly: every CHECK's name is its error message, and nothing in hb_player is written yet.
--    slots_after = the account's characters now + the roster names it does not own yet. One statement
--    per count: MySQL cannot open a TEMPORARY table twice in one statement.
SET @faction_taken_elsewhere = (
	SELECT count(*) FROM characters c
	JOIN faction_roster r ON r.character_name = c.name
	WHERE NOT (c.account_id <=> @faction_account_id));
SET @faction_slots_held = (SELECT count(*) FROM characters WHERE account_id = @faction_account_id);
SET @faction_slots_new = (
	SELECT count(*) FROM faction_roster r
	WHERE NOT EXISTS (SELECT 1 FROM characters c WHERE c.name = r.character_name));
CREATE TEMPORARY TABLE faction_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	target_count INTEGER NOT NULL,
	taken_elsewhere INTEGER NOT NULL,
	slots_after INTEGER NOT NULL,
	start_map_count INTEGER NOT NULL,
	CONSTRAINT wave2test_login_missing_nothing_was_changed CHECK (target_count = 1),
	CONSTRAINT faction_name_taken_elsewhere_nothing_was_changed CHECK (taken_elsewhere = 0),
	CONSTRAINT wave2test_slots_full_nothing_was_changed CHECK (slots_after <= 4),
	CONSTRAINT starting_map_missing_from_world_nothing_was_changed CHECK (start_map_count = 1)
);
INSERT INTO faction_guard (id, target_count, taken_elsewhere, slots_after, start_map_count) VALUES
	(1,
	 IF(@faction_account_id IS NULL, 0, 1),
	 @faction_taken_elsewhere,
	 @faction_slots_held + @faction_slots_new,
	 IF(@faction_start_map_id IS NULL, 0, 1));

-- 4. The three characters, in slot order, so AUTO_INCREMENT hands out their ids - and with them their
--    character-select slots - in that order. Every column the login server writes, plus level,
--    hunger, faction, engagement, criminal_count, the pools and experience stated explicitly.
INSERT INTO characters
	(account_id, name, sex, skin, hair_style, hair_color, underwear_color,
	 strength, vitality, dexterity, intelligence, magic, spirit, agility, charisma,
	 level, unspent_stat_points, hunger, faction, engagement, criminal_count,
	 cur_hp, cur_mp, cur_sp, experience, created_at)
	SELECT @faction_account_id, r.character_name, 0, 0, 0, 0, 0,
	       16, 12, 12, 10, 10, 10, 10, 10,
	       1, 0, 100, r.faction, 0, 0,
	       NULL, NULL, NULL, 0, UNIX_TIMESTAMP()
	FROM faction_roster r
	WHERE NOT EXISTS (SELECT 1 FROM characters c WHERE c.name = r.character_name)
	ORDER BY r.slot_order;

-- 5. The starting-position row every character must have before the world server can read it
--    (accounts.cpp writes the pair in one transaction). map_id is hb_world's id for 'travelerzone'.
INSERT INTO character_position (character_id, map_id, x, y, direction)
	SELECT c.id, @faction_start_map_id, -1, -1, 4
	FROM characters c
	JOIN faction_roster r ON r.character_name = c.name
	WHERE c.account_id = @faction_account_id
	  AND NOT EXISTS (SELECT 1 FROM character_position p WHERE p.character_id = c.id);

-- 6. Re-assert the three factions where they differ, so a second run writes nothing and a run after
--    a hand-edited row repairs it. Wave2Test is deliberately absent: it stays a traveler, the
--    matrix's traveler leg (the kit fixture that once owned its row was retired, HB-0732).
UPDATE characters c
	JOIN faction_roster r ON r.character_name = c.name
	SET c.faction = r.faction
	WHERE c.account_id = @faction_account_id
	  AND NOT (c.faction <=> r.faction);

DROP TEMPORARY TABLE faction_guard;
DROP TEMPORARY TABLE faction_roster;

COMMIT;
