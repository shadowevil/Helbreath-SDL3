-- release: 0.1.1-alpha
-- world.db schema v69: `spell_outcomes.emits_beats` stops being a boolean and becomes a THREE-VALUE
-- presentation mode, and every seeded outcome whose art depicts ONE effect is moved onto the new value.
--
-- WHY. User, 2026-09-06, on the twenty-two spells 0068 seeded an hour earlier: "They authored chill wind,
-- which is spawning a bunch of mini-chill winds instead of a single one."
--
-- THE CAUSE. Chill Wind is two outcomes, both `area_around_target` at radius 2 - a 5x5 - and 0068 gave both
-- emits_beats 1. The resolver emits one beat per tile, so 25 beats go on the wire and the client draws 25
-- gusts. The client's authored art for `chill_wind` is a `cloud_ice` impact with FOUR position offsets: one
-- gust is already four puffs of cloud. Twenty-five of them is a hundred puffs, which is exactly the "bunch
-- of mini-chill winds" the user is looking at.
--
-- WHY 0 COULD NOT FIX IT, and why the column had to grow. Chill Wind is AREA-ONLY: its 5x5 damage outcome
-- is the only thing it has, so emits_beats 0 draws NOTHING AT ALL. 0068 seeded the whole area-only family
-- at 1 for precisely that reason and said so - "DRAWS, necessarily: it is the only outcome, so 0 would give
-- the spell no visual whatsoever" - and flagged Tremor as the one row whose call could reasonably go the
-- other way. The column offered a choice between too many pictures and none, and the spell needed one.
--
--   emits_beats  0  draw nothing                    (the outcome still applies IN FULL)
--                1  one beat per tile of the footprint - a FIELD of impacts
--                2  exactly ONE beat, at the aim tile - a SINGLE effect
--
-- AGREED WITH THE SERVER AGENT (bc827cec) BEFORE THIS WAS WRITTEN, which is where the two halves meet. It
-- reads the column as an int with named constants (`spell_service.h`: beat_mode_none 0, beat_mode_per_tile
-- 1, beat_mode_single_at_aim 2), repairs an ABSENT column or an UNKNOWN value to mode 1 with a named boot
-- warning, and drops a mode-2 outcome's single beat above the footprint loop so it lands at the resolved
-- aim tile whether or not anything is standing on it. Mode 2 changes the PICTURE ONLY: every tile of the
-- footprint still gets its scheduled application, its caps, its chance roll and its occupancy graze,
-- exactly as mode 0 already promised.
--
-- ---------------------------------------------------------------------------------------------------
-- THE CONSTRAINT IS A FLOOR, NOT A LIST, AND THAT IS A DELIBERATE REVERSAL OF 0063.
--
-- SQLite cannot alter a CHECK in place, so `IN (0, 1)` could not simply be widened. 0063 chose that ceiling
-- over 0058's enum rule on one stated ground - that emits_beats was a BOOLEAN, and every boolean on these
-- two tables carries `IN (0, 1)`. That premise is what this migration falsifies. The column was never a
-- boolean; it was an enum with two members so far, and the first time a third was needed it cost a column
-- rewrite. 0058 predicted exactly this when it gave `pool` a floor instead of a ceiling: "a new value is a
-- real prospect and a ceiling turns each one into a table rebuild."
--
-- So the ceiling does not come back one value wider. `IN (0, 1, 2)` would pay the whole cost of this
-- rewrite and buy a constraint that demands the same rewrite again the day a fourth mode is wanted - and
-- one is easy to name: a mode that draws once at the CASTER rather than the aim, for an
-- `area_around_caster` nova. The column lands as `CHECK (emits_beats >= 0)`, which is the rule `pool`
-- already follows on this same table, and the rule `kind`, `target`, `behaviour`, `element` and
-- `scale_stat` follow even more loosely by carrying no CHECK at all. `category BETWEEN 0 AND 2` and
-- `circle BETWEEN 0 AND 9` keep their ceilings and should: those domains are genuinely closed. This one
-- has already proved it is not.
--
-- THE CONSEQUENCE IS STATED RATHER THAN LEFT TO BE DISCOVERED: the database will now accept a mode the
-- server has no case for. That is why the server agent was asked for, and confirmed, an explicit repair
-- path - an unknown value is taken as mode 1 and named in a per-outcome boot warning, the same shape the
-- absent column already had. The guard exists for a database that gets AHEAD of the code, which is the
-- direction a floor makes possible and a ceiling did not.
--
-- ---------------------------------------------------------------------------------------------------
-- HOW THE CONSTRAINT IS REPLACED, AND WHY THIS IS NOT A TABLE REBUILD.
--
-- The twelve-step rebuild (create a new table, copy, drop, rename, recreate the indexes) is the documented
-- way to change a constraint, and it is the wrong tool here. `spell_outcomes` is a 120-line definition
-- whose comments carry most of the reasoning behind the spell schema; restating it in a migration would
-- fork that prose into two places and guarantee they drift.
--
-- DROP COLUMN + ADD COLUMN does the same job and touches nothing else. SQLite edits the one column's span
-- out of the stored CREATE TABLE text and leaves every other column, both table-level CHECKs, the outgoing
-- foreign keys and `idx_spell_outcomes_set` byte-identical. MEASURED, not assumed: run against a copy of
-- the live world.db taken with its -wal sidecar, the sequence preserved all 56 rows, left the resulting
-- schema text identical apart from the one column, accepted a mode-2 insert and rejected a negative one.
-- `emits_beats` is already the LAST column, so it comes back in the same position and no read site sees a
-- column-order change. The test ran with the runner's `PRAGMA foreign_keys = ON` and its per-migration
-- transaction both in force, under SQLite 3.50.4 rather than the 3.53.2 the server vendors - stated
-- because it is a difference, though not a material one: DROP COLUMN arrived in 3.35 and the build defines
-- no SQLITE_OMIT_ALTERTABLE, so both are well past the only feature gate this file depends on.
--
-- THE PRICE, AND WHY IT IS PAID EXPLICITLY: dropping the column DISCARDS its values, and re-adding it puts
-- every row back at the DEFAULT of 1. So this file must restate every non-default row - including the five
-- that 0063 and 0068 already set to 0 - or it would silently un-fix Energy Bolt's splash and the four Type 3
-- splashes beside it. All five are restated below. The live database was read first to confirm the column
-- holds nothing but what those two migrations wrote (five 0s, fifty-one 1s, no hand-tuning), so restating
-- them asserts nothing over a live value.
--
-- BLIZZARD IS SAFE BY CONSTRUCTION AND IS NAMED IN NO STATEMENT IN THIS FILE. Its four outcomes are all at
-- emits_beats 1 in the live database, which is the default the re-added column carries, so they arrive back
-- at their tuned value without this migration mentioning them. Its other hand-tuning - mana_cost, radius 1,
-- line_length_tiles 13, area 1x1 - lives in other columns that a single-column drop and re-add never
-- touches. Blizzard's storm IS many impacts sweeping the ground, the user tuned it by eye and signed it
-- off, and nothing here moves it.
--
-- ---------------------------------------------------------------------------------------------------
-- THE RULE THE CATALOGUE WAS WALKED TO: WHAT THE ART DEPICTS, NOT WHAT THE OUTCOME'S SHAPE IS.
--
-- An outcome's footprint says how far the damage reaches. It does not say how many pictures the spell is.
-- The client's display catalog is the authority on the second question, and it was READ for this migration
-- rather than reasoned about - the current `data/spells.json` (66 entries) was extracted from
-- stage/client/data/effects.hba and every judgement below quotes it.
--
-- The decisive property is that MOST OF THIS ART ALREADY MULTIPLIES ITSELF. An entry carrying `count`,
-- `spread`, `position.count`, `position.offsets` or `position.along_path` paints a whole field from ONE
-- beat. Where that is true, one beat is the entire spell and every additional beat is a duplicate of it -
-- which is the Chill Wind fault in one sentence, and it is not unique to Chill Wind.
--
-- MODE 2 (a single effect; nothing else in the set draws) - EIGHT OUTCOMES, all ordinal 1:
--
--   chill_wind        `cloud_ice`, 4 position offsets           one gust of four puffs. THE REPORTED FAULT.
--   ice_strike        count 21, spread.radius 1.75              one burst of falling shards.
--   mass_chill_wind   `energy_ball_7`, 4 offsets + count 4      one larger gust.
--   mass_ice_strike   count 33, spread.radius 2.0               one larger burst of shards.
--   meteor_strike     ONE falling `meteor_strike` projectile,   one meteor, one impact. The clearest case
--                     then fire_aura_ring + fire_explosion      in the file after Chill Wind.
--   energy_strike     count 8, spread.radius 1.5                one arcane burst that scatters itself.
--   lightning_strike  count 6, spread.radius 1.5                one strike that forks itself six ways.
--   mass_magic_missile  display_id `mass_magic_volley`,         one volley of eight missiles. At radius 3
--                     count 8, spread.radius 2.5                its 49 tiles were 49 volleys = 392 missiles.
--
-- All eight are `area_around_target` on a GROUND-targeted spell, so the aim tile mode 2 draws at is always
-- well defined, and all eight are the only drawing outcome their spell has. This is the family 0068 seeded
-- at 1 "by necessity"; the necessity is what mode 2 removes.
--
-- MODE 0 (a SIBLING outcome already draws the same picture at the same place) - NINE OUTCOMES:
--
--   tremor ordinal 2         the 5x5 box, beside the ordinal 1 aimed hit that keeps mode 1. Tremor's art is
--                            `footprint_dry` with position.count 14 and scatter out to 11 - ONE beat already
--                            cracks the ground fourteen times across a wide radius. That is the quake, and
--                            the aimed outcome draws it. 0068 flagged this row for review; this is the
--                            review. Note the result is the user's "one quake" by a different route than
--                            mode 2: Tremor is entity-targeted, so its aimed outcome always has a target
--                            and always emits, and 2 here would only be collapsed onto the same tile by the
--                            resolver's per-tile de-duplication anyway. 0 states the intent without
--                            depending on that.
--   the four ICE riders      chill_wind / ice_strike / mass_chill_wind / mass_ice_strike ordinal 2, the
--                            apply_status freeze. THIS ROW IS NOT OPTIONAL. It covers the same 5x5 as the
--                            damage outcome, so moving only the damage row to mode 2 and leaving the rider
--                            at 1 would leave 25 beats on the wire and the reported fault entirely unfixed.
--                            0068 left these at the default "for consistency with Blizzard's rider", which
--                            was harmless only while the damage row beside them also drew every tile.
--   lightning_bolt 1 and 2   the corridor and the 5x5 box, beside the ordinal 3 aim-tile outcome that keeps
--                            mode 1. Its art is a single BEAM anchored caster-to-target plus one impact,
--                            with no count and no spread - so each beat draws a complete bolt from the
--                            caster to that tile, and roughly thirty tiles drew thirty bolts fanning out to
--                            every corner of the box. The beam's own geometry already spans the corridor.
--   bloody_shock_wave 1, 2   the same shape, and its art is more explicit still: `ripple_red` with
--                            position.along_path true, start_tiles 2.0, count 7, times an outer count of 4.
--                            ONE beat lays twenty-eight ripples ALONG the caster-to-target path. The art
--                            draws the corridor; the corridor outcome drawing it again thirty times over is
--                            the same duplication as Chill Wind's, at nearly thirty times the scale.
--
-- Both linear spells are GROUND-targeted and their surviving drawing row is `target_tile` at the aim, which
-- the resolver emits for whether or not the tile is occupied (world_runtime.cpp: the beat is built for every
-- in-bounds tile, with anchor id 0 when empty). So neither can end up drawing nothing.
--
-- MODE 1, UNCHANGED, and the reasons are as load-bearing as the changes:
--
--   blizzard, all four       the storm IS many impacts sweeping the ground. Tuned by eye and signed off.
--   the five existing 0s     energy_bolt / fire_ball / fire_strike / triple_energy_bolt / mass_fire_strike
--                            ordinal 2 stay at 0 (restated below, see THE PRICE above). Their ordinal 1
--                            aimed hit already draws one bolt or one fireball at the clicked tile, and
--                            three of those four entries spread themselves further in the art
--                            (fire_strike's 5-tile impact plus, triple_energy_bolt's and mass_fire_strike's
--                            3-tile facing spread). Moving them to 2 would add a SECOND beat at a tile the
--                            aimed outcome already draws.
--   every single-tile row    the two heals, the two stamina restores, magic_missile, lightning_arrow,
--                            lightning, mass_lightning_arrow, poison, mass_poison, cure, create_food, the
--                            four protections and cancellation's five strips. One tile, one beat, nothing
--                            to decide.
--
-- FLAGGED AS THE JUDGEMENT CALLS, because the user is looking at these in play and will say quickly:
-- TREMOR (0068 flagged it, and this file moves it - the outcome is one quake either way, but by 0 rather
-- than by 2), and the two LINEAR spells, whose corridors have never been reported as wrong and which this
-- file silences on the strength of their art alone. If the sweep is wanted back, lightning_bolt and
-- bloody_shock_wave ordinal 1 return to mode 1 in one UPDATE each.

