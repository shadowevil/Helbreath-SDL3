-- release: 0.1.1-alpha
-- world.db schema v105: ELECTROCUTED - THE FIRST STATUS IN THE CATALOGUE THAT DOES NOTHING ON PURPOSE.
-- One status row, five `apply_status` riders on the five lightning spells, two localization rows. NO
-- ALTER of any kind: every column this file writes shipped in 0055, 0061, 0078, 0096, 0101, 0103 and
-- 0104, and not one existing row in `spells`, `spell_outcomes`, `status_effects`,
-- `status_effect_damage_modifiers` or `localization` is touched (section 7 proves it rather than
-- asserting it).
--
-- WHY. The user, 2026-09-08:
--
--   "We need to work on the static electricity for critical strikes... which also would be used for when
--    electrocuted. The electrocution should surround the player using the already built lightning
--    system."
--   "Visible to everyone - and all electric spells should apply it, at this time no effect just a status
--    application"
--
-- The look was specified a fortnight earlier, in design/plans/spells.md 4.47's table, and has been
-- waiting on a status to hang off: "static sparking around them, using the existing lightning system
-- scaled down to entity size and interacting with the entity". 4.47 also named the reason nothing had
-- arrived - "poisoned, burning and electrocuted each need a real applier spell before they can be seen
-- at all". This file is that applier, five times over. THE VISUAL ITSELF IS NOT HERE and cannot be:
-- 4.47 settled that an entity tint is a client record in `data/statuses.json` keyed by
-- `status_effects.internal_name`, with no column, no wire field and no server change (0065 had already
-- declined the tint column once). What this file owes the client is the KEY and a body to hang it on.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE NAME IS `electrocuted`, EXACTLY, AND THAT IS THE MOST LOAD-BEARING BYTE IN THE FILE.
--
-- src/client/asset_ids.h:292 already carries `electrocuted = 6` on the status icon sheet, and the
-- comment above it records the gap this file closes: the symbol is "deliberately absent from
-- status_icon_bar's binding table rather than bound to a guessed internal name ... `electrocuted`, which
-- has no world.db status_effects row at all". Both the icon binding and the 4.47 body treatment key on
-- this string, and the project has already paid for getting such a key wrong once - the same header
-- records it two members down: "data/statuses.json keyed the body treatment on `invisibility` and it was
-- inert". A mismatch here does not fail, warn, or log. It renders nothing, for ever.
--
-- The spelling is therefore taken from the client's own art rather than invented here. It is also the
-- spelling 4.47 and 4.53 both use in prose, so all three agree.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. IT IS SEEDED EMPTY, AND THE EMPTINESS IS THE CONTENT.
--
-- Every column below is at its neutral value. A reader coming to this row later will find no gate, no
-- factor, no tick and no modifier, and the honest reading of that is NOT "somebody left it unfinished":
--
--   blocks_move / blocks_attack / blocks_cast / blocks_pickup   0. It takes nothing away.
--   speed_modifier_factor                                       1.0. It is not a slow. `chilled` is.
--   default_tick_ms / the outcome's tick_ms                     0. It is not a damage-over-time.
--                                                               `poison` and `burn` are.
--   damage_floor_hp / defense_bonus                             0. It changes no number in combat.
--   cast_success_modifier_pct                                   0. It is not `confused`.
--   jumbles_chat / hides_from_enemies / inverts_movement /      0. It is none of 0101's or 0103's
--     disguises_factions                                        four client-side deceptions.
--   breaks_on_damage / breaks_on_cast / breaks_on_attack        0. Section 4 explains why the FIRST of
--                                                               those three is the one that matters.
--   exclusive_group                                             0. Section 5 explains why that is not
--                                                               merely "no group needed".
--   NO ROW IN `status_effect_damage_modifiers`                  no protection_pct, no
--                                                               damage_modifier_factor. It is not a ward
--                                                               and it is not `berserk`.
--
-- The user asked for exactly this - "at this time no effect just a status application" - and the word
-- to hold onto is "at this time". The columns are all there if a later decision gives electrocution a
-- bite; nothing about this row forecloses that. What it must not do in the meantime is acquire an effect
-- by accident, and a row whose every column is stated explicitly below (rather than defaulted silently)
-- is the cheapest guard against that.
--
-- 0103 SET THE PRECEDENT for a status whose whole job is on the client - `illusion` and
-- `illusion_movement` both "take NO action away from their carrier - every gate column and the speed
-- factor are the neutral value". Electrocuted goes one step further: those two at least flip a boolean
-- the client reads. This one flips nothing at all. It is a NAME AND A CLOCK, and the clock is what tells
-- every observer's renderer how long to spark.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. WHICH SPELLS: THE FIVE OF THE LIGHTNING FAMILY, AND NOT THE ELEVEN A PROXY RULE WOULD HAVE GIVEN.
--
-- This is the one decision in the file that is not mechanical, so it is recorded in full, including the
-- answer that was rejected.
--
-- "ALL ELECTRIC SPELLS" HAS NO EXACT ANSWER IN TODAY'S SCHEMA. `spells.element` holds one code from a
-- five-value set (0 none, 1 earth, 2 air, 3 fire, 4 water) and there is no finer classification anywhere
-- - not in our table and not in the original. `element = 2` (air) holds FOURTEEN spells; adding "carries
-- a damage outcome" removes the three that deal none (`resurrection` id 60, `illusion_movement` 62,
-- `mass_illusion_movement` 64) and leaves ELEVEN. That was the working rule this file started from and
-- it is a proxy, not a definition.
--
-- THE 1999 DATA OFFERS NOTHING FINER EITHER, checked rather than assumed.
-- reference/original/Files/GameConfigs/Magic.cfg carries an `Attr` column as its last field and it reads
-- 2 for all fourteen - #0 Magic-Missile and #82 Mass-Magic-Missile exactly as much as #43 Lightning and
-- #74 Lightning-Strike. The original drew no line between lightning and energy. So there is no column,
-- ours or theirs, that answers the user's question.
--
-- THE USER HAS SINCE DESIGNED THE ANSWER (spells.md 4.63, recorded 2026-09-08): a sub-element aspect
-- FOREST replacing the single code - `air -> electric`, `earth -> poison`, `fire -> burn`,
-- `water -> ice` - with the build scoped down to those four ("For now lets not over reach. Lets only
-- focus on the elements that do have status effects or are going to have status effects currently").
-- Under that forest, six of the eleven are NOT electric:
--
--   magic_missile        {magic, energy}   "A dart of raw force that leaps to a single foe."
--   energy_bolt          {magic, energy}   "a bolt of crackling energy"
--   triple_energy_bolt   {magic, energy}   "Three bolts leap together at one foe"
--   energy_strike        {magic, energy}   "Raw force erupts from the chosen ground."
--   mass_magic_missile   {magic, energy}   "A volley of darts falls across the chosen ground."
--   bloody_shock_wave    {magic, blood}    "A wave of ruin rolls out from you..."
--
-- Nothing about Magic Missile is weather, and their own descriptions - authored in 0086 and 0089, long
-- before any of this - say force, darts and ruin rather than lightning or storm. THE FIVE THAT REMAIN
-- all say it in their own text and are not in question:
--
--   circle 3   lightning_arrow        (set 17)   "A shaft of lightning flies straight to one foe"
--   circle 4   lightning              (set 18)   "Calls the storm down on a single foe"
--   circle 5   mass_lightning_arrow   (set 19)   "A quiver of lightning looses at one foe"
--   circle 5   lightning_bolt         (set 25)   "Earths a bolt of lightning on the chosen ground"
--   circle 7   lightning_strike       (set 22)   "The sky opens over the chosen ground"
--
-- WHY FIVE AND NOT ELEVEN, given that the eleven were what was asked for. Because migrations are
-- append-only. Seeding six riders that 4.63 is designed to remove would cost six permanent rows here
-- plus a permanent deletion migration later - two files and twelve row-events to arrive at the five this
-- file could seed directly. And the six are not a close call in either direction: the aspect design puts
-- them out, and their own prose already did. Seeding fewer rows is also the safer error: a missing spark
-- is a spell somebody adds later in one INSERT, where a wrong spark is a row that has already been
-- applied to a live database.
--
-- THE SELECTION IS BY NAME, NOT BY COLUMN, AND THAT IS THE HONEST WEAKNESS OF THIS FILE. There is no
-- `electric` aspect to key on yet - 4.63 is designed and unbuilt - so the five are named one by one
-- below and a reader cannot re-derive them from any query. When the aspect forest lands, the right
-- expression of this rule is "every spell carrying the `electric` aspect and a damage outcome", and the
-- migration that builds the forest should check these five against it. If it finds a sixth, the fix is
-- an INSERT; if it finds one of these five is not electric after all, the fix is the DELETE in section 8.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE RIDER SHAPE, AND THE THREE-HIT CAP IT HAD TO SURVIVE.
--
-- Each rider is an `apply_status` (kind 6) at ordinal 2, below its set's single damage outcome at
-- ordinal 1. That order is what `spell_outcomes.ordinal` exists for and its own comment states it:
-- "damage lands before a freeze, so a target killed by the line is not left as a frozen corpse". A body
-- that died to the bolt should not spend two seconds sparking.
--
-- THE FOOTPRINT RULE IS THE ONE EVERY EXISTING RIDER ALREADY FOLLOWS, read off the live rows rather than
-- invented: the rider covers the spell's ADVERTISED area (`spells.area_x_tiles`), not the damage
-- outcome's `radius`, and it does so with `strike_count` 1 and `scatter_radius` 0.
--
--   mass_fire_strike   area 1   damage radius 1, 3 strikes, scatter 1   rider radius 1   (outcome 159)
--   meteor_strike      area 1   damage radius 1                         rider radius 1   (outcome 160)
--   chill_wind         area 2   damage radius 2                         rider radius 2   (outcome 144)
--   ice_strike         area 2   damage radius 0, 21 strikes, scatter 2  rider radius 2   (outcome 146)
--   mass_ice_strike    area 2   damage radius 0, 33 strikes, scatter 2  rider radius 2   (outcome 150)
--   mass_chill_wind    area 2   damage radius 2                         rider radius 2   (outcome 148)
--
-- So a rider is ONE application over the whole advertised square, however many projectiles the damage
-- half spawns. All five spells here advertise `area_x_tiles` 1, so all five riders are identical:
-- `area_around_target` (target 3) at radius 1. There is no exception in this file to note.
--
-- THE THREE-HIT CAP DOES NOT CLIP ANY OF THIS, verified in the code rather than assumed, because a
-- multi-strike lightning spell is precisely the case that exposed the bug 0090 created. The cap is now
-- gated (src/server/world_runtime.cpp, spends_hit_budget):
--
--     const bool spends_hit_budget =
--         static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::damage;
--
-- and the comment above it names this exact failure - "Mass Ice Strike sorts its Chill rider last, the
-- damage strikes eat all three hits first, and the rider never fires". The gate still holds. So
-- `lightning_strike` (6 strikes) and `mass_lightning_arrow` (5, and its own cap raised to 5) spend their
-- whole budget on damage and the spark still lands.
--
-- `breaks_on_damage` 0 IS PART OF THE SAME PROBLEM AND IS THE SECOND HALF OF THE ANSWER. Set to 1, a
-- six-strike volley would apply the spark on the strike that lands it and strip it again on the next
-- strike to hit the same body, and the sparks would flicker or never appear. 0 is not a default here; it
-- is the value that makes a rider on a multi-strike spell mean anything.
--
-- `reapply_policy` 1 (refresh) FOR THE SAME REASON, and this is where electrocuted departs from
-- `chilled`. Chilled is 0 (refuse) because 1999's ICE handler applied only
-- `if (m_cMagicEffectStatus[ICE] == 0)` and we ported that. Electrocuted has no 1999 counterpart at all,
-- so nothing is being departed from: `refresh` extends the clock and never shortens it, so a staggered
-- volley - mass_lightning_arrow looses five strikes 130 ms apart, lightning_strike six 120 ms apart -
-- sparks until two seconds after the LAST arrival rather than two seconds after the first. `refuse`
-- would have ended the effect mid-volley on the two longest spells in the set. All five riders carry the
-- same 2000, so refresh's never-shorten rule is never even tested; it simply always extends.
--
-- `emits_beats` 0 ON EVERY RIDER, matching all six existing riders. The damage outcome already drew the
-- spell; a second beat would double the visual for no gain.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. TWO GATES THIS FILE DELIBERATELY DOES NOT OPEN.
--
-- `exclusive_group` 0 IS NOT DECORATION. The ward-refusal gate in world_runtime.cpp reads
--
--     if (status == nullptr || status->exclusive_group == 0) { continue; }
--
-- so a grouped status makes a cast REFUSABLE at the gate when the target already carries a rival. Giving
-- electrocuted a group would mean an already-sparking target could refuse the next Lightning Bolt
-- outright - a cosmetic status silently gating five damage spells, which is the worst outcome available
-- from this file. 0 keeps that gate out of the picture entirely, and it is checked in the code rather
-- than reasoned about.
--
-- `positive` 0, so it sorts as an affliction. That is right on appearance and it has exactly one
-- mechanical consequence, `outcome_harms_subject`: safe-attack mode counts an affliction rider as harm
-- and skips applying it to the caster themselves. All five spells are offensive and none can target
-- self, so the branch is unreachable today; it is set correctly anyway so it stays correct if one ever
-- can. The icon bar also uses it, placing the symbol on the affliction side of the row.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. WHAT THIS FILE DOES NOT DO, INCLUDING ONE OMISSION THAT LOOKS LIKE AN OVERSIGHT.
--
-- NO SPELL DESCRIPTION IS REWRITTEN, and every other rider in the catalogue is mentioned in its spell's
-- prose with a `{status_duration}` token - Blizzard "chilling those it strikes for {status_duration}",
-- Mass Fire Strike "What it touches goes on burning for {status_duration}", and four more. So the
-- omission is deliberate and here is the argument for it: every one of those riders CHANGES WHAT HAPPENS
-- TO THE PLAYER. A chill costs a third of your pace; a burn goes on eating. A description that omitted
-- them would be hiding a mechanic. This rider changes nothing at all, and 0089's rule - the reason the
-- descriptions are audited at all - is that prose must not promise what the data does not do. Adding
-- "and sparks crawl over them for two seconds" to five spells promises a mechanic to a player reading
-- the book, on a status whose own tooltip already says plainly that there is none. If the user wants the
-- flavour in the book it is one UPDATE per row and it should be written THEN, when there is something to
-- describe.
--
-- ONE DERIVED VALUE MOVES ON THE WIRE ANYWAY, and it is named here so it is not mistaken for a bug. The
-- spell cache projects `tooltip_status_ms` as "first `apply_status` outcome's duration_ms"
-- (shared/net/protocol.h:1332, filled in shared/net/cache_service.cpp), so these five spells go from 0
-- to 2000 in the client's cache. Nothing renders it: `{status_duration}` is bound only when a
-- description asks for it (in_game_screen.cpp:3913) and none of these five does. It is a u16 clamped at
-- 0xffff, so 2000 is in range with room to spare. No wire format, no packet size and no server code
-- changes; the value is derived from the rows below and nowhere else.
--
-- NO AURA. `display_id` is '' - the empty string, the same value nine of the seventeen existing statuses
-- carry. 4.53 requires every status to author a BODY VISUAL and offers two mechanisms, an aura
-- (`display_id`) or a tint (`data/statuses.json`); this status takes the tint, which is 4.47's own
-- specification for it and is client data by that decision. Borrowing an aura sheet as well would put a
-- ring at the feet of anyone who was just hit by Lightning, five times a fight.
--
-- NO NEW COLUMN, NO NEW SPELL, NO NEW OUTCOME SET. The catalogue was closed at 64 spells by 0103 and is
-- still exactly 64 after this file; `spell_outcome_sets` is still exactly 70.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. THE ACCEPTANCE TEST: 8 ROWS ADDED, 0 CHANGED, 0 REMOVED. 0104'S TEST, REUSED.
--
-- Applied to a snapshot of the live bin/server/data/world.db (user_version 104, taken WITH its -wal and
-- -shm sidecars and then checkpointed, so the snapshot is the live state and not the stale main file),
-- then diffed row by row and column by column against the same snapshot unmigrated. Five tables were
-- compared whole: `spells` (64 rows), `spell_outcomes` (111 rows), `status_effects` (17 rows),
-- `status_effect_damage_modifiers` (4 rows) and `localization` (446 rows).
--
--     RESULT: 0 rows changed, 8 added, 0 removed, across all five tables.
--
--       status_effects                    +1  id 18 `electrocuted`. Ids 1-17 byte-identical, every
--                                             column, including the two `chilled` columns a careless
--                                             rider seed could have disturbed.
--       spell_outcomes                    +5  ids 235-239. All 111 pre-existing rows byte-identical -
--                                             no ordinal renumbered, no radius moved, no `strike_count`
--                                             or `scatter_radius` touched on any damage row.
--       localization                      +2  `status_effect.electrocuted.name` and `.description`.
--                                             All 446 pre-existing rows byte-identical, `text` and
--                                             `date_updated` both.
--       spells                            0   64 rows in, 64 rows out, nothing changed. This file never
--                                             names the table except inside a SELECT.
--       status_effect_damage_modifiers    0   4 rows in, 4 rows out. Electrocuted adds none.
--
--     ASSERTED OVER EVERY ROW rather than eyeballed:
--       - the five target sets gained exactly one rider each, and the new ordinal in each set is
--         strictly greater than every ordinal already in it;
--       - every one of the five new rows has kind 6, status_effect_id 18, duration_ms 2000, tick_ms 0,
--         strike_count 1, scatter_radius 0, emits_beats 0, grants_experience 0 and all three magnitudes
--         at 0;
--       - every rider's radius equals its spell's `area_x_tiles`, which is the footprint rule of
--         section 4 checked against the data rather than trusted;
--       - the SIX element-2 damage spells section 3 excludes gained NOTHING, named one by one, and so
--         did the three element-2 spells that deal no damage (60, 62, 64);
--       - no set outside the five gained a row - checked by set id, not by count.
--
-- 8. RE-RUNNABLE, AND REVERSIBLE ONE SPELL AT A TIME. Every statement is an upsert keyed by its primary
-- key, so a second application writes the same bytes. To take a spell back out later, one statement per
-- spell, keyed by NAME so it says out loud which spell it means (0104's practice):
--
--     DELETE FROM spell_outcomes
--     WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_bolt')
--       AND status_effect_id = (SELECT id FROM status_effects WHERE internal_name = 'electrocuted');
--
-- To ADD one - which is the likelier direction, since section 3 seeded the smaller set on purpose - copy
-- any row below and change the spell name and the id. That removal or addition belongs in a NEW
-- migration, never in this one: migrations are append-only.
--
-- A NOTE ON 0104, WHICH IS NOT A CHANGE AND CANNOT BE ONE. The server agent reports (2026-09-08) that
-- 0104's header line "status_effects.breaks_on_cast - the status ends when its carrier spends a cast" is
-- now stale: the user moved the break from the cast SPEND to the WIND-UP, so the flag is read at the
-- foot of handle_spell_arm and an armed-then-cancelled cast breaks the status. 0104 is append-only and
-- stays exactly as written; the correction is recorded here because this is the next file a reader
-- looking at that column will reach.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE STATUS. Id 18; 17 (`illusion_movement`) is the highest in use. Sections 1, 2 and 5.
--
-- EVERY COLUMN IS STATED, including the ones whose default is already the value wanted, because "does
-- nothing" is this row's entire content and a defaulted column cannot be told apart from a forgotten
-- one. The only two omitted are `speed_scale_pct` and `magic_damage_pct`, the pair 0078 section 7
-- RETIRED and neutralized rather than dropped: they keep their DEFAULT 100, which is that section's
-- required neutral value, and writing to a retired column would be the mistake.

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            damage_floor_hp, defense_bonus, display_id, speed_modifier_factor,
                            breaks_on_damage, breaks_on_cast, breaks_on_attack,
                            cast_success_modifier_pct, jumbles_chat, hides_from_enemies,
                            inverts_movement, disguises_factions)
VALUES
	-- ELECTROCUTED. An affliction that afflicts nothing: charge still crawling over a body that was just
	-- struck. `reapply_policy` 1 (refresh) so a volley sparks until two seconds after its LAST strike;
	-- `exclusive_group` 0 so it can never gate a cast; `display_id` '' because the visual is the 4.47
	-- tint, which is client data. The internal_name is the key src/client/asset_ids.h:292 and
	-- data/statuses.json must match exactly - section 1.
	(18, 'electrocuted', 0, 0, 1, 1,
	 0, 0, 0, 0, 0,
	 0, 0, '', 1.0,
	 0, 0, 0,
	 0, 0, 0,
	 0, 0)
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
	damage_floor_hp = excluded.damage_floor_hp,
	defense_bonus = excluded.defense_bonus,
	display_id = excluded.display_id,
	speed_modifier_factor = excluded.speed_modifier_factor,
	breaks_on_damage = excluded.breaks_on_damage,
	breaks_on_cast = excluded.breaks_on_cast,
	breaks_on_attack = excluded.breaks_on_attack,
	cast_success_modifier_pct = excluded.cast_success_modifier_pct,
	jumbles_chat = excluded.jumbles_chat,
	hides_from_enemies = excluded.hides_from_enemies,
	inverts_movement = excluded.inverts_movement,
	disguises_factions = excluded.disguises_factions;

-- ---------------------------------------------------------------------------------------------------
-- 2. THE FIVE RIDERS. Ids 235-239; 234 is the highest in use. Sections 3 and 4.
--
-- `set_id` IS A SUBQUERY AND `status_effect_id` IS THE LITERAL 18, and the split is deliberate rather
-- than untidy: the sets are PRE-EXISTING ids this file did not author, and a literal that drifted would
-- attach a rider to the wrong spell in silence - the worst failure available here - so each one names
-- its spell out loud instead. The status id 18 is this file's own, seeded eight lines up, so writing it
-- plainly says which row it means with no lookup at all. The set id at authoring time is noted in each
-- comment for tracing.
--
-- EVERY ROW IS THE SAME ROW except for the set it joins: ordinal 2, kind 6, area_around_target (3) at
-- radius 1, chance 100, all three magnitudes 0, no scaling, duration 2000, tick 0, quantity 1, no
-- experience, `emits_beats` 0, one strike, no scatter, no stagger. Columns not listed take their
-- defaults, all of which are the neutral value: roll_group 0 and roll_weight 1 (never a weighted pick),
-- item_id / creature_id / field_outcome_set_id NULL, pool 0, field_shape / field_width / field_height /
-- field_group 0, required_skill_level 0.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id, quantity,
                            grants_experience, emits_beats, splash_damage_pct,
                            strike_count, scatter_radius, strike_step_ms)
