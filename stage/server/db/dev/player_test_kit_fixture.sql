-- 2026-10-11: item ids remapped to the Item Forge rebuild (world data 0040; old -> new in its header). Prose below
-- that names old ids or items (wizard_hat, slime_jelly, trousers, long_bow) predates it; the VALUES rows are current.
-- 2026-10-19 (HB-0674): slot 6 is item 136 raw_walleye (the plain walleye, 11, is retired); item 10 is cooked_meat.
-- hb_player DEV FIXTURE - the in-game test kit for ONE character, named by the caller. NOT A MIGRATION.
--
-- This file lives in stage/server/db/dev/, which is not a data-migration directory. hb_schema runs only
-- <assets_dir>/db/<database>/data/ (src/schema/data_migrations.h, migrations_dir), so db/dev/ is never
-- scanned, never checksummed and never recorded. It has no NNNN number and takes no `-- release:`
-- header for the same reason. Authored against sql_release 0.1.2-alpha, to the 2026-09-16 schema
-- standards (NULL for unset, Unix-second timestamps, the (character_id, account_id) keys), moved to
-- integer keys in MySQL plan phase P1 and rewritten for MySQL in P6 (2026-09-30). It is run BY HAND;
-- the command is at the bottom of this header.
--
-- WHO IT KITS (HB-0190). The account and the character are PARAMETERS: two MySQL user variables the
-- caller sets in the same session, before this file's first statement.
--   @kit_account    the account's name     (accounts.name)
--   @kit_character  the character's name   (characters.name)
-- Nothing in this file names either. It used to hardcode one account and one character, so every
-- tester kitting another ran a hand-substituted copy. Run without both variables it refuses
-- (kit_account_and_character_not_set_nothing_was_changed, below). Where this header says "the
-- character", it means that one.
--
-- WHY IT EXISTS
-- The 2026-09-16 rebuild wiped the kitted 'botprobe' account, and the MySQL switch (2026-09-29) built
-- hb_player empty. A test login is a Warrior preset created through the client: level 1, no items, no
-- gold, no spells, no unspent points. That leaves about a third of the in-game checks unverifiable
-- (user decision 2026-09-28: "seed a fixture character"). This file kits one such character so items,
-- equip, spells, stats, sell and repair can all be exercised. The test-account pool
-- (src/tools/test_accounts/test_accounts.py) runs it for each pool character it leases out. The other
-- fixtures here (player_chat_faction_fixture.sql, the SyncProbe ones) write other characters; this
-- file touches the named character alone, so the order they run in does not matter.
--
-- WHY IT IS NOT A MIGRATION
-- hb_player ships no rows: its schema is code (src/schema/models/player_model.cpp) and its data is
-- disposable (user rule 2026-09-16), so a migration naming one character would do nothing on a fresh
-- schema and, anywhere real, would hand gold and levels to whoever claimed the name. The account and
-- character are NOT minted here either: the login server owns password hashing (a per-account salt plus
-- a server-side pepper), which a fixture must never reimplement. So it kits an EXISTING character,
-- found by account name AND character name, and refuses to run without one (see FAILS LOUDLY).
--
-- THE KIT - item ids are hb_world items(id), read from the dev world at authoring; the cross-schema key
-- player_items.item_id -> hb_world.items(id) refuses a wrong one. Spells are NAMED here (hb_world
-- spells.spell_name) and resolved to their spells(id) at run time, so no spell id is written into this
-- file. Bag coordinates follow the real mint path's fan (world_runtime.cpp next_bag_slot: x 157 +
-- ((slot % 5) - 2) * 16, y 125 + ((slot / 5) - 2) * 16, pos_z one above the bag's highest), i.e. ten
-- things picked up in a row and three of them then worn - equipping flips `location` only and keeps the
-- bag coordinates, exactly as handle_equip does. The two ranged rows (HB-0375, 2026-10-06) are slots 8 and 9
-- of that fan, picked up after the gold.
--
--   slot item                  qty    where      durability  what it makes checkable
--   0    1  dagger             1      EQUIPPED   1000/1000   armed swing; tooltip DAMAGE (3-6) and
--                                                            EQUIP SLOT (right hand); unequip
--   1    2  wooden_shield      1      EQUIPPED    350/1000   tooltip DEFENSE (5) and a short
--                                                            DURABILITY row; Tom's Repair (single
--                                                            and repair-all) has real work
--   2    5  longboots          1      EQUIPPED   1000/1000   second armour slot (leggings), DEFENSE 2
--   3    16 wizard_hat         1      bag        NULL/1000   EQUIP from the bag - head slot is free;
--                                                            a destructible stored NULL (HB-0135)
--   4    3  small_health_potion 5     bag        0 (none)    USE-EFFECT (heal 5-35), QUANTITY, sells
--                                                            for 100
--   5    10 cooked_meat        5      bag        0 (none)    food USE-EFFECT (satiate 10-20%), and a
--                                                            not_sellable notice (sell_price 0)
--   6    136 raw_walleye       10     bag        0 (none)    the sellable non-equip stack (max_stack 25),
--                                                            partial-stack sale, buy-back
--   7    12 gold               10000  bag        NULL (none) currency: Tom's smithy (180 / 320),
--                                                            Marta (110..450) and the wizard tower
--                                                            (learn costs 100..800) many times over;
--                                                            a stackable stored NULL (HB-0135)
--   8    17 long_bow           1      bag        800/800     the bow: EQUIP from the bag (two-handed, right
--                                                            hand), then shoot; durability row (HB-0375)
--   9    18 arrow              1000   bag        0 (none)    the ammunition, one full stack (max_stack 1000):
--                                                            a shot spends one; Tom sells more at 1 gold
--   10   14 pick_axe           1      bag       1000/1000   Mining's tool: EQUIP it, then strike the rocks
--                                                            east of the Training Dummy (HB-0645)
--
-- ONE STACK PER ITEM (HB-0376, user rule 2026-10-06): the kit holds each item_id once (kit_items.item_id is UNIQUE
-- below, so a second row of one item cannot be written into the kit), and a re-kit that finds drift deletes ALL
-- the character's rows first and mints the kit into the empty bag - a held stack is replaced, never added to, so
-- no run can leave a second arrow stack. Every stackable kit quantity stays within its max_stack (the arrow's
-- 1000 is exactly it). To top up one held stack instead of resetting, use player_grant_bow_and_arrows.sql.
--
-- The limit counts SLOTS (HB-0282): a stack is one slot, worn pieces count, gold takes none. The kit
-- holds few slots (ten) against inventory_item_max 50, so purchases and pickups fit. hunger is set to 50 and
-- cur_hp to 30 so a potion, a meal and the Heal spell each move a bar visibly (a use at full still
-- spends the item and restores 0 - apply_item_effect). HP regenerates, so use them early.
--
-- THE SPELL BOOK - four benign, self-castable spells, none of which can hurt a lone tester:
--   heal              circle 0  req int 12   restores HP (outcome set 3)
--   stamina_recovery  circle 1  req int 22   restores SP (outcome set 7)
--   defense_shield    circle 1  req int 26   applies status 2 'defense_shield' for 60 s (positive,
--                                            display fire_ring_blue) - the status icon bar's entry
--   recall            circle 1  req int 20   warps to a random spawn of the faction-home town
--                                            (outcome set 63, 15 mana; recall_player)
-- recall is here because it is the ONLY way to recall now (Escape only cancels, spells.md 4.50 item 6)
-- and it needs verifying in game. Its gates, read from hb_world spells: required_int 20 (26 clears it),
-- required_level 0, required_spirit 0. A character created through the client is a traveler and a
-- traveler's home is the starting map, so a cast lands on 'default' at its single spawn point (134,37),
-- beside the training dummy.
-- Deliberately not granted: the wizard tower still sells every other spell, so buying one is testable
-- (int 26 affords create_food, magic_missile, energy_bolt, arrow_protection, fire_ball, ...).
--
-- THE STAT BLOCK - consistent with the world-enter checks (world_runtime.cpp handle_world_enter):
-- int 26 is what defense_shield needs, and a level-1 character cannot hold it (80 points in total),
-- so the character is raised to level 8. Points: earned = character_creation_points (10) +
-- points_per_level (3) * (level - 1) = 31; allocated = sum of the seven stats - 7 * 10 = 26
-- (the Warrior's str 16 / vit 12 / dex 12 kept, int 10 -> 26); unspent = 31 - 26 = 5. The reconcile
-- (unspent = earned - allocated) therefore agrees with the stored 5 and changes nothing, the total
-- (96) and every stat sit far below stat_caps (560 / 200), and the 5 points light the Level-Up
-- pulse and the allocate dialog. experience 0 = the start of level 8. cur_mp / cur_sp are NULL,
-- "not stored yet", so the server derives full pools; charisma, appearance, faction, engagement,
-- criminal_count and the position row are left exactly as they are.
--
-- DURABILITY IS STORED AS A NUMBER, EXCEPT ON TWO ROWS. The real mint path (grant_item) writes the
-- definition's max_durability, so eight rows state it (the shield's 350 has to state a number against
-- max 1000 anyway). Two rows are stored NULL - "never initialised", which reads as full - so the
-- world-enter rule can be checked in game (HB-0135): a NULL on an item with no durability
-- (max_durability 0) STAYS NULL across an enter and a save, and a NULL on a destructible becomes its
-- max_durability.
--   gold        max_durability 0     NULL -> expect NULL after enter + logout (0 is the HB-0135 fault)
--   wizard_hat  max_durability 1000  NULL -> expect 1000 after enter + logout
-- So the hat reads as drifted once its character has been in the world, and the next run re-mints the
-- kit - which is what a run before a test is for. The verify query prints hb_world's max_durability
-- beside every row.
--
-- RE-RUNNABLE: IT RESETS TO THE KIT, AND A KITTED CHARACTER IS LEFT BYTE-FOR-BYTE ALONE.
--   * Items: if the character's player_items rows are exactly the kit (same count, and every kit row
--     matched on item_id, quantity, location, pos, durability and usage_count 0) nothing is touched.
--     Otherwise EVERY player_items row of that character is deleted and the kit re-minted - so a run
--     after a test session (things sold, bought, eaten, repaired, worn down) restores the kit rather
--     than stacking a second one. Account storage (character_id NULL) is never touched.
--   * Spells: the same rule on the set {heal, stamina_recovery, defense_shield, recall} - a spell
--     learned at the tower during testing is removed again, so learning stays testable.
--   * The character row: one UPDATE, guarded so it writes only when a kit column differs.
-- A second run on a kitted character therefore changes no row, guid or timestamp.
--
-- FAILS LOUDLY, BEFORE ANY hb_player ROW IS WRITTEN. Each guard is a TEMPORARY table whose named CHECK
-- is the error message: MySQL refuses the guard's row with ERROR 3819 "Check constraint '<name>' is
-- violated", mysql.exe stops, and the open transaction is rolled back with the session.
--   kit_account_and_character_not_set_nothing_was_changed
--                                                    @kit_account or @kit_character is unset or '' -
--                                                    set both in the same session (HOW TO RUN IT).
--   kit_character_missing_nothing_was_changed        the named account has no character of that name
--                                                    - create them through the client first
--                                                    (.claude/docs/agent_bridge_playbook.md), then run.
--   kit_spell_missing_from_world_nothing_was_changed a kit spell hb_world does not hold.
--
-- APPLY CONDITIONS. No server has to stop and none needs a restart, but THE CHARACTER MUST BE OUT OF
-- THE WORLD. handle_world_enter loads the stats, the bag and the spell book once into the session,
-- and save_player / persist_stats write level, experience, hunger, the pools and all seven stats
-- back from memory at every world save (about once a minute) and at logout - so a kit applied under
-- a live session is overwritten within a minute, and the session never sees the new items. Before
-- running: check worldserver.log for a 'player entered' of the character with no later leave, and for a
-- stray client or python probe still holding it. Log in AFTER the run.
--
-- CROSS-SCHEMA NOTE. Items sold during testing sit in hb_gamedata buyback_history for this character
-- and survive a re-kit; buying one back simply adds it to the bag. That is harmless. This file writes
-- hb_player only; hb_world is read for the spell lookup and never written.
--
-- TO REMOVE THE KIT (leaves the account, character, level and stats in place; <Character> is its name):
--   DELETE FROM player_items WHERE character_id = (SELECT id FROM characters WHERE name = '<Character>');
--   DELETE FROM character_spells WHERE character_id = (SELECT id FROM characters WHERE name = '<Character>');
--   DELETE FROM character_professions WHERE character_id = (SELECT id FROM characters WHERE name = '<Character>');
--
-- HOW TO RUN IT (PowerShell, from the repo root; the servers may stay up). -Query runs first, in the
-- same session as --input-file, so it is where the two parameters are set; --allow-write is required
-- because db_schemas.py is read-only by default (HB-0130):
--   python src/tools/scripts/db_schemas.py --allow-write --schema hb_player --query "SET @kit_account = '<account>', @kit_character = '<Character>'" --input-file stage\server\db\dev\player_test_kit_fixture.sql
-- The file is its own transaction (START TRANSACTION ... COMMIT): the reset and the re-mint land
-- together or not at all. db_schemas.py takes the credentials from bin/server/worldserver.json and
-- throws with mysql.exe's error text, which names the refusing CHECK. hb_world is named in the SQL: it
-- is the world schema's name in every channel (a scratch run substitutes its own hb_verify_ name).
--
-- AND VERIFY IT (read-only; put the character's name in the three places). Expect 11 item rows (3 at
-- location 1), the shield at 350 of 1000, the hat and the gold NULL, the four spells, and level 8 /
-- int 26 / unspent 5:
--   python src/tools/scripts/db_schemas.py --schema hb_player --query "SELECT pi.guid, pi.item_id, i.item_name, pi.quantity, pi.location, pi.pos_x, pi.pos_y, pi.pos_z, pi.current_durability, i.max_durability FROM player_items pi JOIN characters ch ON ch.id = pi.character_id JOIN hb_world.items i ON i.id = pi.item_id WHERE ch.name = '<Character>' ORDER BY pi.pos_z; SELECT cs.spell_id, s.spell_name FROM character_spells cs JOIN characters ch ON ch.id = cs.character_id JOIN hb_world.spells s ON s.id = cs.spell_id WHERE ch.name = '<Character>' ORDER BY 2; SELECT level, strength, vitality, dexterity, intelligence, magic, spirit, agility, unspent_stat_points, experience, hunger, cur_hp, cur_mp, cur_sp FROM characters WHERE name = '<Character>'"

