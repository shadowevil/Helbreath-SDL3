-- release: 0.1.2-alpha
-- world.db schema v111: THE ASPECT FOREST (design/plans/spells.md 4.63) - TWO NEW TABLES AND 64 SET ROWS.
-- Nothing existing is altered, dropped or re-pointed. No column changes type, no row in `spells`,
-- `spell_outcomes`, `status_effects`, `status_effect_damage_modifiers` or `localization` is touched, and
-- `spells.element` in particular is left EXACTLY as seeded - section 6 is the reason, and it is a measured
-- one rather than caution.
--
-- WHY. `spells.element` holds ONE value from a five-code set, so twenty-five of sixty-four spells carry no
-- element at all - every ward, heal, buff, illusion and utility spell. They are not elementless, they are
-- NEUTRAL, and no value in that set says so. Worse, the one column flattens spells that are not alike:
-- Magic Missile, Energy Strike and Bloody Shock Wave sit at `air` beside Lightning Bolt, which is exactly
-- why migration 0105 had to seed its `electrocuted` riders BY SPELL NAME and said so in its own header -
-- "THE SELECTION IS BY NAME, NOT BY COLUMN, AND THAT IS THE HONEST WEAKNESS OF THIS FILE".
--
-- The user's design, 2026-09-08:
--
--   "We might need to expand into sub-elements not just elements"
--   "Default element category, Energy. This allows us to have a default always as an element that covers
--    everything."
--   "We can then break down earth, air, fire and water into sub elements. Air: Electric ... Water: Ice"
--   "Each one can have multiple sub-elements, if we ever get that far. So leave it open"
--   "Or sub-elements of magic"        (asked where shadow and light belong)
--   "arrow would not be under element or magic"
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE LIVE DECISION 4.63 LEFT OPEN: A SET, NOT A WIDER COLUMN.
--
-- 4.63 records the question and not the answer - "whether `spells.element` widens or spells gain an aspect
-- SET". It is a SET, in a child table, for four reasons and the first is decisive:
--
--   NO SINGLE COLUMN CAN HOLD {magic, air, electric}. That is the set 4.63 states for the lightning
--   family, in those words, and a widened `element` holds one of the three. A column would answer "is this
--   air?" and "is this electric?" with the same byte and would have to pick one.
--   damage.h ALREADY SAYS SET, and it is the user's own 2026-09-07 design: "AN ASPECT IS SOMETHING A PASS
--   CARRIES, NOT A CATEGORY IT BELONGS TO. One pass carries a SET of them", and "A MODIFIER ROW KEYS ON ONE
--   ASPECT AND APPLIES IF THE PASS CARRIES IT". `status_effect_damage_modifiers` is already built to that
--   model and already keys on one aspect per row. This file gives a SPELL the same shape the modifier
--   table has assumed since 0078.
--   A SECOND SINGLE-VALUE COLUMN BESIDE `spells.element` WOULD BE TWO ANSWERS TO ONE QUESTION ON ONE ROW,
--   which is the fault class this project keeps paying for - the `spells` table already carries a note
--   about the last time two columns both held an area ("NOTE the division of labour, because both halves
--   carry a 3").
--   AND IT NEVER HAS TO BE MIGRATED AGAIN. The elemental weapon pairing 4.63 describes, and any spell that
--   ever carries two flavours, is an INSERT rather than an ALTER.
--
-- WHAT IS STORED IS THE DECLARED ASPECT, NOT ITS CLOSURE, and this is the part a reader must not get
-- wrong. `lightning_bolt` has ONE row, `electric`. Its SET - {magic, air, electric} - is derived: the
-- forest supplies `air` because `electric`'s parent is `air`, and `magic` is supplied by the CASTER
-- because the pass was cast at all (4.63: "everything CAST carries it"; damage.h: "Only `magic` is ever
-- produced"). Storing the closure would duplicate the parent relation into sixty-four rows that can drift
-- from it, and would leave `aspects.parent_id` read by nothing - which is the exact defect 0108 was
-- written to clear out. Section 5 states the derivation the server owes.
--
-- SO THE TABLE IS ONE ROW PER SPELL TODAY, AND THAT IS SAID PLAINLY RATHER THAN DRESSED UP. 4.63 warns
-- "Do not seed a one-to-one table and call it open", and the warning is about the ELEMENT-TO-SUB-ELEMENT
-- relation - "an element may have MANY". That relation is `aspects.parent_id` and it is NOT one-to-one in
-- the seed below: `magic` takes four children and `earth` takes one with a second reserved. `spell_aspects`
-- is many-to-many by construction (PRIMARY KEY on the pair, no uniqueness on `spell_id`) and holds one row
-- per spell only because each of the sixty-four has exactly one flavour today.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE NUMBERING, WHICH IS LOAD-BEARING AND HAD ONE REAL COLLISION IN IT.
--
-- `aspects.id` IS `hb::shared::game::damage_type`, exactly - the same codes `status_effect_damage_modifiers
-- .damage_type` has stored since 0078, and the same codes `spells.element` has stored since 0059 for its
-- first five values. damage.h's rule: "CODES ARE STABLE AND ARE NEVER RENUMBERED ... A new aspect takes the
-- next free number and is APPENDED, never inserted." NOT ONE EXISTING CODE MOVES IN THIS FILE.
--
-- THE COLLISION: `energy` CANNOT BE 5. 4.63 calls energy "the floor of the elemental axis", which reads
-- like a fifth element and invites the code after `water` (4). Five is taken by `physical` and has been
-- since damage.h was written; re-pointing it would silently re-aim every future physical modifier row.
-- `energy` is a CHILD OF `magic` rather than a fifth element in any case ("a root exists in the world
-- without a caster; a child of `magic` does not"), so its position in the numbering carries no meaning and
-- the collision costs nothing to avoid.
--
-- THREE CODES ARE APPENDED AFTER `arrow` (12), in the order 4.63 introduces them - the neutral first,
-- because the decision is titled for it, then the two the pattern table marks "aspect NEEDED" in its own
-- order:
--
--     energy = 13    burn = 14    ice = 15
--
-- THESE THREE ARE A CONTRACT WITH `damage.h` AND THE SERVER MUST TAKE THEM VERBATIM. This file is the
-- authority for the numbers because it is the thing that persists them; an enum that disagrees is not a
-- second opinion, it is a database read through the wrong names.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE FOREST, AND THE RULE THAT GENERATED IT.
--
--     magic     -> energy, blood, shadow, light          (+ force, RESERVED, not seeded)
--     physical  -> arrow
--     earth     -> poison                                (+ stone, RESERVED, not seeded)
--     air       -> electric
--     fire      -> burn
--     water     -> ice
--
-- THE RULE, in the user's terms: A ROOT EXISTS IN THE WORLD WITHOUT A CASTER; A CHILD OF `magic` DOES NOT.
-- Fire, water, earth and air are torches, rivers, stone and weather - a flaming sword's second pass is
-- {fire} with no `magic` in it at all. Energy, shadow, light and blood have no existence without casting,
-- so they hang off `magic`. That is why `energy` is not a sixth element beside fire and water.
--
-- `physical` STAYS A ROOT AND `arrow` STAYS UNDER IT, unchanged from damage.h. The user: "arrow would not
-- be under element or magic".
--
-- `arrow` IS A LEAF FOREVER and that is DOCUMENTED HERE RATHER THAN ENFORCED. The user: "An arrow is that.
-- An arrow. It can inherit a weapon's element/sub-element. But it cannot itself have an element." A CHECK
-- forbidding `parent_id = 12` would encode one row's id into the table definition, and 0055's rule is that
-- SQLite cannot relax a CHECK without a full table rebuild - so a ruling that changed later would cost a
-- rebuild to undo. A flaming arrow is TWO PASSES anyway ({physical, arrow} then {fire}), never one pass
-- with three aspects, so nothing in the schema needs the constraint to be true.
--
-- TWO NAMES ARE RESERVED AND DELIBERATELY NOT SEEDED, per the user's scope ("For now lets not over reach.
-- Lets only focus on the elements that do have status effects or are going to have status effects
-- currently"):
--
--   `stone` under `earth`  - earth's impact half. Tremor, Spike Field, Earth Shock Wave, Earthworm Strike
--                            and Armor Break are not poison, and 4.63 calls this "the one real gap".
--   `force` under `magic`  - "physical magic", which cannot be called `physical` because that name is the
--                            mundane root and one name under two parents is the exact collision this
--                            forest exists to prevent.
--
-- Seeding either would be seeding a name nothing carries. They take the next free codes (16, 17) whenever
-- something does; recording them here is what stops the numbers being handed out to something else.
--
-- `shadow` (10) and `light` (11) ARE seeded, and the distinction from `stone` and `force` is not
-- arbitrary: those two codes ALREADY EXIST in damage.h and are already reachable by a modifier row. What
-- this file adds is the parent 4.63 settled for them. No spell carries either, which is why they appear in
-- `aspects` and not in `spell_aspects`.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. WHICH SPELL CARRIES WHAT, AND HOW EVERY ONE OF THE SIXTY-FOUR WAS DECIDED.
--
-- TWO RULES, APPLIED IN ORDER, AND NOTHING ELSE. Every row below comes from one of them; there is no
-- third rule and no spell was classified on taste.
--
--   RULE A - 4.63'S OWN ENUMERATED RE-CLASSIFICATION. Six spells, named by the user's design in the
--   paragraph headed "THE FOREST RE-CLASSIFIES FIVE SPELLS, AND THAT IS THE PROOF IT IS RIGHT":
--   `energy_bolt`, `magic_missile`, `triple_energy_bolt`, `energy_strike` and `mass_magic_missile` are
--   `energy` and "carry no `air` at all", and `bloody_shock_wave` is `blood`.
--
--   RULE B - THE SPELL'S OWN `element`, REFINED TO A SUB-ELEMENT WHEN IT APPLIES THAT SUB-ELEMENT'S
--   STATUS. 4.63's pattern is that "each element's first sub-element is the one that carries its lingering
--   status", so the sub-element a spell carries is answerable from the catalogue rather than from
--   judgement: `earth` + applies `poison` -> `poison`; `air` + applies `electrocuted` -> `electric`;
--   `fire` + applies `burn` -> `burn`; `water` + applies `chilled` -> `ice`. Element 0 becomes `energy`,
--   the neutral. Everything else keeps its element as the bare root.
--
-- RULE B IS RE-DERIVABLE FROM THE DATABASE, which is the whole point of the exercise. This query returns
-- the same assignment for every spell that is not one of Rule A's six, and a reader who doubts a row
-- should run it rather than trust this comment. It reaches through `place_field` (kind 12) into the nested
-- `field_outcome_set_id`, because four of the status-bearing spells - Poison Cloud, Cloud Kill, Ice Storm
-- and Spike Field - apply nothing in their own set and everything in the field's:
--
--     WITH applied AS (
--         SELECT s.id AS spell_id, o.status_effect_id AS status_id
--           FROM spells s JOIN spell_outcomes o ON o.set_id = s.outcome_set_id
--          WHERE o.kind = 6
--         UNION
--         SELECT s.id, f.status_effect_id
--           FROM spells s JOIN spell_outcomes o ON o.set_id = s.outcome_set_id
--                         JOIN spell_outcomes f ON f.set_id = o.field_outcome_set_id
--          WHERE o.kind = 12 AND f.kind = 6)
--     SELECT s.spell_name,
--            CASE WHEN s.element = 1 AND EXISTS (SELECT 1 FROM applied a JOIN status_effects e
--                                                 ON e.id = a.status_id
--                                                WHERE a.spell_id = s.id AND e.internal_name = 'poison')
--                     THEN 'poison'
--                 WHEN s.element = 2 AND EXISTS (SELECT 1 FROM applied a JOIN status_effects e
--                                                 ON e.id = a.status_id
--                                                WHERE a.spell_id = s.id AND e.internal_name = 'electrocuted')
--                     THEN 'electric'
--                 WHEN s.element = 3 AND EXISTS (SELECT 1 FROM applied a JOIN status_effects e
--                                                 ON e.id = a.status_id
--                                                WHERE a.spell_id = s.id AND e.internal_name = 'burn')
--                     THEN 'burn'
--                 WHEN s.element = 4 AND EXISTS (SELECT 1 FROM applied a JOIN status_effects e
--                                                 ON e.id = a.status_id
--                                                WHERE a.spell_id = s.id AND e.internal_name = 'chilled')
--                     THEN 'ice'
--                 WHEN s.element = 0 THEN 'energy'
--                 WHEN s.element = 1 THEN 'earth'  WHEN s.element = 2 THEN 'air'
--                 WHEN s.element = 3 THEN 'fire'   ELSE 'water' END AS aspect
--       FROM spells s ORDER BY s.id;
--
-- The rows below are written out as explicit name lists rather than as that SELECT, because a seed a
-- reader can audit line by line is worth more than a seed that computes itself, and because Rule A's six
-- have to be carved out of it anyway. The counts, which are the cheap check on both:
--
--     energy   30    (the 25 that carried element 0, plus Rule A's five)
--     ice       6    electric   5    poison    4    burn      2    blood    1
--     earth     8    fire       4    air       3    water     1              TOTAL 64
--
-- WHAT EACH SPELL THEREFORE CARRIES, once the forest and the caster have added what they add. This is the
-- set 4.63 promises, and the first three lines are the ones it names as the proof the design is right:
--
--     energy_bolt, magic_missile, triple_energy_bolt,
--     energy_strike, mass_magic_missile                      {magic, energy}          NO air
--     bloody_shock_wave                                      {magic, blood}           NO air
--     lightning_arrow, lightning, mass_lightning_arrow,
--     lightning_strike, lightning_bolt                       {magic, air, electric}
--     the 25 that read as blank                              {magic, energy}
--     poison, mass_poison, poison_cloud, cloud_kill          {magic, earth, poison}
--     blizzard, chill_wind, ice_strike, mass_chill_wind,
--     mass_ice_strike, ice_storm                             {magic, water, ice}
--     mass_fire_strike, meteor_strike                        {magic, fire, burn}
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE CLOSURE, WHICH IS THE SERVER'S TO COMPUTE AND IS STATED HERE SO IT IS COMPUTED ONCE.
--
--     aspects_of(spell) = { declared }  U  { every ancestor of each declared, through parent_id }  U  { magic }
--
-- The last term is unconditional FOR A CAST and is not in this table: every row in `spells` is cast, so
-- sixty-four `magic` rows would state a constant sixty-four times. The server already supplies it -
-- damage.h: "Only `magic` is ever produced" - so the change there is to ADD the rest, not to start.
--
-- THE WALK IS DEPTH-BOUNDED AT TWO TODAY and must be written to terminate anyway. `parent_id` is nullable
-- and self-parenting is refused by a CHECK, but SQLite cannot express "no cycles" in a CHECK, so a reader
-- that walks parents without a visited-set or a depth cap can be hung by one bad row.
--
-- WHAT THIS BUYS, and it is the reason the phase exists rather than a side effect: a modifier row keys on
-- ONE aspect and applies if the pass carries it, so Lightning Protection becomes a SINGLE seed row on
-- `electric` that correctly reduces every spell carrying it without having been written knowing which
-- spells those are. Magic Protection keeps catching everything cast, through `magic`. And an elemental
-- weapon's second pass - {electric} with no `magic`, because it was not cast - inherits the electrocuted
-- rider for free, because the rider will key on the aspect rather than on a spell name.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. `spells.element` IS NOT TOUCHED, AND THE OBVIOUS CHANGE WAS CHECKED AND REJECTED AT THE LINE.
--
-- After this file, six rows in `spells` disagree with their aspect set: `energy_bolt`, `magic_missile`,
-- `triple_energy_bolt`, `energy_strike`, `mass_magic_missile` and `bloody_shock_wave` all still read
-- `element` 2 (air) while carrying no `air`. THE OBVIOUS FIX IS SIX UPDATES SETTING THEM TO 0, which would
-- make `element` a clean lossy projection of the set - "the elemental ROOT, or 0 when there is none" - and
-- that invariant would then hold for all sixty-four rows with no other change. It is not done, because it
-- is not a colour change:
--
--   `in_game_screen.cpp:9934` gates the SPELL readout on `it->splash || it->element != none ||
--   !it->label.empty()`, and falls through to `spawn_damage_number` - the plain MELEE readout - otherwise.
--   `spawn_damage_number` is centre-column by construction ("always the CENTRE column: a melee blow and a
--   pool push have no splash footprint to be at the edge of", :6243) and takes no element. So a direct,
--   non-splash Magic Missile hit at element 0 would stop drawing a spell number and start drawing a melee
--   one. That is a client regression shipped by a data migration, with no client agent in the change set.
--
-- SO: `spell_aspects` IS AUTHORITATIVE WHEREVER THE TWO DISAGREE, exactly as `spell_outcomes.radius` is
-- authoritative over `spells.area_x_tiles` - the same convention, already written into the `spells` table's
-- own comment. `spells.element` stays what it has been since 0059: a five-code DISPLAY value that picks the
-- book row's element line and the damage number's ink, and that is the client's to retire once the book and
-- the readout read the aspect set instead. RE-POINTING IT IS NOT THE FIX; RETIRING IT IS, and a spell that
-- reads "Energy" in the book is a better end state than one that reads nothing.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. 0105'S `electrocuted` RIDERS, RE-DERIVED - AND THEY DO NOT MOVE.
--
-- 0105 asked its successor to do this, in those words: "When the aspect forest lands, the right expression
-- of this rule is 'every spell carrying the `electric` aspect and a damage outcome', and the migration that
-- builds the forest should check these five against it. If it finds a sixth, the fix is an INSERT; if it
-- finds one of these five is not electric after all, the fix is the DELETE in section 8." Run against the
-- seed below:
--
--     SELECT s.spell_name FROM spells s
--       JOIN spell_aspects sa ON sa.spell_id = s.id
--       JOIN aspects a ON a.id = sa.aspect_id AND a.internal_name = 'electric'
--      WHERE EXISTS (SELECT 1 FROM spell_outcomes o WHERE o.set_id = s.outcome_set_id AND o.kind = 1);
--
-- returns `lightning_arrow`, `lightning`, `mass_lightning_arrow`, `lightning_strike`, `lightning_bolt` -
-- the five 0105 seeded, and no sixth. NO INSERT AND NO DELETE IS OWED, so this file contains neither.
--
-- THE CONVERGENCE IS WORTH LESS THAN IT LOOKS AND IS REPORTED HONESTLY. 0105 chose its five from 4.63's own
-- paragraph, and Rule B above reads the riders 0105 then wrote - so the two agree partly by construction
-- and this is not an independent second opinion. Two things are nonetheless gained. First, the list is now
-- DERIVABLE: 0105's stated weakness was that "a reader cannot re-derive them from any query", and the query
-- above is that query. Second, the check for a SIXTH is genuinely independent, because it asks the aspect
-- column rather than the rider rows, and it found none - the six that a proxy rule ("element 2 and carrying
-- a damage outcome") would have swept in are exactly the six Rule A moves out.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. WHAT 4.63 DOES NOT RULE ON, AND WHICH IS THEREFORE SEEDED AS THE COLUMN ALREADY READS.
--
-- SEVEN SPELLS CARRY AN ELEMENT THAT READS AS AN ACCIDENT AND THAT 4.63 DOES NOT RE-CLASSIFY. Every one is
-- a faithful transcription of the 1999 `Attr` column, checked in reference/original/Files/GameConfigs/
-- Magic.cfg rather than assumed:
--
--     resurrection            air    (Attr 2, Magic.cfg line 78)     no damage, no weather
--     illusion_movement       air    (Attr 2, line 68)
--     mass_illusion_movement  air    (Attr 2, line 79)
--     heal                    water  (Attr 4, line 6)                Great Heal, its own greater form, is 0
--     cure                    earth  (Attr 1, line 30)
--     scan                    earth  (Attr 1, line 60)
--     summon_creature         earth  (Attr 1, line 25)
--
-- 4.63 NAMES THE FIRST THREE AS ACCIDENTS - "Resurrection and the two Illusion Movements are `air` as well,
-- purely because that is where they landed" - BUT DOES NOT PUT THEM IN ITS RE-CLASSIFICATION LIST, which
-- enumerates five spells plus Bloody Shock Wave and stops. It says nothing at all about the other four.
--
-- ALL SEVEN ARE SEEDED AS THEIR COLUMN READS: `air`, `air`, `air`, `water`, `earth`, `earth`, `earth`.
-- Under 4.63's own generating rule they would all be `energy` - a summoning is not stone and a mending is
-- not a river, and neither exists in the world without a caster - but applying a rule the user wrote for
-- BUILDING THE FOREST to CLASSIFYING SEVEN SPELLS they never mentioned is a design decision, and this file
-- does not have the authority to make it. Seeding fewer changes is also the safer error, for the reason
-- 0105 gave: a missing aspect is one INSERT later, where a wrong one has already been applied to a live
-- database. THE CORRECTION, IF THE USER WANTS IT, IS SEVEN ROWS IN A LATER MIGRATION AND NOTHING ELSE.
--
-- ONE MORE, RECORDED WITHOUT A RECOMMENDATION: `fire_wall` and `fire_field` set ground alight for thirty
-- seconds and apply no `burn` status, so under Rule B they are bare `fire` while `mass_fire_strike` and
-- `meteor_strike` are `burn`. That may be exactly right - a field that damages is not a body that is
-- burning - or it may be a gap in the rider seeding. It is stated so that a later reader knows it was seen.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. WHAT THE SERVER MUST READ FOR ANY OF THIS TO REACH GAMEPLAY. NOTHING IN THIS FILE ACTS ON ITS OWN.
--
--   1. `aspects` at boot, into a code -> (name, parent) map.
--   2. `spell_aspects` at boot, into the per-spell declared set.
--   3. The closure of section 5, computed ONCE at load into the existing in-memory spell record - never
--      per cast, and never as a recursive query on the damage path.
--   4. That set stamped on the damage application, where `damage_type::magic` is the only aspect produced
--      today, so `status_effect_damage_modifiers` can match on any aspect the pass carries rather than on
--      `magic` alone.
--   5. TOLERANCE OF BOTH TABLES BEING ABSENT, exactly as `spell_service` already tolerates a world.db older
--      than 0078: no rows means every spell carries `{magic}` and nothing else, which is precisely today's
--      behaviour and is the safe direction - the failure mode is "the forest does nothing", never "every
--      spell is suddenly electric".
--
-- THREE ENUM VALUES ARE OWED TO `shared/game/damage.h`, appended after `arrow = 12` and never inserted:
-- `energy = 13`, `burn = 14`, `ice = 15`. The client needs no wire change and no packet field for any of
-- this; the aspect names are enum-code labels and belong in `data/lang.json` as the item and faction codes
-- already do (damage.h: "NOT LOCALIZED and never displayed raw"), which is why this file writes no
-- `localization` row.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. RE-RUNNABLE, AND NO INDEX BEYOND THE TWO PRIMARY KEYS.
--
-- Both CREATEs are `IF NOT EXISTS` and every INSERT is an UPSERT keyed on the primary key, so a second
-- application writes the same bytes and a fresh 0001..0111 replay converges on the same rows. Nothing is
-- deleted, so replaying this file against a database already carrying LATER aspect rows cannot destroy
-- them.
--
-- NO INDEX ON `spell_aspects.aspect_id`, DELIBERATELY, even though "every spell carrying `electric`" is the
-- query this whole file exists to make possible. The table is sixty-four rows, the server loads it whole at
-- boot and answers that question from memory, and 0108 has just finished retiring indexes that were added
-- against a query nobody ran. An index here would be the same mistake with a better excuse.
--
-- ---------------------------------------------------------------------------------------------------
-- 11. TWO CORRECTIONS TO THE RECORD, OWED TO 0109 AND UNFIXABLE IN PLACE.
--
-- Migrations are append-only, so a wrong sentence in a shipped header can only be corrected by a later
-- one saying so. Both of these were found while writing 0110 and neither has been written down until now:
--
--   0109 SECTION 8 CLAIMS ITS UPDATES ARE "a keyed UPDATE against (key, locale)". THEY ARE NOT. All 79 of
--   its statements key on `key` alone; not one carries `AND locale`. `localization` is PRIMARY KEY (key,
--   locale) and holds one locale today, so the two forms are byte-identical NOW - but the unscoped form
--   overwrites a translator's text with English the day a second locale is seeded, and a replay from 0001
--   would do it silently. 0110's form, `WHERE key = '...' AND locale = 'enUS'`, is the one to copy.
--
--   0109's LIST OF LITERALS IT DELIBERATELY KEPT IS MISSING ONE: Ice Storm's "two paces". That number is
--   `radius` 2 on the payload's damage row, while the field's own footprint is `field_width` 1 and
--   `field_height` 1. The two disagree ON PURPOSE - the gap is what the phrase "far wider than the storm
--   looks" exists to warn about - so the literal cannot be tokenised away without losing the warning. It
--   belongs on 0109's kept list and is not on it. 0110 section 1 says this in passing while explaining
--   something else; it is restated here so it is findable by searching for the spell.
--
-- ===================================================================================================

-- ---------------------------------------------------------------------------------------------------
-- 1. THE ASPECT TABLE. Header sections 2 and 3.

CREATE TABLE IF NOT EXISTS aspects (
	id            INTEGER PRIMARY KEY           -- hb::shared::game::damage_type. STABLE, never renumbered:
	                                            -- stored here, in status_effect_damage_modifiers, and (for
	                                            -- the first five values) in spells.element. A new aspect
	                                            -- takes the next free number and is APPENDED.
		CHECK (id > 0),                         -- 0 is `none` and is never a row, as everywhere else in
		                                        -- this schema. NO UPPER BOUND, deliberately: 0055's rule
		                                        -- is that SQLite cannot relax a CHECK without a full table
		                                        -- rebuild, so a ceiling would make every new aspect one.
	internal_name TEXT NOT NULL UNIQUE          -- the client labels a code through lang.json as a
		CHECK (internal_name = lower(internal_name)),  -- 'damage.type.*' enum-code string; this is never
	                                            -- displayed raw and is never localized here.
	-- THE FOREST. NULL is a ROOT - something that exists in the world without a caster (earth, air, fire,
	-- water) or a delivery that was never cast (physical). A child REFINES its parent without displacing
	-- it: a modifier row on the parent still catches everything under it, which is what makes Magic
	-- Protection reduce a shadow bolt and a future Fire Protection reduce a burn.
	--
	-- ONE PARENT MAY HAVE MANY CHILDREN - the user's explicit instruction, "Each one can have multiple
	-- sub-elements, if we ever get that far. So leave it open" - so adding a second sub-element to any
	-- element is one INSERT and touches no code.
	--
	-- A READER MUST BOUND ITS WALK. Self-parenting is refused below, but SQLite cannot express "no cycles"
	-- in a CHECK. The seeded forest is two deep at most.
	parent_id     INTEGER REFERENCES aspects(id)
		CHECK (parent_id IS NULL OR parent_id <> id)
);

-- The five roots and `magic`, at the codes they already hold. NOTHING HERE IS NEW - these six rows name
-- codes that damage.h has declared and status_effect_damage_modifiers has been able to store since 0078.
INSERT INTO aspects (id, internal_name, parent_id) VALUES
	(1,  'earth',    NULL),
	(2,  'air',      NULL),
	(3,  'fire',     NULL),
	(4,  'water',    NULL),
	(5,  'physical', NULL),   -- the mundane root: every swing. NOT a kind of magic, and not renamable -
	                          -- "physical magic" is `force`, reserved under `magic` (header section 3).
	(6,  'magic',    NULL)    -- everything CAST carries it, which is why Magic Protection reduces all
	                          -- spellcasting. Supplied by the caster, not stored per spell.
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name, parent_id = excluded.parent_id;

-- The existing sub-aspects, given the parents 4.63 settles for them. Again no new code: 7 through 12 are
-- damage.h's, and all that changes is that the relation is now written down.
INSERT INTO aspects (id, internal_name, parent_id) VALUES
	(7,  'poison',   1),      -- earth's lingering half; `stone` is its impact half and is RESERVED
	(8,  'electric', 2),
	(9,  'blood',    6),
	(10, 'shadow',   6),      -- settled by the user; no spell carries it yet
	(11, 'light',    6),      -- settled by the user; no spell carries it yet
	(12, 'arrow',    5)       -- a DELIVERY, and a leaf forever: it can parent no element and no element
	                          -- parents it. Documented rather than CHECKed - header section 3.
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name, parent_id = excluded.parent_id;

-- THE THREE NEW CODES. Appended after `arrow` (12); `energy` could not take 5, which `physical` holds.
-- shared/game/damage.h must take these verbatim - header section 2.
INSERT INTO aspects (id, internal_name, parent_id) VALUES
	(13, 'energy',   6),      -- THE NEUTRAL. Not a sixth element: undifferentiated casting, which is why
	                          -- it is a child of `magic` and why it is the sensible default.
	(14, 'burn',     3),      -- completes fire's corner of the square: status `burn` exists since 0088
	(15, 'ice',      4)       -- completes water's: status `chilled` exists since 0077
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name, parent_id = excluded.parent_id;

-- ---------------------------------------------------------------------------------------------------
-- 2. THE SET TABLE. Header section 1.

CREATE TABLE IF NOT EXISTS spell_aspects (
	-- WHAT A SPELL DECLARES, NOT WHAT IT CARRIES. The full set is the closure of these through
	-- aspects.parent_id, plus `magic` because the pass was cast at all - header section 5. `lightning_bolt`
	-- has one row here, `electric`, and carries {magic, air, electric}.
	spell_id  INTEGER NOT NULL REFERENCES spells(id)  ON DELETE CASCADE,
	aspect_id INTEGER NOT NULL REFERENCES aspects(id),
	-- MANY-TO-MANY BY CONSTRUCTION: no uniqueness on spell_id, so a spell that ever carries two flavours
	-- is an INSERT and not an ALTER. Each of the sixty-four declares exactly one today.
	PRIMARY KEY (spell_id, aspect_id)
);

-- ---------------------------------------------------------------------------------------------------
-- 3. `energy` - THE NEUTRAL, AND THE LARGEST SINGLE GROUP AT THIRTY SPELLS. Header section 4.
--
-- 3a. The twenty-five that carried element 0 and therefore read as blank: every ward, heal, buff, illusion
-- and utility spell in the book. They were never elementless; there was simply no value that said neutral.

INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'energy'
	  AND s.spell_name IN ('create_food', 'great_heal', 'stamina_recovery', 'great_stamina_recovery',
	                       'defense_shield', 'greater_defense_shield', 'magic_protection',
	                       'arrow_protection', 'cancellation', 'absolute_magic_protection', 'hold_person',
	                       'paralyze', 'berserk', 'inhibition_casting', 'celebrating_light', 'possession',
	                       'invisibility', 'detect_invisibility', 'confuse_language', 'confusion',
	                       'mass_confusion', 'recall', 'stamina_drain', 'illusion', 'mass_illusion')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 3b. RULE A, FIVE OF THE SIX: the energy family leaves `air`. 4.63: "Under the forest they are
-- {magic, energy} and carry no `air` at all, because nothing about Magic Missile is weather." Their own
-- descriptions, authored in 0086 and 0089 long before this design, already say force and darts rather
-- than lightning or storm.

INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'energy'
	  AND s.spell_name IN ('energy_bolt', 'magic_missile', 'triple_energy_bolt', 'energy_strike',
	                       'mass_magic_missile')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- ---------------------------------------------------------------------------------------------------
-- 4. RULE A, THE SIXTH: `blood`. Bloody Shock Wave is a wave of ruin, not weather - 4.63 names it
-- explicitly, and it is the second of 0105's two problem cases answering itself.

INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'blood' AND s.spell_name = 'bloody_shock_wave'
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- ---------------------------------------------------------------------------------------------------
-- 5. THE FOUR STATUS-BEARING SUB-ELEMENTS. Rule B: the spell's element, refined because the spell applies
-- that element's lingering status. Re-derivable with the query in header section 4.

-- 5a. `electric` - and this is the set 0105 could only name one by one. Exactly the five it seeded; the
-- check for a sixth found none (header section 7).
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'electric'
	  AND s.spell_name IN ('lightning_arrow', 'lightning', 'mass_lightning_arrow', 'lightning_strike',
	                       'lightning_bolt')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 5b. `poison`. Poison Cloud and Cloud Kill apply nothing in their own set and everything in their field's,
-- which is why the derivation query has to walk field_outcome_set_id.
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'poison'
	  AND s.spell_name IN ('poison', 'mass_poison', 'poison_cloud', 'cloud_kill')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 5c. `ice`. Ice Storm is the field case here.
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'ice'
	  AND s.spell_name IN ('blizzard', 'chill_wind', 'ice_strike', 'mass_chill_wind', 'mass_ice_strike',
	                       'ice_storm')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- 5d. `burn`. Only two spells apply the burn status; the other four fire spells stay bare `fire` and that
-- is noted as seen rather than settled in header section 8.
INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'burn'
	  AND s.spell_name IN ('mass_fire_strike', 'meteor_strike')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

-- ---------------------------------------------------------------------------------------------------
-- 6. THE BARE ROOTS: everything Rule A did not move and Rule B did not refine keeps the element its column
-- already holds. Seven of these nineteen rows are the ones header section 8 flags as reading like 1999
-- accidents that 4.63 does not rule on - they are seeded as the column reads, not as this file would
-- guess.

INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'earth'
	  AND s.spell_name IN ('tremor', 'spike_field', 'earth_shock_wave', 'earthworm_strike', 'armor_break',
	                       'cure', 'summon_creature', 'scan')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'air'
	  AND s.spell_name IN ('resurrection', 'illusion_movement', 'mass_illusion_movement')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'fire'
	  AND s.spell_name IN ('fire_ball', 'fire_strike', 'fire_wall', 'fire_field')
ON CONFLICT(spell_id, aspect_id) DO NOTHING;

INSERT INTO spell_aspects (spell_id, aspect_id)
SELECT s.id, a.id FROM spells s, aspects a
	WHERE a.internal_name = 'water' AND s.spell_name = 'heal'
ON CONFLICT(spell_id, aspect_id) DO NOTHING;
