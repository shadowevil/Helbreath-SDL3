-- release: 0.1.1-alpha
-- world.db schema v88: THE STATUSES THE RE-AUTHOR NEEDS. Third of four (0086 the INT ladder, 0087 the
-- bands, 0089 the prose). Four changes: every chill becomes 2 seconds, poison becomes a per-second
-- affliction with one shape and two strengths, BURN is created and hung on the two spells that apply it,
-- and ELECTROCUTED is deliberately NOT created - section 5 says why, because that is the decision most
-- likely to be read as an omission.
--
-- WHY. User, 2026-09-07 (relayed by the PM), giving the four statuses their definitions:
--
--     BURN          N damage per second for B seconds
--     POISON        N damage per second for B seconds
--     CHILLED       33.3% slowed for B seconds
--     ELECTROCUTED  reduces spell casting ability by N% for B seconds
--
-- ---------------------------------------------------------------------------------------------------
-- 1. HOW A PERIODIC STATUS ACTUALLY RESOLVES, BECAUSE IT CONSTRAINS EVERYTHING BELOW.
--
-- Read out of world_runtime.cpp before any number here was chosen, not assumed from the schema:
--
--   apply time   the applying outcome's magnitude is rolled like any other payload -
--                `roll(magnitude_min, magnitude_max) * (1 + MAG * scale_percent_per/100) + bonus` - and
--                the result is stored on the live status as a single number. The DURATION is not rolled
--                and not scaled; a status is a state, not a quantity of a state.
--   each tick    `m_roll.range(1, live.magnitude)`. THE FLOOR IS A HARDCODED 1.
--   the interval `spell_outcomes.tick_ms` when non-zero, else `status_effects.default_tick_ms`.
--
-- THE HARDCODED 1 IS THE CONSTRAINT. The user authored poison as "6-12 per second" and "8-18 per
-- second", and a per-tick MINIMUM is not authorable: the only number the data controls is the TOP of the
-- roll. So the tops are honoured exactly and the bottoms read 1 until the resolver gains a per-tick
-- minimum. That would be a one-field change on the server side (carry `magnitude_min` onto the live
-- status and roll between the two), and it is named in the report rather than assumed here, because the
-- column it would need does not exist and inventing it in a migration the server cannot read would be a
-- schema change nobody asked for.
--
-- WHAT IT COSTS, AS MEANS RATHER THAN AS BANDS. Poison at magnitude 12 rolls 1-12 a second, mean 6.5,
-- against the 9.0 the authored 6-12 would have meant; Mass Poison at 18 rolls 1-18, mean 9.5, against
-- 13.0. The RATIO between the two survives intact - 1.46 against the authored 1.44 - so the two spells
-- stand in the same relation to each other that the user drew, which is the half of "poison is poison"
-- that the data can keep.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE POISON UNIFICATION, WHICH IS A UNIFICATION OF SHAPE AND NOT OF NUMBER.
--
-- User: *"all poison is a bit different, I am not sure how to handle that. Poison is poison so the
-- damage should be relatively similar."*
--
-- The answer taken here: EVERY POISON HAS THE SAME SHAPE - one tick per second, eight seconds, floored
-- so its own ticks never kill - and the only thing a stronger poison changes is the top of the tick
-- roll. There is one `poison` status and there always was; what was different between the two spells was
-- never the venom, it was the number sitting on the outcome that applied it. So the shape moves onto the
-- STATUS (where a shape belongs) and the strength stays on the OUTCOME (where a per-spell number
-- belongs), which is the split 0067 already wrote into its own comment.
--
--   default_tick_ms   12000 -> 1000. "N per second" is the user's own wording and a twelve-second tick
--                     cannot express it. This is the change that makes poison feel like a poison rather
--                     than like a slow, forgettable drip: five ticks over a minute becomes eight over
--                     eight seconds.
--   duration          60000 -> 8000 on both. B is unstated for poison; 8 seconds is BURN's B, the only
--                     one the user gave, and matching it keeps one vocabulary for "an affliction that
--                     ticks" instead of two. TOTAL DAMAGE GOES UP EVEN THOUGH THE DURATION DROPS BY A
--                     FACTOR OF SEVEN: poison was ~40 over a minute and is now ~52 over eight seconds,
--                     Mass Poison was ~102 and is now ~76. Poison stops being something you walk off.
--   magnitude         12 and 18, the tops of the user's two bands (section 1).
--   scaling           MAG at 0.33333, matching every other payload in 0087. Poison does not scale today
--                     at all, which would have left it worthless at the MAG the spells around it are
--                     built for. THIS IS AN EXTENSION OF THE USER'S DECISION RATHER THAN A QUOTATION OF
--                     IT - they wrote poison's numbers in the same band column as everything else, and
--                     everything else scales - so it is flagged for the tweak pass. At MAG 200 the tops
--                     become 20 and 30, i.e. ~84 and ~124 over the eight seconds.
--
-- MASS POISON IS NOT MASS, AND THIS FILE DOES NOT FIX THAT. Its only outcome targets `target_entity`,
-- exactly like Poison's - one victim, no area. It is a straight upgrade rather than a spread. Reported
-- rather than corrected: the user's table does not mention its shape, and turning a single-target spell
-- into an area one is a design change, not a band tweak.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. EVERY CHILL BECOMES TWO SECONDS.
--
-- The user wrote "applies CHILLED 2s" against all five spells that carry it. Only Blizzard is already
-- 2000; the other four run 4000 to 10000. The status itself needs nothing - `speed_modifier_factor`
-- 0.6667 IS the user's 33.3% and 0077 already put it there - so this is five duration values and no
-- more. It also ends Mass Chill Wind's claim to hold the cold longer than any other art, which was true
-- when it was 10 seconds against Blizzard's 2 and is corrected in 0089.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. BURN, WHICH DID NOT EXIST AND IS APPLIED BY TWO SPELLS.
--
-- Status id 7. It is poison's shape with one deliberate difference:
--
--     BURN CAN KILL. `damage_floor_hp` 0, against poison's 1. Poison's floor is a 1999 rule about a
--     venom that brings a body to the edge; nothing in the user's definition of BURN says a fire stops
--     short, and a rider on Meteor Strike that politely refuses to finish anyone would be a strange
--     mercy. THIS MAKES BURN THE FIRST STATUS IN THE GAME WHOSE TICKS CAN KILL. The code path exists and
--     is written (world_runtime.cpp gathers due ticks outside the status walk precisely so that a killing
--     tick cannot invalidate the iterator) but it has never once run, because poison floors at 1 and
--     nothing else ticks. It is called out here so it is TESTED rather than discovered.
--
--   N is 10, i.e. a tick rolls 1-10 for a mean of 5.5 and about 44 over the eight seconds, 72 at MAG
--   200. THE USER GAVE B AND NOT N - "applies BURN 8s" is all their table says - so this number is
--   proposed, not quoted. It is anchored just under poison's 12 on the reading that a dedicated
--   affliction spell should out-poison a rider on a damage spell.
--
--   display_id is EMPTY, exactly like `chilled`. An aura sheet is a client deliverable and the client
--   has no burn entry; an empty id draws nothing, which is the safe miss. Filling it later is one UPDATE
--   and no schema change.
--
-- THE TWO RIDERS GO ON AT THE HIGHEST ORDINAL, which is load-bearing and not tidiness: damage resolves
-- first so a target the spell killed is never left as a burning corpse (0055's rule for the freeze, and
-- the resolver still skips a status on a corpse).
--
-- ---------------------------------------------------------------------------------------------------
-- 5. ELECTROCUTED IS RESERVED, NOT SEEDED, AND THAT IS THE DECISION HERE.
--
-- Nothing in the 34 spells that exist applies it. The user's table names it in the status glossary and
-- attaches it to no spell in the catalogue we have built. Seeding it anyway would put a row in the
-- status catalog that no outcome references and nothing can ever produce - the bug-0018 pattern, content
-- that is authored, shipped, unreachable, and indistinguishable from a fault the first time somebody
-- goes looking for it.
--
-- IT ALSO HAS NO COLUMN TO LIVE IN, WHICH IS THE STRONGER REASON. "Reduces spell casting ability by N%"
-- is not any gate `status_effects` carries: `blocks_cast` is a boolean (all or nothing), `speed_scale_pct`
-- and `speed_modifier_factor` are movement and attack pacing, and there is no cast-speed or cast-failure
-- percentage anywhere in the table. So the row could not be authored correctly even if a spell applied
-- it - it would be a name with no mechanism.
--
--     RESERVED: status_effects.id 8 is ELECTROCUTED. It needs a new column (a cast-ability percentage,
--     name to be agreed with the server agent, which owns the resolver that would read it) and at least
--     one spell that applies it. Both are prerequisites; neither is in this change set.
--
-- 6. RE-RUNNABLE. The UPDATEs set absolute values; the INSERTs carry explicit ids and ON CONFLICT
-- clauses, so a second application writes the same bytes rather than erroring or duplicating.