START TRANSACTION;

-- 0. The parameters (WHO IT KITS in the header): @kit_account and @kit_character, set by the caller
--    in this session. Fail loudly when either is unset or empty, before anything is looked up.
CREATE TEMPORARY TABLE kit_parameter_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	parameters_set INTEGER NOT NULL,
	CONSTRAINT kit_account_and_character_not_set_nothing_was_changed CHECK (parameters_set = 2)
);
INSERT INTO kit_parameter_guard (id, parameters_set)
	VALUES (1, IF(IFNULL(@kit_account, '') = '', 0, 1) + IF(IFNULL(@kit_character, '') = '', 0, 1));

-- 1. The target, looked up by account AND character name. Both columns are case-insensitive,
--    utf8mb4_0900_as_ci, and that collation is NAMED here: a user variable carries the session's own,
--    and MySQL refuses to compare the two without being told which one wins (ERROR 1267). NULL when
--    either is missing; the guard below refuses that.
SET @kit_account_id = NULL;
SET @kit_character_id = NULL;
SELECT c.account_id, c.id
	INTO @kit_account_id, @kit_character_id
	FROM characters c
	JOIN accounts a ON a.id = c.account_id
	WHERE a.name = CONVERT(@kit_account USING utf8mb4) COLLATE utf8mb4_0900_as_ci
	  AND c.name = CONVERT(@kit_character USING utf8mb4) COLLATE utf8mb4_0900_as_ci;

