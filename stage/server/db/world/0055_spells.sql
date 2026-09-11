-- release: 0.1.0-alpha
-- world.db schema v55: the spell system's static content - what a spell costs to CAST, what HAPPENS
-- when it resolves, and the timed states an outcome leaves behind. Four tables, and exactly ONE spell
-- seeded: Blizzard (design/plans/spells.md sect. 4.30 - the whole first milestone is one spell, and no
-- development database of extra rows exists anywhere). The other 64 arrive only once the pipeline is
-- reviewed and tuned on this one.
--
-- The split that decides where every column lives (spells.md 4.5): `spells` carries what it takes to
-- CAST and how the cast sequences; `spell_outcomes` carries what happens. So there is deliberately NO
-- payload block and NO status-rider block on `spells` - a spell that damages twice with different
-- magnitudes and freezes what it touches is four outcome rows, not four column sets.
--
-- Follows the shape items (0023) / item_effects (0026) / npc_dialogue (0037) already established: a
-- catalog keyed by a stable integer, structure only, with every display string authored as a
-- `localization` row (0029) and delivered by the content cache - NEVER resolved server-side onto the
-- wire. Un-delivered strings show RAW on purpose (localization splits by ORIGIN).
--
-- The enum codes below are ASSIGNED HERE and mirrored by the server in src/shared/game/spell.h, the
-- single source of truth for both sides (the item.h precedent). They are stable and never renumbered.
-- Values are assigned as the spell that needs them is seeded rather than all at once, so this file
-- lists only what exists; a new resolver takes the next free number and needs no migration.
--
-- Deliberately NO upper-bound CHECK on the enum columns: SQLite cannot relax a CHECK without a table
-- rebuild, so an upper bound would make every new enum value a rebuild. Shape is checked here (foreign
-- keys, ranges, the lowercase-name rule); SEMANTICS are checked by the boot-time validator in the
-- service that loads these rows, which drops a bad row and logs it rather than resolving something
-- wrong (design/plans/spell_effects.md sect. 5, the three gates). `circle` and `category` are the two
-- exceptions - both are closed sets by design (ten book pages; support/offensive/defensive).