-- ---------------------------------------------------------------------------------------------------
-- 1. EVERY CHILL IS TWO SECONDS. Section 3. Keyed on the status id, so it reaches all five riders -
-- Blizzard (already 2000), Chill Wind (5000), Ice Strike (4000), Mass Chill Wind (10000), Mass Ice
-- Strike (7000) - without naming five spells that could grow a sixth tomorrow.

UPDATE spell_outcomes SET duration_ms = 2000
	WHERE kind = 6 AND status_effect_id = (SELECT id FROM status_effects WHERE internal_name = 'chilled');

-- ---------------------------------------------------------------------------------------------------
-- 2. POISON TICKS ONCE A SECOND. Section 2. The SHAPE lives on the status.

UPDATE status_effects SET default_tick_ms = 1000 WHERE internal_name = 'poison';

-- ...and the STRENGTH on the outcome that applies it. min = max, so the stored magnitude is the top of
-- the tick roll exactly rather than a roll inside a roll (section 1).

UPDATE spell_outcomes SET magnitude_min = 12, magnitude_max = 12, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333, duration_ms = 8000
	WHERE kind = 6 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'poison');

UPDATE spell_outcomes SET magnitude_min = 18, magnitude_max = 18, magnitude_bonus = 0,
	scale_stat = 5, scale_floor = 0, scale_percent_per = 0.33333, duration_ms = 8000
	WHERE kind = 6 AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_poison');