-- 2. Fail loudly when the character is missing: the CHECK's name is the error message, and nothing
--    in hb_player has been written yet. A TEMPORARY table lives in this session only.
CREATE TEMPORARY TABLE kit_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	target_count INTEGER NOT NULL,
	CONSTRAINT kit_character_missing_nothing_was_changed CHECK (target_count = 1)
);
INSERT INTO kit_guard (id, target_count) VALUES (1, IF(@kit_character_id IS NULL, 0, 1));

-- 3. The kit, one row per bag slot in mint order (see THE KIT in the header). current_durability is
--    nullable: two rows are stored NULL on purpose (DURABILITY in the header).
CREATE TEMPORARY TABLE kit_items (
	slot INTEGER NOT NULL PRIMARY KEY,
	item_id INTEGER NOT NULL UNIQUE,
	quantity INTEGER NOT NULL,
	location INTEGER NOT NULL,
	pos_x INTEGER NOT NULL,
	pos_y INTEGER NOT NULL,
	pos_z INTEGER NOT NULL,
	current_durability INTEGER NULL
);
INSERT INTO kit_items (slot, item_id, quantity, location, pos_x, pos_y, pos_z, current_durability) VALUES
	(0,  2,     1, 1, 125,  93, 1,  200), -- dagger, wielded
	(1,  8,     1, 1, 141,  93, 2,  350), -- wooden_shield, worn and worn down: Repair's work
	(2, 37,     1, 1, 157,  93, 3,  250), -- boots, worn
	(3, 23,     1, 0, 173,  93, 4, NULL), -- aresdens_hero_cap, in the bag: the equip leg; a destructible stored NULL
	(4, 41,     5, 0, 189,  93, 5,    0), -- small_health_potion x5
	(5, 10,     5, 0, 125, 109, 6,    0), -- cooked_meat x5
	(6, 136,   10, 0, 141, 109, 7,    0), -- raw_walleye x10, the sellable stack
	(7,  1, 10000, 0, 157, 109, 8, NULL), -- gold; a stackable (max_durability 0) stored NULL
	(8,  6,     1, 0, 173, 109, 9,  300), -- short_bow, in the bag: equip it, then shoot (HB-0375); full durability
	(9,  7,  1000, 0, 189, 109, 10,   0), -- arrows x1000, one full stack (HB-0375); max_durability 0 stored 0 like the potions
	(10, 14,    1, 0, 125, 125, 11, 1000); -- pick_axe, in the bag: equip it to mine (HB-0645); full durability

