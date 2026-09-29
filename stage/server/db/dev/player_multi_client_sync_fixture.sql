-- player.db DEV FIXTURE - eight brand-new characters for the multi-client player-sync + PvP test.
-- NOT A MIGRATION. DEV ONLY - these credentials must never exist in TEST or PROD.
--
-- This file lives in stage/server/db/dev/, which is not a data-migration directory. database::open
-- (shared/db/database.cpp) runs only <assets_dir>/db/<database>/data/ (db::migrations_dir), and
-- only for the three databases the servers name, so db/dev/ is never scanned, never checksummed and
-- never recorded. The deploy copies it to
-- bin/server/db/dev/ purely so it sits beside the databases it is run against. It has no NNNN
-- number and takes no `-- release:` header for the same reason. Authored against sql_release
-- 0.0.2-alpha, and brought up to the 2026-09-16 schema standards (STRICT tables, NULL for unset,
-- criminal_count, engagement written here); retargeted from botprobe to wave2test against sql_release
-- 0.1.2-alpha (2026-09-28). It is run BY HAND; the command is at the bottom of this header.
--
-- WHAT IT IS FOR
-- Verifying that player state - movement, animation, attack swings, peace/combat stance, death,
-- equip/unequip and drops - streams correctly between MANY players at once, and that the PvP
-- permission matrix behaves. That needs six to eight characters visible to each other on one screen,
-- each driven by its OWN client, which in turn needs eight independently loginable accounts - and it
-- needs them spread across FACTIONS, because faction is what decides who may hit whom.
--
-- WHY EIGHT ACCOUNTS AND NOT ONE ACCOUNT WITH EIGHT CHARACTERS
-- Two reasons. An account holds at most net::character_slot_count (4) characters, so eight will not
-- fit on one. And bug 0004 (.claude/design/bugs/0004-same-character-can-enter-the-world-twice.md) is about a
-- single character entering the world twice: a shared account puts a second variable into a test
-- that is supposed to be about many DIFFERENT players, so each character gets its own account and
-- the two faults stay separable.
--
-- WHY BRAND-NEW CHARACTERS
-- A fresh character is parked on the starting map's initial point, so all eight resolve to the same
-- tile the moment they enter and nobody has to be walked anywhere to be co-located.
--
-- THE FACTION SPLIT, AND WHY IT IS NOT ALL-TRAVELER
-- An earlier revision of this file left all eight at the schema default, faction 0 (traveler),
-- because that is what the real creation path produces - nothing in either server ever writes
-- characters.faction. That was correct about the creation path and useless for this test.
-- shared/game/relationship.h's attack_permission_of makes traveler immunity SYMMETRIC on purpose
-- ("a one-way immunity would make every traveler a griefer with impunity"): a traveler can neither
-- attack a player nor be attacked by one. Eight travelers therefore cannot fight EACH OTHER AT ALL,
-- and every combat leg of the test - attacks, dash, critical, death, the criminal brand, the
-- retaliation exemption - is unreachable. So the eight are split:
--
--   SyncProbe1..3   faction 3  ARESDEN
--   SyncProbe4..6   faction 4  ELVINE
--   SyncProbe7..8   faction 0  TRAVELER
--
-- Contiguous blocks, travelers LAST, so any name-ordered log or query puts the two immune ones
-- together at the end and the mapping needs no lookup table.
--
-- WHAT THAT SPLIT BUYS, CELL BY CELL. The rule is attack_permission_of (the server's authority; the
-- client's cursor is only an affordance drawn from the same shared function), with both characters
-- combatant (this file writes engagement = 1, below) and 'default' carrying damage_allowed = 1:
--
--   ENEMY FACTION      Aresden vs Elvine, both combatant  -> allowed        plain PvP, no modifier
--   SAME FACTION       Aresden vs Aresden                 -> needs_force    the Ctrl force-attack,
--                                                                          and the path that BRANDS
--                                                                          the killer criminal
--   TRAVELER, EITHER SIDE                                 -> forbidden      the gate itself, proven
--                                                                          to BLOCK rather than
--                                                                          assumed to exist
--   CRIMINAL TARGET    any faction                        -> allowed        an open target, and the
--                                                                          only case that overrides
--                                                                          same-faction and the
--                                                                          civilian gate
--
-- THREE PER SIDE, NOT TWO, and the reason is the brand's persistence. judge_player_kill increments
-- criminal_count and calls save_player immediately ("a brand is rare, consequential and earned"), so a
-- branded character stays branded across logins, and compute_relationship's rule 0 gives a criminal
-- VIEWER no friends at all - every cursor, nameplate and keeper flips for the rest of the test. Two
-- per side would mean the criminal leg consumes half a faction and the retaliation leg then has no
-- clean same-faction pair left. Three leaves a clean pair after one character is branded.
--
-- The RETALIATION EXEMPTION must be tested SAME-FACTION, and this is easy to get wrong. A killed by B
-- cross-faction never brands anybody regardless of who swung first (judge_player_kill returns early
-- on "an enemy-faction combatant: a legitimate war kill"), so a cross-faction retaliation test would
-- pass while proving nothing. Same-faction is the only pairing where the exemption is load-bearing:
-- A strikes B unprovoked, B kills A back inside criminal.mutual_combat_window_seconds (300s), and B
-- must come away UNBRANDED where an unprovoked same-faction kill would have branded it.
--
-- WHAT THE SPLIT DOES NOT COVER: civilian immunity. That gate needs an enemy-faction pair with one
-- side at engagement 0, and this file writes all eight as combatants and re-asserts it on every run
-- (steps 3 and 5). A civilian SyncProbe would last exactly until the next run. It is deliberately
-- out of scope here rather than half-supported.
--
-- IT MATCHES THE REAL CREATION PATH, COLUMN FOR COLUMN - BUT ONE
-- Everything in steps 2 to 4 below reproduces what the login server writes (src/loginserver/accounts.cpp:
-- account_service::create for the account, create_character_verdict for the character and its
-- position), in the same order, with the same columns set and - just as important - the same
-- columns deliberately LEFT TO THEIR DEFAULT. The one exception is engagement, below:
--
--   accounts            SET  name, password_hash, password_salt, email, created_at
--                       DEFAULTED  id (AUTOINCREMENT), last_login_at (NULL - never logged in)
--   characters          SET  account_id, name, sex, skin, hair_style, hair_color, underwear_color,
--                            strength, vitality, dexterity, intelligence, magic, spirit, agility,
--                            unspent_stat_points, charisma, created_at
--                            + engagement (1) - the one column the login server does not write
--                       DEFAULTED  id (AUTOINCREMENT), level (1), hunger (100),
--                            faction (0 traveler), criminal_count (0),
--                            cur_hp / cur_mp / cur_sp (NULL "not stored yet" - the server derives
--                            full pools), experience (0)
--   character_position  SET  character_id, map_id, x, y, direction
--                       (map_id = world.db's maps(id) for 'default', looked up by name)
--
-- faction stays absent from the INSERT and is assigned by a SEPARATE UPDATE in step 5, exactly as
-- player_chat_faction_fixture.sql does it. That is not squeamishness about a column: keeping the
-- insert as close to the login server's as the test allows is what lets this file double as
-- evidence about the creation path, and a re-asserting UPDATE additionally REPAIRS DRIFT, so a hand-edited faction is
-- corrected by a second run where a guarded insert would silently leave it wrong.
--
-- engagement IS WRITTEN HERE, the one departure from the login server's insert. It is the PvP
-- opt-in (0 civilian, 1 combatant; hb::shared::game::engagement), there is no UI for it yet, so the
-- real path leaves every character a civilian - and civilians cannot fight, which would leave every
-- combat leg of this test unreachable. It used to be forced by a companion dev script,
-- player_force_combatant_engagement.sql, whose AFTER INSERT trigger flipped EVERY character in the
-- database to combatant, real-path ones included. That script was deleted on 2026-09-16: a trigger
-- rewriting the whole table was a posture on the database, not a fixture, and a player.db built
-- fresh from the model never carries it. This file now asks for exactly what the test needs, for
-- exactly its own eight characters.
--   (The posture used to be player.db migration 0012. It is NOT a migration any more and never
--    should have been: a development-stage PvP posture must not enter append-only history that TEST
--    and PROD replay. 0012 was deleted before it was ever applied anywhere, and the number is free.)
--
-- charisma is the orphaned column from migration 0010 - never read or shown again, but still NOT
-- NULL - so it takes the base floor (10) exactly as accounts.cpp does. The seven live stats are the
-- client's warrior preset (16/12/12/10/10/10/10): every stat is within
-- [character_stat_base, character_stat_base + character_creation_points] and the seven sum to
-- character_stat_creation_sum (80), which is what the login server validates by RULE, so the
-- world-enter stat-cap check and the unspent-point reconcile both pass without correcting anything.
--
-- THEY ALL LAND ON ONE TILE, STACKED
-- map 'default' has exactly ONE initial point, (134,37) facing 4/south (world.db map_spawn_points,
-- map_id 1 - verified, it is the only row for that map). map_service::resolve_spawn does not check
-- occupancy for a player spawn - only movement does (world_runtime::tile_occupied) - so all eight
-- arrive on that single tile on top of each other. That is co-located in the strongest sense, but
-- they will overlap until each takes one step; the whole run x = 130..143 at y = 37 is walkable
-- (verified against the compiled attributes plane in maps/default.map: every one of those tiles is
-- attribute 0 - not blocked, not water, not a no-damage pad). This is deliberately NOT worked around
-- here: a hand-picked fan-out position would be a position the real creation path never writes.
--
-- AND THE TILE ALLOWS DAMAGE, WHICH IS NOT A SAFE ASSUMPTION. handle_attack zeroes a swing when the
-- MAP forbids damage or when the attacker's or the target's own TILE is a no-damage pad, and it does
-- so silently - the animation still plays. Both were checked rather than assumed: world.db maps says
-- 'default' is active with damage_allowed = 1, and default.map carries ZERO tiles with the
-- map_flags::nodamage bit set anywhere in its 170x170 attribute plane. Nothing about the spawn tile
-- can turn a PvP hit into a no-op.
--
-- HAIR COLOUR: EIGHT DISTINCT DOLLS, AND THE FAMILY READS THE FACTION
-- The one intentional divergence in the character rows is hair_color, which is spread across the
-- eight instead of all-zero. These are ordinary values the creation screen produces (it steps the
-- field across appearance_hair_color_count = 16) and they are validated by the same
-- game::is_valid(look), so the row is still one the real path could have written. Two jobs at once:
--
--   ARESDEN  are the WARM heads   12 red, 1 orange, 2 light brown
--   ELVINE   are the COOL heads   4 bright blue, 5 dark blue, 11 violet
--   TRAVELER is neither           3 green, 7 black
--
-- so "not warm, not blue" identifies the two immune characters on sight, while all eight values stay
-- DISTINCT (client/appearance_colors.h hair_tints), which is what matters when eight otherwise
-- identical characters are stacked on one tile and bug 0007 means the hover nameplate does not
-- identify a player. The colour is a reading aid for this test only and is never the faction marker
-- proper - that is the nameplate and the faction symbol. sex and skin stay 0 for all eight on
-- purpose: same body, same animation timing, so a difference seen during the test is the network's
-- and not the doll's.
--
-- FACTION DOES NOT RE-HOME THEM AT WORLD-ENTER. VERIFIED, NOT ASSUMED.
-- The obvious way this fixture could be useless is if a factioned character were sent to its faction
-- town on entry, scattering the eight before the first frame. It is not. handle_preload
-- (server/world_runtime.cpp) resolves the spawn from the character_position row and NOTHING ELSE -
-- it selects only account_id from characters, never faction - and hands map/x/y to the ticket.
-- handle_world_enter then reads faction out of the character row LATER and only to set
-- session.entity.set_faction(), long after claimed->spawn has already decided the position.
--
-- The pre-rebuild dev database corroborated it as a natural experiment: of the three factioned
-- characters the chat fixture created on 'default', two (Corwin, Elvine; Sigrun, Aresden) came to sit
-- on 'elvine' and 'aresden' while Isolde - also Elvine, same fixture, same starting row - was still
-- on 'default' at (144,37). Same faction, different outcome, so faction at world-enter is not what
-- moved them.
--
-- BUT DEATH AND RECALL DO RE-HOME THEM, AND THE MOVE IS PERSISTED
-- This is what moved Corwin and Sigrun, and it is why the chat fixture keeps its kitted character a
-- traveler - and it extends here. revive_destination() maps faction to a home map: aresden -> 'aresden',
-- elvine -> 'elvine', traveler -> the starting map. Three paths use it, all of which write the new
-- position through:
--   - REVIVE warps to the home map's initial point (both towns are active in world.db, so it
--     resolves for real - there is no fallback to 'default' to save us).
--   - THE RECALL SPELL warps to a RANDOM one of the home town's spawn points (5 each for aresden and
--     elvine), so it also scatters within the town. This is recall_player(), the same function the
--     Escape key used to call directly before Escape was retired to cancel-only this branch
--     (.claude/design/plans/spells.md 4.50 item 6) - reaching this path now needs casting Recall, which none
--     of the eight SyncProbes currently know (player_test_kit_fixture.sql shows the character_spells
--     row a grant writes; the retired player_recall_spell_fixture.sql was folded into it).
--   - LOGGING OUT WHILE DEAD persists the revive destination directly (save_player writes the state
--     the character will revive INTO, never a death state).
-- Consequence for this fixture: SyncProbe1..6 leave 'default' permanently the first time they die -
-- currently the only one of these three paths reachable without a spell grant - and re-running this
-- file will NOT bring them back - its position insert is guarded by NOT EXISTS and the row already
-- exists. Use the RE-PARK block below between test runs.
--
-- SyncProbe7 and SyncProbe8 are the exception and that is worth exploiting: a traveler's home IS the
-- starting map, so their death/revive cycle lands them back on 'default' at the same (134,37) this
-- file parks them on. If a leg of the test only needs a death and a revive, run it on the travelers -
-- it is self-restoring and needs no re-park.
--
-- WHAT A BRAND COSTS, BEYOND THE BRAND
-- Also worth knowing before the criminal leg: world.db places a guard_aresden / guard_elvine spawn
-- one tile diagonally off EVERY town spawn point (aresden guards at (141,50) (69,127) (171,146)
-- (141,206) (117,246) against spawn points (140,49) (68,125) (170,145) (140,205) (116,245); elvine
-- likewise). Those guards are faction 3 / 4, aggressive, sight range 8, and compute_relationship's
-- rule 3 checks target.criminal_count BEFORE the same-faction friendly check - so a branded
-- character's OWN town guards read it as an enemy. A criminal SyncProbe that dies or recalls
-- therefore arrives next to two hostile guards. It is not a loop (criminal.decay_on_death is true and
-- brand_per_kill is 1, so one death clears a single brand), but it will produce a death nobody asked
-- for, and it leaves the character in the town rather than on 'default'. There are no faction guards
-- of any kind on 'default' - only slime and guard_neutral, and a faction-1 creature never initiates
-- on a player - so the fixture's own tile is unaffected.
--
-- NO ITEMS OUT OF THIS FILE, BECAUSE THE REAL PATH GRANTS NONE
-- accounts.cpp writes no player_items row - a freshly created character owns nothing, and the two
-- most recent real-path characters in the dev database confirm it (zero rows each). The eight
-- therefore come out of THIS file empty-handed, which is correct: it reproduces the creation path
-- and the creation path grants nothing.
--
-- They do not STAY empty-handed. The equip / unequip / drop legs need gear, and an empty-handed
-- character attacks on a different code path from an armed one, so the companion fixture
-- player_multi_client_sync_gear_fixture.sql - RUN IT AFTER THIS ONE, AND BEFORE ANYONE LOGS IN -
-- gives each of the eight SIX player_items rows (48 in total): a wielded dagger, a worn shirt and
-- trousers, a varied fourth worn piece, a varied spare in the bag, and a 20-unit slime_jelly stack to
-- throw. Keeping the two files apart is deliberate: this one must stay indistinguishable from what
-- the login server writes, and gear is something the login server never writes.
--
-- PASSWORDS ARE NOT COMPUTED HERE, THEY ARE COPIED
-- accounts.password_hash is PBKDF2-HMAC-SHA256 over a per-account salt PLUS a server-side pepper
-- that lives in the login server's config and never in the database (0001_accounts.sql). A fixture
-- must not reimplement that, and a hard-coded digest would be silently wrong on any machine whose
-- pepper differs. So each of the eight copies password_hash and password_salt verbatim from the
-- existing 'wave2test' account, whose password is the documented dev one
-- (.claude/docs/agent_bridge_playbook.md sect. 8). The login server's check
-- (accounts.cpp verify_credentials) reads only the row's hash and salt plus its own pepper - the
-- account name plays no part - so the eight are exactly as loginable as wave2test is, never more,
-- never less, under whatever pepper minted it. The copy is taken once, at the first run: changing
-- wave2test's password later does not follow through, and the eight keep wavetest1.
-- (Until 2026-09-28 the source was 'botprobe' / botpass1; the 2026-09-16 rebuild removed botprobe,
-- which made this file a silent no-op.)
--
--   ACCOUNTS  syncacc01 .. syncacc08      PASSWORD  wavetest1 (all eight; wave2test's)
--   CHARACTERS  SyncProbe1 .. SyncProbe8  (SyncProbeN belongs to syncaccNN)
--
-- Deliberately obvious test data that sorts together, so it is easy to spot in a log and easy to
-- remove. These are throwaway local dev accounts on a dev database and there is nothing sensitive
-- in them, but they are DEV-ONLY: a shared, published password must never exist in TEST or PROD,
-- and nothing in this file may ever be run against either.
--
-- REQUIRES the 'wave2test' account to exist (it is the password source) while any of the eight
-- accounts is still missing, and FAILS LOUDLY otherwise, before any player.db row is written - the
-- botprobe version inserted nothing and said nothing, which is how its breakage went unseen. The
-- guard's named CHECKs are the error message the runner raises (sqlite3.IntegrityError):
--   sync_password_source_missing_nothing_was_changed   no 'wave2test' account to copy from - create
--                                                      account wave2test / wavetest1 through the
--                                                      client first (.claude/docs/agent_bridge_playbook.md)
--   sync_name_taken_elsewhere_nothing_was_changed      a SyncProbeN already belongs to an account
--                                                      other than its syncaccNN (names are unique, NOCASE)
--   sync_starting_map_missing_from_world_nothing_was_changed
--                                                      world.db has no map 'default' to start them on
-- Once all eight accounts exist the source is no longer read, so a re-run still repairs faction and
-- engagement even if wave2test has since gone.
--
-- SAFE TO RUN WITH THE SERVERS UP, AND NO RESTART IS NEEDED. It only inserts new rows and sets
-- faction on rows it owns: the login server reads accounts and the character list fresh per request
-- rather than caching them, and the world server never sees a character until a client enters with
-- it. faction in particular can never be clobbered from under this file - the world server SELECTs it
-- at world-enter and its save path writes cur_hp/cur_mp/cur_sp/hunger/level/experience/engagement/
-- criminal_count and never faction, so a periodic save cannot undo step 5. (engagement it writes back
-- as the session loaded it, which is the 1 this file wrote.) A character that is ALREADY
-- in the world keeps the faction its session loaded; log it out and back in to pick up a new value.
--
-- DO NOT LOG THE EIGHT IN UNTIL THE GEAR FIXTURE HAS RUN. The world server loads the whole inventory
-- into the session at world-enter and mutates it from memory afterwards, so a character already in
-- the world will not see items added underneath it and its next save can write over them. The full
-- order is: this file, the gear fixture, THEN log in.
--
-- RE-RUNNABLE. Every insert is guarded by NOT EXISTS on the row it would create, and step 5
-- re-asserts the eight factions and their engagement where they differ, so a second run writes no
-- row on an untouched database and repairs a hand-edited faction or engagement on a touched one. It
-- does NOT repair position, gear or the criminal count - see the re-park block below for those.
--
-- TO RE-PARK THEM BETWEEN TEST RUNS - after a death, a Recall-spell cast or a brand has scattered or
-- marked them. Run it with the eight OUT of the world, or their next save will overwrite it. (-1,-1)
-- is the use-initial-point sentinel, the same value this file writes, so it re-resolves to 'default'
-- (134,37) rather than pinning a hard-coded tile. world.db must be attached as `w`, exactly as the
-- runner below attaches it:
--   UPDATE character_position
--     SET map_id = (SELECT id FROM w.maps WHERE internal_name = 'default'), x = -1, y = -1, direction = 4
--     WHERE character_id IN (SELECT id FROM characters WHERE name LIKE 'SyncProbe%');
--   UPDATE characters SET criminal_count = 0 WHERE name LIKE 'SyncProbe%' AND criminal_count <> 0;
-- Neither statement is in the body of this file on purpose: both MOVE or UNMARK a character, which is
-- a test-operations act, not part of reproducing the creation path, and both would fight a live
-- session if run at the wrong moment.
--
-- TO REMOVE THEM AGAIN, CHARACTERS FIRST, THEN ACCOUNTS - in that order and no other:
--   DELETE FROM characters WHERE name LIKE 'SyncProbe%';
--   DELETE FROM accounts   WHERE name LIKE 'syncacc%';
-- characters.account_id REFERENCES accounts(id) with NO cascade (player_model.cpp), so deleting an
-- account that still owns a character FAILS with a foreign-key error (verified). Deleting the
-- characters first is safe: character_position, character_spells and player_items all hang off
-- characters ON DELETE CASCADE and go with them - including every row the gear fixture wrote.
--
-- HOW TO RUN IT (from the repo root, in Git Bash; bare `python`, and the servers may stay up). The
-- trailing backslashes are Bash line continuations - in PowerShell, paste it as ONE line instead:
--   python -c "import sqlite3,pathlib; \
--     s=pathlib.Path('stage/server/db/dev/player_multi_client_sync_fixture.sql').read_text(encoding='utf-8'); \
--     c=sqlite3.connect('file:bin/server/data/player.db',uri=True,timeout=30,isolation_level=None); \
--     c.execute('PRAGMA busy_timeout = 30000'); c.execute('PRAGMA foreign_keys = ON'); \
--     c.execute('ATTACH DATABASE ? AS w', ('file:bin/server/data/world.db?mode=ro',)); \
--     c.executescript('BEGIN IMMEDIATE;'+s+';COMMIT;'); c.close()"
-- The runner supplies the transaction (a character and its position row must land together, the
-- same rule accounts.cpp follows), the busy timeout (the servers hold the database open in WAL
-- mode), foreign_keys = ON, which the position row's reference relies on, and world.db attached
-- READ-ONLY as `w` (uri=True is what makes mode=ro mean read-only): the position row stores the
-- starting map's world.db maps(id), looked up there by name and never written here as a literal
-- (integer keys, MySQL plan phase P1, 2026-09-29). A runner that did not attach it fails on
-- "no such table: w.maps" before any write.
--
-- AND VERIFY IT - one line, works in either shell. Expect faction 3,3,3,4,4,4,0,0 in name order;
-- engagement 1 on all eight; criminal_count 0; cur_hp None (not stored yet) until the character's
-- first save; map/x/y default/-1/-1, the sentinel; and 6 items each once the gear fixture has run:
--   python -c "import sqlite3; c=sqlite3.connect('bin/server/data/player.db'); c.execute('ATTACH ? AS w', ('bin/server/data/world.db',)); print(*c.execute('''SELECT c.name, c.faction, c.engagement, c.criminal_count, c.cur_hp, m.internal_name, p.x, p.y, (SELECT count(*) FROM player_items pi WHERE pi.character_id = c.id) FROM characters c JOIN character_position p ON p.character_id = c.id LEFT JOIN w.maps m ON m.id = p.map_id WHERE c.name LIKE 'SyncProbe%' ORDER BY c.name'''), sep=chr(10))"

-- 0. The roster, named once. A TEMP table lives in the connection's temp database, so it touches
--    neither player.db's schema nor its migration history, and it dies with the connection.
--    faction is hb::shared::game::faction (shared/game/entity.h): 0 traveler, 3 aresden, 4 elvine.
--    1 (neutral) and 2 (enemy) are creature-only and are never written to a player row.
--    Both names are NOCASE, matching accounts.name and characters.name, so every comparison below
--    agrees whichever side it is read from.
CREATE TEMP TABLE sync_roster (
	account_name TEXT NOT NULL COLLATE NOCASE PRIMARY KEY,
	character_name TEXT NOT NULL COLLATE NOCASE UNIQUE,
	hair_color INTEGER NOT NULL,
	faction INTEGER NOT NULL CHECK (faction IN (0, 3, 4))
) STRICT;
INSERT INTO sync_roster (account_name, character_name, hair_color, faction) VALUES
	('syncacc01', 'SyncProbe1', 12, 3),  -- red         Aresden
	('syncacc02', 'SyncProbe2',  1, 3),  -- orange      Aresden
	('syncacc03', 'SyncProbe3',  2, 3),  -- light brown Aresden
	('syncacc04', 'SyncProbe4',  4, 4),  -- bright blue Elvine
	('syncacc05', 'SyncProbe5',  5, 4),  -- dark blue   Elvine
	('syncacc06', 'SyncProbe6', 11, 4),  -- violet      Elvine
	('syncacc07', 'SyncProbe7',  3, 0),  -- green       TRAVELER (immune, both ways)
	('syncacc08', 'SyncProbe8',  7, 0);  -- black       TRAVELER (immune, both ways)

-- 1. Fail loudly (see REQUIRES in the header): every CHECK's name is its error message, and nothing
--    in player.db is written yet. missing_accounts counts roster accounts not created yet; the
--    password source only matters while that is non-zero.
CREATE TEMP TABLE sync_guard (
	id INTEGER NOT NULL PRIMARY KEY CHECK (id = 1),
	missing_accounts INTEGER NOT NULL,
	source_count INTEGER NOT NULL,
	taken_elsewhere INTEGER NOT NULL,
	start_map_count INTEGER NOT NULL,
	CONSTRAINT sync_password_source_missing_nothing_was_changed
		CHECK (missing_accounts = 0 OR source_count = 1),
	CONSTRAINT sync_name_taken_elsewhere_nothing_was_changed CHECK (taken_elsewhere = 0),
	CONSTRAINT sync_starting_map_missing_from_world_nothing_was_changed CHECK (start_map_count = 1)
) STRICT;
INSERT INTO sync_guard (id, missing_accounts, source_count, taken_elsewhere, start_map_count)
	SELECT 1,
		(SELECT count(*) FROM sync_roster r
		 WHERE NOT EXISTS (SELECT 1 FROM accounts a WHERE a.name = r.account_name)),
		(SELECT count(*) FROM accounts WHERE name = 'wave2test'),
		(SELECT count(*) FROM characters c
		 JOIN sync_roster r ON r.character_name = c.name
		 JOIN accounts a ON a.id = c.account_id
		 WHERE a.name <> r.account_name),
		(SELECT count(*) FROM w.maps WHERE internal_name = 'default');
DROP TABLE temp.sync_guard;

-- 2. The eight accounts, in the shape account_service::create writes: name, hash, salt, email and
--    created_at, with the row id and last_login_at left to the schema. The hash and salt come from
--    wave2test, so the password is wave2test's (wavetest1) rather than anything computed here.
--    ORDER BY keeps the AUTOINCREMENT ids in roster order.
INSERT INTO accounts (name, password_hash, password_salt, email, created_at)
	SELECT r.account_name, src.password_hash, src.password_salt, 'sync@test.local',
	       CAST(strftime('%s', 'now') AS INTEGER)
	FROM sync_roster r
	CROSS JOIN accounts src
	WHERE src.name = 'wave2test'
	  AND NOT EXISTS (SELECT 1 FROM accounts a WHERE a.name = r.account_name)
	ORDER BY r.account_name;

-- 3. One character per account, in create_character_verdict's exact column order, plus engagement.
--    Everything else the login server leaves to a DEFAULT is left to a DEFAULT here - level, hunger,
--    faction, criminal_count, cur_hp/cur_mp/cur_sp and experience are all absent on purpose.
--    engagement = 1 (combatant) is the one addition, because the test cannot fight without it (see
--    the header). faction is left for step 5, which assigns it as its own act rather than smuggling
--    it into a row that otherwise matches the login server's.
INSERT INTO characters
	(account_id, name, sex, skin, hair_style, hair_color, underwear_color,
	 strength, vitality, dexterity, intelligence, magic, spirit, agility,
	 unspent_stat_points, charisma, created_at, engagement)
	SELECT a.id, r.character_name, 0, 0, 0, r.hair_color, 0,
	       16, 12, 12, 10, 10, 10, 10,
	       0, 10, CAST(strftime('%s', 'now') AS INTEGER), 1
	FROM sync_roster r
	JOIN accounts a ON a.name = r.account_name
	WHERE NOT EXISTS (SELECT 1 FROM characters c WHERE c.name = r.character_name)
	ORDER BY r.account_name;

-- 4. The starting-position row every character must have before the world server can read it
--    (0003_character_position.sql states the rule; accounts.cpp writes the pair in one
--    transaction). The starting map with the (-1,-1) use-initial-point sentinel and direction 4 -
--    hb::shared::game::starting_map_name / position_use_initial_point / default_spawn_direction,
--    the map stored as world.db's id for that name. Faction plays no part in this: handle_preload
--    resolves the spawn from this row alone.
INSERT INTO character_position (character_id, map_id, x, y, direction)
	SELECT c.id, (SELECT m.id FROM w.maps m WHERE m.internal_name = 'default'), -1, -1, 4
	FROM sync_roster r
	JOIN characters c ON c.name = r.character_name
	JOIN accounts a ON a.id = c.account_id AND a.name = r.account_name
	WHERE NOT EXISTS (SELECT 1 FROM character_position p WHERE p.character_id = c.id);

-- 5. Assign - and on a re-run RE-ASSERT - the eight factions, and their engagement = 1 with them
--    (the world server writes engagement back on save, so a hand edit could have moved it; nothing
--    in the game moves it today, there being no opt-in UI). Guarded by VALUE, not by existence: it
--    writes only a row whose faction or engagement differs from the roster, so a second run writes
--    nothing and a hand-edited row is repaired, which a NOT EXISTS guard could not do. Scoped to the
--    exact (character, its own syncaccNN) pair, so it can only ever touch characters this file owns.
--    Safe against a live server: nothing writes characters.faction back, so this cannot be undone by
--    a save (it IS ignored by a session already in the world until that character logs out and back
--    in).
--
--    The roster's names are COLLATE NOCASE like characters.name and accounts.name, and that is
--    load-bearing: SQLite resolves a comparison by the LEFT operand's collation, and with a BINARY
--    roster column the WHERE and the SET subquery would disagree about a row spelled 'syncprobe3' -
--    the WHERE would select it, the SET would find no roster row and write NULL into a NOT NULL
--    column, rolling the whole transaction back.
UPDATE characters
	SET faction = (SELECT r.faction FROM sync_roster r WHERE r.character_name = characters.name),
	    engagement = 1
	WHERE EXISTS (
		SELECT 1 FROM sync_roster r
		JOIN accounts a ON a.name = r.account_name
		WHERE r.character_name = characters.name
		  AND a.id = characters.account_id
		  AND (characters.faction IS NOT r.faction OR characters.engagement IS NOT 1));

DROP TABLE temp.sync_roster;
