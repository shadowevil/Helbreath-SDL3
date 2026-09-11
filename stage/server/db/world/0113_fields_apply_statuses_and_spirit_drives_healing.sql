-- release: 0.1.2-alpha
-- world.db schema v113: A FIELD IS THE APPLICATOR, AND SPIRIT DRIVES HEALING.
-- Three corrections the user made while testing live, 2026-09-10, and the four descriptions they make
-- false. No new mechanism: every row this file writes uses a kind, a target and a status the catalogue
-- already carries somewhere else.
--
--   "The poison cloud should not deal damage along side the status. The status is the damage. The
--    cloud is the applicator. If it has that wrong it is indeed wrong."
--   "The fire in the field should both deal damage and apply burn. To which it does not currently, it
--    only damages. So this spell becomes the applicator and the damager along side the status as the
--    damager."
--   "Spirit does not appear to affect Healing, when it should. Not sure of the ratio, but 200 spirit
--    should warrant ~200pt of healing per cast of great heal."
--
-- WHAT MOVES, AND NOTHING ELSE DOES. Two tables. No table, column or index is created, dropped or retyped,
-- and `status_effects` is not touched (section 5).
--
--   spell_outcomes   182, 187   DELETED     the two clouds' direct damage                    (section 1)
--                    183, 188   ordinal 2 -> 1, the two clouds' poison riders              (section 2)
--                    240, 241   INSERTED    burn riders on the two fire payloads            (section 3)
--                    102, 107   scale_percent_per 0.33333 -> 4.04545, Heal and Great Heal  (section 4)
--   localization     enUS descriptions of fire_wall, fire_field, poison_cloud, cloud_kill   (section 6)
--
-- Read from a checkpointed copy of the live database at schema 112 while this was written; every figure
-- below was re-derived from the migrated copy rather than restated.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. POISON CLOUD AND CLOUD KILL STOP STRIKING. THE VENOM IS THE WHOLE EFFECT.
--
--     set 43  poison_cloud_payload   was  o1 damage 1-6 (MAG 0.33333%/pt, experience)   o2 poison 12, 8 s
--     set 46  cloud_kill_payload     was  o1 damage 1-8 (MAG 0.33333%/pt, experience)   o2 poison 18, 8 s
--
-- Each loses its `damage` row. The rider is untouched - magnitude, scaling, duration and chance are what
-- 0094 seeded. Three consequences follow from the data:
--
--   A CLOUD NO LONGER KILLS. Poison keeps `damage_floor_hp` 1 (section 5), so the venom wears a body down to
--   one hit point and stops. The damage row was the only thing in either cloud that could finish anyone.
--   A CLOUD NO LONGER GRANTS EXPERIENCE. Both damage rows carried `grants_experience` 1; the riders carry 0,
--   and a status tick credits its source but grants nothing (world_runtime.cpp, both status sweeps). The
--   fire fields keep theirs: their damage rows stay.
--   A WARD STILL STOPS IT. The field tick's `apply_status` branch asks the victim's protection itself and
--   never depended on a damage row beside it - its own comment says a status-only field is authorable and
--   must be correct alone.
--
-- GUARDED, because the failure would be silent. A `place_field` row whose payload set has no surviving rows
-- is DROPPED at boot with a warning (spell_service.cpp, the field gate's second half), which disables the
-- field outright. The guard at the end of this file refuses to commit if either cloud payload is left
-- without its rider or still holds a damage row.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE RIDERS MOVE TO ORDINAL 1, BECAUSE A GAP WOULD BE THE ONLY ONE IN THE CATALOGUE.
--
-- Nothing REQUIRES it, and every reader was checked. spell_service loads a set in (ordinal, id) order and
-- the field tick walks it in that order; cache_service's tooltip scan sorts by ordinal and takes the first
-- row of each kind; the log prints `o<ordinal>`; and the column's only constraint is `ordinal >= 1` - not
-- uniqueness, not contiguity. A lone ordinal 2 would load, apply and project exactly as ordinal 1 does.
--
-- But MEASURED on the live table: every one of the 116 outcome rows sits in a set whose ordinals run
-- contiguously from 1. Left alone these two sets would be the only exceptions, and every field-tick log line
-- for a cloud would read `o2 status 6 applied` in a set with no o1. Poison and Mass Poison already carry
-- their venom at ordinal 1.
--
-- The rule the old order served - damage first, so a victim the tick just killed is not left as a poisoned
-- corpse - has nothing left to order once the rider is the only row.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. FIRE WALL AND FIRE FIELD APPLY BURN. THEIR DAMAGE STAYS.
--
--     set 41  fire_wall_payload    o1 damage 1-6 (outcome 180, kept)    o2 burn   NEW, outcome 240
--     set 42  fire_field_payload   o1 damage 1-6 (outcome 181, kept)    o2 burn   NEW, outcome 241
--
-- THE RIDER IS THE ONE MASS FIRE STRIKE (outcome 159) AND METEOR STRIKE (outcome 160) ALREADY CARRY, column
-- for column: `apply_status` of burn (7), magnitude 10-10 with no bonus, MAG-scaled at 0.33333%/pt from floor
-- 0, 8000 ms, no tick override (burn's own `default_tick_ms` 1000), chance 100, no roll group, weight 1,
-- quantity 1, no experience, pool 0, no beats, one strike, no scatter, no stagger, splash 50, every field
-- column empty, no skill level.
--
-- FIVE COLUMNS DIFFER, AND EACH ONE HAS TO:
--
--   id, set_id           the row's own identity and the payload set it joins.
--   ordinal 2            AFTER the damage, for the corpse rule: a victim the tick's damage just killed is
--                        skipped rather than left burning. Meteor Strike's rider is ordinal 2 for the same
--                        reason; Mass Fire Strike's is 3 only because that spell carries two damage rows.
--   target 2, radius 0   `target_tile`, the cell's own tile - exactly what the damage row above it uses, and
--                        what both clouds' poison riders use. The strikes' `area_around_target` at radius 1
--                        would make every cell of a field burn its eight neighbours as well, so a 3x3 Fire
--                        Field would set a 5x5 square alight. A field's footprint is its cells
--                        (`field_width` / `field_height`); among the payload rows 0094 seeded, only Ice
--                        Storm's carry a radius, and on purpose.
--
-- IDS 240 AND 241 are the next two free: the table's highest id is 239. Literal, for 0094's reason - a replay
-- and a live database hold the same row under the same key - and upserted on that key, so a second
-- application restates the row instead of failing.
--
-- WHAT IT CHANGES IN PLAY. Standing in either field now also means burning, and the burn runs for eight
-- seconds after the last tick that reached you - renewed every second you stay, since burn's
-- `reapply_policy` is 2, overwrite. BURN CAN KILL (0088 gave it `damage_floor_hp` 0), so a fire field can now
-- finish someone who has already stepped out of it, its own caster included. Section 6 states that cost.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. SPIRIT DRIVES HEALING: 0.33333%/pt -> 4.04545%/pt ON HEAL AND GREAT HEAL.
--
-- Spirit already scaled both heals, at the rate every scaled row in the catalogue was seeded with -
-- 0.33333%/pt, the 1999 MAG/3.3 - which is invisible in play: Great Heal averaged 36.67 at Spirit 200. The
-- user wants about 200 there.
--
-- THE ARITHMETIC, against the formula the server runs (world_runtime.cpp, roll_outcome_magnitude):
--
--     healed = lround(roll * (1 + max(0, spirit - scale_floor) * scale_percent_per / 100)) + magnitude_bonus
--
-- `roll` is uniform on [min, max] inclusive (shared/util/rng.h); `scale_floor` and `magnitude_bonus` are 0 on
-- both rows. Great Heal's mean roll is (12 + 32) / 2 = 22, so a mean of 200 at Spirit 200 needs
-- 1 + 200 * p / 100 = 200 / 22, i.e. p = (200 / 22 - 1) / 2 = 4.0454545..., authored to five places as
-- 0.33333 was. Over all twenty-one rolls, lround included, that rate gives a mean of exactly 200.00.
--
-- THE TABLE: min / mean / max over every roll, at the rate this file writes, with the rate it replaces in
-- brackets.
--
--     Spirit   Heal 4-12                              Great Heal 12-32
--       10      6 / 11.22 /  17   ( 4 /  8.00 / 12)    17 /  30.90 /  45   (12 / 22.81 / 33)
--       50     12 / 24.00 /  36   ( 5 /  9.33 / 14)    36 /  66.48 /  97   (14 / 25.57 / 37)
--      100     20 / 40.11 /  61   ( 5 / 10.67 / 16)    61 / 111.00 / 161   (16 / 29.33 / 43)
--      200     36 / 72.78 / 109   ( 7 / 13.33 / 20)   109 / 200.00 / 291   (20 / 36.67 / 53)
--
-- LINEAR FROM ZERO, and the table makes the choice visible: at Spirit 0 both heals are exactly their authored
-- band, and every point counts from the first - Spirit 10 already heals 40% above the band. A `scale_floor`
-- would hold low-Spirit heals at the band and steepen the slope above it; nobody asked for one, so none is
-- authored.
--
-- ONE RATE FOR BOTH, so Great Heal stays about 2.75 times Heal at every Spirit, as its band already made it.
--
-- NOT TOUCHED: the Spirit-scaled `restore_pool` rows (Stamina Recovery, Great Stamina Recovery) and the
-- `drain_pool` row (Stamina Drain). The user asked about health. The statement is keyed on `kind` 2 (heal)
-- inside the two heal sets, so it cannot reach either.
--
-- THE TOOLTIP UNDERSTATES THIS UNTIL THE STAT-SCALED TOOLTIP LANDS. `tooltip_damage_min/max` is still the
-- authored band, so Great Heal's book row says 12 to 32 while a Spirit-200 caster heals 109 to 291. At Spirit
-- 200 the mean heal was 1.67 times the band's mean, the understatement 0110 section 2 accepted; it is now
-- 9.09 times. The change that quotes the reader's own stats is in progress in server and client, and nothing
-- here depends on it.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. POISON KEEPS `damage_floor_hp` 1, AND `status_effects` IS NOT TOUCHED.
--
-- Section 1 raised the question directly: with the floor in place, neither cloud can kill. Asked, the user
-- answered: "Poison should not kill entities." So poison stays 0067's transcription of the 1999 rule, for
-- every source alike - Poison, Mass Poison and both clouds. A cloud wears a body down to one hit point and
-- leaves the finish to something else. Both status sweeps apply the floor, to players and creatures alike
-- (world_runtime.cpp).
--
-- The poison descriptions already say so and are left alone: `status_effect.poison` and `spell.poison`
-- ("never past it"), `spell.mass_poison` ("stops short of killing"), and `status_effect.burn`, whose
-- "Unlike a venom it will not stop short" stays true for the same reason.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. THE FOUR DESCRIPTIONS, AND WHAT THE PLACEHOLDERS CAN AND CANNOT REACH.
--
-- Under Phase 1 (design/plans/spells.md section 8) silence about a hidden effect is a bug, and a cost must be
-- stated. After sections 1 and 3 all four rows are wrong: the clouds promise per-second damage they no longer
-- deal, and the fire fields hide a burn that outlasts them and can kill.
--
-- THE CLOUDS LOSE {field_damage_min} AND {field_damage_max}, AND THEY HAVE TO. cache_service projects that pair
-- from the payload set's first row of a magnitude kind - `damage`, `heal`, `restore_pool` or `drain_pool` -
-- and `apply_status` is not one of them. With the damage rows gone both project 0. The client binds each
-- token only when its value is above 0 (in_game_screen.cpp), so the braces would print. {field_duration}
-- still binds: it is the placing row's own `duration_ms`, which this file does not touch.
--
-- WHAT NO TOKEN REACHES, REPORTED RATHER THAN INVENTED. The spell book binds six names - {damage_min},
-- {damage_max}, {status_duration}, {field_duration}, {field_damage_min}, {field_damage_max} - and none of
-- them carries a rider on a field:
--
--   {status_duration} reads the SPELL's own set, and on all four spells that set holds only the
--   `place_field` row, so it binds nothing here. The projection's second pass copies a payload's magnitude,
--   never its `duration_ms`.
--   No token anywhere carries a status's MAGNITUDE - not the poison riders' 12 and 18, not burn's 10.
--
-- So the texts state that the rider happens, never how hard or for how long. Closing either gap is server
-- and client work: a field-rider projection in cache_service, and a token name the client binds.
--
-- ONE COMPARATIVE IS PROSE: Cloud Kill's "fouler fog than Poison Cloud" is 18 against 12 on the two riders,
-- and it moves if those two magnitudes ever meet. The precedent is Mass Poison's "A fouler venom than the
-- lesser art brews".
--
-- CLOUD KILL'S NAME NOW MISLEADS, which is the one case where Phase 1 spends words. A spell called Cloud Kill
-- that stops every victim at one hit point says so in its own description.
--
-- "A SECOND" IS STILL 0110's MEASURED LITERAL on the two fire rows. It was re-checked here against `tick_ms`
-- 1000 on both placing rows. The cloud rows no longer state a cadence.
--
-- WORDED FOR THE STAT-SCALED TOOLTIP now in progress. Nothing below calls a number a base, a floor or a
-- minimum, so each sentence reads true whether the pair it binds is the authored band or the reader's own.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. TEXT THIS FILE LEAVES STALE, SAID SO RATHER THAN FIXED.
--
-- 0094's seed comments and 0110's placeholder table describe both clouds as dealing 1-6 and 1-8; both files
-- are applied history, so they are not edited, and this header supersedes them. Two comments in
-- world_runtime.cpp are server-owned: the field tick's "a Poison Cloud's damage is ordinal 1 and its poison
-- ordinal 2", which is no longer true of the data (the rule that comment explains still holds for the fire
-- fields); and the status sweep's "Nothing seeded today is periodic ... unreachable until a poison ships",
-- which was already stale before this file.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. RE-RUNNABLE, ONE GUARD, AND NO INDEX.
--
-- The delete is keyed on (set, kind) and finds nothing the second time. The renumber and the rate are plain
-- assignments. The riders are upserts on their literal ids, and the descriptions are keyed on (key, locale).
-- A second application writes identical rows, and a fresh 0001..0113 replay converges on the live-migrated
-- database.
--
-- THE GUARD is 0112's device: a TEMP table whose CHECKs refuse a wrong outcome, created and dropped inside the
-- runner's transaction. If any of its six counts is wrong, the runner rolls the whole file back and refuses to
-- boot. That beats a cloud whose field was silently dropped, or a heal rate that landed on one row of two.
--
-- No index: the server loads `spell_outcomes` and `localization` whole at boot.
--
-- ===================================================================================================

-- ---------------------------------------------------------------------------------------------------
-- 1. THE CLOUDS STOP STRIKING. Header section 1. Keyed on the payload set and the damage kind, so it names the
-- two rows it means (182, 187) and cannot reach a rider.

DELETE FROM spell_outcomes
	WHERE set_id IN (43, 46)          -- poison_cloud_payload, cloud_kill_payload
	  AND kind = 1;                   -- damage

-- ---------------------------------------------------------------------------------------------------
-- 2. THE RIDERS TAKE ORDINAL 1. Header section 2. After the delete, which makes each rider its set's only row.

UPDATE spell_outcomes
	SET ordinal = 1
	WHERE set_id IN (43, 46)
	  AND kind = 6                    -- apply_status
	  AND status_effect_id = 6;       -- poison

-- ---------------------------------------------------------------------------------------------------
-- 3. THE FIRE FIELDS' BURN RIDERS. Header section 3. Every column is stated, so each row can be read whole
-- against Mass Fire Strike's outcome 159 without consulting a default.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct, roll_group, roll_weight,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, item_id, status_effect_id, creature_id, quantity,
                            grants_experience, pool, emits_beats, strike_count, scatter_radius, strike_step_ms,
                            splash_damage_pct,
                            field_shape, field_width, field_height, field_group, field_outcome_set_id,
                            required_skill_level)