-- The spell book, by name; each name resolved to hb_world's spells(id). A name hb_world does not hold
-- stays NULL, and the guard after it refuses the run by name. The collation is spells.spell_name's, so
-- the join compares like with like.
CREATE TEMPORARY TABLE kit_spells (
	spell_name VARCHAR(64) COLLATE utf8mb4_0900_bin NOT NULL PRIMARY KEY,
	spell_id INTEGER NULL
);
INSERT INTO kit_spells (spell_name) VALUES
	('heal'),
	('stamina_recovery'),
	('defense_shield'),
	('recall');
UPDATE kit_spells k
	JOIN hb_world.spells s ON s.spell_name = k.spell_name
	SET k.spell_id = s.id;

CREATE TEMPORARY TABLE kit_spell_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	unresolved INTEGER NOT NULL,
	CONSTRAINT kit_spell_missing_from_world_nothing_was_changed CHECK (unresolved = 0)
);
INSERT INTO kit_spell_guard (id, unresolved)
	SELECT 1, count(*) FROM kit_spells WHERE spell_id IS NULL;

-- 4. Drift, decided ONCE before anything is written: 0 when the character already holds exactly the
--    kit, 1 otherwise. Kit rows differ pairwise by item_id, so "same count and every kit row matched"
--    is an exact one-to-one match. One statement per count: MySQL cannot open a TEMPORARY table twice
--    in one statement.
SET @kit_item_count = (SELECT count(*) FROM kit_items);
SET @kit_held_items = (SELECT count(*) FROM player_items WHERE character_id = @kit_character_id);
SET @kit_unmatched_items = (
	SELECT count(*) FROM kit_items k
	WHERE NOT EXISTS (
		SELECT 1 FROM player_items pi
		WHERE pi.character_id = @kit_character_id
		  AND pi.account_id = @kit_account_id
		  AND pi.item_id = k.item_id
		  AND pi.quantity = k.quantity
		  AND pi.location = k.location
		  AND pi.pos_x = k.pos_x
		  AND pi.pos_y = k.pos_y
		  AND pi.pos_z = k.pos_z
		  AND pi.current_durability <=> k.current_durability
		  AND pi.usage_count = 0));