-- The status catalog: a TIMED state an outcome put on an entity. SHARED with items, not spell-scoped -
-- a freeze is a freeze whoever applied it (spells.md 4.12), which is why the reference column
-- everywhere is `status_effect_id` and never a bare `effect_id` ("effect" belongs to the VISUAL layer,
-- permanently). The gate columns are the design move: a row that only combines them is DATA, and only
-- a gate that is not yet a column is CODE. Positive or negative is a column here, not two vocabularies
-- - there are no `buffs` and `debuffs` tables (spells.md sect. 3).
CREATE TABLE status_effects (
	id              INTEGER PRIMARY KEY,          -- status_effect enum code; stable, never renumbered.
	                                              -- 0 is reserved for "none" and is never a row.
	internal_name   TEXT NOT NULL UNIQUE          -- localization 'status_effect.<internal_name>.name'
		CHECK (internal_name = lower(internal_name)),
	positive        INTEGER NOT NULL DEFAULT 0    -- 1 = a boon, 0 = an affliction (display + dispel rules)
		CHECK (positive IN (0, 1)),
	exclusive_group INTEGER NOT NULL DEFAULT 0,   -- two statuses sharing a non-zero group cannot coexist
	reapply_policy  INTEGER NOT NULL DEFAULT 0    -- 0 refuse (the 1999 default), 1 refresh, 2 overwrite, 3 stack
		CHECK (reapply_policy BETWEEN 0 AND 3),
	max_stacks      INTEGER NOT NULL DEFAULT 1
		CHECK (max_stacks >= 1),
	default_tick_ms INTEGER NOT NULL DEFAULT 0    -- 0 = not periodic
		CHECK (default_tick_ms >= 0),
	-- the GATES it imposes. A new status that only combines these needs no code.
	blocks_move     INTEGER NOT NULL DEFAULT 0 CHECK (blocks_move   IN (0, 1)),
	blocks_attack   INTEGER NOT NULL DEFAULT 0 CHECK (blocks_attack IN (0, 1)),
	blocks_cast     INTEGER NOT NULL DEFAULT 0 CHECK (blocks_cast   IN (0, 1)),
	blocks_pickup   INTEGER NOT NULL DEFAULT 0 CHECK (blocks_pickup IN (0, 1)),
	speed_scale_pct INTEGER NOT NULL DEFAULT 100  -- 150 = acts 50% slower
		CHECK (speed_scale_pct > 0),
	damage_floor_hp INTEGER NOT NULL DEFAULT 0    -- 1 = its own ticks never kill (poison's rule)
		CHECK (damage_floor_hp >= 0)
);

-- A named, ordered list of outcomes: the unit a spell points at. Named rather than anonymous so a set
-- can be shared and so it reads in a log without a join.
CREATE TABLE spell_outcome_sets (
	id            INTEGER PRIMARY KEY,
	internal_name TEXT NOT NULL UNIQUE
		CHECK (internal_name = lower(internal_name))
);

-- One spell: everything needed to decide whether a cast may happen, what it costs, and how it
-- sequences. Nothing about what it does to a target (that is spell_outcomes) and nothing about what it
-- looks like (that is the client's data/spells.json, reached through display_id).
CREATE TABLE spells (
	id                  INTEGER PRIMARY KEY,      -- the 1999 magic number: 91 is Blizzard forever.
	                                              -- STABLE - the wire and the client cache store it.
	spell_name          TEXT NOT NULL UNIQUE      -- localization 'spell.<spell_name>.name' / '.description'
		CHECK (spell_name = lower(spell_name)),   -- lowercase-only, matched with a BINARY compare, so a
		                                          -- capitalization drift is impossible to author rather
		                                          -- than tolerated at read time (spells.md 4.15, bug 0008)
	display_id          TEXT NOT NULL,            -- client display catalog (data/spells.json), which is
	                                              -- STRING-keyed. VISUAL ONLY - the server never
	                                              -- validates it; an unknown id is the client's problem.
	                                              -- Separate from spell_name because two spells may
	                                              -- share one authored look (spells.md 4.20).
	outcome_set_id      INTEGER REFERENCES spell_outcome_sets(id),  -- NULL = the cast does nothing yet

	-- WHAT IT IS. All four are enums of IMPLEMENTED BEHAVIOUR: a new value needs code on both sides.
	behaviour           INTEGER NOT NULL,         -- spell_behaviour - which resolver runs.
	                                              -- ASSIGNED: 0 unimplemented (seeded, refused at cast,
	                                              -- greyed in the book), 1 ice_linear.
	target_kind         INTEGER NOT NULL,         -- spell_target: 0 self, 1 entity, 2 ground, 3 direction.
	                                              -- Decides the cursor and what a click means.
	area_shape          INTEGER NOT NULL DEFAULT 0, -- spell_area: 0 point, 1 rect, 2 disc, 3 line,
	                                              -- 4 line_plus. The shape FAMILY; the geometry columns
	                                              -- below parameterize it.
	element             INTEGER NOT NULL DEFAULT 0, -- damage_element: 0 none, 1 earth, 2 air, 3 fire,
	                                              -- 4 water. The 1999 Attr column; also picks the
	                                              -- element colour in the book and on damage numbers.
	category            INTEGER NOT NULL DEFAULT 1 -- spell_category: 0 support, 1 offensive, 2 defensive.
		CHECK (category BETWEEN 0 AND 2),         -- NOT a boolean: a boolean collapses support and
		                                          -- defensive together, losing heal-versus-shield. The
		                                          -- no-magic-tile refusal is category == offensive.

	-- ACQUISITION. INT gates LEARNING, never casting (spells.md 4.6); learning is PERMANENT and
	-- castability is DERIVED as `learned AND characters.intelligence >= required_int`, never stored (4.17).
	required_int        INTEGER NOT NULL DEFAULT 0 CHECK (required_int   >= 0),
	required_level      INTEGER NOT NULL DEFAULT 0 CHECK (required_level >= 0),  -- 0 = no level gate
	mana_cost           INTEGER NOT NULL DEFAULT 0 CHECK (mana_cost      >= 0),
	circle              INTEGER NOT NULL DEFAULT 0 -- the book page it sits on, stored AS DISPLAYED so no
		CHECK (circle BETWEEN 0 AND 9),           -- read site does a plus-or-minus one (spells.md 4.19)
	learnable           INTEGER NOT NULL DEFAULT 1 CHECK (learnable IN (0, 1)),  -- may be acquired at all
	buyable             INTEGER NOT NULL DEFAULT 0 CHECK (buyable   IN (0, 1)),  -- may be BOUGHT for gold
	learn_cost          INTEGER NOT NULL DEFAULT 0 -- a plain price; the -1 "not for sale" sentinel is
		CHECK (learn_cost >= 0),                  -- replaced by buyable = 0 (spells.md 4.22)

	-- TIMING, in milliseconds. The SERVER states them; the client paces its animation to them and holds
	-- no default of its own.
	cast_ms             INTEGER NOT NULL DEFAULT 1280 CHECK (cast_ms     >= 0), -- wind-up; caster rooted
	cooldown_ms         INTEGER NOT NULL DEFAULT 0    CHECK (cooldown_ms >= 0),
	duration_ms         INTEGER NOT NULL DEFAULT 0    CHECK (duration_ms >= 0), -- how long a FIELD this
	                                              -- spell places persists. A status rider's duration is
	                                              -- on its outcome row, not here.

	-- GEOMETRY, in tiles.
	cast_range_tiles    INTEGER NOT NULL DEFAULT 0 CHECK (cast_range_tiles  >= 0), -- 0 = self only
	area_x_tiles        INTEGER NOT NULL DEFAULT 0 CHECK (area_x_tiles      >= 0), -- HALF-extent: 3 -> 7 wide
	area_y_tiles        INTEGER NOT NULL DEFAULT 0 CHECK (area_y_tiles      >= 0), -- HALF-extent: 3 -> 7 deep
	line_start_tiles    INTEGER NOT NULL DEFAULT 0 CHECK (line_start_tiles  >= 0), -- first step resolved
	line_length_tiles   INTEGER NOT NULL DEFAULT 0 CHECK (line_length_tiles >= 0), -- last step resolved
	line_width_tiles    INTEGER NOT NULL DEFAULT 0 CHECK (line_width_tiles  >= 0), -- half-width around each
	                                              -- step; with area_shape line_plus, 1 is the four-arm
	                                              -- plus the original walks.
	-- NOTE the division of labour, because both halves carry a 3: area_x/area_y here are what the CLIENT
	-- is given for its ground preview under the cursor. The RESOLVER reads spell_outcomes.radius. They
	-- agree today by authoring, and the outcome row is authoritative if they ever disagree.

	-- REPETITION (spells.md 4.3 / 4.4). Seeded so that tick_count 1 reproduces 1999 exactly, which
	-- resolved every damage spell in ONE instant and let the client animate a storm arriving.
	tick_count                   INTEGER NOT NULL DEFAULT 1 CHECK (tick_count       >= 1),
	tick_interval_ms             INTEGER NOT NULL DEFAULT 0 CHECK (tick_interval_ms >= 0),
	hits_per_tick                INTEGER NOT NULL DEFAULT 1 CHECK (hits_per_tick    >= 1),
	max_hits_per_target_per_tick INTEGER NOT NULL DEFAULT 0 CHECK (max_hits_per_target_per_tick >= 0), -- 0 = uncapped
	max_hits_per_target_total    INTEGER NOT NULL DEFAULT 0 CHECK (max_hits_per_target_total    >= 0), -- 0 = uncapped
	retarget_each_tick           INTEGER NOT NULL DEFAULT 1 -- 1 = resolve the target set FRESH at each
		CHECK (retarget_each_tick IN (0, 1)),               -- tick (walking out saves you); 0 = locked
	                                                        -- at cast. The default is re-check (4.4).

	-- PERMISSION. Routed through the same compute_relationship melee already uses; these columns sit on
	-- top of it rather than reproducing the 1999 per-magic-type civilian switch.
	can_target_self     INTEGER NOT NULL DEFAULT 0 CHECK (can_target_self     IN (0, 1)),
	can_target_friendly INTEGER NOT NULL DEFAULT 0 CHECK (can_target_friendly IN (0, 1)),
	can_target_enemy    INTEGER NOT NULL DEFAULT 1 CHECK (can_target_enemy    IN (0, 1)),
	requires_wand       INTEGER NOT NULL DEFAULT 1 CHECK (requires_wand       IN (0, 1)),

	-- "not learnable, but purchasable" is incoherent, so it is rejected at authoring time rather than
	-- left for a reviewer to notice (spells.md 4.22).
	CHECK (buyable = 0 OR learnable = 1)
);

-- One entry in an outcome set: what actually happens, to whom, for how much. Named, typed, nullable
-- columns rather than value1..valueN - the 1999 file gave m_sValue4 eight incompatible meanings and
-- nothing in the data said which applied. Typed references also mean SQLite itself rejects a dangling
-- item / status / creature at seed time (foreign keys are enforced on every connection).
CREATE TABLE spell_outcomes (
	id                INTEGER PRIMARY KEY,
	set_id            INTEGER NOT NULL REFERENCES spell_outcome_sets(id) ON DELETE CASCADE,
	ordinal           INTEGER NOT NULL            -- apply order, low to high. LOAD-BEARING: damage lands
		CHECK (ordinal >= 1),                     -- before a freeze, so a target killed by the line is
	                                              -- not left as a frozen corpse. Not unique - rows in one
	                                              -- roll_group deliberately share an ordinal.
	kind              INTEGER NOT NULL,           -- outcome_kind: 0 none, 1 damage, 2 heal,
	                                              -- 3 restore_pool, 4 drain_pool, 5 satiate_hunger
	                                              -- (ITEMS ONLY - no spell feeds you; the value is held
	                                              -- so the two vocabularies stay number-identical and a
	                                              -- later merge is a rename), 6 apply_status,
	                                              -- 7 remove_status, 8 create_item, 9 summon,
	                                              -- 10 teleport, 11 resurrect.
	target            INTEGER NOT NULL,           -- outcome_target: 0 caster, 1 target_entity,
	                                              -- 2 target_tile, 3 area_around_target,
	                                              -- 4 area_around_caster, 5 line_caster_to_target
	radius            INTEGER NOT NULL DEFAULT 0  -- tiles, for the two area targets; 0 = the single tile
		CHECK (radius >= 0),
	chance_pct        INTEGER NOT NULL DEFAULT 100 -- rolled PER TARGET, matching the original's per-target
		CHECK (chance_pct BETWEEN 0 AND 100),      -- resistance rolls inside every area loop
	roll_group        INTEGER NOT NULL DEFAULT 0  -- 0 = always applies; a non-zero group is one weighted
		CHECK (roll_group >= 0),                  -- pick-one resolved once (Meat or Bread)
	roll_weight       INTEGER NOT NULL DEFAULT 1
		CHECK (roll_weight >= 0),

	-- MAGNITUDE as a plain RANGE, never dice (spells.md 4.16). Dice notation encodes a DISTRIBUTION in
	-- the content, so an author picking 3d6 over 1d16+2 silently chooses a probability curve while
	-- appearing to choose a damage range. Data declares the range; CODE owns the curve. The 1999 triple
	-- converts as min = dice, max = dice * faces, and the bonus stays SEPARATE because scaling
	-- multiplies the roll and the bonus is a guaranteed floor it must not multiply.
	magnitude_min     INTEGER NOT NULL DEFAULT 0 CHECK (magnitude_min   >= 0),
	magnitude_max     INTEGER NOT NULL DEFAULT 0 CHECK (magnitude_max   >= 0),
	magnitude_bonus   INTEGER NOT NULL DEFAULT 0 CHECK (magnitude_bonus >= 0),

	-- SCALING of the roll by a caster stat. Seeded to reproduce the 1999 MAG / 3.3 percent exactly, so
	-- no 1999 constant is ever read at runtime (spells.md 4.7).
	scale_stat        INTEGER NOT NULL DEFAULT 0, -- stat_code: 0 none, 1 str, 2 vit, 3 dex, 4 int,
	                                              -- 5 mag, 6 spi, 7 agi. MAG is the potency stat; INT is
	                                              -- access and reliability, and must not be confused
	                                              -- for a damage stat (spells.md 4.6).
	scale_floor       INTEGER NOT NULL DEFAULT 0  -- points at or below this contribute nothing
		CHECK (scale_floor >= 0),
	scale_percent_per REAL NOT NULL DEFAULT 0.0   -- + this % of the ROLL per point above the floor
		CHECK (scale_percent_per >= 0.0),

	-- TIME. duration_ms is how long THIS entry's status lasts; tick_ms makes it periodic.
	duration_ms       INTEGER NOT NULL DEFAULT 0 CHECK (duration_ms >= 0),
	tick_ms           INTEGER NOT NULL DEFAULT 0 CHECK (tick_ms     >= 0),

	-- TYPED REFERENCES. Exactly one is non-null for the kinds that need one; the boot validator states
	-- which kind requires and which forbids each.
	item_id           INTEGER REFERENCES items(id),
	status_effect_id  INTEGER REFERENCES status_effects(id),
	creature_id       INTEGER REFERENCES creatures(id),
	quantity          INTEGER NOT NULL DEFAULT 1  -- create_item / summon count
		CHECK (quantity >= 1),

	-- 1999 granted experience for the AIMED roll only and never for splash. That is a property of the
	-- payload, so it rides the outcome rather than the spell.
	grants_experience INTEGER NOT NULL DEFAULT 0
		CHECK (grants_experience IN (0, 1)),

	-- Table-level, because each spans two columns: a range whose top is below its floor is a typo, and a
	-- periodic entry with no duration would tick for ever.
	CHECK (magnitude_max >= magnitude_min),
	CHECK (tick_ms = 0 OR duration_ms > 0)
);
CREATE INDEX idx_spell_outcomes_set ON spell_outcomes(set_id, ordinal);

-- ---------------------------------------------------------------------------------------------------
-- SEED: Blizzard, and nothing else.
--
-- Every number below traces to reference/original/Files/GameConfigs/Magic.cfg line 77:
--
--   magic = 91  Blizzard  26  0  20  170  3 3  5 1 20  7 8 16  2  0 0  195  43000  1  4
--   Num Name Type Delay Last ManaCost range23 effect456 effect789 effect101112 ReqInt Cost Category Attr
--
-- Three of those columns are deliberately NOT carried forward, each for a measured reason:
--
--   Last = 20  is DEAD DATA for this behaviour. m_dwLastTime is never read anywhere in the ICE_LINEAR
--              block (HGServer/Game.cpp:18099-18670); the freeze duration comes from Value10, which is
--              2. Carrying 20000 ms forward would invent a twenty-second freeze the original never had.
--   Delay = 0  is a post-cast special-ability lockout, non-zero only for Resurrection. Not a cooldown.
--   Type = 26  is the 1999 resolver id; ours is the `behaviour` enum, numbered independently.
--
-- And three values have NO 1999 analogue and are hand-assigned, flagged rather than smuggled in:
--   circle 8            - matches the spell book mockup; the full catalogue is banded by quantile later
--   cast_ms 1280        - there is no per-spell cast time in the 1999 data at all, only a fixed 16-frame
--                         animation and an anti-spam floor. 1280 is that animation, agreed as the default
--   cast_range_tiles 9  - the original bounded a cast only by what the client could click; unbounded is
--                         an exploit surface for a server that must validate. 9 matches the line length

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            speed_scale_pct, damage_floor_hp)
VALUES
	-- freeze. reapply_policy = refuse reproduces the original exactly: the ICE handler applies only
	-- `if (m_cMagicEffectStatus[ICE] == 0)`, i.e. a second freeze on an already-frozen target is dropped
	-- (Game.cpp:18118). speed_scale_pct 150 is the original's +50% action time - which it applied to
	-- NPCs ONLY, a player being merely tinted blue. Applying it to both is a DESIGNED value the original
	-- does not supply, and it is the one number here open to review.
	(1, 'freeze', 0, 0, 0, 1, 0, 0, 0, 0, 0, 150, 0);

INSERT INTO spell_outcome_sets (id, internal_name) VALUES (1, 'blizzard');

INSERT INTO spells (id, spell_name, display_id, outcome_set_id,
                    behaviour, target_kind, area_shape, element, category,
                    required_int, required_level, mana_cost, circle, learnable, buyable, learn_cost,
                    cast_ms, cooldown_ms, duration_ms,
                    cast_range_tiles, area_x_tiles, area_y_tiles,
                    line_start_tiles, line_length_tiles, line_width_tiles,
                    tick_count, tick_interval_ms, hits_per_tick,
                    max_hits_per_target_per_tick, max_hits_per_target_total, retarget_each_tick,
                    can_target_self, can_target_friendly, can_target_enemy, requires_wand)
VALUES
	(91, 'blizzard', 'blizzard', 1,
	 1, 2, 4, 4, 1,          -- ice_linear, aimed at GROUND, line_plus footprint, water, offensive
	 195, 0, 170, 8, 1, 1, 43000,
	 1280, 0, 0,             -- duration_ms 0: see the Last = 20 note above
	 9, 3, 3,                -- half-extents: the 3/3 in Magic.cfg is a 7x7 box, not a 3x3 one
	 2, 9, 1,                -- the walk is i = 2..9 (eight steps); width 1 is the four-arm plus
	 1, 0, 1,                -- ONE instant resolution - the 1999 behaviour, exactly
	 0, 0, 1,                -- uncapped: a target on the aim tile really is rolled three times in 1999
	 0, 0, 1, 1);

-- The four outcomes, in the order they apply. The ordinal is load-bearing: the corridor damage lands
-- BEFORE the freeze, so a target the line kills is not left as a frozen corpse.
INSERT INTO spell_outcomes (set_id, ordinal, kind, target, radius, magnitude_min, magnitude_max,
                            magnitude_bonus, scale_stat, scale_floor, scale_percent_per,
                            duration_ms, status_effect_id, grants_experience)
VALUES
	-- 1. the corridor. Magic.cfg's SPLASH triple 7 8 16 -> dice(7,8) is 7..56, +16 outside the roll.
	(1, 1, 1, 5, 0, 7, 56, 16, 5, 0, (1.0 / 3.3), 0, NULL, 0),
	-- 2. the freeze rider on everything the corridor struck. Value10 = 2 seconds; the ice resist roll
	--    that gates it is the resolver's, not a column.
	(1, 2, 6, 5, 0, 0,  0,  0, 0, 0, 0.0, 2000, 1, 0),
	-- 3. the 7x7 area around the aim tile, same splash roll (Value2 = Value3 = 3, half-extents).
	(1, 3, 1, 3, 3, 7, 56, 16, 5, 0, (1.0 / 3.3), 0, NULL, 0),
	-- 4. the aimed tile itself, on the PRIMARY triple 5 1 20 - five ONE-sided dice, i.e. a flat 25,
	--    split as a 5 that MAG scaling multiplies plus a guaranteed 20 that it does not. This is the
	--    roll that grants experience; splash never did.
	(1, 4, 1, 2, 0, 5,  5, 20, 5, 0, (1.0 / 3.3), 0, NULL, 1);

-- The spell's NAME and DESCRIPTION are SERVER-authored content, so they go in the unified localization
-- table under a new `spell` namespace, following item.<name>.<field> exactly (0029). The description
-- carries NAMED placeholders, never positional ones - a translator reordering the sentence must be able
-- to move each value independently. The client resolves them from its own cached spell row.
INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.blizzard.name', 'enUS', 'Blizzard', strftime('%s', 'now') * 1000),
	('spell.blizzard.description', 'enUS',
	 'Calls a corridor of ice from your position to the target, dealing {damage_min} to {damage_max} damage to everything in its path and chilling those it strikes for {status_duration}.',
	 strftime('%s', 'now') * 1000);
