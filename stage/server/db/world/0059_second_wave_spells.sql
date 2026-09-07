-- release: 0.1.1-alpha
-- world.db schema v59: the SECOND WAVE of spells - Magic Missile, Energy Bolt, Create Food, Heal, Great
-- Heal, Stamina Recovery and Great Stamina Recovery. Blizzard (0055) was the whole first milestone and
-- for four migrations the only spell in the game; these seven are the first content added on top of a
-- pipeline that has been cast, resolved and reviewed end to end.
--
-- WHY THESE SEVEN AND NOT ANY OTHER SEVEN. The user, 2026-09-06: "all of these do not change a player's
-- state but change their stats such as HP, Stamina etc." They are chosen as the LOW-RISK SHAPES - no new
-- geometry, no status riders, no summon, no teleport, nothing that needs a resolver we have not already
-- proven on Blizzard. What they DO exercise is the part of the catalogue Blizzard could not: a plain
-- single-target hit, a paired weak/strong magnitude, a pool that is not HP, and an outcome that produces
-- an item instead of a number (design/plans/spells.md 4.38).
--
-- EVERY NUMBER BELOW TRACES TO reference/original/Files/GameConfigs/Magic.cfg, re-read and verified line
-- by line for this migration rather than copied from the plan's table:
--
--   magic = 0    Magic-Missile           1  0 0  8   1 1   1 8  0    0 0 0   18 100  1  2
--   magic = 1    Heal                    2  0 0  15  1 1   2 6  10   0 0 0   20 100  0  4
--   magic = 2    Create-Food             10 0 0  18  1 1   1 0  0    0 0 0   18 100  0  0
--   magic = 10   Energy-Bolt             3  0 0  15  2 2   2 4  1    2 4 1   24 200  1  2
--   magic = 21   Great-Heal              2  0 0  28  1 1   4 10 20   0 0 0   28 500  0  0
--   magic = 23   Staminar-Recovery       7  0 0  20  3 3   4 8  8    2 6 5   20 300  0  0
--   magic = 28   Great-Staminar-Recov.   7  0 0  45  3 3   4 16 16   2 12 10 30 800  0  0
--   Num Name Type Delay Last ManaCost range23 effect456 effect789 ... ReqInt Cost Category Attr
--
-- THE TRIPLES CONVERT PER 4.16: min = dice, max = dice x faces, and the bonus is held SEPARATE because
-- scale_percent_per multiplies the ROLL and the bonus is a guaranteed floor it must not multiply. The
-- resulting bands, which are the numbers a player will actually see:
--
--   Magic Missile           1 8  0   ->  1..8   damage
--   Energy Bolt             2 4  1   ->  2..8  +1  = 3..9   damage, twice (aimed, then splash)
--   Heal                    2 6  10  ->  2..12 +10 = 12..22 health
--   Great Heal              4 10 20  ->  4..40 +20 = 24..60 health
--   Stamina Recovery        4 8  8   ->  4..32 +8  = 12..40 stamina
--   Great Stamina Recovery  4 16 16  ->  4..64 +16 = 20..80 stamina
--
-- The two pairs are the point of the wave, in the user's words: they "give us the ability to make sure we
-- can set the healing capacity for two different spells", and the same for stamina. Both "great" versions
-- are clearly stronger at both ends of their band, which is the check that the conversion is right.
--
-- ---------------------------------------------------------------------------------------------------
-- WHAT THE SECOND TRIPLE IS, since three of these spells carry one and the answer was not obvious.
--
-- READ OUT OF THE 1999 SERVER, not guessed. The handlers are HGServer/Game.cpp:
--
--   Energy-Bolt is Type 3 = DEF_MAGICTYPE_DAMAGE_AREA (Game.cpp:17822). It calls Effect_Damage_Spot on
--   the AIMED tile with triple 456, then loops ix/iy over the box +/- Value2 / +/- Value3 around the aim
--   and calls Effect_Damage_Spot_DamageMove with triple 789.
--
--   Staminar-Recovery is Type 7 = DEF_MAGICTYPE_SPUP_AREA (Game.cpp:18739), built identically: triple
--   456 on the aimed tile, then the same box loop applying triple 789.
--
-- So the second triple is A SECOND OUTCOME OVER A DIFFERENT TARGET SET - the area splash - and it is NOT
-- a scaling band, not a second roll on the same target, and not a critical. That settles it for all
-- three spells that carry one.
--
-- ENERGY BOLT KEEPS ITS SPLASH, AT radius 1 RATHER THAN THE 1999 radius 2. The user, 2026-09-06: "Energy
-- Bolt is a single target attack with splash damage. via radius 1 (3x3)". Magic.cfg authored range23 as
-- 2 2, which is a 5x5 box; the tighter 3x3 is a DESIGNED value and is flagged here rather than smuggled
-- in, exactly as 0055 flagged its three hand-assigned columns.
--
-- BOTH STAMINA SPELLS DROP THEIR SPLASH ENTIRELY, and this is the one place these rows deliberately do
-- not reproduce 1999. The user grouped them with Heal and Great Heal - "give us the same ability but for
-- stamina" - and Heal is single-target, so the pair is seeded single-target to match. The consequence is
-- that triples 789 (2 6 5 for Stamina Recovery, 2 12 10 for Great Stamina Recovery) are NOT carried
-- forward, and neither is range23's 3 3. If the area version is ever wanted it is two more outcome rows
-- and no schema change, because the splash is already expressible - Blizzard proves it.
--
-- ---------------------------------------------------------------------------------------------------
-- MAGIC MISSILE'S ID IS 1000 AND NOT 0, WHICH BREAKS 0055's RULE ON PURPOSE.
--
-- 0055 states the id IS the 1999 magic number ("91 is Blizzard forever"). Magic-Missile is 1999 number 0
-- and 0 IS NOT AVAILABLE: the client reserves spell_id 0 to mean "no server spell behind this row - a
-- debug fixture or the dev Magic page" (client/spell_book_dialog.h:63) and drops BOTH outbound cast
-- messages on it without a word:
--
--   in_game_screen.cpp:3450  send_spell_arm      if (spell_id == 0 || !m_networked) return;
--   in_game_screen.cpp:3466  send_spell_release  if (spell_id == 0 || !m_networked) return;
--
-- A spell seeded at id 0 would appear in the book, be learnable, satisfy every server gate and then
-- silently send nothing - no error, no log, no cast. That is the worst failure shape available, so it is
-- avoided in the data rather than debugged later.
--
-- ids >= 1000 ARE THEREFORE THE RESERVED BLOCK for spells whose 1999 number cannot be used. The highest
-- number Magic.cfg authors is 96, so the block can never collide with a real one. Only Magic Missile
-- needs it today; the other six keep their 1999 numbers unchanged. The alternative fix - the client
-- moving its sentinel to 0xFFFF so id 0 becomes usable - is a client change and is not taken here.
--
-- ---------------------------------------------------------------------------------------------------
-- CREATE FOOD IS THE ODD ONE OUT, and it is worth saying so rather than letting a reader assume the wave
-- is homogeneous. Six of these seven move a number on a stat bar. This one produces an ITEM, so it is
-- the only member of the wave that touches inventory and the only one whose result outlives the cast.
-- The user grouped it with the others anyway, and the schema shape is genuinely as simple as theirs.
--
-- IT IS A WEIGHTED PICK, NOT TWO GRANTS. 1999 (Game.cpp:19282, DEF_MAGICTYPE_CREATE) switches on
-- m_sValue4 == 1 for "Food", then `if (iDice(1,2) == 1) "Meat" else "Baguette"` - one item, chosen
-- 50/50. That is precisely what roll_group / roll_weight were put on spell_outcomes for, so the two
-- create_item rows share roll_group 1 at equal weight and exactly one of them resolves.
--
-- NOTE THAT ITS TRIPLE IS NOT A MAGNITUDE. Magic.cfg gives Create-Food `1 0 0`, and that 1 is the branch
-- SELECTOR m_sValue4 tests, not a dice count - Value5 and Value6 are never read by this handler at all.
-- Seeding it as a 1..0 magnitude would have been a faithful-looking transcription of something that was
-- never a number. The magnitudes on both rows are 0.
--
-- THE TWO ITEMS EXIST AND ARE POINTED AT BY REAL IDS: meat = 13 and bread = 14, both seeded by 0035,
-- which introduced them as "the first FOOD items (Meat, Bread)". 1999's second branch is spelled
-- "Baguette"; our catalogue calls the same crusty loaf `bread`, so id 14 is that item under this
-- project's naming rather than an approximation of it. No `baguette` row exists and none is invented -
-- the foreign key on item_id would reject one anyway.
--
-- 1999 DROPPED THE FOOD ON THE GROUND at the aimed tile, having first refused any tile that is not
-- walkable. That is why the outcome target is target_tile and the spell's target_kind is ground: it is
-- not a grant into the bag, and a full bag therefore cannot block it.
--
-- ---------------------------------------------------------------------------------------------------
-- THREE MORE THINGS READ OUT OF THE ORIGINAL, EACH OF WHICH CHANGES A COLUMN:
--
--   NO MAG SCALING ON HEAL OR STAMINA. Effect_HpUp_Spot (Game.cpp:29584) and Effect_SpUp_Spot
--   (Game.cpp:29662) are both exactly `iDice(sV1, sV2) + sV3` and contain no MAG term anywhere, whereas
--   Effect_Damage_Spot (Game.cpp:28147) carries the MAG / 3.3 bonus that 0055 seeded onto Blizzard. So
--   scale_stat is `magic` on the two damage spells and `none` on the four restorative ones. This is the
--   1999 behaviour reproduced exactly, and per 4.7 it is a DEFAULT the server may later override - it is
--   flagged as the most likely value in this file to be revisited, because a heal that ignores the
--   caster's magic stat is a design choice the original made and we have not yet ratified.
--
--   GRANTS_EXPERIENCE FOLLOWS THE AIMED ROLL ONLY. The 1999 bExp argument is true on the aimed
--   Effect_Damage_Spot and false inside every area loop, which is the rule 0055 already records: splash
--   never paid. Energy Bolt's aimed outcome grants, its splash does not. The four restorative spells and
--   Create Food grant nothing - Effect_HpUp_Spot and Effect_SpUp_Spot have no bExp parameter at all.
--
--   HEAL IS AUTHORED AS WATER AND GREAT HEAL AS NONE. Magic.cfg's Attr column really does read 4 for
--   Heal and 0 for Great-Heal, so the pair disagrees about its own element. It is transcribed faithfully
--   rather than tidied, because inventing an element for Great Heal would be inventing content.
--
-- ---------------------------------------------------------------------------------------------------
-- COLUMNS WITH NO 1999 ANALOGUE, hand-assigned and listed so none of them is smuggled in:
--
--   circle             - BANDED BY QUANTILE over all 65 authored spells' ReqInt, per 4.19, not chosen to
--                        make a spell feel low. Ten equal-count groups put the boundaries at ReqInt
--                        0-20, 20-26, 26-30, 32-38, 42-48, 49-59, 59-85, 93-123, 130-160, 169-200, so:
--                        Magic Missile (18), Heal (20), Create Food (18) and Stamina Recovery (20) land
--                        on circle 0; Energy Bolt (24) on circle 1; Great Heal (28) and Great Stamina
--                        Recovery (30) on circle 2.
--   cast_ms 1280       - the 16-frame cast animation, the agreed default; there is no per-spell cast
--                        time in the 1999 data at all.
--   cast_range_tiles 13 - none of these seven is deliberately shorter than the player's view, so each is
--                        seeded at the shared spell_view_range_tiles floor rather than at a smaller
--                        number the floor would silently raise anyway.
--   requires_wand 1    - inherited from Blizzard's authoring, not from Magic.cfg, which has no such
--                        column. It means Create Food and the heals need a wand too, which is a design
--                        choice worth a review pass rather than a fact about the original.
--   behaviour 2        - `direct`: no bespoke geometry, the outcome set is applied at the aim point and
--                        each outcome row's own target + radius decides its tiles. See the note below.
--
-- BEHAVIOUR 2 REQUIRES A SERVER ENUM VALUE THAT MAY NOT EXIST YET. `behaviour` is not a resolver switch
-- today: it is read in exactly one place, as a boolean build-gate (world_runtime.cpp:4219, "if behaviour
-- == unimplemented -> cast_failed"), and all real dispatch happens on the outcome's KIND. So these seven
-- need any non-zero value; 0 would refuse them at the gate and 1 (ice_linear) would be a lie. 2 is
-- proposed to the server agent as `spell_behaviour::direct`. If it is numbered differently there, a
-- one-line follow-up migration corrects these rows.
--
-- TWO OUTCOME KINDS STILL HAVE NO RESOLVER (4.38, GAP 2): restore_pool and create_item both fall to the
-- default arm of the switch in resolve_spell_cast, which logs "skip kind ... has no resolver". Stamina
-- Recovery, Great Stamina Recovery and Create Food are therefore SEEDED AND CORRECT BUT INERT until the
-- server builds those two. Magic Missile, Energy Bolt, Heal and Great Heal use damage and heal, which
-- are built, and should work the day this lands.
--
-- WRITTEN AS UPSERTS, like 0056 and for its reason: the live dev world.db is hand-tuned during spell
-- review, so a migration that merely tolerated a re-run would let a hand-typed row disagree with this
-- file forever with nothing to notice it. These converge instead - after this runs, a fresh database and
-- the live one hold exactly the values authored here. Deliberately NOT seeded: the live hand-tuning of
-- Blizzard's mana, line length and area, which is a separate settled-values migration.

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Set 1 is Blizzard's (0055); these take 2 through 8.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(2, 'magic_missile'),
	(3, 'heal'),
	(4, 'create_food'),
	(5, 'energy_bolt'),
	(6, 'great_heal'),
	(7, 'stamina_recovery'),
	(8, 'great_stamina_recovery')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS.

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
	-- MAGIC MISSILE. The simplest spell in the catalogue and deliberately kept that way: one entity, one
	-- damage roll, no area of any kind. Air (Attr 2), offensive. Note id 1000, explained in the header.
	(1000, 'magic_missile', 'magic_missile', 2,
	 2, 1, 0, 2, 1,          -- direct, aimed at an ENTITY, point footprint, air, offensive
	 18, 0, 8, 0, 1, 1, 100,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,                -- one instant resolution, as every 1999 damage spell had
	 0, 0, 1,
	 0, 0, 1, 1),

	-- HEAL. Aimed at an entity like its 1999 HPUP_SPOT handler, which healed whoever stood on the target
	-- tile. can_target_enemy 0 is ours: 1999 would happily have let you heal an enemy, and refusing it is
	-- a design choice rather than a transcription. Water (Attr 4), support.
	(1, 'heal', 'heal', 3,
	 2, 1, 0, 4, 0,          -- direct, ENTITY, point, water, support
	 20, 0, 15, 0, 1, 1, 100,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 1, 0, 1),            -- self and friendly only

	-- CREATE FOOD. Aimed at GROUND, because 1999 dropped the item on a walkable tile rather than granting
	-- it. All three permission gates are open: the original checked only that the tile could be walked
	-- on and never asked who was standing there, so closing any of them would invent a refusal.
	(2, 'create_food', 'create_food', 4,
	 2, 2, 0, 0, 0,          -- direct, GROUND, point, no element, support
	 18, 0, 18, 0, 1, 1, 100,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 1, 1, 1),

	-- ENERGY BOLT. An aimed hit plus a 3x3 splash - rect footprint, half-extents 1/1 for the client's
	-- ground preview. Air (Attr 2), offensive.
	(10, 'energy_bolt', 'energy_bolt', 5,
	 2, 1, 1, 2, 1,          -- direct, ENTITY, RECT footprint, air, offensive
	 24, 0, 15, 1, 1, 1, 200,
	 1280, 0, 0,
	 13, 1, 1,               -- half-extents: 1/1 previews as the 3x3 the splash actually covers
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- GREAT HEAL. Heal's shape exactly, with the stronger band. Element none (Attr 0) - see the header;
	-- the 1999 pair genuinely disagrees about its own element and it is not tidied here.
	(21, 'great_heal', 'great_heal', 6,
	 2, 1, 0, 0, 0,
	 28, 0, 28, 2, 1, 1, 500,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 1, 0, 1),

	-- STAMINA RECOVERY. Single-target, matching Heal, with the 1999 area splash dropped (header).
	(23, 'stamina_recovery', 'stamina_recovery', 7,
	 2, 1, 0, 0, 0,
	 20, 0, 20, 0, 1, 1, 300,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 1, 0, 1),

	-- GREAT STAMINA RECOVERY. The strong half of the stamina pair.
	(28, 'great_stamina_recovery', 'great_stamina_recovery', 8,
	 2, 1, 0, 0, 0,
	 30, 0, 45, 2, 1, 1, 800,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 1, 0, 1)
ON CONFLICT(id) DO UPDATE SET
	spell_name = excluded.spell_name,
	display_id = excluded.display_id,
	outcome_set_id = excluded.outcome_set_id,
	behaviour = excluded.behaviour,
	target_kind = excluded.target_kind,
	area_shape = excluded.area_shape,
	element = excluded.element,
	category = excluded.category,
	required_int = excluded.required_int,
	required_level = excluded.required_level,
	mana_cost = excluded.mana_cost,
	circle = excluded.circle,
	learnable = excluded.learnable,
	buyable = excluded.buyable,
	learn_cost = excluded.learn_cost,
	cast_ms = excluded.cast_ms,
	cooldown_ms = excluded.cooldown_ms,
	duration_ms = excluded.duration_ms,
	cast_range_tiles = excluded.cast_range_tiles,
	area_x_tiles = excluded.area_x_tiles,
	area_y_tiles = excluded.area_y_tiles,
	line_start_tiles = excluded.line_start_tiles,
	line_length_tiles = excluded.line_length_tiles,
	line_width_tiles = excluded.line_width_tiles,
	tick_count = excluded.tick_count,
	tick_interval_ms = excluded.tick_interval_ms,
	hits_per_tick = excluded.hits_per_tick,
	max_hits_per_target_per_tick = excluded.max_hits_per_target_per_tick,
	max_hits_per_target_total = excluded.max_hits_per_target_total,
	retarget_each_tick = excluded.retarget_each_tick,
	can_target_self = excluded.can_target_self,
	can_target_friendly = excluded.can_target_friendly,
	can_target_enemy = excluded.can_target_enemy,
	requires_wand = excluded.requires_wand;

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOMES. Blizzard holds ids 1-4 (0055 let them autoincrement); these are numbered explicitly from
-- 101 so the upsert has a key to converge on and so the two blocks can never interleave.
--
-- `pool` is the column 0058 added: sp (3) on the two restore_pool rows, none (0) everywhere else. The two
-- heals do NOT set it - kind `heal` is HP-only by definition and never reads it.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            roll_group, roll_weight,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, item_id, status_effect_id, creature_id, quantity,
                            pool, grants_experience)
VALUES
	-- MAGIC MISSILE: one damage roll on the aimed entity. 1 8 0 -> 1..8, no bonus. MAG scales the roll at
	-- the 1999 rate, exactly as Blizzard does. The aimed roll grants experience.
	(101, 2, 1, 1, 1, 0, 100, 0, 1,   1,  8,  0,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 1),

	-- HEAL: 2 6 10 -> 2..12 with a guaranteed 10 on top, so 12..22. scale_stat none, because
	-- Effect_HpUp_Spot has no MAG term (header).
	(102, 3, 1, 2, 1, 0, 100, 0, 1,   2, 12, 10,  0, 0, 0.0,          0, 0, NULL, NULL, NULL, 1,  0, 0),

	-- CREATE FOOD: ONE item, chosen 50/50. Both rows share ordinal 1 and roll_group 1 at equal weight, so
	-- the group resolves once and only one of them fires - the schema's pick-one, which is exactly the
	-- original's iDice(1,2). Dropped on the aimed tile, not granted into the bag.
	(103, 4, 1, 8, 2, 0, 100, 1, 1,   0,  0,  0,  0, 0, 0.0,          0, 0,   13, NULL, NULL, 1,  0, 0),
	(104, 4, 1, 8, 2, 0, 100, 1, 1,   0,  0,  0,  0, 0, 0.0,          0, 0,   14, NULL, NULL, 1,  0, 0),

	-- ENERGY BOLT: the aimed hit, then the splash. Both roll 2 4 1 -> 2..8 +1; they are separate outcomes
	-- over separate target sets, which is what the two identical triples in Magic.cfg mean. Ordinal is
	-- load-bearing only in that the aimed roll is the one that pays experience.
	(105, 5, 1, 1, 1, 0, 100, 0, 1,   2,  8,  1,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 1),
	(106, 5, 2, 1, 3, 1, 100, 0, 1,   2,  8,  1,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 0),

	-- GREAT HEAL: 4 10 20 -> 4..40 +20 = 24..60. Comfortably above Heal's 12..22 at both ends.
	(107, 6, 1, 2, 1, 0, 100, 0, 1,   4, 40, 20,  0, 0, 0.0,          0, 0, NULL, NULL, NULL, 1,  0, 0),

	-- STAMINA RECOVERY: restore_pool with pool = sp. 4 8 8 -> 4..32 +8 = 12..40.
	(108, 7, 1, 3, 1, 0, 100, 0, 1,   4, 32,  8,  0, 0, 0.0,          0, 0, NULL, NULL, NULL, 1,  3, 0),

	-- GREAT STAMINA RECOVERY: 4 16 16 -> 4..64 +16 = 20..80, against the lesser spell's 12..40.
	(109, 8, 1, 3, 1, 0, 100, 0, 1,   4, 64, 16,  0, 0, 0.0,          0, 0, NULL, NULL, NULL, 1,  3, 0)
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
	pool = excluded.pool,
	grants_experience = excluded.grants_experience;

-- ---------------------------------------------------------------------------------------------------
-- NAMES AND DESCRIPTIONS. Server-authored content, so the unified localization table under the `spell`
-- namespace, following 0055 exactly. The descriptions carry NAMED placeholders, never positional ones, so
-- a translator reordering a sentence can move each value independently.
--
-- {damage_min} / {damage_max} ARE RESOLVED TODAY - the spell cache projects them from the first `damage`
-- outcome (min + bonus, max + bonus), which is why Magic Missile reads 1-8 and Energy Bolt 3-9.
--
-- THE FOUR RESTORATIVE SPELLS CARRY NO NUMBERS, AND THAT IS DELIBERATE. cache_service.cpp's load_spells
-- builds its tooltip numbers from ONLY `damage` and `apply_status` outcomes, so a `heal` (kind 2) and a
-- `restore_pool` (kind 3) contribute nothing and their bands never reach the client at all. A
-- description written against {heal_min} or {restore_min} would therefore render the placeholder text
-- VERBATIM in the spell book (spell_text.h: a value this build does not hold is left as it stands), which
-- is safe but visibly broken. So Heal, Great Heal, Stamina Recovery and Great Stamina Recovery are
-- authored as PROSE, and the prose is written to carry the pairing - each greater spell says plainly that
-- it reaches further than its lesser - so the book still shows a player which of the two is stronger.
--
-- MAKING THOSE NUMBERS DISPLAYABLE IS A CLIENT + SERVER PAIR and is deliberately NOT attempted here: it
-- needs four new fields on spell_cache_row (the blob the client parses) plus the client pushing their
-- names into description_values, so neither side can land alone. Raised with the server agent, agreed
-- with it, and reported to the project manager as a proposed follow-up. When it lands, these four
-- descriptions get their placeholders in a new migration and nothing else has to change.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.magic_missile.name', 'enUS', 'Magic Missile', strftime('%s', 'now') * 1000),
	('spell.magic_missile.description', 'enUS',
	 'A dart of raw force that leaps to a single foe, striking for {damage_min} to {damage_max} damage.',
	 strftime('%s', 'now') * 1000),

	('spell.heal.name', 'enUS', 'Heal', strftime('%s', 'now') * 1000),
	('spell.heal.description', 'enUS',
	 'Knits a wound closed, restoring a measure of health to yourself or an ally.',
	 strftime('%s', 'now') * 1000),

	('spell.create_food.name', 'enUS', 'Create Food', strftime('%s', 'now') * 1000),
	('spell.create_food.description', 'enUS',
	 'Draws a portion of food out of the air and sets it down on the chosen ground - meat or bread, whichever the weave settles on.',
	 strftime('%s', 'now') * 1000),

	('spell.energy_bolt.name', 'enUS', 'Energy Bolt', strftime('%s', 'now') * 1000),
	('spell.energy_bolt.description', 'enUS',
	 'Hurls a bolt of crackling energy at a single foe for {damage_min} to {damage_max} damage, and the discharge catches everything beside it for as much again.',
	 strftime('%s', 'now') * 1000),

	('spell.great_heal.name', 'enUS', 'Great Heal', strftime('%s', 'now') * 1000),
	('spell.great_heal.description', 'enUS',
	 'A far deeper mending than the lesser art allows, closing wounds that Heal can only ease.',
	 strftime('%s', 'now') * 1000),

	('spell.stamina_recovery.name', 'enUS', 'Stamina Recovery', strftime('%s', 'now') * 1000),
	('spell.stamina_recovery.description', 'enUS',
	 'Eases weary limbs, returning some of the vigour spent on the road to yourself or an ally.',
	 strftime('%s', 'now') * 1000),

	('spell.great_stamina_recovery.name', 'enUS', 'Great Stamina Recovery', strftime('%s', 'now') * 1000),
	('spell.great_stamina_recovery.description', 'enUS',
	 'Drives the ache from tired muscles outright, restoring far more of a body''s vigour than the lesser art can reach.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