SET @kit_items_drifted = IF(@kit_held_items = @kit_item_count AND @kit_unmatched_items = 0, 0, 1);

SET @kit_spell_count = (SELECT count(*) FROM kit_spells);
SET @kit_held_spells = (SELECT count(*) FROM character_spells WHERE character_id = @kit_character_id);
SET @kit_unmatched_spells = (
	SELECT count(*) FROM kit_spells k
	WHERE NOT EXISTS (
		SELECT 1 FROM character_spells cs
		WHERE cs.character_id = @kit_character_id
		  AND cs.account_id = @kit_account_id
		  AND cs.spell_id = k.spell_id));
SET @kit_spells_drifted = IF(@kit_held_spells = @kit_spell_count AND @kit_unmatched_spells = 0, 0, 1);

-- 5. Items: on drift, clear the character's rows and re-mint the kit. Account storage
--    (character_id NULL) is not the character's and is never matched here.
DELETE FROM player_items
	WHERE character_id = @kit_character_id
	  AND @kit_items_drifted = 1;
INSERT INTO player_items
	(account_id, character_id, item_id, quantity, location, pos_x, pos_y, pos_z,
	 current_durability, obtained_when, last_updated)
	SELECT @kit_account_id, @kit_character_id, k.item_id, k.quantity, k.location, k.pos_x, k.pos_y, k.pos_z,
	       k.current_durability, UNIX_TIMESTAMP(), UNIX_TIMESTAMP()
	FROM kit_items k
	WHERE @kit_items_drifted = 1
	ORDER BY k.slot;