VALUES
	-- LIGHTNING ARROW (circle 3, set 17). Damage outcome 128 is area_around_target radius 1; the rider
	-- matches the advertised 3x3. THE LOWEST-CIRCLE SPARK IN THE GAME - a level-8 mage's Lightning Arrow
	-- is the first time any player sees this status.
	(235, (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_arrow'),
	 2, 6, 3, 1, 100,   0, 0, 0,   0, 0, 0.0,   2000, 0, 18, 1,   0, 0, 50,   1, 0, 0),

	-- LIGHTNING (circle 4, set 18). Damage outcome 129, same shape.
	(236, (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning'),
	 2, 6, 3, 1, 100,   0, 0, 0,   0, 0, 0.0,   2000, 0, 18, 1,   0, 0, 50,   1, 0, 0),

	-- MASS LIGHTNING ARROW (circle 5, set 19). Damage outcome 130 looses FIVE strikes 130 ms apart and
	-- the spell raises its own hit cap to 5. The rider is still one application over the square - and
	-- this is one of the two spells `reapply_policy` refresh was chosen for: the spark ends 2 s after the
	-- last arrival rather than 2 s after the first.
	(237, (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_lightning_arrow'),
	 2, 6, 3, 1, 100,   0, 0, 0,   0, 0, 0.0,   2000, 0, 18, 1,   0, 0, 50,   1, 0, 0),

	-- LIGHTNING BOLT (circle 5, set 25). area_shape 4 (line_plus) but the rider covers the IMPACT only,
	-- never the channel: the description says "The channel it travels is light and nothing more; it harms
	-- nothing on the way", and a spark on a bystander the bolt merely passed over would contradict it in
	-- the one place the player can see.
	(238, (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_bolt'),
	 2, 6, 3, 1, 100,   0, 0, 0,   0, 0, 0.0,   2000, 0, 18, 1,   0, 0, 50,   1, 0, 0),

	-- LIGHTNING STRIKE (circle 7, set 22). Damage outcome 134 looses six strikes 120 ms apart, so this is
	-- the row that most needs both halves of section 4: the cap gate and breaks_on_damage 0.
	(239, (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_strike'),
	 2, 6, 3, 1, 100,   0, 0, 0,   0, 0, 0.0,   2000, 0, 18, 1,   0, 0, 50,   1, 0, 0)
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
	quantity = excluded.quantity,
	grants_experience = excluded.grants_experience,
	emits_beats = excluded.emits_beats,
	splash_damage_pct = excluded.splash_damage_pct,
	strike_count = excluded.strike_count,
	scatter_radius = excluded.scatter_radius,
	strike_step_ms = excluded.strike_step_ms;

-- ---------------------------------------------------------------------------------------------------
-- 3. THE LOCALIZATION. Two new rows and NOT ONE EXISTING ROW REWRITTEN. Section 6.
--
-- Namespace `status_effect` for the icon tooltip. No placeholder of any kind: `{status_duration}` is not
-- offered to a status tooltip at all (status_icon_bar.cpp:465 says so and why), so the two seconds are
-- written out, and they are the real authored number - the 2000 on all five rows above.
--
-- THE DESCRIPTION SAYS OUT LOUD THAT IT DOES NOTHING, which is unusual for a tooltip and is the point.
-- A player who sees a new icon appear and reads a description full of atmosphere will look for the
-- effect and conclude the game is broken when they cannot find it. Saying "it costs nothing" is the
-- honest tooltip for an honest no-op, and it is also the sentence that will need rewriting the day
-- electrocution is given a bite. It names LIGHTNING rather than an element, which is both what the five
-- appliers are and what stays true when 4.63 renames the classification underneath it.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('status_effect.electrocuted.name', 'enUS', 'Electrocuted', strftime('%s', 'now') * 1000),
	('status_effect.electrocuted.description', 'enUS',
	 'Charge is still crawling over the skin and the armour, and it will be for two seconds yet. It costs nothing at all - it slows no step, blocks no blow and eats no health - and it is the only mark in the book that is purely a mark: something to look at, and the proof that lightning has just been through this body. Every lightning spell leaves it, and everyone can see it, not only you.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
