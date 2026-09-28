-- player.db DEV FIXTURE - chat faction matrix. NOT A MIGRATION.
--
-- This file lives in stage/server/db/dev/, which is not a data-migration directory. database::open
-- (shared/db/database.cpp) runs only <assets_dir>/db/<database>/data/ (db::migrations_dir), and
-- only for the three databases the servers name, so db/dev/ is never scanned, never checksummed and
-- never recorded. Nothing here is ever applied
-- automatically. It is run BY HAND, with the command recorded at the bottom of this header. Brought
-- up to the 2026-09-16 schema standards (STRICT tables, NULL for unset, criminal_count).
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
-- schema is code (player_model.cpp) and it ships no rows, and every account and character in it was
-- minted by the login server,
-- whose password hashing (a per-account salt plus a server-side pepper from config - see
-- 0001_accounts.sql) a fixture must not reimplement. So: a documented, repeatable, hand-run one-off.
--
-- WHAT IT DOES
-- Adds three characters to the existing test account 'botprobe' - the only account whose password
-- is documented (botpass1); every other account's hash is unrecoverable, so no other existing
-- character can actually be logged in. Together with the character already there, the account then
-- covers every cell of the chat matrix from credentials the harness already has:
--
--   Botfighter  faction 0  Traveler   UNTOUCHED - keeps its id, position, 9-item kit and its
--                                     recall home on 'default' (where the test dummy is). Escape no
--                                     longer recalls - it only cancels (.claude/design/plans/spells.md 4.50
--                                     item 6) - so reaching it now takes casting the Recall spell,
--                                     which player_recall_spell_fixture.sql grants Botfighter.
--                                     Reads both faction channels, speaks on neither, and is the
--                                     only character that sees the [Aresden] / [Elvine] tags.
--   Corwin      faction 4  Elvine     new
--   Isolde      faction 4  Elvine     new - the SECOND Elvine. One is not enough: with a single
--                                     member of a side, a line can only ever be seen by its own
--                                     speaker, which exercises the echo path and not the routing.
--                                     Two also separate own-line #e56c6c from other-line #d97a7a.
--   Sigrun      faction 3  Aresden    new - the cross-faction filter (must see neither Elvine) and
--                                     the [Aresden] tag on the traveler's side.
--
-- Corwin and Sigrun are the names .claude/design/plans/completed/chat_system.md already uses in its "who sees what"
-- table. Isolde is new; the plan's other example name (Halvard, a traveler) is not used, because
-- Botfighter already fills that role and re-using the name for an Elvine would contradict the plan.
-- Every other character in the database stays at faction 0, so travelers are not in short supply.
--
-- Faction values are hb::shared::game::faction (src/shared/game/entity.h): 0 traveler, 1 neutral,
-- 2 enemy, 3 aresden, 4 elvine. 1 and 2 are creature-only and are never written to a player row.
--
-- SAFE TO RUN WITH THE SERVERS UP, AND NO RESTART IS NEEDED. Neither server writes
-- characters.faction - the world server selects it once at world-enter and never includes it in a
-- save - so a periodic save cannot clobber it, and the login server reads the character list fresh
-- per request rather than caching it. A character already in the world keeps the faction its
-- session loaded; log out and back in to pick up a new value.
--
-- RE-RUNNABLE. Every insert is guarded by NOT EXISTS on the character name and the factions are
-- re-asserted on each run, so a second run changes nothing and a run after a hand-edited row
-- repairs the drift. It is a no-op if the 'botprobe' account is absent: on a fresh database, create
-- account botprobe / botpass1 and character Botfighter through the client first
-- (.claude/docs/agent_bridge_playbook.md), then run this.
--
-- New characters are minted exactly as the login server mints them (accounts.cpp): the stat block
-- sums to character_stat_creation_sum (seven stats at base 10 plus the 10 creation points, spent
-- here as Botfighter's warrior build) at level 1 with an empty point pool, so the world-enter
-- stat-cap check and the point reconcile both pass without correcting anything; charisma is the
-- orphaned column from migration 0010, still NOT NULL, so it takes the base floor and is never
-- read; cur_hp / cur_mp / cur_sp are NULL, "not stored yet", so the server derives full pools
-- (they were -1 standing in for that until the 2026-09-16 standards); and the position row is the starting map with the (-1,-1) use-initial-point sentinel and
-- direction 4 - the identical row create-character writes. The three enter on 'default' rather than
-- beside Botfighter, and used to be moved to their own faction-home town by pressing Escape - worth
-- watching, since both 'aresden' and 'elvine' are active maps, so it resolved for real. Escape no
-- longer recalls (it only cancels, .claude/design/plans/spells.md 4.50 item 6); none of the three knows the
-- Recall spell that replaced it, so re-homing them today needs either casting Recall after granting
-- it (see player_recall_spell_fixture.sql) or a direct position UPDATE, as the sync fixture's
-- RE-PARK block does for SyncProbe1..6.
--
-- COST: this takes botprobe to 4 of its 4 slots (net::character_slot_count). A further test
-- character needs a new account, created through the client the usual way.
--
-- HOW TO RUN IT (from the repo root; bare `python`, and the servers may stay up):
--   python -c "import sqlite3,pathlib; \
--     s=pathlib.Path('stage/server/db/dev/player_chat_faction_fixture.sql').read_text(encoding='utf-8'); \
--     c=sqlite3.connect('bin/server/data/player.db',timeout=30,isolation_level=None); \
--     c.execute('PRAGMA busy_timeout = 30000'); c.execute('PRAGMA foreign_keys = ON'); \
--     c.executescript('BEGIN IMMEDIATE;'+s+';COMMIT;'); c.close()"
-- The runner supplies the transaction (a character and its position row must land together, the
-- same rule accounts.cpp follows), the busy timeout (the servers hold the database open in WAL
-- mode), and foreign_keys = ON, which this file relies on for the position row's reference.

-- 1. Corwin - Elvine.
INSERT INTO characters
	(account_id, name, sex, skin, hair_style, hair_color, underwear_color,
	 strength, vitality, dexterity, intelligence, magic, spirit, agility, charisma,
	 level, unspent_stat_points, hunger, faction, engagement, criminal_count,
	 cur_hp, cur_mp, cur_sp, experience, created_at)
	SELECT a.id, 'Corwin', 0, 0, 0, 0, 0,
	       16, 12, 12, 10, 10, 10, 10, 10,
	       1, 0, 100, 4, 0, 0,
	       NULL, NULL, NULL, 0, CAST(strftime('%s', 'now') AS INTEGER)
	FROM accounts a
	WHERE a.name = 'botprobe'
	  AND NOT EXISTS (SELECT 1 FROM characters c WHERE c.name = 'Corwin');

-- 2. Isolde - the second Elvine.
INSERT INTO characters
	(account_id, name, sex, skin, hair_style, hair_color, underwear_color,
	 strength, vitality, dexterity, intelligence, magic, spirit, agility, charisma,
	 level, unspent_stat_points, hunger, faction, engagement, criminal_count,
	 cur_hp, cur_mp, cur_sp, experience, created_at)
	SELECT a.id, 'Isolde', 0, 0, 0, 0, 0,
	       16, 12, 12, 10, 10, 10, 10, 10,
	       1, 0, 100, 4, 0, 0,
	       NULL, NULL, NULL, 0, CAST(strftime('%s', 'now') AS INTEGER)
	FROM accounts a
	WHERE a.name = 'botprobe'
	  AND NOT EXISTS (SELECT 1 FROM characters c WHERE c.name = 'Isolde');

-- 3. Sigrun - Aresden.
INSERT INTO characters
	(account_id, name, sex, skin, hair_style, hair_color, underwear_color,
	 strength, vitality, dexterity, intelligence, magic, spirit, agility, charisma,
	 level, unspent_stat_points, hunger, faction, engagement, criminal_count,
	 cur_hp, cur_mp, cur_sp, experience, created_at)
	SELECT a.id, 'Sigrun', 0, 0, 0, 0, 0,
	       16, 12, 12, 10, 10, 10, 10, 10,
	       1, 0, 100, 3, 0, 0,
	       NULL, NULL, NULL, 0, CAST(strftime('%s', 'now') AS INTEGER)
	FROM accounts a
	WHERE a.name = 'botprobe'
	  AND NOT EXISTS (SELECT 1 FROM characters c WHERE c.name = 'Sigrun');

-- 4. The starting-position row every character must have before the world server can read it
--    (0002_characters.sql states the rule; accounts.cpp writes the pair in one transaction).
INSERT INTO character_position (character_id, map_name, x, y, direction)
	SELECT c.id, 'default', -1, -1, 4
	FROM characters c
	WHERE c.name IN ('Corwin', 'Isolde', 'Sigrun')
	  AND c.account_id = (SELECT id FROM accounts WHERE name = 'botprobe')
	  AND NOT EXISTS (SELECT 1 FROM character_position p WHERE p.character_id = c.id);

-- 5. Re-assert the three factions, so a second run repairs a hand-edited row rather than doing
--    nothing. Botfighter is deliberately absent from this list: it stays a traveler, which is both
--    the matrix's traveler leg and what keeps its recall home on the dummy's map - reachable today
--    by casting Recall (Escape itself no longer recalls; it only cancels).
UPDATE characters
	SET faction = CASE name
		WHEN 'Sigrun' THEN 3
		ELSE 4
	END
	WHERE name IN ('Corwin', 'Isolde', 'Sigrun')
	  AND account_id = (SELECT id FROM accounts WHERE name = 'botprobe');