-- 6. Spells: the same rule on the spell book.
DELETE FROM character_spells
	WHERE character_id = @kit_character_id
	  AND @kit_spells_drifted = 1;
INSERT INTO character_spells (account_id, character_id, spell_id)
	SELECT @kit_account_id, @kit_character_id, k.spell_id
	FROM kit_spells k
	WHERE @kit_spells_drifted = 1
	ORDER BY k.spell_name;

-- 6b. Professions (HB-0645): Mining at skill 1, no progress, and no other profession. learned_at is kept when the
--     row is already right, so an unchanged re-kit writes nothing.
DELETE FROM character_professions
	WHERE character_id = @kit_character_id
	  AND NOT (profession_id = 1 AND skill = 1 AND progress = 0);
INSERT IGNORE INTO character_professions (character_id, profession_id, skill, progress, learned_at)
	VALUES (@kit_character_id, 1, 1, 0, UNIX_TIMESTAMP());

-- 7. The character: level 8, int 26, 5 unspent (the arithmetic is in THE STAT BLOCK), hunger 50 and
--    cur_hp 30 so the consumables show, full MP / SP. Written only when a column differs; <=> is
--    MySQL's NULL-safe equality.
UPDATE characters
	SET level = 8,
	    experience = 0,
	    strength = 16,
	    vitality = 12,
	    dexterity = 12,
	    intelligence = 26,
	    magic = 10,
	    spirit = 10,
	    agility = 10,
	    unspent_stat_points = 5,
	    hunger = 50,
	    cur_hp = 30,
	    cur_mp = NULL,
	    cur_sp = NULL,
	    -- HB-0629: the kit IS the creation items; the world must not grant them again on first entry.
	    starter_items_granted = 1
	WHERE id = @kit_character_id
	  AND NOT (level <=> 8 AND experience <=> 0
	           AND strength <=> 16 AND vitality <=> 12 AND dexterity <=> 12 AND intelligence <=> 26
	           AND magic <=> 10 AND spirit <=> 10 AND agility <=> 10 AND unspent_stat_points <=> 5
	           AND hunger <=> 50 AND cur_hp <=> 30 AND cur_mp <=> NULL AND cur_sp <=> NULL
	           AND starter_items_granted <=> 1);

DROP TEMPORARY TABLE kit_spell_guard;
DROP TEMPORARY TABLE kit_spells;
DROP TEMPORARY TABLE kit_items;
DROP TEMPORARY TABLE kit_guard;
DROP TEMPORARY TABLE kit_parameter_guard;

COMMIT;
