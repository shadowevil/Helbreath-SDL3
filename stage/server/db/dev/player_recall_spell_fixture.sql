-- player.db DEV FIXTURE - grants the Recall spell to one botprobe test character. NOT A MIGRATION.
--
-- This file lives in stage/server/db/dev/, which is not one of the three migration directories
-- (player/, world/, gamedata/). database::apply_migrations (shared/db/database.cpp) is handed ONE
-- named directory, <assets_dir>/db/<database>/, and iterates only that; the only names ever passed
-- are "player", "gamedata" and "world" (server/app.cpp:263, loginserver/app.cpp:232). db/dev/ is
-- therefore never scanned, never checksummed and never reaches schema_migrations. It has no NNNN
-- number and takes no `-- release:` header for the same reason. Authored against sql_release
-- 0.1.2-alpha. It is run BY HAND; the command is at the bottom of this header.
--
-- WHY IT EXISTS
-- recall_request (the old Escape-key recall) was retired this branch - Escape now only cancels
-- (design/plans/spells.md 4.50 item 6). The Recall spell (`recall`, world.db spells, migration
-- 0102, circle 1, ReqInt 20) is now the ONLY way to recall, and it calls the exact same
-- recall_player() the Escape key used to call (server/world_runtime.cpp:10763-10807) - a random spawn
-- point of the caster's faction-home town - so it needs verifying in game. 0012_character_spells.sql
-- carries deliberately no seed data (a character's book is live player state, granted only through
-- play or a one-off dev write, never a permanent migration row), so a character has to be GIVEN the
-- spell before that path can be exercised at all.
--
-- WHY NOT THE USER'S OWN CHARACTER
-- 'ShadowEvil' already knows `recall` (learned through ordinary play) and is the only character in
-- the dev database that does. The tester must not use it - it is the user's own character, not a test
-- fixture - so a botprobe character needs the grant instead.
--
-- WHICH botprobe CHARACTER, AND WHY BOTFIGHTER
-- botprobe has four characters (Botfighter, Corwin, Isolde, Sigrun - player_chat_faction_fixture.sql).
-- Checked against the live dev database before picking one, in case a character's spell book is
-- deliberately shaped for another test:
--
--   Botfighter  44 spells already granted (arrow_protection .. triple_energy_bolt, see the magic
--               testing history) and intelligence 200 - comfortably above recall's ReqInt 20, so the
--               cast gate needs no further change. Nothing in any fixture comment describes this
--               spread as deliberate for a purpose recall would interfere with; it reads as the
--               general-purpose magic-testing character, which recall testing fits naturally into.
--   Corwin      0 spells. player_chat_faction_fixture.sql never grants any - its purpose is the chat
--               faction matrix, not magic.
--   Sigrun      0 spells, same as Corwin.
--   Isolde      1 spell (`chill_wind`). No fixture comment documents this as deliberate - it reads as
--               leftover ad hoc test state, not a designed "empty/near-empty book" case - but it is
--               left alone anyway: Botfighter is a strictly better fit and there is no reason to touch
--               a second character.
--
-- Botfighter is therefore the natural pick, exactly as CLAUDE.md's SQL brief expected.
--
-- INTELLIGENCE, CHECKED AGAINST THE CAST GATE. spell.h's cast gate is
-- `learned AND character.intelligence >= spells.required_int`, both figures re-read at authoring time:
-- Botfighter's `characters.intelligence` is 200 (bin/server/data/player.db), recall's
-- `spells.required_int` is 20 (bin/server/data/world.db, matching world.db migration 0102's row). 200
-- clears 20 with headroom to spare, so no stat change is needed alongside the grant.
--
-- THIS DOES NOT ITSELF MOVE ANYONE. It only inserts the character_spells row; nothing about the
-- Recall spell's destination, its mana cost or its cooldown is touched here.
--
-- SAFE TO RUN WITH THE SERVERS UP, BUT THE CHARACTER MUST RE-ENTER THE WORLD TO SEE IT. The world
-- server loads a character's whole spell book ONCE, at world-enter, into session.known_spells
-- (world_runtime.cpp::load_character_spells, called from the world-enter handler) and nothing ever
-- reloads it mid-session; grant_spell (the in-game "learn a spell" path) updates both the database row
-- and the in-memory list together, but a row inserted from OUTSIDE that path only reaches the
-- database. And nothing in save_player writes character_spells at all, in either direction, so this
-- insert can never be clobbered by a periodic save and never needs the character to be offline to be
-- safe - only to be RELOADED to be visible. If Botfighter is already in the world when this runs, log
-- it out and back in before trying to cast Recall; if it is offline, the very next login picks the
-- spell up.
--
-- RE-RUNNABLE. The insert is guarded by NOT EXISTS on (character_id, internal_spell_name) - the same
-- pair character_spells' own UNIQUE constraint protects - so a second run changes nothing. It is a
-- no-op if 'botprobe' or 'Botfighter' is absent: create the account and character through the client
-- first (claude_docs/agent_bridge_playbook.md), then run this.
--
-- TO REVOKE IT AGAIN (leaves every other spell and the character otherwise untouched):
--   DELETE FROM character_spells
--     WHERE internal_spell_name = 'recall'
--       AND character_id = (SELECT id FROM characters WHERE name = 'Botfighter');
--
-- HOW TO RUN IT (from the repo root; bare `python`, and the servers may stay up - see above for why
-- Botfighter still needs a fresh login to see the grant):
--   python -c "import sqlite3,pathlib; \
--     s=pathlib.Path('stage/server/db/dev/player_recall_spell_fixture.sql').read_text(encoding='utf-8'); \
--     c=sqlite3.connect('bin/server/data/player.db',timeout=30,isolation_level=None); \
--     c.execute('PRAGMA busy_timeout = 30000'); c.execute('PRAGMA foreign_keys = ON'); \
--     c.executescript('BEGIN IMMEDIATE;'+s+';COMMIT;'); c.close()"
-- The runner supplies the transaction, the busy timeout (the servers hold the database open in WAL
-- mode) and foreign_keys = ON, which character_spells' account_id / character_id references rely on.
--
-- AND VERIFY IT - one line, works in either shell. Expect exactly one row, Botfighter/recall:
--   python -c "import sqlite3; c=sqlite3.connect('bin/server/data/player.db'); print(*c.execute('''SELECT ch.name, cs.internal_spell_name, ch.intelligence FROM character_spells cs JOIN characters ch ON ch.id = cs.character_id WHERE cs.internal_spell_name = 'recall' AND ch.name = 'Botfighter'''), sep=chr(10))"

-- 1. Grant `recall` to Botfighter, looked up by account + character name rather than a hard-coded id,
--    matching the other dev fixtures' convention. Guarded so a second run is a no-op.
INSERT INTO character_spells (account_id, character_id, internal_spell_name)
	SELECT c.account_id, c.id, 'recall'
	FROM characters c
	JOIN accounts a ON a.id = c.account_id
	WHERE a.name = 'botprobe'
	  AND c.name = 'Botfighter'
	  AND NOT EXISTS (
		SELECT 1 FROM character_spells cs
		WHERE cs.character_id = c.id AND cs.internal_spell_name = 'recall');
