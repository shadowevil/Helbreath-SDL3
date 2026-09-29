-- player.db DEV FIXTURE - chat faction matrix. NOT A MIGRATION.
--
-- This file lives in stage/server/db/dev/, which is not a data-migration directory. database::open
-- (shared/db/database.cpp) runs only <assets_dir>/db/<database>/data/ (db::migrations_dir), and
-- only for the three databases the servers name, so db/dev/ is never scanned, never checksummed and
-- never recorded. It has no NNNN number and takes no `-- release:` header for the same reason.
-- Authored against sql_release 0.1.2-alpha, to the 2026-09-16 schema standards (STRICT tables, NULL
-- for unset, Unix-second timestamps, criminal_count). It is run BY HAND; the command is at the bottom
-- of this header.
--
-- WHY IT IS NOT A MIGRATION
-- Faction selection is not implemented: nothing in either server ever WRITES characters.faction, so
-- every character in every player.db is faction 0 (traveler). The chat system refuses the FACTION
-- channel to travelers by design, which makes the whole faction log - own-line colour, hanging
-- indent, scrollbar, cross-faction filtering, the traveler's [Aresden]/[Elvine] tags - unreachable,
-- because no factioned character exists to produce a line.
--
-- The fix for the TEST is not a schema change, so a migration is the wrong instrument three times
-- over. Migrations are append-only and ship to every environment: one that hard-coded these names
-- would do nothing at all on a fresh database - so it would not even deliver the fixture on another
-- machine, which is the entire point - and in a real environment it would silently faction any
-- player who happened to claim one of the names. player.db also has no seed path to extend: its
-- schema is code (player_model.cpp), it ships no rows, and the file is disposable (user rule
-- 2026-09-16). The account is not minted here either: the login server owns password hashing (a
-- per-account salt plus a server-side pepper from config), which a fixture must never reimplement.
-- So: a documented, repeatable, hand-run one-off onto an EXISTING login.
--
-- WHAT IT DOES
-- Adds three characters to the test account 'wave2test' (password wavetest1 - the one documented
-- login, .claude/docs/agent_bridge_playbook.md sect. 8), which the 2026-09-16 rebuild left holding
-- one character in four slots. Until then they hung off 'botprobe', which the rebuild removed, so
-- this file was a silent no-op; it now keys on the live login and FAILS LOUDLY when it cannot run.
-- Together with the character already there, the account covers every cell of the chat matrix from
-- credentials the harness already has:
--
--   slot 0  Wave2Test  faction 0  Traveler  UNTOUCHED - player_test_kit_fixture.sql owns it (kit,
--                                           stats, spell book, which includes Recall; a traveler's
--                                           Recall lands on 'default', where the training dummy is).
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
-- Two of one side, one of the other, and the kitted character stays a traveler - the design points
-- the botprobe version carried, unchanged. Corwin and Sigrun are the names
-- .claude/design/plans/completed/chat_system.md already uses in its "who sees what" table; Isolde is
-- new, and the plan's other example name (Halvard, a traveler) is not used, because Wave2Test fills
-- that role and re-using the name for an Elvine would contradict the plan.
--
-- THE SLOT ORDER IS THE ORDER OF characters.id. account_service::characters_of selects the account's
-- characters with no ORDER BY (database::select writes none), SQLite answers it through
-- idx_characters_account, whose entries run in (account_id, rowid) order, and the client draws slot i
-- from row i unsorted. So the slots are the ids ascending: Wave2Test, created first, then the three in
-- the order the single insert below writes them. A character deleted and re-created moves to the last
-- slot. Confirm the name on screen before entering - a wrong pick silently changes the faction.
--
-- Faction values are hb::shared::game::faction (src/shared/game/entity.h): 0 traveler, 1 neutral,
-- 2 enemy, 3 aresden, 4 elvine. 1 and 2 are creature-only and are never written to a player row.
--
-- NO KIT. The three are chat speakers, not fighters or casters: level 1, empty bag, empty spell book,
-- civilians (engagement 0), exactly as the botprobe version minted them. None knows Recall.
--
-- New characters are minted exactly as the login server mints them (accounts.cpp
-- create_character_verdict): the stat block is the Warrior preset (16/12/12/10/10/10/10), which sums
-- to character_stat_creation_sum (80) at level 1 with an empty point pool, so the world-enter
-- stat-cap check and the point reconcile both pass without correcting anything; charisma is the
-- orphaned column from migration 0010, still NOT NULL, so it takes the base floor (10) and is never
-- read; cur_hp / cur_mp / cur_sp are NULL, "not stored yet", so the server derives full pools; and the
-- position row is the starting map with the (-1,-1) use-initial-point sentinel and direction 4 - the
-- identical row create-character writes. All three enter on 'default' at its single spawn point
-- (134,37), beside Wave2Test's Recall destination. Death re-homes a factioned character for good
-- (revive_destination: Aresden -> 'aresden', Elvine -> 'elvine', persisted), and this file does NOT
-- move them back - its position insert is guarded. To re-park them, with the three OUT of the world
-- and world.db attached as `w` exactly as the runner below attaches it:
--   UPDATE character_position
--     SET map_id = (SELECT id FROM w.maps WHERE internal_name = 'default'), x = -1, y = -1, direction = 4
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
-- FAILS LOUDLY, BEFORE ANY player.db ROW IS WRITTEN. The guard's three named CHECKs are the error
-- message: the runner raises sqlite3.IntegrityError with the name and the transaction is abandoned.
--   wave2test_login_missing_nothing_was_changed      account 'wave2test' or its 'Wave2Test' is absent -
--                                                    create them through the client first
--                                                    (.claude/docs/agent_bridge_playbook.md), then run.
--   faction_name_taken_elsewhere_nothing_was_changed Corwin, Isolde or Sigrun already belongs to a
--                                                    DIFFERENT account (names are unique, NOCASE).
--   wave2test_slots_full_nothing_was_changed         the account would pass net::character_slot_count
--                                                    (4); characters_of would silently drop the extra.
--   starting_map_missing_from_world_nothing_was_changed
--                                                    world.db has no map 'default' to start them on.
-- A runner that did not attach world.db fails on "no such table: w.maps", also before any write.
--
-- COST: this takes wave2test to 4 of its 4 slots. A further test character needs a new account,
-- created through the client the usual way.
--
-- TO REMOVE THEM AGAIN (Wave2Test and the account stay; character_position, character_spells and
-- player_items hang off characters ON DELETE CASCADE and go with them):
--   DELETE FROM characters WHERE name IN ('Corwin', 'Isolde', 'Sigrun')
--     AND account_id = (SELECT id FROM accounts WHERE name = 'wave2test');
--
-- HOW TO RUN IT (from the repo root, in Git Bash; bare `python`, and the servers may stay up). The
-- trailing backslashes are Bash line continuations - in PowerShell, paste it as ONE line instead:
--   python -c "import sqlite3,pathlib; \
--     s=pathlib.Path('stage/server/db/dev/player_chat_faction_fixture.sql').read_text(encoding='utf-8'); \
--     c=sqlite3.connect('file:bin/server/data/player.db',uri=True,timeout=30,isolation_level=None); \
--     c.execute('PRAGMA busy_timeout = 30000'); c.execute('PRAGMA foreign_keys = ON'); \
--     c.execute('ATTACH DATABASE ? AS w', ('file:bin/server/data/world.db?mode=ro',)); \
--     c.executescript('BEGIN IMMEDIATE;'+s+';COMMIT;'); c.close()"
-- The runner supplies the transaction (a character and its position row must land together, the
-- same rule accounts.cpp follows), the busy timeout (the servers hold the database open in WAL
-- mode), foreign_keys = ON, which this file relies on for the position row's reference, and
-- world.db attached READ-ONLY as `w` (uri=True is what makes mode=ro mean read-only): the position
-- row stores the starting map's world.db maps(id), looked up there by name and never written here
-- as a literal (integer keys, MySQL plan phase P1, 2026-09-29).
--
-- AND VERIFY IT - one line, works in either shell. Expect four rows in slot order: Wave2Test 0,
-- Corwin 4, Isolde 4, Sigrun 3, the three new ones on default/-1/-1 until they first enter:
--   python -c "import sqlite3; c=sqlite3.connect('bin/server/data/player.db'); c.execute('ATTACH ? AS w', ('bin/server/data/world.db',)); print(*c.execute('''SELECT c.id, c.name, c.faction, c.engagement, c.level, m.internal_name, p.x, p.y FROM characters c JOIN accounts a ON a.id = c.account_id LEFT JOIN character_position p ON p.character_id = c.id LEFT JOIN w.maps m ON m.id = p.map_id WHERE a.name = 'wave2test' ORDER BY c.id'''), sep=chr(10))"