VALUES
	-- FIRE WALL (set 41, fire_wall_payload), after damage outcome 180.
	(240, 41, 2, 6, 2, 0, 100, 0, 1,   10, 10, 0,   5, 0, 0.33333,   8000, 0, NULL, 7, NULL, 1,
	 0, 0, 0, 1, 0, 0,   50,   0, 0, 0, 0, NULL,   0),

	-- FIRE FIELD (set 42, fire_field_payload), after damage outcome 181.
	(241, 42, 2, 6, 2, 0, 100, 0, 1,   10, 10, 0,   5, 0, 0.33333,   8000, 0, NULL, 7, NULL, 1,
	 0, 0, 0, 1, 0, 0,   50,   0, 0, 0, 0, NULL,   0)
ON CONFLICT(id) DO UPDATE SET
	set_id = excluded.set_id,
	ordinal = excluded.ordinal,
	kind = excluded.kind,
	target = excluded.target,
	radius = excluded.radius,
	chance_pct = excluded.chance_pct,
	roll_group = excluded.roll_group,
	roll_weight = excluded.roll_weight,
	magnitude_min = excluded.magnitude_min,
	magnitude_max = excluded.magnitude_max,
	magnitude_bonus = excluded.magnitude_bonus,
	scale_stat = excluded.scale_stat,
	scale_floor = excluded.scale_floor,
	scale_percent_per = excluded.scale_percent_per,
	duration_ms = excluded.duration_ms,
	tick_ms = excluded.tick_ms,
	item_id = excluded.item_id,
	status_effect_id = excluded.status_effect_id,
	creature_id = excluded.creature_id,
	quantity = excluded.quantity,
	grants_experience = excluded.grants_experience,
	pool = excluded.pool,
	emits_beats = excluded.emits_beats,
	strike_count = excluded.strike_count,
	scatter_radius = excluded.scatter_radius,
	strike_step_ms = excluded.strike_step_ms,
	splash_damage_pct = excluded.splash_damage_pct,
	field_shape = excluded.field_shape,
	field_width = excluded.field_width,
	field_height = excluded.field_height,
	field_group = excluded.field_group,
	field_outcome_set_id = excluded.field_outcome_set_id,
	required_skill_level = excluded.required_skill_level;

