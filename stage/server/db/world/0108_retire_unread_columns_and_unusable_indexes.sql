-- release: 0.1.1-alpha
-- world.db schema v108: THE SCHEMA SAYS THINGS THAT ARE NOT TRUE, AND THIS SWEEPS THE WORLD-DATABASE
-- HALF. Two columns nothing reads are retired (`localization.date_updated`, `archetype_presets.lang_id`)
-- and eight explicit indexes no query this project can emit could ever choose are dropped. No row is
-- inserted or deleted, no value any reader sees changes, and all 448 localization rows and all 5 preset
-- rows survive with identical payloads - section 6 proves that by measurement rather than assertion.
--
-- WHY. The whole-project review of 2026-09-08 (design/plans/cleanup_backlog.md sections 4d, 4e, 4f); the
-- user approved acting on all of it. The rule the review ran under, and which this file keeps: UNUSED AND
-- EXPLAINED = IT STAYS. This project deliberately lands vocabulary ahead of implementation -
-- `damage_type` declares nine elements that nothing produces yet, `spell_outcomes.required_skill_level`
-- is authored and read by nothing ON PURPOSE - and a pass optimising for "remove what is unused" would
-- strip the design while every deletion looked defensible. Nothing dropped here is vocabulary waiting for
-- an implementation. Each one is a statement about the data that is false today and would still be false
-- if every planned feature shipped, and each is argued separately below rather than as a batch.
--
-- ONE CHANGE SET, THREE FILES, BECAUSE THE THREE DATABASES ARE SEPARATE and a migration in one may not
-- assume a table in another. The same sweep lands as world 0108 (this file), player 0013 (two indexes)
-- and gamedata 0008 (the replaced respawn design). The gamedata file carries the one decision in the
-- sweep that went the other way - `spawned_creatures.dead` is KEPT - and the reasoning there is the
-- counterweight to the reasoning here, so read them together.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. `localization.date_updated` IS DROPPED, AND THE DECIDING ARGUMENT IS NOT THE AUTHORING TAX.
--
-- WHAT IT IS: 448 rows, INTEGER NOT NULL, UTC epoch ms, seeded by every migration that authors a string
-- as `strftime('%s','now') * 1000`. SEVEN migrations carry 24 UPDATEs restamping it and every new
-- localization row anywhere in the history hand-writes the strftime again.
--
-- NOTHING READS IT. Zero references to `date_updated` in src/ - not in the two full-table loaders
-- (item_service::load and spell_service::load, which both read key/locale/text by name through the
-- tolerant cell readers), not in the cache path (cache_service.cpp's load_localization_rows projects
-- exactly {"key", "text"} with a locale condition), not in src/tools/. It cannot even
-- serve as a cache invalidation key, which is the one purpose that would justify it: the content cache
-- hashes the serialized blob, so a timestamp column could not participate even if someone wanted it to.
--
-- THE AUTHORING TAX IS REAL BUT IT IS THE WEAKER HALF OF THE CASE. The stronger half, and the reason this
-- is dropped rather than merely noted: THIS COLUMN DEFEATS THE ONLY TOOL THAT CAN DETECT LIVE-ROW DRIFT.
-- 0107 exists because four Blizzard values were tuned on the live database and never written down, and
-- the ONLY thing that found them was replaying every migration into an empty database and diffing it
-- against the live one column-by-column. world.db is never written at runtime, so that diff should be
-- empty. Measured before this file: it contained 450 differing values - the 2 real ones and 448 copies of
-- `date_updated`, which cannot ever match because `strftime('now')` is the wall clock at apply time. The
-- signal-to-noise ratio of the project's only drift detector was 2:448. After this file the same replay
-- diff comes back completely clean, so the next drift of any kind stands out on its own.
--
-- A COLUMN THAT MUST BE SPECIAL-CASED BY EVERY VERIFICATION PASS FOREVER, IN ORDER TO VERIFY DATA NOBODY
-- READS, IS NOT PAYING FOR ITSELF. If a future need for per-row provenance appears, it comes back as a
-- column with a DEFAULT (so authoring costs nothing) and with a reader (so it can be verified), and the
-- replay diff excludes it deliberately rather than by accident.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE COLUMN IS REMOVED BY A TABLE REBUILD RATHER THAN `DROP COLUMN`, AND THE REASON IS ONE COMMENT.
--
-- `ALTER TABLE localization DROP COLUMN date_updated` works - measured, see section 6 - but SQLite
-- implements it by editing that column's span out of the stored CREATE TABLE text, and the dropped
-- column's TRAILING COMMENT survives the edit and re-attaches to the line above it:
--
--     text         TEXT NOT NULL, -- UTC epoch ms
--
-- That is a brand-new false statement about a live column, produced by the migration whose entire purpose
-- is removing false statements about columns. 0069 argued against rebuilding `spell_outcomes` for a
-- constraint change and it was right to: that is a 120-line definition whose comments carry most of the
-- spell schema's reasoning, and restating it in a migration would fork that prose. THAT ARGUMENT DOES NOT
-- TRANSFER TO A FOUR-COLUMN TABLE WITH THREE SHORT COMMENTS. The rebuild restates six lines, and the
-- resulting schema text is correct rather than misleading.
--
-- WHAT THE REBUILD COSTS, STATED SO IT IS NOT READ AS DAMAGE LATER: `ALTER TABLE ... RENAME TO` leaves
-- the table name QUOTED in the stored DDL - `CREATE TABLE "localization" (...)`. That is SQLite's normal
-- behaviour for a renamed table, not corruption, and it is purely cosmetic: the name, the columns, the
-- (key, locale) PRIMARY KEY and its automatic index, and all three NOT NULLs are unchanged. Nothing
-- references `localization` by foreign key (measured: no table's DDL mentions it), so the drop-and-rename
-- cannot orphan anything, and nothing reads its rowids, so renumbering them is invisible.
--
-- A NOTE THE NEXT AUTHOR OF A LOCALIZATION ROW NEEDS: after this file, INSERT INTO localization takes
-- THREE columns. A migration copied from an older one and left with its `strftime('%s','now') * 1000`
-- will fail loudly at apply time rather than quietly, which is the correct failure.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. `archetype_presets.lang_id` IS DROPPED, AND IT IS WORSE THAN UNREAD - IT IS WRONG.
--
-- Five rows, TEXT NOT NULL, holding 'archetype.warrior', 'archetype.mage', 'archetype.archer',
-- 'archetype.support', 'archetype.battlemage'. Its own comment calls it "client lang.json key for the
-- localized display name".
--
-- IT IS NOT READ. The only loader is load_archetype_presets (src/shared/net/cache_service.cpp), and it
-- COLUMN-PROJECTS: {"code"} plus the seven stat columns, by name. So the drop cannot even be noticed by
-- the reader that exists, in either deploy direction.
--
-- IT IS ALSO STALE BY ONE SUFFIX, WHICH IS THE ARGUMENT FOR DROPPING RATHER THAN DOCUMENTING. The
-- localized names do not live in lang.json at all - they are SERVER-authored content and travel as the
-- `loc_archetype` cache resource, keyed 'archetype.<code>.name'. This database holds those five rows
-- itself: 'archetype.warrior.name' -> 'Warrior', and so on. `lang_id` holds 'archetype.warrior' - a
-- PREFIX of the real key, which would resolve to nothing. A future author who wired this column up as its
-- comment invites would get five lookup misses and have to debug a column that was never right. A missing
-- column asks a question; a wrong one gives a wrong answer.
--
-- AND IT IS DERIVABLE ANYWAY: it is `code` with a fixed prefix. There is no information in it. Retiring
-- it also removes a NOT NULL with no default that every future preset row would have to fill in with a
-- restatement of its own `code`.
--
-- `code` IS UNAFFECTED and remains UNIQUE - the drop takes the column, not the constraint on its
-- neighbour (measured in section 6).
--
-- ---------------------------------------------------------------------------------------------------
-- 4. EIGHT INDEXES ARE DROPPED BECAUSE THE ACCESS LAYER CANNOT EMIT A QUERY THAT WOULD USE THEM.
--
-- src/shared/db/database.h defines `where` as a map of column -> value combined with AND, and `select`
-- takes (table, columns, where, limit). THERE IS NO ORDER BY, NO RANGE, NO JOIN and no raw SQL outside
-- src/shared/db/ (verified by the review). So an index can only ever be chosen when a read supplies an
-- equality condition on its leading column. Every read of these eight tables was traced to its call site:
--
--   idx_creature_spawn_members_spawn  (spawn_id)        creature_service::load     no condition
--   idx_creature_spawns_map           (map_id)          creature_service::load     condition is {active=1}
--   idx_npc_greetings_creature        (creature_id)     dialogue_service::load     no condition
--                                                      cache_service load_npc_dialogue    no condition
--   idx_npc_offerings_creature        (creature_id)     dialogue_service::load     no condition
--                                                      cache_service load_npc_dialogue    no condition
--   idx_npc_talk_choices_node         (node_id)         dialogue_service::load     no condition
--                                                      cache_service load_npc_dialogue    no condition
--   idx_npc_talk_choices_next         (next_node_id)    the same two reads         no condition
--   idx_shop_items_shop               (shop_id)         shop_service::load         no condition
--   idx_spell_outcomes_set            (set_id, ordinal) spell_service::load        no condition
--                                                      cache_service load_spells          no condition
--
-- EVERY ONE IS A FULL TABLE SCAN AT BOOT INTO AN IN-MEMORY STRUCTURE, and the one that does carry a WHERE
-- filters on a DIFFERENT column than its index leads with. Not one of these eight can be chosen by the
-- planner, today or after any amount of tuning, without a new query shape the layer cannot express.
--
-- THE THREE THAT EARN THEIR PLACE STAY: idx_gameobjects_map (map_service's load_map_objects filters on
-- `map` over 50,794 rows), idx_map_spawn_points_map (map_id, filtered in map_service::load) and
-- idx_map_teleports_source (source_map, 830 rows, filtered in load_map_teleports). Those three are the
-- proof that this is a measurement and not a policy: the same test kept them.
--
-- CITED BY FUNCTION AND NOT BY LINE ON PURPOSE. src/server is being restructured in the same cleanup
-- effort - world_runtime.cpp went from 16,029 lines to 14,544 while this file was being written - so a
-- line number here would have been stale before it was committed.
--
-- WHY A DROP RATHER THAN THE "NEUTRALIZED, NOT DROPPED" TREATMENT 0078 GAVE ITS RETIRED COLUMNS. 0078's
-- reason was DEPLOY SAFETY IN BOTH DIRECTIONS: an old binary READS a column by name, so keeping the
-- column let a mismatched deploy degrade to "the statuses have no effect" instead of failing. AN INDEX
-- HAS NO SUCH EXPOSURE. No code anywhere can name an index - not this access layer, not raw SQL, since
-- there is none. An index is invisible to every binary ever built, so both deploy directions are
-- identical whether it exists or not, and 0078's argument has nothing to hold on to here.
--
-- WHAT THEY COST WHILE THEY EXIST, AND IT IS NOT ZERO: eight b-trees kept up to date on every write to
-- their tables, and - the part that actually matters at this scale - eight IMPLIED QUERY SHAPES THAT DO
-- NOT EXIST. An index is a claim that something looks rows up this way. A reader deciding how to fetch
-- shop items sees `idx_shop_items_shop` and reasonably concludes there is a by-shop lookup to reuse.
--
-- THE ASYMMETRY THAT MAKES THIS THE SAFE DIRECTION: a dropped index is one CREATE INDEX line away from
-- coming back, and the day a real by-shop query appears it should be written then, against that query. A
-- dropped COLUMN loses data and cannot come back - which is exactly why the columns in sections 1 and 3
-- had to be argued individually and the indexes could be argued as a class.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. WHAT NO BINARY CAN NOTICE, WHICH IS WHY THIS FILE NEEDS NO COORDINATED DEPLOY. Applying the 0078
-- test to each change in this file:
--
--   old binary + new database   `select *` on localization returns three columns instead of four; both
--                               full-table loaders read key/locale/text BY NAME through the tolerant
--                               cell readers and never mention date_updated, so they see nothing. The
--                               archetype loader column-projects and never asks for lang_id. No index is
--                               nameable from code. NOTHING DEGRADES.
--   new binary + old database   the two columns are still there and still ignored; the eight indexes are
--                               still there and still unchosen. NOTHING DEGRADES.
--
-- SO THIS FILE IS SAFE TO DEPLOY IN EITHER ORDER, with no matching server change and no gate. That is a
-- deliberate property of what was selected, not luck: the one column in the sweep that DOES have a live
-- reader - gamedata's `spawned_creatures.dead` - was left in place for exactly this reason, and gamedata
-- 0008 explains why at length.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. MEASURED, NOT ASSUMED. Every statement below was run against a checkpointed snapshot of the live
-- bin/server/data/world.db, taken through its -wal sidecar via the SQLite backup API (a plain file copy,
-- or immutable=1, reads the stale main file and would have proved nothing). Run with the runner's
-- `PRAGMA foreign_keys = ON` in force and all statements inside one transaction, exactly as
-- database::apply_migrations applies them. Results:
--
--   - all eight DROP INDEX statements and both column retirements succeeded;
--   - row counts unchanged on every table in the database (448 localization, 5 archetype_presets);
--   - the 448 (key, locale, text) triples are byte-identical before and after the rebuild;
--   - the rebuilt table still refuses a duplicate (key, locale) and a NULL text, and accepts a
--     three-column insert;
--   - the five preset rows keep their code and all seven stats, and `code` is still UNIQUE;
--   - `PRAGMA integrity_check` returns ok and `PRAGMA foreign_key_check` is empty afterwards;
--   - the three surviving world indexes are idx_gameobjects_map, idx_map_spawn_points_map and
--     idx_map_teleports_source.
--
-- Stated because it is a difference even though it is not a material one: the measurements ran under
-- SQLite 3.50.4 while the server vendors 3.53.2 (external/sqlite). DROP COLUMN arrived in 3.35 and the
-- build defines no SQLITE_OMIT_ALTERTABLE, so both are well past the only feature gate this file needs.
--
-- AND THE END-TO-END CHECK, WHICH IS THE ONE THAT MATTERS: 0001..0108 replayed into an empty database
-- was diffed against the live snapshot with 0107 and this file applied to it. Every table, every column,
-- every row: IDENTICAL, and the stored CREATE statements match too. Before 0107 and this file the same
-- diff against the live snapshot carried 450 differing values (the 4 Blizzard ones 0107 records, plus 448
-- date_updated timestamps and their two-out-of-450 signal). This is the first time world.db has replayed
-- to exactly what is live.

-- ---------------------------------------------------------------------------------------------------
-- 1 + 2. localization loses date_updated, by rebuild, so the surviving comments stay true.

CREATE TABLE localization_v108 (
	key          TEXT NOT NULL,    -- '<identifier>.<entity>.<field>', e.g. 'item.dagger.name' / 'effect.heal.description'
	locale       TEXT NOT NULL,    -- 'enUS', ...
	text         TEXT NOT NULL,
	PRIMARY KEY (key, locale)
);

INSERT INTO localization_v108 (key, locale, text)
	SELECT key, locale, text FROM localization;

DROP TABLE localization;

ALTER TABLE localization_v108 RENAME TO localization;

-- ---------------------------------------------------------------------------------------------------
-- 3. archetype_presets loses lang_id. `code` plus the seven stats is the whole row the loader wants.

ALTER TABLE archetype_presets DROP COLUMN lang_id;

-- ---------------------------------------------------------------------------------------------------
-- 4. The eight indexes no emittable query can choose. The three that a real equality read does use -
-- idx_gameobjects_map, idx_map_spawn_points_map, idx_map_teleports_source - are deliberately untouched.

DROP INDEX idx_creature_spawn_members_spawn;
DROP INDEX idx_creature_spawns_map;
DROP INDEX idx_npc_greetings_creature;
DROP INDEX idx_npc_offerings_creature;
DROP INDEX idx_npc_talk_choices_node;
DROP INDEX idx_npc_talk_choices_next;
DROP INDEX idx_shop_items_shop;
DROP INDEX idx_spell_outcomes_set;