-- 1. The roster, named once, in slot order. A TEMP table lives in the connection's temp database and
--    dies with it; it never touches player.db. NOCASE matches characters.name, so every comparison
--    below agrees whichever side it is read from.
CREATE TEMP TABLE faction_roster (
	character_name TEXT NOT NULL COLLATE NOCASE PRIMARY KEY,
	slot_order INTEGER NOT NULL UNIQUE,
	faction INTEGER NOT NULL CHECK (faction IN (3, 4))
) STRICT;
INSERT INTO faction_roster (character_name, slot_order, faction) VALUES
	('Corwin', 1, 4),  -- Elvine
	('Isolde', 2, 4),  -- Elvine, the second member of a side
	('Sigrun', 3, 3);  -- Aresden

-- 2. The login, looked up by account AND its traveler (both columns are COLLATE NOCASE).
CREATE TEMP TABLE faction_target (
	account_id INTEGER NOT NULL PRIMARY KEY
) STRICT;
INSERT INTO faction_target (account_id)
	SELECT a.id
	FROM accounts a
	JOIN characters c ON c.account_id = a.id
	WHERE a.name = 'wave2test'
	  AND c.name = 'Wave2Test';

-- 3. Fail loudly: every CHECK's name is its error message, and nothing in player.db is written yet.
--    slots_after = the account's characters now + the roster names it does not own yet.
CREATE TEMP TABLE faction_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	target_count INTEGER NOT NULL,
	taken_elsewhere INTEGER NOT NULL,
	slots_after INTEGER NOT NULL,
	start_map_count INTEGER NOT NULL,
	CONSTRAINT wave2test_login_missing_nothing_was_changed CHECK (target_count = 1),
	CONSTRAINT faction_name_taken_elsewhere_nothing_was_changed CHECK (taken_elsewhere = 0),
	CONSTRAINT wave2test_slots_full_nothing_was_changed CHECK (slots_after <= 4),
	CONSTRAINT starting_map_missing_from_world_nothing_was_changed CHECK (start_map_count = 1)
) STRICT;
INSERT INTO faction_guard (id, target_count, taken_elsewhere, slots_after, start_map_count)
	SELECT 1,
		(SELECT count(*) FROM faction_target),
		(SELECT count(*) FROM characters c
		 JOIN faction_roster r ON r.character_name = c.name
		 WHERE c.account_id NOT IN (SELECT account_id FROM faction_target)),
		(SELECT count(*) FROM characters c WHERE c.account_id IN (SELECT account_id FROM faction_target))
		+ (SELECT count(*) FROM faction_roster r
		   WHERE NOT EXISTS (SELECT 1 FROM characters c WHERE c.name = r.character_name)),
		(SELECT count(*) FROM w.maps WHERE internal_name = 'default');