-- ---------------------------------------------------------------------------------------------------
-- 4. SPIRIT DRIVES HEALING. Header section 4. The heal kind inside the two heal sets, and nothing else.

UPDATE spell_outcomes
	SET scale_percent_per = 4.04545
	WHERE set_id IN (SELECT outcome_set_id FROM spells WHERE spell_name IN ('heal', 'great_heal'))
	  AND kind = 2                    -- heal
	  AND scale_stat = 6;             -- spirit

-- ---------------------------------------------------------------------------------------------------
-- 5. THE FOUR DESCRIPTIONS. Header section 6. Scoped to enUS, the 0110 form.

UPDATE localization SET text = 'A wall of flame across the chosen ground, square to the way you cast it, for {field_duration}. Whatever stands in it takes {field_damage_min} to {field_damage_max} a second and catches fire - its own caster included - and safe attack mode forbids placing it.'
	WHERE key = 'spell.fire_wall.description' AND locale = 'enUS';

UPDATE localization SET text = 'Sets the chosen ground alight in every direction for {field_duration}. Whatever stands in it takes {field_damage_min} to {field_damage_max} a second and catches fire - its own caster included - and safe attack mode forbids placing it.'
	WHERE key = 'spell.fire_field.description' AND locale = 'enUS';

UPDATE localization SET text = 'A green fog over the chosen ground for {field_duration}, poisoning whatever stands in it - its own caster included. The venom brings a body to the edge and never past it, and safe attack mode forbids placing it.'
	WHERE key = 'spell.poison_cloud.description' AND locale = 'enUS';