-- ---------------------------------------------------------------------------------------------------
-- THE COLUMN. Dropped and re-added, which is what replaces the `IN (0, 1)` ceiling with a floor. Every row
-- returns at the DEFAULT of 1; the three statements below then restate every row that is not 1.

ALTER TABLE spell_outcomes DROP COLUMN emits_beats;

ALTER TABLE spell_outcomes ADD COLUMN emits_beats INTEGER NOT NULL DEFAULT 1
	CHECK (emits_beats >= 0);

-- ---------------------------------------------------------------------------------------------------
-- MODE 2 - ONE BEAT AT THE AIM TILE. The eight area-only outcomes whose art is a single effect. Keyed
-- through `spells.spell_name`, which is the one name a reader of this file already knows: outcome ids are
-- auto-increment since 0060 and set ids are internal plumbing, so neither says WHICH spell it means.

UPDATE spell_outcomes SET emits_beats = 2
WHERE (ordinal, set_id) IN (
	SELECT 1, outcome_set_id FROM spells WHERE spell_name IN (
		'chill_wind',
		'ice_strike',
		'mass_chill_wind',
		'mass_ice_strike',
		'meteor_strike',
		'energy_strike',
		'lightning_strike',
		'mass_magic_missile'));

-- ---------------------------------------------------------------------------------------------------
-- MODE 0 - DRAW NOTHING, because a sibling outcome draws the same picture at the same place. Ordinal 2 of
-- ten spells: the five splashes 0063 and 0068 already set to 0 and that the column rewrite above reset to
-- the default (restated, NOT re-decided), Tremor's box, and the four ice freeze riders.

UPDATE spell_outcomes SET emits_beats = 0
WHERE (ordinal, set_id) IN (
	SELECT 2, outcome_set_id FROM spells WHERE spell_name IN (
		-- restored: 0063's Energy Bolt splash and 0068's four Type 3 siblings
		'energy_bolt',
		'fire_ball',
		'fire_strike',
		'triple_energy_bolt',
		'mass_fire_strike',
		-- new: the box beside Tremor's aimed quake
		'tremor',
		-- new: the freeze riders, which cover the same 5x5 as the mode-2 damage outcome beside them
		'chill_wind',
		'ice_strike',
		'mass_chill_wind',
		'mass_ice_strike'));

-- The two linear spells lose BOTH their corridor (ordinal 1) and their box (ordinal 2); their ordinal 3
-- aim-tile outcome keeps mode 1 and is the one beat the whole spell now draws.

UPDATE spell_outcomes SET emits_beats = 0
WHERE ordinal IN (1, 2)
  AND set_id IN (
	SELECT outcome_set_id FROM spells WHERE spell_name IN (
		'lightning_bolt',
		'bloody_shock_wave'));
