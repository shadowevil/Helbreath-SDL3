-- player.db DEV FIXTURE - equipment for the eight SyncProbe characters. NOT A MIGRATION.
-- DEV ONLY. Companion to player_multi_client_sync_fixture.sql, which mints the eight and assigns
-- their factions (SyncProbe1..3 Aresden, 4..6 Elvine, 7..8 traveler); this arms them. RUN IT SECOND,
-- and have all eight OUT of the world when it runs.
--
-- This file lives in stage/server/db/dev/, which is not one of the three migration directories
-- (player/, world/, gamedata/). database::apply_migrations (shared/db/database.cpp) is handed ONE
-- named directory, <assets_dir>/db/<database>/, and iterates only that; the only names ever passed
-- are "player", "gamedata" and "world" (server/app.cpp:263, loginserver/app.cpp:232). db/dev/ is
-- therefore never scanned, never checksummed and never reaches schema_migrations. It has no NNNN
-- number and takes no `-- release:` header for the same reason. Authored against sql_release
-- 0.0.2-alpha. It is run BY HAND; the command is at the bottom of this header.
--
-- WHY IT EXISTS
-- The real creation path grants NOTHING: loginserver/accounts.cpp writes no player_items row, so the
-- eight SyncProbe characters come out of the sync fixture empty-handed. Three legs of the
-- multi-client test are then unreachable - EQUIP has nothing to put on, UNEQUIP has nothing to take
-- off, DROP has nothing to throw - and a fourth is measured on the wrong code path, because a
-- bare-handed swing is not the armed swing (different stance, different animation, different
-- damage source). This gives every one of the eight a wielded weapon, worn garments, a spare
-- equippable sitting in the bag and a droppable stack.
--
-- IT MATCHES WHAT THE GAME ITSELF WRITES, COLUMN FOR COLUMN
-- A hand-written player_items row that differs from a real one shows up during the test as a sync
-- bug and costs the night, so the shape was taken from the code that mints real rows and checked
-- against rows the running game actually left in the dev database.
--
-- There are exactly two mint sites, and they write the SAME eleven columns in the same shape:
-- ground pickup and shop purchase (server/world_runtime.cpp, the two m_player.insert("player_items")
-- calls). Equipping is not a mint - handle_equip / handle_unequip flip `location` and stamp
-- `last_updated` and TOUCH NOTHING ELSE, deliberately ("equipping only ever flips location, so the
-- item's pos_x/pos_y/pos_z still hold the bag coordinates it had before it was worn"), so an
-- equipped row still carries the bag slot it was minted into. That is why the equipped rows below
-- carry bag coordinates: it is what the real path leaves behind, not an oversight.
--
--   COLUMN              WHAT THE REAL PATH WRITES                      WHAT THIS FIXTURE WRITES
--   guid                not written - takes the rowid                  same, not written
--   account_id          session.account_id                             characters.account_id (joined)
--   character_id        session.character_id                           characters.id (joined)
--   item_id             the definition's id                            same
--   quantity            the stack size; 1 for a non-stackable          1, or 20 for the jelly stack
--   location            0 (inventory) at mint; equip flips it to 1     0 or 1, per the loadout below
--   pos_x               157 + ((slot % 5) - 2) * 16                    same, for slots 0..5
--   pos_y               125 + ((slot / 5) - 2) * 16                    same, for slots 0..5
--   pos_z               max(bag pos_z) + 1, floor 1, capped at 255     1..6, the same sequence
--   current_durability  the definition's max_durability, fresh         1000 (gear) / 0 (the jelly)
--   obtained_when       now_epoch_ms()                                 now, in ms (see below)
--   last_updated        now_epoch_ms()                                 same
--   usage_count         NOT WRITTEN - takes migration 0009's DEFAULT 0 same, not written
--
-- inventory_center_x/y (157,125) and pickup_fan_step (16) are the constants at the top of
-- world_runtime.cpp; `slot` is bag_item_count() at the moment of the mint, so six items picked up in
-- a row by an empty-handed character land at (125,93) (141,93) (157,93) (173,93) (189,93) (125,109)
-- with pos_z 1..6. That is exactly the sequence below - the state this file writes is a state the
-- real path could have produced, by picking six things up and then wearing four of them.
--
-- CHECKED AGAINST REAL ROWS, not just against the code. The dev database's existing player_items
-- rows confirm every value that matters: freshly acquired gear sits at current_durability 1000
-- (shoes, wooden_shield, skirt, cape, wizard_hat, shirt rows), a non-wearable sits at 0 (slime_jelly
-- rows, whose definition has max_durability 0), usage_count is 0 on all 32 rows, and three separate
-- characters carry a dagger at pos (173,109) - which is the fan formula's slot 8 exactly, i.e. a row
-- the real mint path wrote. Note that the two 9-item "kits" in that database (probehero's and the
-- copy made of it for Botfighter on 2026-09-03, see claude_docs/agent_bridge_playbook.md) were
-- HAND-SEEDED and are NOT evidence of anything - their (40,40)+34 grid matches no formula in the
-- server. They were excluded from the comparison.
--
-- THE ONE DELIBERATE DIVERGENCE is timestamp precision: the real path stamps now_epoch_ms() with
-- millisecond resolution, this file rounds to the second (strftime('%s') * 1000). Both columns are
-- WRITE-ONLY in the current server - obtained_when is never read anywhere, and last_updated is only
-- ever overwritten - so the rounding cannot be observed. It is called out rather than hidden.
--
-- WHICH ITEMS, AND WHY THESE
-- Every item used here is one a REAL character in the dev database already has EQUIPPED, which is
-- the strongest available evidence that the client has art for it and will draw the overlay. An item
-- that rendered as nothing would look exactly like a failed equipment broadcast, which is the one
-- failure this test must not manufacture for itself.
--
--   1  dagger         right_hand (8)  wielded: arms the swing, so the combat stance and the attack
--                                     animation differ from the bare-handed path
--   6  shirt          arms (3)        worn: dresses the doll
--   7  trousers       pants (4)       worn: dresses the doll
--   2  wooden_shield  left_hand (7)   worn/varied - free slot, no clash with the dagger
--   5  longboots      leggings (5)    worn/varied
--   15 cape           back (12)       worn/varied - the most visible overlay of the four
--   16 wizard_hat     head (1)        worn/varied
--   10 slime_jelly    not worn        the droppable stack: a pure resource with no use-effect, so
--                                     dropping and picking it up tests only drop and pickup
--
-- DELIBERATELY NOT USED: skirt (9) is sex_restriction 2 (female) and all eight SyncProbes are sex 0,
-- so a pre-equipped skirt would be a state the server would never have allowed (handle_equip
-- rejects it) - exactly the kind of impossible row that reads as a bug. shoes (4) appears in the dev
-- database only in a BAG, never equipped, so its worn overlay is unproven; longboots (5) is the
-- proven footwear and is used instead. gold (12) is omitted: currency is exempt from the bag cap and
-- opens the shop legs of testing, but none of that is on this test's list.
--
-- THE BAG CAP IS THE REASON THE JELLY STACK IS 20 AND NOT 50
-- world_runtime.h's inventory_item_max is 50 and bag_item_load() counts a stack's FULL QUANTITY, not
-- one per row, over bag-located items only (equipped items and currency are exempt). Pickup is
-- rejected outright at the cap. With the loadout below the bag holds 1 + 20 = 21, leaving 29 units
-- of headroom - enough for a character to pick up another's entire dropped stack (21 + 20 = 41) and
-- still have room. A 50-jelly stack, which is what the real database's slime_jelly rows happen to
-- carry, would put the bag at 51 and REJECT THE VERY FIRST PICKUP of the test with a "bag full"
-- notice that looks precisely like a broadcast failure.
--
-- Related cap, not a problem here but worth knowing: the ground holds per_tile_max = 12 items per
-- tile (server/app.cpp). The eight spawn stacked on ONE tile, so they can drop 12 things between
-- them before the tile refuses more. One drop each is fine; two each is not.
--
-- THE LOADOUT - four pieces worn, two in the bag, so unequip and equip are BOTH reachable with no
-- prior step, and the droppable stack can be thrown without disarming anyone:
--
--   slot 0  dagger (1)          EQUIPPED   pos (125, 93) z 1   durability 1000
--   slot 1  shirt (6)           EQUIPPED   pos (141, 93) z 2   durability 1000
--   slot 2  trousers (7)        EQUIPPED   pos (157, 93) z 3   durability 1000
--   slot 3  varied worn piece   EQUIPPED   pos (173, 93) z 4   durability 1000
--   slot 4  varied spare piece  IN THE BAG pos (189, 93) z 5   durability 1000
--   slot 5  slime_jelly (10) x20 IN THE BAG pos (125,109) z 6  durability 0
--
-- EVERY ONE OF THE EIGHT GETS A DIFFERENT PAIR. Eight identical loadouts make a mis-attributed
-- equipment broadcast invisible - if all eight wear the same thing, an overlay drawn on the wrong
-- player looks correct. The worn piece and the bag spare are varied together, giving eight distinct
-- (worn, spare) pairs out of the four-item pool, on top of the eight distinct hair colours the
-- character fixture already gives them. In every case the spare's target slot is FREE, so equipping
-- it displaces nothing and the equip leg needs no setup:
--
--   SyncProbe1  wears wizard_hat (head)      spare wooden_shield -> left_hand, free
--   SyncProbe2  wears cape (back)            spare longboots     -> leggings,  free
--   SyncProbe3  wears longboots (leggings)   spare wizard_hat    -> head,      free
--   SyncProbe4  wears wooden_shield (l.hand) spare cape          -> back,      free
--   SyncProbe5  wears wizard_hat (head)      spare longboots     -> leggings,  free
--   SyncProbe6  wears cape (back)            spare wooden_shield -> left_hand, free
--   SyncProbe7  wears longboots (leggings)   spare cape          -> back,      free
--   SyncProbe8  wears wooden_shield (l.hand) spare wizard_hat    -> head,      free
--
-- The dagger is right_hand and the shield is left_hand, so they never contend; no two-hand item is
-- used, so handle_equip's two-hand conflict path is never tripped by the starting state.
--
-- THE LOADOUT AXIS AND THE FACTION AXIS ARE INDEPENDENT, deliberately. The character fixture splits
-- the eight into contiguous faction blocks (1..3 Aresden, 4..6 Elvine, 7..8 traveler) and gives each
-- a distinct hair colour whose family reads the faction; the eight (worn, spare) pairs above cut
-- across those blocks and repeat no pair. So a wrongly attributed equipment broadcast cannot hide
-- behind a faction grouping, and a faction mix-up cannot hide behind a loadout grouping - each axis
-- is a separate, independent way to name which of the eight a given doll is.
--
-- DURABILITY IS HARD-CODED, AND SAFELY SO. current_durability must equal the definition's
-- max_durability from world.db items - a CROSS-DATABASE value this connection cannot join to. All
-- seven equippables above carry max_durability 1000 and slime_jelly carries 0 (world.db items,
-- migrations 0023 / 0024 / 0032-0036, re-confirmed at authoring), and both numbers are corroborated
-- by real rows in player.db. Drift is survivable in both directions: the world server CLAMPS the
-- loaded value into [0, max_durability] at world-enter, so a value that grew too large is corrected
-- silently, and one that is too small merely means slightly worn gear. Neither can produce a sync
-- fault. The verify command at the bottom re-checks the numbers against world.db anyway.
--
-- RUN IT AFTER player_multi_client_sync_fixture.sql - it grants to characters, so the characters
-- must exist. If they do not, it inserts nothing at all and reports nothing; that is not an error,
-- it is the guard.
--
-- RUN IT BEFORE THE EIGHT LOG IN. The world server loads the whole inventory into the session at
-- world-enter (handle_world_enter) and mutates it from memory afterwards, so a character already in
-- the world will not see items added underneath it, and its next save can write over them. No server
-- RESTART is needed - just have the eight out of the world when this runs.
--
-- RE-RUNNABLE. Eligibility is resolved ONCE, before any insert: the roster is trimmed to SyncProbe
-- characters that exist AND own no player_items row at all, and the six inserts then run unguarded
-- against that trimmed roster. Resolving it up front is deliberate - a per-insert NOT EXISTS guard
-- would see the rows the earlier inserts had just added and grant only the first item. A second run
-- therefore grants nothing, and - like the character fixture - it does NOT repair drift: a
-- SyncProbe that has been played with keeps whatever it now owns, because a re-grant would create a
-- duplicate kit rather than restore the original one.
--
-- TO REMOVE THE GEAR AGAIN (leaves the characters and accounts in place):
--   DELETE FROM player_items WHERE character_id IN (SELECT id FROM characters WHERE name LIKE 'SyncProbe%');
-- To remove the characters entirely, use the sync fixture's teardown instead - CHARACTERS FIRST,
-- THEN ACCOUNTS. characters.account_id REFERENCES accounts(id) with NO cascade
-- (0002_characters.sql), so deleting an account that still owns a character FAILS with a foreign-key
-- error; deleting the characters first is safe, because player_items and character_position both
-- hang off characters ON DELETE CASCADE and go with them - including every row this file wrote.
--
-- HOW TO RUN IT (from the repo root, in Git Bash; bare `python`, and the servers may stay up). The
-- trailing backslashes are Bash line continuations - in PowerShell, paste it as ONE line instead:
--   python -c "import sqlite3,pathlib; \
--     s=pathlib.Path('stage/server/db/dev/player_multi_client_sync_gear_fixture.sql').read_text(encoding='utf-8'); \
--     c=sqlite3.connect('bin/server/data/player.db',timeout=30,isolation_level=None); \
--     c.execute('PRAGMA busy_timeout = 30000'); c.execute('PRAGMA foreign_keys = ON'); \
--     c.executescript('BEGIN IMMEDIATE;'+s+';COMMIT;'); c.close()"
-- The runner supplies the transaction (a character's kit lands whole or not at all), the busy
-- timeout (the servers hold the database open in WAL mode) and foreign_keys = ON, which the
-- account_id and character_id references rely on.
--
-- AND VERIFY IT - one line, works in either shell. Expect 48 rows, SIX per character: four at
-- location 1 and two at location 0, with every current_durability equal to the max_durability the
-- world.db definition carries:
--   python -c "import sqlite3; c=sqlite3.connect('bin/server/data/player.db'); c.execute('ATTACH ? AS w', ('bin/server/data/world.db',)); print(*c.execute('''SELECT ch.name, pi.item_id, i.item_name, pi.quantity, pi.location, pi.pos_x, pi.pos_y, pi.pos_z, pi.current_durability, i.max_durability, pi.usage_count FROM player_items pi JOIN characters ch ON ch.id = pi.character_id JOIN w.items i ON i.id = pi.item_id WHERE ch.name LIKE 'SyncProbe%' ORDER BY ch.name, pi.pos_z'''), sep=chr(10))"

-- 0. The roster: who gets what. A TEMP table lives in the connection's temp database, so it touches
--    neither player.db's schema nor its migration history, and it dies with the connection.
CREATE TEMP TABLE sync_gear (
	character_name TEXT NOT NULL,
	worn_item_id INTEGER NOT NULL, -- kit slot 3, equipped
	bag_item_id INTEGER NOT NULL   -- kit slot 4, in the bag
);
INSERT INTO sync_gear (character_name, worn_item_id, bag_item_id) VALUES
	('SyncProbe1', 16,  2),  -- wears wizard_hat,    spare wooden_shield
	('SyncProbe2', 15,  5),  -- wears cape,          spare longboots
	('SyncProbe3',  5, 16),  -- wears longboots,     spare wizard_hat
	('SyncProbe4',  2, 15),  -- wears wooden_shield, spare cape
	('SyncProbe5', 16,  5),  -- wears wizard_hat,    spare longboots
	('SyncProbe6', 15,  2),  -- wears cape,          spare wooden_shield
	('SyncProbe7',  5, 15),  -- wears longboots,     spare cape
	('SyncProbe8',  2, 16);  -- wears wooden_shield, spare wizard_hat

-- 1. Eligibility, resolved ONCE and only once: keep a roster entry only if that character exists and
--    owns nothing at all. Doing this here rather than as a NOT EXISTS on each insert is what makes
--    the file re-runnable - a per-insert guard would see the rows the previous insert had just
--    written and stop after the first item. c.name is COLLATE NOCASE, so the compare is too.
DELETE FROM sync_gear
WHERE NOT EXISTS (
	SELECT 1 FROM characters c
	WHERE c.name = sync_gear.character_name
	  AND NOT EXISTS (SELECT 1 FROM player_items pi WHERE pi.character_id = c.id));

-- 2. Kit slot 0 - the dagger, WIELDED. Minted at bag slot 0 and then worn, which is why it carries
--    bag coordinates: equipping preserves pos_x/pos_y/pos_z and flips location only.
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT c.account_id, c.id, 1, 1, 1, 125, 93, 1, 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000
	FROM sync_gear g
	JOIN characters c ON c.name = g.character_name;

-- 3. Kit slot 1 - the shirt, WORN (arms slot).
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT c.account_id, c.id, 6, 1, 1, 141, 93, 2, 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000
	FROM sync_gear g
	JOIN characters c ON c.name = g.character_name;

-- 4. Kit slot 2 - the trousers, WORN (pants slot).
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT c.account_id, c.id, 7, 1, 1, 157, 93, 3, 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000
	FROM sync_gear g
	JOIN characters c ON c.name = g.character_name;

-- 5. Kit slot 3 - the VARIED worn piece, so no two neighbours look alike and a wrongly attributed
--    equipment broadcast is visible. All four candidates carry max_durability 1000.
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT c.account_id, c.id, g.worn_item_id, 1, 1, 173, 93, 4, 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000
	FROM sync_gear g
	JOIN characters c ON c.name = g.character_name;

-- 6. Kit slot 4 - the VARIED spare, left IN THE BAG so equip is reachable with no prior unequip. Its
--    target slot is free on every character (see the loadout table in the header).
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT c.account_id, c.id, g.bag_item_id, 1, 0, 189, 93, 5, 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000
	FROM sync_gear g
	JOIN characters c ON c.name = g.character_name;

-- 7. Kit slot 5 - the droppable stack. 20, not 50: bag_item_load counts a stack's whole quantity
--    against inventory_item_max (50), and 1 + 50 would reject the first pickup of the test.
--    slime_jelly's definition is indestructible (max_durability 0), so its durability is 0, exactly
--    as the real slime_jelly rows in this database carry.
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT c.account_id, c.id, 10, 20, 0, 125, 109, 6, 0,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000,
	       CAST(strftime('%s', 'now') AS INTEGER) * 1000
	FROM sync_gear g
	JOIN characters c ON c.name = g.character_name;

DROP TABLE sync_gear;
