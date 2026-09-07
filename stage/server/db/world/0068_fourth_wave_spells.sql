-- release: 0.1.1-alpha
-- world.db schema v68: the FOURTH wave - twenty-two spells, and the point at which the catalog stops being
-- a demonstration and becomes a spell book. Blizzard (0055) was one spell, 0059 added seven low-risk stat
-- movers, 0061 added the four protections; this file takes the whole of Magic.cfg and seeds every entry
-- whose mechanics THIS SERVER ALREADY RESOLVES, leaving the rest untouched and listed.
--
-- WHY. User, 2026-09-06: "We can also begin authoring the remainder of the spells as actual spells...
-- Defer any overly complex spells that require my decisions or if needing to talk about it."
--
-- THE RULE THIS FILE IS WRITTEN TO, and it is the whole of its discipline: a spell is seeded ONLY if every
-- outcome it needs has a working resolver in resolve_spell_cast. The kinds that do are `damage` (1),
-- `heal` (2), `restore_pool` (3), `apply_status` (6), `remove_status` (7) and `create_item` (8). The kinds
-- that DO NOT are `drain_pool` (4), `summon` (9), `teleport` (10) and `resurrect` (11): they fall to the
-- default arm of the switch (world_runtime.cpp:6324), which logs "has no resolver yet" and applies
-- nothing. A row using one of those would load, pass every check this schema and the boot validator can
-- make, appear in the book, cost mana - and silently do nothing. That is design/bugs/0018's exact shape and
-- it is the single most repeated failure of this effort, so not one such row is written below.
--
-- ---------------------------------------------------------------------------------------------------
-- WHAT IS SEEDED, GROUPED BY THE 1999 HANDLER IT COMES FROM. The 1999 magic number is PROVENANCE only -
-- since 0060 the id is auto-increment and nothing joins on the original number (spells.md 4.40).
--
--   Type 1  DAMAGE_SPOT   one damage roll on the aimed entity
--                         37 Lightning-Arrow, 43 Lightning, 56 Mass-Lightning-Arrow
--   Type 3  DAMAGE_AREA   an aimed hit plus a box splash around it (Energy Bolt's shape, already proven)
--                         20 Fire-Ball, 30 Fire-Strike, 47 Triple-Energy-Bolt, 61 Mass-Fire-Strike
--   Type 22 TREMOR        an aimed hit plus a box, on two different triples
--                         38 Tremor
--   Type 21 AREA_NOSPOT   a box and nothing else - no aimed roll at all
--                         60 Energy-Strike, 74 Lightning-Strike, 81 Meteor-Strike, 82 Mass-Magic-Missile
--   Type 19 DAMAGE_LINEAR a corridor from the caster, then a box at the aim, then the aim tile
--                         51 Lightning-Bolt, 70 Bloody-Shock-Wave
--   Type 23 ICE           a box of damage with a freeze rider on everything it strikes
--                         45 Chill-Wind, 57 Ice-Strike, 63 Mass-Chill-Wind, 72 Mass-Ice-Strike
--   Type 17 POISON        the value4 == 1 branch applies poison; the value4 == 0 branch CURES it
--                         27 Poison, 53 Mass-Poison, 36 Cure
--   Type 29 CANCELLATION  strips the target's magical states
--                         76 Cancellation
--
-- WHAT IS NOT SEEDED IS REPORTED SEPARATELY AND IS NOT IN THIS FILE. Thirty-one entries are deferred, each
-- for a stated reason - a missing resolver, a mechanic that does not exist here (archery, invisibility,
-- skills, dynamic ground fields), or a number that does not port and needs the user's call. Nothing is
-- guessed to fill a gap.
--
-- ---------------------------------------------------------------------------------------------------
-- EVERY NUMBER TRACES TO reference/original/Files/GameConfigs/Magic.cfg, re-read line by line for this
-- migration. Its columns are:
--
--   Num  Name  Type  Delay  Last  ManaCost  range23  effect456  effect789  effect101112  ReqInt  Cost
--        Category  Attr
--
--   magic = 20  Fire-Ball             3  0  0   27   2 2   2 6  2    2 6  2    0 0 0    26   500  1  3
--   magic = 27  Poison                17 0  0   28   1 1   1 15 0    0 0  0    0 0 0    29   700  1  1
--   magic = 30  Fire-Strike           3  0  0   36   2 2   2 8  3    2 8  3    0 0 0    34  1000  1  3
--   magic = 36  Cure                  17 0  0   32   1 1   0 0  0    0 0  0    0 0 0    35   700  0  1
--   magic = 37  Lightning-Arrow       1  0  0   32   1 1   4 5  10   0 0  0    0 0 0    38  1100  1  2
--   magic = 38  Tremor                22 0  0   34   2 2   3 4  3    3 4  3    0 0 0    33  1000  1  1
--   magic = 43  Lightning             1  0  0   44   1 1   4 7  12   0 0  0    0 0 0    47  1700  1  2
--   magic = 45  Chill-Wind            23 0  0   48   2 2   2 8  3    2 8  3    5 0 0    50  2000  1  4
--   magic = 47  Triple-Energy-Bolt    3  0  0   40   2 2   2 4  2    3 8  3    0 0 0    45  1700  1  2
--   magic = 51  Lightning-Bolt        19 0  0   58   2 2   4 5  18   4 2  6    0 0 0    58  2500  1  2
--   magic = 53  Mass-Poison           17 0  0   54   1 1   1 40 0    0 0  0    0 0 0    52  2100  1  1
--   magic = 56  Mass-Lightning-Arrow  1  0  0   55   1 1   5 6  20   0 0  0    0 0 0    53  3000  1  2
--   magic = 57  Ice-Strike            23 0  0   59   2 2   5 6  12   0 0  0    4 0 0    60  4200  1  4
--   magic = 60  Energy-Strike         21 0  0   65   2 2   0 0  0    7 6  17   0 0 0    67  5000  1  2
--   magic = 61  Mass-Fire-Strike      3  0  0   80   2 3   5 6  12   7 10 18   0 0 0    85    -1  1  3
--   magic = 63  Mass-Chill-Wind       23 0  0   90   2 2   3 8  6    3 8  6    10 0 0   93  9800  1  4
--   magic = 70  Bloody-Shock-Wave     19 0  0   120  2 2   5 8  20   5 4  9    0 0 0   105    -1  1  2
--   magic = 72  Mass-Ice-Strike       23 0  0   120  2 2   7 8  25   0 0  0    7 0 0   133 21000  1  4
--   magic = 74  Lightning-Strike      21 0  0   90   2 2   0 0  0    7 7  20   0 0 0   123 35000  1  2
--   magic = 76  Cancellation          29 0  30  120  1 1   1 0  0    0 0  0    0 0 0   135  -200  1  0
--   magic = 81  Meteor-Strike         21 0  0   120  2 2   6 8  12   7 12 18   0 0 0   169 40000  1  3
--   magic = 82  Mass-Magic-Missile    21 0  0   160  3 3   0 0  0    7 7  30   0 0 0   185 45000  1  2
--
-- THE TRIPLES CONVERT PER spells.md 4.16: min = dice, max = dice x faces, and the bonus is held SEPARATE
-- because scale_percent_per multiplies the ROLL and the bonus is a guaranteed floor it must not multiply.
-- The bands a player will actually see (min + bonus .. max + bonus):
--
--   Lightning Arrow        4 5  10  ->  14..30      Fire Ball        aim 2 6  2  ->  4..14
--   Lightning              4 7  12  ->  16..40      Fire Strike      aim 2 8  3  ->  5..19
--   Mass Lightning Arrow   5 6  20  ->  25..50      Triple E.Bolt    aim 2 4  2  ->  4..10 / splash 6..27
--   Tremor                 3 4  3   ->  6..15       Mass Fire Strike aim 5 6  12 ->  17..42 / splash 25..88
--   Energy Strike          7 6  17  ->  24..59      Chill Wind       2 8  3      ->  5..19
--   Lightning Strike       7 7  20  ->  27..69      Ice Strike       5 6  12     ->  17..42
--   Meteor Strike          7 12 18  ->  25..102     Mass Chill Wind  3 8  6      ->  9..30
--   Mass Magic Missile     7 7  30  ->  37..79      Mass Ice Strike  7 8  25     ->  32..81
--   Lightning Bolt         corridor 4 2 6 -> 10..14, aim tile 4 5 18 -> 22..38
--   Bloody Shock Wave      corridor 5 4 9 -> 14..29, aim tile 5 8 20 -> 25..60
--
-- ---------------------------------------------------------------------------------------------------
-- FOUR THINGS READ OUT OF THE 1999 HANDLERS, EACH OF WHICH WOULD HAVE BEEN WRONG FROM THE CONFIG ALONE.
-- This is the trap 0059 caught on Create Food and 0061 caught on the protections, and it is live here too.
--
-- (a) POISON'S TRIPLE IS NOT A MAGNITUDE. Magic.cfg gives Poison `1 15 0` and Mass-Poison `1 40 0`. The
--     handler (Game.cpp:19835) branches on m_sValue4 - 1 applies poison, 0 cures it - and then stores
--     m_sValue5 as the POISON LEVEL:
--
--         m_pClientList[sOwnerH]->m_iPoisonLevel = m_pMagicConfigList[sType]->m_sValue5;
--
--     m_sValue6 is never read. So the leading 1 is a branch selector, the 15 / 40 is a level, and there is
--     no dice roll in the triple at all. Seeded as magnitude_min = magnitude_max = the level, bonus 0: the
--     tick loop rolls [1, magnitude] itself (world_runtime.cpp:6650), which is 1999's iDice(1, level)
--     exactly, so the roll happens in the same place it always did.
--
-- (b) CURE IS THE SAME HANDLER'S OTHER BRANCH. Magic.cfg gives Cure `0 0 0` - m_sValue4 == 0 - and
--     Game.cpp:19877 clears m_bIsPoisoned and nothing else. It is therefore `remove_status` on poison, one
--     row, and its all-zero triple is a selector rather than a magnitude of nothing.
--
-- (c) THE ICE FAMILY'S FREEZE DURATION IS effect101112, NOT the Last column. Game.cpp:20009 registers the
--     release at `dwTime + (m_sValue10 * 1000)`, so Chill-Wind's `5 0 0` is five seconds, Ice-Strike's
--     `4 0 0` is four, Mass-Chill-Wind's `10 0 0` is ten and Mass-Ice-Strike's `7 0 0` is seven. This is
--     the same reading 0055 made for Blizzard, whose Value10 is 2 and whose Last of 20 is dead data.
--     Their Last column is 0 throughout, so there was nothing to be tempted by here - but the rule is
--     stated because it is what makes the four numbers below traceable.
--
-- (d) THE LINEAR PAIR IS BLIZZARD'S GEOMETRY MINUS THE FREEZE. DEF_MAGICTYPE_DAMAGE_LINEAR
--     (Game.cpp:17990) walks i = 2..9 with CMisc::GetPoint2, covers a four-arm plus at each step, breaks
--     once within one tile of the aim, then applies a box of +/- Value2 / +/- Value3 at the aim, and
--     finally the aim tile itself. The corridor and the box both use triple 789 with bExp FALSE; the aim
--     tile uses 456 with bExp TRUE. That is precisely 0055's Blizzard authoring, so both spells take
--     line_start 2 / line_length 9 / line_width 1 and need NO new behaviour - `collect_line_tiles`
--     (world_runtime.cpp:4914) is reached from the outcome's `line_caster_to_target` target and never
--     consults `spells.behaviour`, which is why these two are `direct` (2) and not `ice_linear`.
--
-- ---------------------------------------------------------------------------------------------------
-- THREE DELIBERATE DEVIATIONS FROM 1999, each flagged rather than smuggled in.
--
-- 1. THE AREA_NOSPOT FAMILY GRANTS EXPERIENCE, AND 1999'S DID NOT. The rule 0055 and 0059 both record is
--    "the aimed roll pays, splash never does", and it comes from the bExp argument: true on the aimed
--    Effect_Damage_Spot, false inside every area loop. DEF_MAGICTYPE_AREA_NOSPOT (Game.cpp:18719) has no
--    aimed roll at all - its box IS the spell - so it passes false and therefore NEVER PAYS. Transcribed
--    faithfully, Energy Strike, Lightning Strike, Meteor Strike and Mass Magic Missile would be four
--    high-circle spells, one of them the most expensive in the game to learn, that grant no experience for
--    anything they kill. That is not the rule the rule was; "splash never pays" describes a splash that
--    accompanies a roll that does. Where the area is the only outcome, it pays. Reviewable in one UPDATE
--    if the faithful reading is preferred.
--
-- 2. MASS-FIRE-STRIKE'S SPLASH IS SQUARED OFF. Its range23 is `2 3` - the only asymmetric footprint in
--    Magic.cfg - which the handler walks as ix over +/- 2 and iy over +/- 3, a 5 wide by 7 deep box.
--    `spell_outcomes.radius` is one number and cannot say that. Seeded at radius 2 (the narrower extent,
--    so the spell covers less than the original rather than more) and flagged. Widening to an asymmetric
--    footprint is a schema change, not a data one, and no other spell would use it.
--
-- 3. MASS-POISON AND MASS-LIGHTNING-ARROW ARE SINGLE-TARGET, BECAUSE THEIR HANDLERS ARE. Both are named
--    "Mass" and neither is: Mass-Poison is Type 17, which does one GetOwner at the aim point, and
--    Mass-Lightning-Arrow is Type 1, which does the same. Their range23 is `1 1` in both cases. They are
--    transcribed as what they DO - a stronger poison and a stronger bolt - rather than being given an area
--    the original never gave them. Their names are the original's and are kept.
--
-- ---------------------------------------------------------------------------------------------------
-- emits_beats (0063) IS SET DELIBERATELY ON EVERY OUTCOME, and the rule is: A SPELL MUST DRAW SOMETHING.
--
-- The resolver emits one wire beat per distinct tile a cast touches and the client draws one projectile
-- and impact per beat, so a radius-2 splash is 25 beats and 25 projectiles. That is what the user reported
-- on Energy Bolt - "a single visual spell cast. Currently it does 9 projectiles instead of an implied
-- splash damage area" - and 0063 answered it by giving Energy Bolt's splash emits_beats 0.
--
-- Applied to this wave:
--
--   Type 3 (aimed hit + splash)   the aimed outcome DRAWS, the splash does NOT. Energy Bolt's settled
--                                 shape exactly: one bolt or one fireball arrives at the tile the player
--                                 clicked, and the damage beside it lands unseen.
--   Type 22 (Tremor)              BOTH draw. A tremor is a ground effect over an area and its box IS the
--                                 picture - the same argument that keeps Blizzard's 7x7 drawing. This is
--                                 the one row in the file where the call could reasonably go the other
--                                 way, and it is flagged for review rather than left silent.
--   Type 21 (area only)           DRAWS, necessarily: it is the only outcome, so 0 would give the spell no
--                                 visual whatsoever.
--   Type 23 (ice box + freeze)    the damage box DRAWS - it is a storm, like Blizzard's. The freeze rider
--                                 covers the same tiles and contributes no new beats either way, and is
--                                 left at the default for consistency with Blizzard's rider.
--   Type 19 (corridor + box + aim tile)   ALL THREE DRAW, exactly as Blizzard does. The sweep is the
--                                 spell.
--   Types 17 / 29 (single tile)   DRAW. One tile, one beat.
--
-- ---------------------------------------------------------------------------------------------------
-- COLUMNS WITH NO 1999 ANALOGUE, listed so none of them is smuggled in. All five follow 0059 and 0061.
--
--   circle              BANDED BY QUANTILE over all 65 authored spells' ReqInt (spells.md 4.19), using the
--                       SAME bands 0059 published and 0061 reproduced, so this wave cannot drift from the
--                       two already applied: 0-20, 22-26, 28-30, 32-38, 42-48, 49-59, 60-85, 93-123,
--                       130-160, 169-200. Verified against every circle those two migrations assigned
--                       (Heal 20 -> 0, Energy Bolt 24 -> 1, Great Heal 28 -> 2, Magic Protection 32 -> 3,
--                       Greater Defense Shield 46 -> 4) before being applied here.
--   cast_ms 1280        the 16-frame cast animation, the agreed default. 1999 has no per-spell cast time.
--   cast_range_tiles 13 0059's value and its reasoning: none of these is deliberately shorter than the
--                       player's view, so each is seeded at the shared spell_view_range_tiles floor rather
--                       than at a smaller number. Note this is INERT below 13 either way.
--   requires_wand 1     inherited from Blizzard's authoring, not from Magic.cfg, which has no such column.
--                       0059 and 0061 both flagged it as a design choice worth a review pass; it is
--                       followed here for consistency and flagged a third time rather than diverged from.
--   behaviour 2         `direct` - no bespoke geometry; the outcome set is applied at the aim point and
--                       each outcome row's own target + radius decides its tiles. Proven by eleven spells
--                       already loading, and it carries the two linear spells too (note (d) above).
--   beat_step_ms        NOT WRITTEN AT ALL. 0066 gave the column DEFAULT 40, so an omitted column is the
--                       tuned cadence, and naming it here would re-assert 40 over any live tuning done
--                       since. The same reason `pool` is omitted: no outcome below moves a pool.
--
-- COST -1 MEANS NOT FOR SALE, per spells.md 4.22: Mass-Fire-Strike (-1), Bloody-Shock-Wave (-1) and
-- Cancellation (-200, and the sign is what matters) take `buyable 0, learn_cost 0` while staying
-- `learnable 1`. The -1 sentinel is replaced by the gate, which is what the gate was added for.
--
-- ---------------------------------------------------------------------------------------------------
-- display_id VALUES ARE UNCONFIRMED AND ARE FLAGGED AS SUCH. `spells.display_id` resolves against the
-- CLIENT's data/spells.json, which lives inside effects.hba and cannot be read from a database migration -
-- only the client agent can confirm one. Eight of the twenty-two were found in an EARLIER EXTRACT of that
-- file that happened to be lying in a scratch directory, and are recorded here as likely rather than
-- certain (that extract predates Blizzard, so it is demonstrably not the current catalog): fire_ball,
-- fire_strike, lightning_arrow, lightning, tremor, poison, cure, and mass_magic_volley. The other
-- fourteen, and in truth all twenty-two, are the spell's own snake_case name,
-- which is the convention every confirmed key follows. An id the client does not know costs the spell its
-- cast visual and nothing else - no crash, no refusal - and is repaired by one UPDATE, so this is the
-- right way round to be wrong. Every one is listed in the report for the client agent to confirm.
--
-- MASS-MAGIC-MISSILE IS SEEDED AT `mass_magic_volley` AND NOT AT ITS OWN NAME. That key is authored in the
-- client's catalog as "Mass Magic Volley", and Mass-Magic-Missile is the only spell in Magic.cfg it can
-- describe. It is the one place this file prefers the client's name over the derived one, and it is said
-- out loud because a reader comparing the two columns will otherwise think it a typo.
--
-- ---------------------------------------------------------------------------------------------------
-- WRITTEN AS UPSERTS, like 0056 / 0059 / 0061: the live dev world.db is hand-tuned during spell review, so
-- a migration that merely tolerated a re-run would let a hand-typed row disagree with this file forever.
-- The `spells` key is `spell_name` (0060's rule - the id is auto-increment and no one chooses it); the
-- outcome-set and outcome keys are their hand-assigned ids, which are internal plumbing and never leave
-- the server. DELIBERATELY NOT TOUCHED: Blizzard's live hand-tuning (mana_cost, line_length_tiles 13,
-- radius 1, area 1x1) and every row 0059 / 0061 / 0062 / 0063 / 0064 / 0065 seeded. No row outside the
-- twenty-two named below appears in this file.

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Blizzard holds 1, 0059's seven hold 2-8, 0061's four hold 9-12; these take 13-34.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(13, 'fire_ball'),
	(14, 'fire_strike'),
	(15, 'triple_energy_bolt'),
	(16, 'mass_fire_strike'),
	(17, 'lightning_arrow'),
	(18, 'lightning'),
	(19, 'mass_lightning_arrow'),
	(20, 'tremor'),
	(21, 'energy_strike'),
	(22, 'lightning_strike'),
	(23, 'meteor_strike'),
	(24, 'mass_magic_missile'),
	(25, 'lightning_bolt'),
	(26, 'bloody_shock_wave'),
	(27, 'chill_wind'),
	(28, 'ice_strike'),
	(29, 'mass_chill_wind'),
	(30, 'mass_ice_strike'),
	(31, 'poison'),
	(32, 'mass_poison'),
	(33, 'cure'),
	(34, 'cancellation')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS. The id column is OMITTED (0060): SQLite assigns it and the upsert converges on spell_name.

INSERT INTO spells (spell_name, display_id, outcome_set_id,
                    behaviour, target_kind, area_shape, element, category,
                    required_int, required_level, mana_cost, circle, learnable, buyable, learn_cost,
                    cast_ms, cooldown_ms, duration_ms,
                    cast_range_tiles, area_x_tiles, area_y_tiles,
                    line_start_tiles, line_length_tiles, line_width_tiles,
                    tick_count, tick_interval_ms, hits_per_tick,
                    max_hits_per_target_per_tick, max_hits_per_target_total, retarget_each_tick,
                    can_target_self, can_target_friendly, can_target_enemy, requires_wand)
VALUES
	-- --- Type 3 DAMAGE_AREA: an aimed hit plus a box splash. Energy Bolt's shape, at 1999's radius 2 -
	-- --- the tightening to radius 1 was Energy Bolt's own, asked for by name, and is not generalised here.

	-- FIRE BALL. Magic.cfg #20: mana 27, ReqInt 26, cost 500, fire (Attr 3).
	('fire_ball', 'fire_ball', 13,
	 2, 1, 1, 3, 1,          -- direct, ENTITY, rect footprint, fire, offensive
	 26, 0, 27, 1, 1, 1, 500,
	 1280, 0, 0,
	 13, 2, 2,               -- half-extents 2/2: the 5x5 the splash actually covers
	 0, 0, 0,
	 1, 0, 1,                -- one instant resolution, as every 1999 damage spell had
	 0, 0, 1,
	 0, 0, 1, 1),

	-- FIRE STRIKE. Magic.cfg #30: mana 36, ReqInt 34, cost 1000.
	('fire_strike', 'fire_strike', 14,
	 2, 1, 1, 3, 1,
	 34, 0, 36, 3, 1, 1, 1000,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- TRIPLE ENERGY BOLT. Magic.cfg #47: mana 40, ReqInt 45, cost 1700, air. The only Type 3 whose splash
	-- triple differs from its aimed one, and the splash is the STRONGER of the two (3 8 3 against 2 4 2).
	('triple_energy_bolt', 'triple_energy_bolt', 15,
	 2, 1, 1, 2, 1,
	 45, 0, 40, 4, 1, 1, 1700,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- MASS FIRE STRIKE. Magic.cfg #61: mana 80, ReqInt 85, cost -1 so buyable 0. Its 2x3 footprint is
	-- squared off to radius 2 (deviation 2 in the header).
	('mass_fire_strike', 'mass_fire_strike', 16,
	 2, 1, 1, 3, 1,
	 85, 0, 80, 6, 1, 0, 0,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- --- Type 1 DAMAGE_SPOT: one roll, one entity, no area of any kind. Magic Missile's shape.

	-- LIGHTNING ARROW. Magic.cfg #37: mana 32, ReqInt 38, cost 1100, air.
	('lightning_arrow', 'lightning_arrow', 17,
	 2, 1, 0, 2, 1,          -- direct, ENTITY, point footprint, air, offensive
	 38, 0, 32, 3, 1, 1, 1100,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- LIGHTNING. Magic.cfg #43: mana 44, ReqInt 47, cost 1700.
	('lightning', 'lightning', 18,
	 2, 1, 0, 2, 1,
	 47, 0, 44, 4, 1, 1, 1700,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- MASS LIGHTNING ARROW. Magic.cfg #56: mana 55, ReqInt 53, cost 3000. SINGLE TARGET despite the name -
	-- Type 1 with range23 1 1 (deviation 3 in the header).
	('mass_lightning_arrow', 'mass_lightning_arrow', 19,
	 2, 1, 0, 2, 1,
	 53, 0, 55, 5, 1, 1, 3000,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- --- Type 22 TREMOR: an aimed hit, then a box around it on the second triple.

	-- TREMOR. Magic.cfg #38: mana 34, ReqInt 33, cost 1000, earth (Attr 1). Both triples read 3 4 3, so the
	-- two outcomes differ only in who they reach and whether they pay experience.
	('tremor', 'tremor', 20,
	 2, 1, 1, 1, 1,          -- direct, ENTITY, rect footprint, earth, offensive
	 33, 0, 34, 3, 1, 1, 1000,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- --- Type 21 DAMAGE_AREA_NOSPOT: a box and nothing else. GROUND-aimed, because there is no aimed
	-- --- entity roll for the click to mean.

	-- ENERGY STRIKE. Magic.cfg #60: mana 65, ReqInt 67, cost 5000, air. Its 456 triple is 0 0 0 - the
	-- handler reads only 789 - so there is exactly one outcome.
	('energy_strike', 'energy_strike', 21,
	 2, 2, 1, 2, 1,          -- direct, GROUND, rect footprint, air, offensive
	 67, 0, 65, 6, 1, 1, 5000,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- LIGHTNING STRIKE. Magic.cfg #74: mana 90, ReqInt 123, cost 35000.
	('lightning_strike', 'lightning_strike', 22,
	 2, 2, 1, 2, 1,
	 123, 0, 90, 7, 1, 1, 35000,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- METEOR STRIKE. Magic.cfg #81: mana 120, ReqInt 169, cost 40000, fire. Its 456 triple (6 8 12) is
	-- NEVER READ by Type 21 and is deliberately not carried forward.
	('meteor_strike', 'meteor_strike', 23,
	 2, 2, 1, 3, 1,
	 169, 0, 120, 9, 1, 1, 40000,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- MASS MAGIC MISSILE. Magic.cfg #82: mana 160, ReqInt 185, cost 45000, air, and the only spell in this
	-- wave with range23 3 3 - a 7x7 box. display_id is the client's own `mass_magic_volley` (header).
	('mass_magic_missile', 'mass_magic_volley', 24,
	 2, 2, 1, 2, 1,
	 185, 0, 160, 9, 1, 1, 45000,
	 1280, 0, 0,
	 13, 3, 3,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- --- Type 19 DAMAGE_LINEAR: Blizzard's geometry minus the freeze (note (d) in the header). GROUND-
	-- --- aimed and line_plus, the two columns that make the corridor mean anything.

	-- LIGHTNING BOLT. Magic.cfg #51: mana 58, ReqInt 58, cost 2500, air.
	('lightning_bolt', 'lightning_bolt', 25,
	 2, 2, 4, 2, 1,          -- direct, GROUND, line_plus footprint, air, offensive
	 58, 0, 58, 5, 1, 1, 2500,
	 1280, 0, 0,
	 13, 2, 2,               -- the 5x5 box at the aim, for the client's ground preview
	 2, 9, 1,                -- the walk is i = 2..9; width 1 is the four-arm plus, exactly as 1999 walks it
	 1, 0, 1,
	 0, 0, 1,                -- uncapped: a target on the aim tile really is rolled three times, as Blizzard
	 0, 0, 1, 1),

	-- BLOODY SHOCK WAVE. Magic.cfg #70: mana 120, ReqInt 105, cost -1 so buyable 0.
	('bloody_shock_wave', 'bloody_shock_wave', 26,
	 2, 2, 4, 2, 1,
	 105, 0, 120, 7, 1, 0, 0,
	 1280, 0, 0,
	 13, 2, 2,
	 2, 9, 1,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- --- Type 23 ICE: a box of damage with a freeze rider over the same tiles. GROUND-aimed - the whole
	-- --- spell is the box, and 1999 centres it on the clicked point.

	-- CHILL WIND. Magic.cfg #45: mana 48, ReqInt 50, cost 2000, water (Attr 4). Freeze 5 s (Value10).
	('chill_wind', 'chill_wind', 27,
	 2, 2, 1, 4, 1,          -- direct, GROUND, rect footprint, water, offensive
	 50, 0, 48, 5, 1, 1, 2000,
	 1280, 0, 0,             -- duration_ms 0: the spell places no field; the freeze duration is on its
	                         -- outcome row, which is where 0055 says a status rider's duration belongs
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- ICE STRIKE. Magic.cfg #57: mana 59, ReqInt 60, cost 4200. Freeze 4 s.
	('ice_strike', 'ice_strike', 28,
	 2, 2, 1, 4, 1,
	 60, 0, 59, 6, 1, 1, 4200,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- MASS CHILL WIND. Magic.cfg #63: mana 90, ReqInt 93, cost 9800. Freeze 10 s - the longest in the game.
	('mass_chill_wind', 'mass_chill_wind', 29,
	 2, 2, 1, 4, 1,
	 93, 0, 90, 7, 1, 1, 9800,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- MASS ICE STRIKE. Magic.cfg #72: mana 120, ReqInt 133, cost 21000. Freeze 7 s.
	('mass_ice_strike', 'mass_ice_strike', 30,
	 2, 2, 1, 4, 1,
	 133, 0, 120, 8, 1, 1, 21000,
	 1280, 0, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- --- Type 17 POISON, both branches. Single entity, single tile, no area (their range23 is 1 1).

	-- POISON. Magic.cfg #27: mana 28, ReqInt 29, cost 700, earth (Attr 1). Level 15 (note (a)).
	('poison', 'poison', 31,
	 2, 1, 0, 1, 1,          -- direct, ENTITY, point footprint, earth, offensive
	 29, 0, 28, 2, 1, 1, 700,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- MASS POISON. Magic.cfg #53: mana 54, ReqInt 52, cost 2100. Level 40, and SINGLE TARGET despite the
	-- name - Type 17 does one GetOwner at the aim (deviation 3 in the header).
	('mass_poison', 'mass_poison', 32,
	 2, 1, 0, 1, 1,
	 52, 0, 54, 5, 1, 1, 2100,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1),

	-- CURE. Magic.cfg #36: mana 32, ReqInt 35, cost 700, earth, and Category 0 - the only SUPPORT spell in
	-- this wave. Self and friendly only, matching Heal's authoring; 1999 would have let you cure an enemy
	-- and refusing it is a design choice rather than a transcription, exactly as 0059 records for Heal.
	('cure', 'cure', 33,
	 2, 1, 0, 1, 0,          -- direct, ENTITY, point footprint, earth, SUPPORT
	 35, 0, 32, 3, 1, 1, 700,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 1, 0, 1),            -- self and friendly only

	-- --- Type 29 CANCELLATION: strips the target's magical states.

	-- CANCELLATION. Magic.cfg #76: mana 120, ReqInt 135, cost -200 so buyable 0, no element, Category 1.
	-- Enemy only: 1999 aimed it at a player at the target tile and skipped admins, and a dispel pointed at
	-- an ally is a different spell nobody asked for.
	('cancellation', 'cancellation', 34,
	 2, 1, 0, 0, 1,
	 135, 0, 120, 8, 1, 0, 0,
	 1280, 0, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 0, 0, 1, 1)
ON CONFLICT(spell_name) DO UPDATE SET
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
-- THE OUTCOMES. Blizzard holds 1-4, 0059's hold 101-109 and 0061's hold 110-113; these are numbered
-- explicitly from 120 so the upsert has a key and the blocks can never interleave.
--
-- `scale_stat` IS `magic` (5) WITH scale_percent_per 1/3.3 ON EVERY DAMAGE ROW and `none` on everything
-- else. That is 1999 reproduced exactly: Effect_Damage_Spot (Game.cpp:28147) carries the MAG / 3.3 term
-- and Effect_HpUp_Spot / Effect_SpUp_Spot do not, and neither does the poison level, which is stored flat.
--
-- `pool` IS NOT WRITTEN: no outcome here moves a vital pool, so the column keeps its 0 (`none`) default,
-- which is the truthful value and the one 0058 chose the default for.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            roll_group, roll_weight,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, item_id, status_effect_id, creature_id, quantity,
                            grants_experience, emits_beats)
VALUES
	-- FIRE BALL: the aimed hit draws and pays; the 5x5 splash is felt and not seen.
	(120, 13, 1, 1, 1, 0, 100, 0, 1,   2,  12,  2,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(121, 13, 2, 1, 3, 2, 100, 0, 1,   2,  12,  2,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 0),

	-- FIRE STRIKE: the same shape, one band up.
	(122, 14, 1, 1, 1, 0, 100, 0, 1,   2,  16,  3,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(123, 14, 2, 1, 3, 2, 100, 0, 1,   2,  16,  3,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 0),

	-- TRIPLE ENERGY BOLT: the only Type 3 whose splash out-rolls its aimed hit (3 8 3 against 2 4 2).
	(124, 15, 1, 1, 1, 0, 100, 0, 1,   2,   8,  2,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(125, 15, 2, 1, 3, 2, 100, 0, 1,   3,  24,  3,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 0),

	-- MASS FIRE STRIKE: radius 2 rather than 1999's 2x3 box (deviation 2 in the header).
	(126, 16, 1, 1, 1, 0, 100, 0, 1,   5,  30, 12,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(127, 16, 2, 1, 3, 2, 100, 0, 1,   7,  70, 18,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 0),

	-- LIGHTNING ARROW / LIGHTNING / MASS LIGHTNING ARROW: one roll, one entity, and it pays.
	(128, 17, 1, 1, 1, 0, 100, 0, 1,   4,  20, 10,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(129, 18, 1, 1, 1, 0, 100, 0, 1,   4,  28, 12,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(130, 19, 1, 1, 1, 0, 100, 0, 1,   5,  30, 20,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),

	-- TREMOR: aimed roll then the box, both on 3 4 3. BOTH DRAW - the quake is the area (header).
	(131, 20, 1, 1, 1, 0, 100, 0, 1,   3,  12,  3,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(132, 20, 2, 1, 3, 2, 100, 0, 1,   3,  12,  3,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 1),

	-- ENERGY STRIKE / LIGHTNING STRIKE / METEOR STRIKE / MASS MAGIC MISSILE: the box IS the spell, so it
	-- draws and it pays experience (deviation 1 in the header). Mass Magic Missile alone is radius 3.
	(133, 21, 1, 1, 3, 2, 100, 0, 1,   7,  42, 17,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(134, 22, 1, 1, 3, 2, 100, 0, 1,   7,  49, 20,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(135, 23, 1, 1, 3, 2, 100, 0, 1,   7,  84, 18,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(136, 24, 1, 1, 3, 3, 100, 0, 1,   7,  49, 30,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),

	-- LIGHTNING BOLT: corridor, then the box at the aim, then the aim tile. The ordinal follows the 1999
	-- handler's own order, and only the aim tile pays - the corridor and the box pass bExp false.
	(137, 25, 1, 1, 5, 0, 100, 0, 1,   4,   8,  6,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 1),
	(138, 25, 2, 1, 3, 2, 100, 0, 1,   4,   8,  6,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 1),
	(139, 25, 3, 1, 2, 0, 100, 0, 1,   4,  20, 18,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),

	-- BLOODY SHOCK WAVE: the same three, one band up.
	(140, 26, 1, 1, 5, 0, 100, 0, 1,   5,  20,  9,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 1),
	(141, 26, 2, 1, 3, 2, 100, 0, 1,   5,  20,  9,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  0, 1),
	(142, 26, 3, 1, 2, 0, 100, 0, 1,   5,  40, 20,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),

	-- THE ICE FAMILY: damage over the box on ordinal 1, then the freeze rider over the same box on
	-- ordinal 2. THE ORDINAL IS LOAD-BEARING and is Blizzard's rule exactly - the damage lands first, so a
	-- target the box kills is not left as a frozen corpse. status_effect 1 is `freeze` (0055); the
	-- durations are effect101112's Value10 in seconds (note (c) in the header).
	(143, 27, 1, 1, 3, 2, 100, 0, 1,   2,  16,  3,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(144, 27, 2, 6, 3, 2, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,       5000, 0, NULL,    1, NULL, 1,  0, 1),
	(145, 28, 1, 1, 3, 2, 100, 0, 1,   5,  30, 12,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(146, 28, 2, 6, 3, 2, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,       4000, 0, NULL,    1, NULL, 1,  0, 1),
	(147, 29, 1, 1, 3, 2, 100, 0, 1,   3,  24,  6,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(148, 29, 2, 6, 3, 2, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,      10000, 0, NULL,    1, NULL, 1,  0, 1),
	(149, 30, 1, 1, 3, 2, 100, 0, 1,   7,  56, 25,  5, 0, (1.0 / 3.3),  0, 0, NULL, NULL, NULL, 1,  1, 1),
	(150, 30, 2, 6, 3, 2, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,       7000, 0, NULL,    1, NULL, 1,  0, 1),

	-- POISON / MASS POISON: apply_status on status_effect 6 (`poison`, migration 0067). The MAGNITUDE IS
	-- THE 1999 POISON LEVEL - a flat 15 and a flat 40, min = max and no bonus - because the tick loop
	-- itself rolls [1, magnitude], which is iDice(1, level) in the place it always was (note (a)).
	-- scale_stat is `none` on purpose: 1999 stores Value5 straight into the level with no MAG term, so a
	-- MAG-scaled poison would be an invented mechanic.
	-- 60000 ms is 5 ticks at the status's 12 s cadence; 0067's header records why it is not 1999's derived
	-- ~120 s (entity_status_effects.remaining_ms is 16-bit and saturates at 65535).
	(151, 31, 1, 6, 1, 0, 100, 0, 1,  15,  15,  0,  0, 0, 0.0,      60000, 0, NULL,    6, NULL, 1,  0, 1),
	(152, 32, 1, 6, 1, 0, 100, 0, 1,  40,  40,  0,  0, 0, 0.0,      60000, 0, NULL,    6, NULL, 1,  0, 1),

	-- CURE: the other branch of the same 1999 handler - remove `poison` and nothing else (note (b)).
	(153, 33, 1, 7, 1, 0, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,          0, 0, NULL,    6, NULL, 1,  0, 1),

	-- CANCELLATION: ONE remove_status ROW PER STATUS IT STRIPS, because the outcome kind names exactly one
	-- status. The list is the 1999 handler's (Game.cpp:17901), which clears invisibility, illusion, the two
	-- defense shields, magic protection, arrow protection, illusion movement, berserk and ice. Of those,
	-- five exist in this catalog today - freeze (1) and 0061's four protections (2-5) - and those five are
	-- the five rows below. The others are statuses no spell can apply yet, so a row for them would name a
	-- status_effect_id that does not exist and the foreign key would reject it; they arrive with their
	-- spells.
	-- POISON IS DELIBERATELY NOT IN THE LIST. 1999's Cancellation does not clear it - the poison flag is
	-- untouched by that handler and Cure is the spell for it - so adding it here would hand a 135-INT
	-- dispel a job the 35-INT spell exists to do.
	(154, 34, 1, 7, 1, 0, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,          0, 0, NULL,    1, NULL, 1,  0, 1),
	(155, 34, 2, 7, 1, 0, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,          0, 0, NULL,    2, NULL, 1,  0, 1),
	(156, 34, 3, 7, 1, 0, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,          0, 0, NULL,    3, NULL, 1,  0, 1),
	(157, 34, 4, 7, 1, 0, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,          0, 0, NULL,    4, NULL, 1,  0, 1),
	(158, 34, 5, 7, 1, 0, 100, 0, 1,   0,   0,  0,  0, 0, 0.0,          0, 0, NULL,    5, NULL, 1,  0, 1)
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
	emits_beats = excluded.emits_beats;

-- ---------------------------------------------------------------------------------------------------
-- NAMES AND DESCRIPTIONS. Server-authored content, so the unified localization table (0029) under the
-- `spell` namespace, following 0055 / 0059 / 0061 exactly. Placeholders are NAMED, never positional, so a
-- translator reordering a sentence can move each value independently.
--
-- WHICH PLACEHOLDERS ACTUALLY RESOLVE, measured rather than assumed. cache_service.cpp's load_spells
-- projects tooltip numbers from ONLY `damage` and `apply_status` outcomes, so:
--
--   {damage_min} / {damage_max}   resolve for every spell here that damages, off its FIRST damage outcome
--                                 (min + bonus, max + bonus). For the two linear spells that is the
--                                 CORRIDOR, not the stronger aim tile - which is the same thing Blizzard's
--                                 description quotes, so the catalog stays consistent with itself.
--   {status_duration}             resolves for the four ice spells and for Poison / Mass Poison.
--   nothing else                  there is no projection for a poison LEVEL, so a {poison_level} would
--                                 render VERBATIM in the book. Poison's strength is therefore PROSE, and
--                                 the prose carries the pairing so a player can still tell which of the
--                                 two is the stronger - the same device 0059 used for the heals.
--
-- CURE AND CANCELLATION CARRY NO NUMBERS AT ALL and are pure prose: a remove_status outcome contributes
-- nothing to the projection and has no magnitude to quote in the first place.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.fire_ball.name', 'enUS', 'Fire Ball', strftime('%s', 'now') * 1000),
	('spell.fire_ball.description', 'enUS',
	 'Throws a ball of fire that bursts on a single foe for {damage_min} to {damage_max} damage, the blast scorching the ground for two paces around them.',
	 strftime('%s', 'now') * 1000),

	('spell.fire_strike.name', 'enUS', 'Fire Strike', strftime('%s', 'now') * 1000),
	('spell.fire_strike.description', 'enUS',
	 'A column of fire falls on a single foe for {damage_min} to {damage_max} damage and washes out across everything standing near them.',
	 strftime('%s', 'now') * 1000),

	('spell.triple_energy_bolt.name', 'enUS', 'Triple Energy Bolt', strftime('%s', 'now') * 1000),
	('spell.triple_energy_bolt.description', 'enUS',
	 'Three bolts leap together at one foe for {damage_min} to {damage_max} damage, and the discharge that follows them out is fiercer still than the strike itself.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_fire_strike.name', 'enUS', 'Mass Fire Strike', strftime('%s', 'now') * 1000),
	('spell.mass_fire_strike.description', 'enUS',
	 'A pillar of fire answers the call, striking one foe for {damage_min} to {damage_max} damage and burning far harder across everything around them. It cannot be bought, only found.',
	 strftime('%s', 'now') * 1000),

	('spell.lightning_arrow.name', 'enUS', 'Lightning Arrow', strftime('%s', 'now') * 1000),
	('spell.lightning_arrow.description', 'enUS',
	 'A shaft of lightning flies straight to one foe, striking for {damage_min} to {damage_max} damage.',
	 strftime('%s', 'now') * 1000),

	('spell.lightning.name', 'enUS', 'Lightning', strftime('%s', 'now') * 1000),
	('spell.lightning.description', 'enUS',
	 'Calls the storm down on a single foe for {damage_min} to {damage_max} damage.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_lightning_arrow.name', 'enUS', 'Mass Lightning Arrow', strftime('%s', 'now') * 1000),
	('spell.mass_lightning_arrow.description', 'enUS',
	 'A quiver of lightning looses at one foe all at once, striking for {damage_min} to {damage_max} damage.',
	 strftime('%s', 'now') * 1000),

	('spell.tremor.name', 'enUS', 'Tremor', strftime('%s', 'now') * 1000),
	('spell.tremor.description', 'enUS',
	 'Shakes the earth under a foe for {damage_min} to {damage_max} damage, and the ground heaves for two paces around them.',
	 strftime('%s', 'now') * 1000),

	('spell.energy_strike.name', 'enUS', 'Energy Strike', strftime('%s', 'now') * 1000),
	('spell.energy_strike.description', 'enUS',
	 'Raw force erupts from the chosen ground, tearing at everything within two paces of it for {damage_min} to {damage_max} damage. It has no single target - only a place.',
	 strftime('%s', 'now') * 1000),

	('spell.lightning_strike.name', 'enUS', 'Lightning Strike', strftime('%s', 'now') * 1000),
	('spell.lightning_strike.description', 'enUS',
	 'The sky opens over the chosen ground and everything standing within two paces of it takes {damage_min} to {damage_max} damage.',
	 strftime('%s', 'now') * 1000),

	('spell.meteor_strike.name', 'enUS', 'Meteor Strike', strftime('%s', 'now') * 1000),
	('spell.meteor_strike.description', 'enUS',
	 'Pulls a burning stone out of the heavens onto the chosen ground, dealing {damage_min} to {damage_max} damage to everything within two paces of where it lands.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_magic_missile.name', 'enUS', 'Mass Magic Missile', strftime('%s', 'now') * 1000),
	('spell.mass_magic_missile.description', 'enUS',
	 'A volley of darts falls across the chosen ground, striking everything within three paces of it for {damage_min} to {damage_max} damage.',
	 strftime('%s', 'now') * 1000),

	('spell.lightning_bolt.name', 'enUS', 'Lightning Bolt', strftime('%s', 'now') * 1000),
	('spell.lightning_bolt.description', 'enUS',
	 'Lays a channel of lightning from your feet to the chosen ground, dealing {damage_min} to {damage_max} damage to everything in its path and striking far harder where it earths.',
	 strftime('%s', 'now') * 1000),

	('spell.bloody_shock_wave.name', 'enUS', 'Bloody Shock Wave', strftime('%s', 'now') * 1000),
	('spell.bloody_shock_wave.description', 'enUS',
	 'A wave of ruin rolls out from you to the chosen ground, tearing everything in its path for {damage_min} to {damage_max} damage and breaking hardest at the far end. It cannot be bought, only found.',
	 strftime('%s', 'now') * 1000),

	('spell.chill_wind.name', 'enUS', 'Chill Wind', strftime('%s', 'now') * 1000),
	('spell.chill_wind.description', 'enUS',
	 'A killing wind crosses the chosen ground, dealing {damage_min} to {damage_max} damage to everything within two paces and chilling those it strikes for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.ice_strike.name', 'enUS', 'Ice Strike', strftime('%s', 'now') * 1000),
	('spell.ice_strike.description', 'enUS',
	 'Ice drives up out of the chosen ground for {damage_min} to {damage_max} damage, holding those it catches fast for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_chill_wind.name', 'enUS', 'Mass Chill Wind', strftime('%s', 'now') * 1000),
	('spell.mass_chill_wind.description', 'enUS',
	 'The deeper cold, dealing {damage_min} to {damage_max} damage across the chosen ground and freezing what it touches for {status_duration} - longer than any other art can hold a body still.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_ice_strike.name', 'enUS', 'Mass Ice Strike', strftime('%s', 'now') * 1000),
	('spell.mass_ice_strike.description', 'enUS',
	 'A field of ice erupts from the chosen ground for {damage_min} to {damage_max} damage, and what survives it stands frozen for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.poison.name', 'enUS', 'Poison', strftime('%s', 'now') * 1000),
	('spell.poison.description', 'enUS',
	 'Sickens a single foe. The venom bites again every few moments over {status_duration}, and though it will bring a body to the edge it never quite finishes the work.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_poison.name', 'enUS', 'Mass Poison', strftime('%s', 'now') * 1000),
	('spell.mass_poison.description', 'enUS',
	 'A far fouler venom than the lesser art brews, biting several times harder over the same {status_duration}. It too stops short of killing.',
	 strftime('%s', 'now') * 1000),

	('spell.cure.name', 'enUS', 'Cure', strftime('%s', 'now') * 1000),
	('spell.cure.description', 'enUS',
	 'Draws the venom out of yourself or an ally, ending a poisoning outright.',
	 strftime('%s', 'now') * 1000),

	('spell.cancellation.name', 'enUS', 'Cancellation', strftime('%s', 'now') * 1000),
	('spell.cancellation.description', 'enUS',
	 'Unpicks the weave around a foe, stripping away the wards and the chill that hold them - though it has no answer for poison, which must be drawn out rather than dispelled.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
