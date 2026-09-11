-- release: 0.1.1-alpha
-- world.db schema v104: INVISIBILITY STOPS BEING A CLOCK AND BECOMES A CHOICE. Two columns, one
-- duration, three flags and two rewritten descriptions. NO spell and NO status is added - the catalogue
-- was completed at 64 spells and 17 statuses by 0103 and is still exactly that after this file.
--
-- WHY. The user, testing live, 2026-09-08:
--
--   "invisibility doesn't expire. It is indefinite. It does go away on spell cast, attacking, taking
--    damage or detect invisibility."
--
-- 0101 gave the spell a 60-second clock from Magic.cfg #32 ("Last 60", which the user restated at the
-- time) and recorded a matching decision in its section 7: `breaks_on_damage` 0 on `invisible`, argued
-- there as deliberate rather than defaulted - "Item 20 says nothing about being struck ... Making it
-- break on damage would add a second counterplay nobody asked for. Detect Invisibility, Cancellation
-- and the 60 s clock are the three ways out."
--
-- THAT ARGUMENT IS NOW OVERTURNED BY PLAY, and it is worth saying which half of it fell. The reasoning
-- was sound on the evidence it had - item 20 genuinely is silent on damage - but it was reasoning from
-- silence, and the user has now filled that silence directly. The clock, which 0101 counted as one of
-- the three ways out, is the thing being removed; the four conditions replacing it are all things the
-- CARRIER does or has done to them, which is a different design entirely. A concealment that expires on
-- a timer asks the player to wait it out. A concealment that ends when you cast, swing, or are hit asks
-- the player to choose between being hidden and being useful, and that choice is the spell.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE TWO COLUMNS, WHICH ARE 0096'S COLUMN TWICE MORE.
--
--   status_effects.breaks_on_cast     the status ends when its carrier spends a cast
--   status_effects.breaks_on_attack   the status ends when its carrier commits an attack
--
-- SAME SHAPE, SAME DEFAULT AND SAME ARGUMENT AS `breaks_on_damage` (0096 section 2), deliberately, so
-- that three causes read as one mechanism rather than as three special cases:
--
--   0 = ACTING ENDS NOTHING, which is the behaviour of all seventeen statuses that exist when this file
--   lands and the behaviour of sixteen of them afterwards. Every existing row is therefore unchanged BY
--   CONSTRUCTION - the column is added at the END of the table with a default that is already the
--   meaning of every row in it - and section 6 proves that rather than asserting it.
--
-- NEITHER IS A GATE. This is the distinction 0096 drew for `breaks_on_damage` and it holds here: the
-- four `blocks_*` columns STOP the carrier doing something, and these three do not stop anything at
-- all. The carrier casts, swings and takes the hit exactly as they would have; the status is what ends.
-- A reader skimming the table sees five booleans in a row and the difference matters, which is why the
-- server keeps them apart too (`status_gates` does not consult these three).
--
-- THEY LAND ON `status_effects` AND NOT ON `spell_outcomes`, for 0096's reason restated: the break rule
-- travels with the status once it is on a body, and `entity_status_effects` carries the status id and
-- not the outcome that applied it - so an outcome column would state the rule and then lose it at the
-- moment of application. The rule is a property of BEING invisible, not of the casting of Invisibility.
--
-- WHY TWO COLUMNS AND NOT ONE `breaks_on_action`. Because the two causes are already separable and
-- something will want them separated: a concealment breaks on both, but a channelled ward that should
-- survive its bearer swinging while ending if they cast is one column each, and collapsing them now
-- would make that a migration instead of a flag. It also costs nothing - the pair is two booleans
-- against one, and the server drives all three off a single cause-to-column switch either way.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. `duration_ms` 0 MEANS INDEFINITE, AND THE SERVER HAD TO BE TAUGHT IT BEFORE THIS FILE COULD LAND.
--
-- This is the part of the change that is NOT visible in the SQL, and it is recorded here because a
-- later reader looking at the seed below would otherwise have every reason to think it was a mistake.
-- Until the server change that ships with this migration, THREE separate places refused an unbounded
-- status, each of them silently:
--
--   spell_service.cpp   `apply_status` returned false outright on duration_ms <= 0. The application was
--                       dropped and the spell simply did nothing.
--   world_runtime.cpp   the expiry sweep compared `expires_at <= now` inline, and 0.0 is the sentinel -
--                       so an indefinite status would have been applied, broadcast to every observer,
--                       and erased within one 2 ms poll. Nothing a client can see distinguishes that
--                       from the spell never landing at all.
--   the boot validator  rejected an `apply_status` row carrying duration_ms 0 as "apply_status without
--                       a duration" and dropped the spell from the catalogue with a warning naming the
--                       AUTHOR of the row - which is to say, blaming this file for the server's rule.
--
-- All three now agree that 0 MEANS INDEFINITE AND ONLY A NEGATIVE IS AN ERROR (spell_service.cpp:90:
-- "0 means indefinite; below 0 means nothing"), and the boot self-tests pin it in both directions so a
-- re-tightening to `<= 0` cannot pass. THE ORDER MATTERED: had the code not landed first, this
-- migration would have looked wrong at exactly the moment it was right, and the obvious "fix" would
-- have been to put the 60 seconds back.
--
-- 0 IS NOT A NEW CONVENTION IN THIS COLUMN, which is the other half of why it is the right sentinel:
-- every `remove_status` row in the table already carries duration_ms 0 (Cancellation's fourteen, and
-- Detect Invisibility's own outcome), because a removal has no duration to carry. The value has always
-- meant "this row has no clock". It now means that for an application too.
--
-- NOTHING PERSISTED NEEDS MIGRATING. Statuses live only in server memory - there is no
-- `entity_status_effects` table in player.db or gamedata.db, verified by reading both - so no row
-- anywhere carries a stale 60-second expiry that this file would have to correct. Every running
-- Invisibility ends at the next server restart regardless, and every one applied after it is
-- indefinite.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE THREE SEEDS, AND WHAT EACH ONE ALONE WOULD DO.
--
-- They are three because the change genuinely has three parts, and each is inert or harmful without the
-- others - stated so that a partial application is recognisable rather than mysterious:
--
--   the flags alone     a 60-second concealment that also breaks on action. Strictly worse than what
--                       shipped: it keeps the clock the user is removing AND adds the four conditions.
--   the duration alone  a PERMANENT invisibility with no way out but Detect Invisibility and
--                       Cancellation. This is the dangerous half and the reason the flags are seeded in
--                       the same file rather than a later one.
--   the prose alone     two descriptions that are true of a spell the database does not contain.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE DESCRIPTIONS, WHICH ARE 0089'S RULE DOING EXACTLY WHAT IT EXISTS FOR.
--
-- 0089 exists because a re-authored ladder left prose describing spells that no longer existed. Two
-- rows are falsified here and BOTH are false in a different way, which is worth separating:
--
--   status_effect.invisible.description   "Unseen by enemies for 60 seconds."
--       A HARDCODED NUMBER, and the number is gone. This one is simply untrue after the seed.
--
--   spell.invisibility.description        "...until the eye slides off them, for {status_duration}."
--       A TOKEN THAT NOW RESOLVES TO NOTHING, which is worse than a wrong number because it does not
--       read as a data fault. `duration_text` returns an empty string for anything <= 0
--       (client/spell_text.cpp:116-121), so the rendered sentence becomes "...until the eye slides off
--       them, for . No enemy can see them at all" - a dangling preposition and a stranded full stop
--       that reads as a client bug, and would be reported as one.
--
-- IT IS THE ONLY ONE OF THE TWENTY-SIX. Twenty-six localization rows carry `{status_duration}` and this
-- is the only spell whose status duration goes to zero, so the other twenty-five render exactly as they
-- did - checked, not assumed (section 6).
--
-- WHAT THE NEW PROSE SAYS, AND WHY IT NAMES FIVE ENDS AND NOT FOUR. The user named four: casting,
-- attacking, taking damage, Detect Invisibility. CANCELLATION IS A TRUE FIFTH - outcome 212 removes
-- status 13 and this file does not touch it - and 0089 section 2 recorded the precise fault of leaving
-- such a thing out, in cancellation's own description: "a true statement that has become an incomplete
-- enumeration". A list of ways to end a concealment that omits one of the ways is that same fault, so
-- all five are named. No number appears in either row, because there is no longer a number to be wrong
-- about, and that is the point: the description now describes the DESIGN rather than a duration, which
-- is a better description than a number was.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. WHAT THIS FILE DOES NOT DO.
--
-- No spell row changes. No status row but `invisible` changes. No outcome row but Invisibility's own
-- `apply_status` changes. Detect Invisibility is untouched - it already removes status 13 and always
-- did, and it does NOT become more important than it was so much as it becomes one of five answers
-- instead of one of three. Cancellation is untouched. `reapply_policy` stays 1 (refresh): re-casting
-- Invisibility on an already-hidden target now refreshes an indefinite status with an indefinite one,
-- which the server's reapply comparison handles explicitly rather than by accident.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. THE ACCEPTANCE TEST: ZERO ROWS MOVE EXCEPT THE FOUR NAMED. 0096's test, reused and tightened.
--
-- Applied to a snapshot of the live bin/server/data/world.db (user_version 103, taken WITH its -wal and
-- -shm sidecars and then checkpointed, so the snapshot is the live state and not the stale main file),
-- then diffed row by row and column by column against the same snapshot unmigrated. The full tables
-- were compared: `spells` (64 rows), `spell_outcomes` (111 rows), `status_effects` (17 rows) and
-- `localization` (446 rows).
--
--     RESULT: 4 rows changed, 0 added, 0 removed, across all four tables.
--
--       status_effects id 13 `invisible`   breaks_on_damage 0 -> 1, and the two new columns land on 1.
--                                          No other column moved.
--       spell_outcomes id 204              duration_ms 60000 -> 0. No other column moved.
--       localization  x2                   `status_effect.invisible.description` and
--                                          `spell.invisibility.description`: text rewritten,
--                                          date_updated restamped. THE COUNT IS FOUR AND NOT THREE
--                                          because these are two rows - stated because the first draft
--                                          of this header summed them as one and the test caught it.
--
--       Every OTHER row in all four tables is byte-identical. Asserted over every row rather than
--       eyeballed:
--         - the two NEW columns hold 0 on all sixteen status rows that are not `invisible`;
--         - `breaks_on_damage` moves on `invisible` AND NOWHERE ELSE. It is NOT 0 everywhere else and
--           must not be asserted to be: 0096 seeded `immobile` (Hold Person) to 1 deliberately, which
--           is that column's whole reason for existing. `immobile` is the one pre-existing 1 and this
--           file leaves it exactly as it found it;
--         - the other 25 `{status_duration}` rows are unchanged AND every one of their status
--           durations is still greater than zero, so every one still renders a real number;
--         - `spells` is untouched entirely: 64 rows in, 64 rows out, 0 changed.
--
-- 7. RE-RUNNABLE FROM THE SEED DOWN. Every statement below the two ALTERs is a keyed UPDATE, so a
-- second application writes the same bytes. The ALTERs are not idempotent and do not need to be - the
-- runner applies a file exactly once and records it in `schema_migrations`.
--
-- The UPDATEs are keyed by NAME rather than by raw id (0100's practice), so they survive a renumber and
-- say out loud which row they mean. The live ids at authoring time are noted beside each for tracing.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE TWO COLUMNS. Section 1.

ALTER TABLE status_effects ADD COLUMN breaks_on_cast INTEGER NOT NULL DEFAULT 0
	CHECK (breaks_on_cast IN (0, 1));

ALTER TABLE status_effects ADD COLUMN breaks_on_attack INTEGER NOT NULL DEFAULT 0
	CHECK (breaks_on_attack IN (0, 1));

-- ---------------------------------------------------------------------------------------------------
-- 2. THE THREE FLAGS ON `invisible` (live id 13). Sections 1 and 3.
--
-- All three together: the user's "spell cast, attacking, taking damage". `breaks_on_damage` moves off
-- the 0 that 0101 argued for deliberately, which is why it is set here rather than left alone.

UPDATE status_effects
SET breaks_on_damage = 1,
	breaks_on_cast   = 1,
	breaks_on_attack = 1
WHERE internal_name = 'invisible';

-- ---------------------------------------------------------------------------------------------------
-- 3. THE DURATION (live spell_outcomes id 204, set 55). Sections 2 and 3.
--
-- 60000 -> 0. The row is Invisibility's only outcome and its only `apply_status`; the kind and status
-- are both named so this cannot drift onto a sibling if the set ever grows one.

UPDATE spell_outcomes
SET duration_ms = 0
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'invisibility')
  AND kind = 6
  AND status_effect_id = (SELECT id FROM status_effects WHERE internal_name = 'invisible');

-- ---------------------------------------------------------------------------------------------------
-- 4. THE TWO DESCRIPTIONS. Section 4.
--
-- The hardcoded "60 seconds" goes, and so does the `{status_duration}` token that would now render
-- empty. Neither replacement carries a number or a placeholder of any kind.

UPDATE localization
SET text = 'Unseen by enemies, for as long as it holds - there is no clock on it. It ends the moment its bearer casts a spell or strikes a blow, and it ends if anything lands a hit on them. Allies see them plainly throughout, and so does anybody watching the ground, since the footfalls and the dust they raise are not hidden. Detect Invisibility and Cancellation each break it outright.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'status_effect.invisible.description';

UPDATE localization
SET text = 'Draws the light around whoever stands on the chosen tile until the eye slides off them, and there it stays - no enemy can see them at all, and nothing counts down. What ends it is the bearer: the first spell they cast or the first blow they strike gives them away, and so does any blow that lands on them. Detect Invisibility and Cancellation strip it as well. Even while it holds, their feet still fall where they fall, and the dust and the sound of it are not hidden from anyone who thinks to look down.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.invisibility.description';