-- ---------------------------------------------------------------------------------------------------
-- 3. BURN. Section 4. Poison's shape, but its ticks are allowed to finish the job.

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            speed_scale_pct, damage_floor_hp,
                            defense_bonus, magic_damage_pct, display_id, speed_modifier_factor)
VALUES
	-- reapply_policy 2 (overwrite): a second meteor re-lights the fire rather than being refused by the
	-- first one's remainder. exclusive_group 0 - a body can be burning and chilled at once, and nothing
	-- in either definition says otherwise.
	(7, 'burn', 0, 0, 2, 1, 1000, 0, 0, 0, 0, 100, 0,  0, 100, '', 1.0)
ON CONFLICT(id) DO UPDATE SET
	internal_name = excluded.internal_name,
	positive = excluded.positive,
	exclusive_group = excluded.exclusive_group,
	reapply_policy = excluded.reapply_policy,
	max_stacks = excluded.max_stacks,
	default_tick_ms = excluded.default_tick_ms,
	blocks_move = excluded.blocks_move,
	blocks_attack = excluded.blocks_attack,
	blocks_cast = excluded.blocks_cast,
	blocks_pickup = excluded.blocks_pickup,
	speed_scale_pct = excluded.speed_scale_pct,
	damage_floor_hp = excluded.damage_floor_hp,
	defense_bonus = excluded.defense_bonus,
	magic_damage_pct = excluded.magic_damage_pct,
	display_id = excluded.display_id,
	speed_modifier_factor = excluded.speed_modifier_factor;

-- ---------------------------------------------------------------------------------------------------
-- 4. THE TWO SPELLS THAT APPLY IT. Section 4. Both land on `area_around_target` with radius 1, which is
-- the same square their own damage already covers, and both sit at the highest ordinal so the damage has
-- resolved first. `emits_beats` 0 - the fire the damage rows draw IS the picture; a status rider that
-- emitted its own beats would draw a second volley nobody authored (the four chill riders are 0 for the
-- same reason).
--
-- The ids are explicit rather than autoincremented so this file is re-runnable and so the rows can be
-- named in a report. 158 is the highest id in the table today.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id, emits_beats)
VALUES
	-- Mass Fire Strike: ordinals 1 (the aimed hit) and 2 (the three scattered strikes) are damage.
	(159, (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_fire_strike'),
	 3, 6, 3, 1, 100,  10, 10, 0,  5, 0, 0.33333,  8000, 0, 7, 0),
	-- Meteor Strike: ordinal 1 is its single damage row.
	(160, (SELECT outcome_set_id FROM spells WHERE spell_name = 'meteor_strike'),
	 2, 6, 3, 1, 100,  10, 10, 0,  5, 0, 0.33333,  8000, 0, 7, 0)
ON CONFLICT(id) DO UPDATE SET
	set_id = excluded.set_id,
	ordinal = excluded.ordinal,
	kind = excluded.kind,
	target = excluded.target,
	radius = excluded.radius,
	chance_pct = excluded.chance_pct,
	magnitude_min = excluded.magnitude_min,
	magnitude_max = excluded.magnitude_max,
	magnitude_bonus = excluded.magnitude_bonus,
	scale_stat = excluded.scale_stat,
	scale_floor = excluded.scale_floor,
	scale_percent_per = excluded.scale_percent_per,
	duration_ms = excluded.duration_ms,
	tick_ms = excluded.tick_ms,
	status_effect_id = excluded.status_effect_id,
	emits_beats = excluded.emits_beats;

-- ---------------------------------------------------------------------------------------------------
-- 5. BURN'S DISPLAY STRINGS. Server-authored content, so the unified localization table (0029), and
-- delivered by the content cache rather than resolved onto the wire. `{tick_interval}` is the token the
-- status bar already substitutes for poison.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('status_effect.burn.name', 'enUS', 'Burning', strftime('%s', 'now') * 1000),
	('status_effect.burn.description', 'enUS',
	 'Fire has taken hold and is still eating. It bites again every {tick_interval}, and unlike a venom it will not stop short of the end.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