UPDATE localization SET text = 'A fouler fog than Poison Cloud over the chosen ground for {field_duration}, poisoning whatever stands in it - its own caster included. For all its name it kills nothing: the venom brings a body to the edge and never past it, and safe attack mode forbids placing it.'
	WHERE key = 'spell.cloud_kill.description' AND locale = 'enUS';

-- ---------------------------------------------------------------------------------------------------
-- 6. THE GUARD. Header section 8. Six counts, each refused by name if it is wrong.

CREATE TEMP TABLE migration_0113_guard (
	cloud_payloads_without_their_rider INTEGER NOT NULL
		CONSTRAINT a_cloud_payload_must_keep_its_poison_rider CHECK (cloud_payloads_without_their_rider = 0),
	damage_rows_in_cloud_payloads INTEGER NOT NULL
		CONSTRAINT a_cloud_payload_must_not_strike CHECK (damage_rows_in_cloud_payloads = 0),
	fire_payloads_with_a_burn_rider INTEGER NOT NULL
		CONSTRAINT both_fire_payloads_must_carry_burn CHECK (fire_payloads_with_a_burn_rider = 2),
	heals_at_the_spirit_rate INTEGER NOT NULL
		CONSTRAINT both_heals_must_carry_the_spirit_rate CHECK (heals_at_the_spirit_rate = 2),
	descriptions_present INTEGER NOT NULL
		CONSTRAINT all_four_descriptions_must_exist CHECK (descriptions_present = 4),
	cloud_descriptions_quoting_field_damage INTEGER NOT NULL
		CONSTRAINT no_cloud_may_quote_a_band_it_lost CHECK (cloud_descriptions_quoting_field_damage = 0)
);
INSERT INTO migration_0113_guard (cloud_payloads_without_their_rider, damage_rows_in_cloud_payloads,
                                  fire_payloads_with_a_burn_rider, heals_at_the_spirit_rate,
                                  descriptions_present, cloud_descriptions_quoting_field_damage)
SELECT
	2 - (SELECT count(DISTINCT set_id) FROM spell_outcomes
	     WHERE set_id IN (43, 46) AND kind = 6 AND status_effect_id = 6),
	(SELECT count(*) FROM spell_outcomes WHERE set_id IN (43, 46) AND kind = 1),
	(SELECT count(DISTINCT set_id) FROM spell_outcomes
	 WHERE set_id IN (41, 42) AND kind = 6 AND status_effect_id = 7),
	(SELECT count(*) FROM spell_outcomes
	 WHERE set_id IN (SELECT outcome_set_id FROM spells WHERE spell_name IN ('heal', 'great_heal'))
	   AND kind = 2 AND scale_stat = 6 AND scale_percent_per = 4.04545),
	(SELECT count(*) FROM localization
	 WHERE locale = 'enUS'
	   AND key IN ('spell.fire_wall.description', 'spell.fire_field.description',
	               'spell.poison_cloud.description', 'spell.cloud_kill.description')),
	(SELECT count(*) FROM localization
	 WHERE locale = 'enUS'
	   AND key IN ('spell.poison_cloud.description', 'spell.cloud_kill.description')
	   AND instr(text, '{field_damage') > 0);
DROP TABLE temp.migration_0113_guard;