-- 4. The three characters, in slot order, so AUTOINCREMENT hands out their ids - and with them their
--    character-select slots - in that order. Every column the login server writes, plus level,
--    hunger, faction, engagement, criminal_count, the pools and experience stated explicitly.
INSERT INTO characters
	(account_id, name, sex, skin, hair_style, hair_color, underwear_color,
	 strength, vitality, dexterity, intelligence, magic, spirit, agility, charisma,
	 level, unspent_stat_points, hunger, faction, engagement, criminal_count,
	 cur_hp, cur_mp, cur_sp, experience, created_at)
	SELECT t.account_id, r.character_name, 0, 0, 0, 0, 0,
	       16, 12, 12, 10, 10, 10, 10, 10,
	       1, 0, 100, r.faction, 0, 0,
	       NULL, NULL, NULL, 0, CAST(strftime('%s', 'now') AS INTEGER)
	FROM faction_roster r
	CROSS JOIN faction_target t
	WHERE NOT EXISTS (SELECT 1 FROM characters c WHERE c.name = r.character_name)
	ORDER BY r.slot_order;

-- 5. The starting-position row every character must have before the world server can read it
--    (accounts.cpp writes the pair in one transaction). map_id is world.db's id for 'default'.
INSERT INTO character_position (character_id, map_id, x, y, direction)
	SELECT c.id, (SELECT m.id FROM w.maps m WHERE m.internal_name = 'default'), -1, -1, 4
	FROM characters c
	JOIN faction_roster r ON r.character_name = c.name
	WHERE c.account_id IN (SELECT account_id FROM faction_target)
	  AND NOT EXISTS (SELECT 1 FROM character_position p WHERE p.character_id = c.id);

-- 6. Re-assert the three factions where they differ, so a second run writes nothing and a run after
--    a hand-edited row repairs it. Wave2Test is deliberately absent: it stays a traveler, the
--    matrix's traveler leg, and player_test_kit_fixture.sql owns its row.
UPDATE characters
	SET faction = (SELECT r.faction FROM faction_roster r WHERE r.character_name = characters.name)
	WHERE account_id IN (SELECT account_id FROM faction_target)
	  AND name IN (SELECT character_name FROM faction_roster)
	  AND faction IS NOT (SELECT r.faction FROM faction_roster r WHERE r.character_name = characters.name);

DROP TABLE temp.faction_guard;
DROP TABLE temp.faction_target;
DROP TABLE temp.faction_roster;
