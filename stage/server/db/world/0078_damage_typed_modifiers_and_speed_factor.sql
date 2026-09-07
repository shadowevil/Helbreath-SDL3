-- release: 0.1.1-alpha
-- world.db schema v78: THE STATUS CATALOG STOPS DESCRIBING DAMAGE WITH COLUMNS. Two mistuned ideas are
-- retired - `magic_damage_pct` (percent TAKEN, where 0 meant immunity) and `speed_scale_pct` (an
-- ACTION-TIME percentage) - and replaced by a damage-typed CHILD TABLE and one REAL factor. Six status
-- descriptions are authored, which the table has never had.
--
-- WHY. Five user decisions on 2026-09-07, relayed by the PM, each superseding the last. Only the final
-- shape is built; the discarded ones are named in section 8 so nobody re-proposes them as improvements:
--
--     "magic_protection_pct, 100 = full immunity, 0 full damage" / "Same for all"
--
--     "speed_scale_pct, if I understand it right is at which the speed is reduced by. Instead we should
--      treat it as a floating percentage. 1.0 = default, no reduction - 0.5 => 50% reduction. 1.5 =>
--      50% increase - meaning speed_modifier_factor would be a good naming scheme"
--
--     "berserk would not increase speed. It would increase damage, which we might want to add a new
--      column to that" ... "Physical only - add a separate column for magic damage"
--
--     "If it cannot, it should. Especially since we are going to have elemental damage effects.
--      physical, magic (generic), fire, poison, electric, water, air, earth, blood, shadow, light - all
--      future possibilities but should definitely be coded to be expandable with little effort"
--
--     "Arrow is a physical type. Which can be paired with an elemental type"
--
-- THE FOURTH DECIDES THE SHAPE, and it arrived after two columns had already been agreed. Eleven damage
-- types across two directions (protection coming IN, modifier going OUT) is 22 columns on
-- `status_effects`, and every twelfth element would then cost a migration, a loader field, a struct
-- member and a code path. "Expandable with little effort" rules a column-per-type out, so both axes
-- become ROWS: one child table keyed by (status_effect_id, damage_type). A new element after this costs
-- one enum value and a seed row - no schema change at all.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE SEMANTICS ARE THE USER'S, UNCHANGED. ONLY THE STORAGE MOVED.
--
--   protection_pct          a PERCENTAGE, and it is DAMAGE COMING IN.  0 = full damage (the default),
--                           50 = half, 100 = full immunity.
--   damage_modifier_factor  a REAL FACTOR, and it is DAMAGE GOING OUT. 1.0 = normal (the default),
--                           above is harder, below is weaker, 0 deals nothing.
--
-- THE TWO DIRECTIONS ARE WRITTEN DOWN HERE BECAUSE THE NAMES DO NOT CARRY THEM, and the PM raised
-- exactly that risk before this table existed. The convention this file establishes, and which the next
-- author should keep:
--
--   "protection"      always means damage arriving AT the entity carrying the status
--   "damage_modifier" always means damage LEAVING the entity carrying the status
--   `defense_bonus`   (0061, still a plain column) is incoming and flat - it predates the convention
--
-- The two different UNITS reinforce the split: a percentage is always incoming, a factor always
-- outgoing. That is legible, but only once someone writes it down, so it is written down.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. A damage_type IS AN ASPECT THE DAMAGE CARRIES, NOT A CATEGORY IT BELONGS TO. This is the sharpest
-- point in the file and everything else follows from it (user, refined through the PM 2026-09-07).
--
-- A damage application carries a SET of these, not one:
--
--   a sword swing       {physical}
--   a bow shot          {physical, arrow}     arrow IMPLIES physical - the user's own words
--   a Fire Ball         {magic, fire}
--
-- AND A MODIFIER ROW KEYS ON ONE ASPECT AND APPLIES WHENEVER THE APPLICATION CARRIES IT. That single
-- rule is what makes the table expandable: Arrow Protection is a row on `arrow`, a future Fire
-- Protection is a row on `fire`, and against a flaming arrow BOTH apply without either row ever having
-- been told the other exists. A `(kind, element)` pair of columns could not do this - it would need a
-- row per combination and a wildcard to say "all arrows, whatever their element".
--
-- WHERE SEVERAL ROWS MATCH, THEY COMPOSE BY MULTIPLIED REMAINDERS: (1 - a) * (1 - b) for protections,
-- and the product of the factors for damage modifiers. Two 50% protections leave 25% of the damage -
-- 75% protected, never 100% - so TOTAL IMMUNITY IS ONLY EVER REACHED BY A ROW THAT AUTHORS 100, never
-- by stacking, and the order the rows are applied in cannot matter. This is deliberately the SAME rule
-- world_runtime.h already documents for stacked protections, so the system has one composition rule
-- rather than two.
--
-- AN ELEMENTAL PAIRING IS A SECOND PASS, NOT AN EXTRA ASPECT ON ONE PASS. A flaming sword is not one
-- application tagged {physical, fire}; it is a physical pass and then a fire pass, each with its own
-- magnitude, its own chance roll and its own status rider (user: "that damage pass will most likely
-- want to have chances to apply specific status effects or do something specific"). Nothing in this
-- migration builds that - weapons are not in this change set - but the table is already the right shape
-- for it, because protections then apply PER PASS: arrow protection reduces the physical/arrow pass and
-- does nothing to the fire pass, and fire protection the reverse. That falls out for free and is the
-- main evidence that the aspect-per-row shape is the correct one.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE ENUM CODES, AND A COLLISION THAT IS REPORTED RATHER THAN SOLVED HERE.
--
-- `damage_type` is owned and assigned by the SERVER in src/shared/game/ and mirrored here - the reverse
-- of 0055's direction for its own enums, because this one is read by combat code long before it is read
-- by anything in this schema. There is deliberately no `damage_types` lookup table: one source of truth
-- per enum, and 0055 set that precedent.
--
--   0  none      never a row (this schema's rule, same as status_effects.id)
--   1  physical      6  water
--   2  magic         7  air
--   3  fire          8  earth
--   4  poison        9  blood
--   5  electric     10  shadow
--                   11  light
--   12 arrow      appended AFTER the user's eleven, so their list keeps their own order at 1..11
--
-- ARROW IS AN ENUM MEMBER RATHER THAN A SECOND "DELIVERY" AXIS. Both were weighed. A delivery axis is
-- pure - an arrow is a way of delivering physical damage, not an element - but it costs a column, a key,
-- a loop and a decision at every read site for a distinction NOTHING ELSE IN THE GAME MAKES YET, which
-- is the opposite of what was asked for. It also matches 1999, where Arrow Protection is its own
-- protection and not a variety of armour. The day a bow fires a FIRE arrow, that is a physical/arrow
-- pass and a fire pass (section 2), which needs no axis either.
--
-- THE COLLISION, AND IT IS A REAL RISK THAT THIS FILE DOES NOT FIX. `damage_element` already exists
-- (src/shared/game/spell.h:132), is already seeded in `spells.element`, and is already shipped to the
-- client content cache: none = 0, earth = 1, air = 2, fire = 3, water = 4. Four of its five members are
-- also `damage_type` members, AT DIFFERENT CODES:
--
--   element   damage_element   damage_type   agrees?
--   -------   --------------   -----------   -------
--   earth            1              8          no
--   air              2              7          no
--   fire             3              3          by accident
--   water            4              6          no
--
-- SO THE PROJECT NOW HAS TWO ELEMENT VOCABULARIES WHOSE INTEGERS CONTRADICT EACH OTHER, one of them
-- already persisted and already cached on clients. Anything that converts one to the other by assignment
-- gets the wrong answer with no error - a water spell would meet an air protection. Numbering
-- `damage_type` as a strict superset of `damage_element` (keeping 1-4 and appending from 5) was proposed
-- and would have removed the hazard for nothing, but the enum is the server's to own and the user's
-- typed order was kept instead. RECORDED HERE AS A LIVE RISK, raised with the PM, and NOT worked around
-- in data: no row in this file converts between the two, and no future one should without a stated
-- mapping. The safe long-term fix is for `damage_element` to retire into `damage_type`; nothing forces
-- it today.
--
-- NO UPPER-BOUND CHECK ON `damage_type`, and this is the load-bearing constraint decision in the file.
-- 0055's rule is that SQLite cannot relax a CHECK without a full table rebuild, so a ceiling would make
-- EVERY NEW ELEMENT A TABLE REBUILD - precisely the opposite of "expandable with little effort". The
-- lower bound stays, because `> 0` can never need relaxing (0058's wording) and 0 is `none`, which is
-- never a row. Semantics are checked by the boot-time validator, as for every other enum here: an
-- unknown type is dropped and logged, never resolved as something wrong.
--
-- `protection_pct` DOES take an upper bound, unlike the lower-bound-only convention 0058 set, and the
-- difference is real rather than an inconsistency: A PERCENTAGE OF PROTECTION IS GENUINELY BOUNDED AT
-- 100, where a radius or a strike count is not. Above 100 has no meaning to invent later - 100 is
-- already total immunity - so this bound can never need relaxing either.
--
-- `damage_modifier_factor` takes `>= 0` and NOT `> 0`: a damage factor of 0 is meaningful ("deals
-- nothing"), where a SPEED factor of 0 is an infinite action time and a division hazard. That is why the
-- two factors in this file carry different CHECKs, and it is not an oversight.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE TABLE IS SPARSE, AND THE LOADER MUST TREAT "NO ROW" AND "DEFAULT ROW" IDENTICALLY.
--
-- Only rows that DIFFER from the defaults exist. Six statuses times twelve types is 72 rows that would
-- almost all say nothing; the catalogue after this migration is TWO rows. An absent row means protection
-- 0 and factor 1.0, which are exactly the column defaults, so a redundant all-default row is harmless
-- rather than forbidden - deliberately NOT enforced with a CHECK, because this project tunes on live
-- rows and a constraint that rejects resetting a row to normal would fight that.
--
-- The PRIMARY KEY (status_effect_id, damage_type) is also the only index the read path needs: the loader
-- reads the whole table once at boot. No second index is created, which is worth stating because an
-- index is exactly what would make a future DROP COLUMN on this table refuse.
--
-- ON DELETE CASCADE, unlike `spell_outcomes.set_id` which 0055 left plain. A status row is never deleted
-- today (ids are stable and never renumbered), so this changes nothing now; it is here because an
-- orphaned modifier row would be a silently-applied protection belonging to a status that no longer
-- exists. Foreign keys ARE enforced at runtime (`PRAGMA foreign_keys = ON`, database.cpp:422), so the
-- reference also rejects a seed against a status id that does not exist, which is the more valuable half.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE INVERSION, WRITTEN AS TWO STEPS ON PURPOSE.
--
-- `magic_damage_pct` meant percent of incoming spell damage TAKEN: 100 = full damage, 70 = a 30% cut,
-- 0 = immunity. `protection_pct` is its mirror, so the conversion is `100 - magic_damage_pct`, and the
-- 0-means-immunity end becomes the 0-means-nothing end. The backfill and the user's retune are SEPARATE
-- STATEMENTS at the server agent's request, because a bare 50 in a file reads like a mis-inversion:
--
--   magic_protection    magic_damage_pct 70   ->  backfill 100 - 70 = 30   ->  retuned to 50
--   every other row     magic_damage_pct 100  ->  100 - 100 = 0, the default, so NO ROW IS WRITTEN
--
-- 50 is the user's own number and is a REAL change, not a transcription: 70-taken was a 30% cut and this
-- is genuinely half. Absolute Magic Protection becomes a `protection_pct` of 100 when 4.50 item 3 is
-- authored - NOT here, and 100 is reachable only by a row that authors it outright, never by stacking
-- (section 2).
--
-- ARROW PROTECTION IS SEEDED AT 50 ON `arrow`, and it is a DECLARED FORWARD SLOT rather than a live
-- number: archery does not exist - no bow, no ammo, no ranged damage path anywhere in the server, exactly
-- as 0061 recorded when it declined to add an `arrow_damage_pct` column for the same reason. So nothing
-- can carry the `arrow` aspect yet and the row cannot be reached. The difference from 0061 is that the
-- shape now costs nothing to declare: it is one row in a sparse table rather than a column that would
-- LOOK wired and be silently dead, which is the bug 0018 pattern. It is a forward slot because it is
-- written down as one.
--
-- NOTE WHAT IS NOT SEEDED, because the user was explicit that Arrow Protection gives NO magic
-- protection: there is no `(arrow_protection, magic)` row, and under the sparse rule that absence IS
-- zero protection. It needed no statement, which is the sparse rule earning its place.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. SPEED BECOMES A FACTOR, AND THE CONVERSION IS NEITHER 1.5 NOR 0.5.
--
-- `speed_scale_pct` was an ACTION-TIME percentage - 150 meant "an action takes 150% as long". The new
-- column is a SPEED factor, so BOTH the units and the DIRECTION change, and an action-time percentage
-- inverts rather than rescales:
--
--   speed_modifier_factor = 100.0 / speed_scale_pct
--
--   chilled          150  ->  0.6667      +50% action time IS a 33.3% speed loss
--   every other row  100  ->  1.0
--
-- 150 -> 1.5 would have turned a slow into a haste-shaped number, and 150 -> 0.5 would have made it a
-- true half-speed. Neither is what the catalogue has been running. THE USER'S OWN EXAMPLE SENTENCE SAYS
-- "0.5 => 50% reduction", so if they intend chilled to be a true half-speed the seed is 0.5, not 0.6667 -
-- that is a real question and it has been RAISED rather than rounded into silently. This file takes the
-- faithful conversion, which is the only one that changes no live behaviour.
--
-- THE EXACT RECIPROCAL IS STORED, not the 3-decimal 0.667 the decision was quoted with. REAL carries it
-- for free and rounding would be a small silent buff (0.667 is very slightly faster than 2/3). The final
-- statement is written as `100.0 / 150.0` rather than as a decimal literal so the file SHOWS its own
-- conversion instead of asserting a number.
--
-- REAL IS A DEPARTURE from this schema's integer-percentage convention and it is the user's explicit
-- instruction ("a floating percentage"), recorded so it does not read as an accident. It also removes
-- the rounding an integer percentage forces on a value like 2/3.
--
-- `CHECK (> 0)` STRICTLY, and the reason is not symmetry with the damage factor: a factor of 0 is not
-- "stopped", it is an infinite action time and a division by zero one call later in status_gates.
-- IMMOBILITY IS `blocks_move` / `blocks_attack`, which already exist and are what Hold Person and
-- Paralyze (4.50 items 15-16) will use. The `> 1` direction is forward-proofed and unused today; Haste
-- (4.50 item 17) and Berserk (item 18) are what will reach for it.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. THE TWO RETIRED COLUMNS ARE NEUTRALIZED, NOT DROPPED, AND THE USUAL REASON GIVEN FOR THAT IS WRONG.
--
-- It has been said that SQLite would REFUSE to drop `magic_damage_pct` because 0061 gave it a CHECK.
-- MEASURED ON A COPY OF THE LIVE world.db RATHER THAN TAKEN ON REPORT: it does not refuse.
-- `ALTER TABLE status_effects DROP COLUMN magic_damage_pct` SUCCEEDS and `PRAGMA integrity_check`
-- returns ok, because 0061's constraint is a COLUMN-level one and SQLite removes it together with the
-- column definition it belongs to. DROP COLUMN refuses for a TABLE-level CHECK naming the column, or for
-- an INDEXED column - both verified, neither applicable here. The record is corrected so the next author
-- does not decline a safe drop for a reason that is not true.
--
-- THEY ARE STILL NOT DROPPED, for a better reason: DEPLOY SAFETY IN BOTH DIRECTIONS.
--
--   old binary + new database   reads `magic_damage_pct` and finds 100 = "takes 100% of the damage",
--                               its own no-op; reads `speed_scale_pct` and finds 100 = normal pace.
--                               Protections and slows do NOTHING. Visible, harmless, self-correcting.
--   new binary + old database   looks for the child table and the factor column, finds neither, and
--                               reads every default: no protection, normal speed. Also nothing.
--
-- BOTH ORDERINGS DEGRADE TO "THE STATUSES HAVE NO EFFECT", which is the property worth buying, and a
-- drop would have cost it: an old binary would have failed to read the column at all rather than reading
-- a safe value. THE EARLIER ORDERING HAZARD IS THEREFORE GONE - it existed only while the inverted value
-- kept the OLD column NAME, where a 0 would have meant "no protection" to the data and "total immunity"
-- to the code and every entity in the world would have become immune to magic. Nothing in this file
-- reuses a name at a new meaning, so nothing can be misread across the boundary.
--
-- THAT IS NOT A LICENCE TO SPLIT THE DEPLOY. Data and code must still land TOGETHER for the feature to
-- work at all; what changed is that a mistake is now boring instead of catastrophic. A reader replaying
-- migrations against an old binary should expect protections and the chill to do nothing until the
-- matching server build is deployed, and should not read that as a fault in this migration.
--
-- ONE THING A MISSING TABLE DOES DIFFERENTLY FROM A MISSING COLUMN, flagged for the server: the loader
-- tolerates an absent COLUMN (it selects * and tests presence), but selecting an absent TABLE is a hard
-- failure rather than an empty result. A build that reads `status_effect_damage_modifiers` needs to
-- survive a database older than 78 - a guard the column-based shape never needed.
--
-- BOTH RETIRED COLUMNS SHOULD EVENTUALLY BE DROPPED, in a dedicated later migration once no deployed
-- binary reads either name. Left here, `magic_damage_pct` sits one word away from the child table's
-- `damage_modifier_factor` while meaning the opposite DIRECTION, which is a genuine trap - so it is
-- named as retired and dead below, and a human browsing the table cannot mistake a stale value for a
-- live one.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. THE SHAPES THAT WERE AGREED AND THEN SUPERSEDED, so they are not re-proposed as improvements. All
-- four were settled decisions at the time and all four were overtaken within the hour:
--
--   `magic_protection_pct` / `arrow_protection_pct` AS COLUMNS on status_effects. Superseded by the
--   elemental requirement - two types is fine as columns, twelve is not. They must NOT also survive as
--   columns beside the table: two mechanisms for one concept is the trap this project has already hit
--   once on Blizzard's `line_width_tiles` versus `radius`.
--
--   A single `damage_modifier_factor` column. Superseded by "Physical only - add a separate column for
--   magic damage", which is itself now the type axis rather than a second column.
--
--   `physical_damage_modifier_factor` + `magic_damage_modifier_factor` as two columns. Superseded by the
--   elemental requirement one message later. They are `(type, factor)` rows here.
--
--   "An application carries a set of aspects" as the WHOLE model. Sharpened, not discarded: it still
--   carries a set, but an elemental PAIRING spawns a second pass rather than adding an aspect to one
--   (section 2).
--
-- WHAT THE CODE CAN ALREADY DISTINGUISH, checked because the user's "If it cannot, it should" turns on
-- it: PHYSICAL and MAGIC are already two separate paths that never meet before the damage amount is
-- decided. Physical runs through `mitigated_damage` at exactly three call sites (world_runtime.cpp:3658
-- player melee, :3721 creature strikes player, :3755 creature strikes creature); spell damage runs
-- through `outcome_kind::damage` (~:6866) and has NO `mitigated_damage` call at all, because worn defence
-- deliberately does not reduce spell damage. So that split is structural already. THE ELEMENTAL HALF IS
-- NOT: every spell's damage goes through one code path, so a fire spell and an ice spell are
-- indistinguishable there, and a `fire` row in this table is UNREACHABLE until an outcome can name its
-- own damage_type. That column is NOT added here - it is the server's finding and the PM's to route -
-- but it is recorded so nobody seeds elemental rows believing they will fire.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. SIX STATUS DESCRIPTIONS, WHICH THIS TABLE HAS NEVER HAD.
--
-- Every status carries a `.name` (0061, 0067, renamed by 0077) and NOT ONE carries a `.description`, so
-- the status tooltip has been rendering a name and a countdown over an empty body since it shipped. The
-- client resolves 'status_effect.<internal_name>.description' and draws NO fallback sentence when it is
-- missing - deliberately, so the gap stays visible - which is why this has been invisible rather than
-- broken. Six rows, one per status, keyed on the POST-0077 name (`chilled`, not `freeze`).
--
-- THE TOKENS ARE THE CONTRACT AND THEY ARE NOT ALL RESOLVABLE YET. An unlisted token renders VERBATIM,
-- braces included, by the client's own deliberate rule. Of the five tokens used below, exactly one
-- resolves today - `status_icon_bar::description_values` offers remaining / defense_bonus /
-- magic_damage_pct / stacks:
--
--   {defense_bonus}          RESOLVES TODAY - two rows are complete on arrival
--   {magic_protection_pct}   needs the client to read the child row for damage_type `magic`
--   {arrow_protection_pct}   needs the child row for damage_type `arrow`
--   {slow_pct}               needs round((1 - speed_modifier_factor) * 100) - a transform, not a column
--   {tick_interval}          needs default_tick_ms rendered as a duration - a transform, not a column
--
-- THE TWO PROTECTION TOKENS ARE NOW A LOOKUP, NOT A FIELD, and that is a real cost of the child table
-- worth stating: the client's status cache row carries flat numbers today, so reaching a protection
-- means shipping the modifier rows to the cache and selecting by damage_type. That is a server and
-- client change, not this file's, and it is why these two tokens are the ones that stay raw longest.
--
-- `{magic_damage_pct}` IS DELIBERATELY NOT USED even though it is the one protection token that WOULD
-- resolve today, and this is the most important line in this section. Section 7 neutralizes that column
-- to 100 on every row, so the existing token now renders a meaningless 100 everywhere - and in a
-- sentence about protection a resolved "100" reads as TOTAL IMMUNITY. A verbatim `{magic_protection_pct}`
-- is strictly safer than a number that is both wrong and confident. The client should DROP
-- `magic_damage_pct` from its value list rather than rename it.
--
-- The value of {slow_pct} also CHANGES READING even though the mechanic does not move: under
-- `speed_scale_pct` it was `col - 100` = 50 ("+50% action time"), and under the factor it is 33 ("33%
-- slower"). Both describe the same 150% action time. 33 is the correct one to show, because a SPEED
-- reduction is exactly what the rename to `chilled` exists to communicate.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. WHAT DOES NOT MOVE. No existing row's behaviour changes on application: the magic mitigation
-- arithmetic is identical (the old code multiplied taken/100, and taken IS 100 - protection), and the
-- speed conversion is the exact reciprocal of what was running. No spell, no outcome, no id, no `spells`
-- column, no `spell_outcomes` column. No release bump - the user is holding all bumps until the spell
-- catalogue is complete - so the header quotes `sql_release` 0.1.1-alpha as it stands.
--
-- NOT RE-RUNNABLE, and unlike 0076 and 0077 that is unavoidable rather than a choice: a migration that
-- CREATEs a table and ADDs a column cannot converge from an arbitrary state, and SQLite has no
-- `ADD COLUMN IF NOT EXISTS`. This is 0058's and 0061's accepted position - the runner applies each
-- migration exactly once and checksums it. The SEEDS below are still written as upserts and as
-- unconditional updates keyed on `internal_name`, so the DATA converges even though the DDL cannot, and
-- the file states its intended end state rather than only computing it.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE CHILD TABLE. Sections 1-4. Sparse: a row exists only where it differs from the defaults, and an
-- absent row means "protection 0, factor 1.0" - the loader must read those two the same way.

CREATE TABLE status_effect_damage_modifiers (
	status_effect_id       INTEGER NOT NULL
		REFERENCES status_effects(id) ON DELETE CASCADE,
	damage_type            INTEGER NOT NULL          -- hb::shared::game::damage_type, section 3. An
		CHECK (damage_type > 0),                     -- ASPECT the damage carries, not a category it
		                                             -- belongs to: a row applies whenever the incoming
		                                             -- application carries this aspect. 0 is `none` and
		                                             -- is never a row. NO upper bound, deliberately - a
		                                             -- ceiling would make every new element a REBUILD.
	-- INCOMING. A percentage, and genuinely bounded at 100 - hence an upper CHECK where this schema
	-- normally takes only a lower one. 0 = full damage (the default), 100 = total immunity. Several
	-- matching rows compose by multiplied remainders, so 100 is reachable only by authoring it.
	protection_pct         INTEGER NOT NULL DEFAULT 0
		CHECK (protection_pct BETWEEN 0 AND 100),
	-- OUTGOING. A factor. 1.0 = normal (the default), above harder, below weaker, 0 deals nothing - which
	-- is why this takes `>= 0` where the speed factor takes `> 0`.
	damage_modifier_factor REAL NOT NULL DEFAULT 1.0
		CHECK (damage_modifier_factor >= 0),
	PRIMARY KEY (status_effect_id, damage_type)
);

-- ---------------------------------------------------------------------------------------------------
-- 2. THE INVERSION, BACKFILLED FROM THE LIVE VALUES. Section 5. `100 - magic_damage_pct` onto damage_type
-- 2 (`magic`), and only where the old column was not already its own no-op - a row at 100-taken inverts
-- to 0-protection, which is the default, and the sparse rule says do not write it. On the live catalogue
-- this produces exactly one row: magic_protection, 70 taken -> 30 protected.

INSERT INTO status_effect_damage_modifiers
	(status_effect_id, damage_type, protection_pct, damage_modifier_factor)
SELECT id, 2, 100 - magic_damage_pct, 1.0
FROM status_effects
WHERE magic_damage_pct <> 100
ON CONFLICT(status_effect_id, damage_type) DO UPDATE SET
	protection_pct = excluded.protection_pct;

-- 3. THE USER'S RETUNE, as its own statement so the 50 cannot be misread as the inversion arithmetic
-- going wrong. 30 was the faithful conversion of the old 70; 50 is a deliberate change on top of it.
-- Keyed on internal_name rather than id, per 0076: ids have been auto-increment since 0060.

INSERT INTO status_effect_damage_modifiers
	(status_effect_id, damage_type, protection_pct, damage_modifier_factor)
SELECT id, 2, 50, 1.0
FROM status_effects
WHERE internal_name = 'magic_protection'
ON CONFLICT(status_effect_id, damage_type) DO UPDATE SET
	protection_pct = excluded.protection_pct;

-- 4. ARROW PROTECTION, on damage_type 12 (`arrow`). A DECLARED FORWARD SLOT: archery does not exist, so
-- nothing can carry the `arrow` aspect and this row cannot be reached yet. Section 5. There is
-- deliberately NO (arrow_protection, magic) row - the user was explicit that it gives no magic
-- protection, and under the sparse rule that absence already IS zero.

INSERT INTO status_effect_damage_modifiers
	(status_effect_id, damage_type, protection_pct, damage_modifier_factor)
SELECT id, 12, 50, 1.0
FROM status_effects
WHERE internal_name = 'arrow_protection'
ON CONFLICT(status_effect_id, damage_type) DO UPDATE SET
	protection_pct = excluded.protection_pct;

-- ---------------------------------------------------------------------------------------------------
-- 5. SPEED BECOMES A FACTOR. Section 6.

ALTER TABLE status_effects ADD COLUMN speed_modifier_factor REAL NOT NULL DEFAULT 1.0
	CHECK (speed_modifier_factor > 0);

-- Backfilled from the live values by the inversion, so a hand-tuned pace carries across rather than
-- being reset to the seed. The `> 0` guard covers a legacy 0 that the old column's own CHECK forbade.

UPDATE status_effects
SET speed_modifier_factor = 100.0 / speed_scale_pct
WHERE speed_scale_pct > 0;

-- The settled value, stated as its own conversion rather than as a decimal literal so the file shows its
-- arithmetic. 100/150 = 0.6667: +50% action time is a 33.3% speed loss.

UPDATE status_effects
SET speed_modifier_factor = 100.0 / 150.0
WHERE internal_name = 'chilled';

-- ---------------------------------------------------------------------------------------------------
-- 6. THE TWO RETIRED COLUMNS, NEUTRALIZED. Section 7. Each is set to its OWN meaning's no-op, so an old
-- binary reading either finds "no effect" rather than a stale number. RETIRED AND DEAD: nothing should
-- read `magic_damage_pct` or `speed_scale_pct` again, and a later migration should drop both once no
-- deployed binary names them. Ordered after the backfills above, which read them.

UPDATE status_effects SET magic_damage_pct = 100;
UPDATE status_effects SET speed_scale_pct = 100;

-- ---------------------------------------------------------------------------------------------------
-- 7. THE SIX DESCRIPTIONS. Section 9. Keyed on the POST-0077 internal names. Tokens the client cannot yet
-- resolve render verbatim with their braces, which is the client's deliberate rule and is flagged in
-- section 9 rather than worked around - a wrong number would be worse than a visible gap.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('status_effect.chilled.description', 'enUS',
	 'The cold has settled into the limbs. Every step and every blow comes {slow_pct}% slower until it lifts.',
	 strftime('%s', 'now') * 1000),

	('status_effect.defense_shield.description', 'enUS',
	 'Hardened air turns blows aside, lending {defense_bonus} defence for as long as it holds.',
	 strftime('%s', 'now') * 1000),

	('status_effect.greater_defense_shield.description', 'enUS',
	 'The deeper ward. It turns blows aside with {defense_bonus} defence for as long as it holds.',
	 strftime('%s', 'now') * 1000),

	('status_effect.magic_protection.description', 'enUS',
	 'A veil of resistance lies over the body, turning aside {magic_protection_pct}% of the harm hostile magic would do.',
	 strftime('%s', 'now') * 1000),

	('status_effect.arrow_protection.description', 'enUS',
	 'A ward against loosed arrows, turning aside {arrow_protection_pct}% of what one would do. No bow has been drawn in this world since it was written, and it was never any answer to magic.',
	 strftime('%s', 'now') * 1000),

	('status_effect.poison.description', 'enUS',
	 'Venom works through the body, biting again every {tick_interval}. It will bring a body to the edge and never quite finish the work.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
