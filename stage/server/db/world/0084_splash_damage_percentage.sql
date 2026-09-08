-- release: 0.1.1-alpha
-- world.db schema v84: A DAMAGE OUTCOME NOW SAYS WHAT ITS IMPACT TILE IS WORTH AND WHAT THE TILES AROUND
-- IT ARE WORTH. One column is added to `spell_outcomes`; Lightning Bolt loses the damage it dealt along
-- its bolt; and the nine spells that modelled their splash as a SECOND overlapping outcome collapse into
-- one row that carries both halves. No table is created or dropped and no column is renamed. Outside the
-- new column's backfill, a statement in this file reaches exactly 22 rows of `spell_outcomes` (10 deleted,
-- 12 updated), 5 rows of `spells` and 5 rows of `localization`, and section 12 names every one of them.
--
-- WHY. User, 2026-09-07, in three sentences that are quoted entire because every judgement below is
-- traceable to one of them:
--
--     "we need to be able to specify what is splash damage and what is direct damage. At this time, all
--      spells that should have splash damage, should have a single tile as direct damage and a 1 tile
--      radius for splash damage at 50%."
--
--     "Each 'strike' i.e. each beat, should have a single tile of base damage, except for line damage
--      spells. With splash damage if specified."
--
--     "by default splash damage should offer 50% of base damage"
--
-- and separately, on the one spell that loses a whole outcome:
--
--     "Lightning Bolt doesn't have damage along it's bolt, only at impact."
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE RULE, AND THE ONE SENTENCE THAT DECIDES WHICH ROWS IT APPLIES TO.
--
-- Within a single damage outcome the IMPACT TILE pays 100% and every other tile inside `radius` pays
-- `splash_damage_pct`% of the same roll. What counts as the impact tile depends on the outcome's shape,
-- and there are exactly three answers:
--
--   - a MULTI-STRIKE outcome: each strike's OWN tile, so a volley has as many impact tiles as it has
--     strikes and they may collide;
--   - a SINGLE-STRIKE outcome: the aim tile;
--   - a `line_caster_to_target` outcome: every tile of the WALKED Bresenham path, and only those - the
--     `spells.line_width_tiles` arms beside it are splash, not path (section 9).
--
-- THE SENTENCE A FUTURE READER WILL NEED, because it is NOT derivable from the numbers in this file
-- and it is the whole reason three rows below keep 100 while eighteen take a 50 that bites (PM relaying
-- the user, 2026-09-07):
--
--     A radius that is an EXTENT - a wind, a storm's destination bloom - stays whole at 100.
--     A radius that is a BLAST around an impact takes 50.
--
-- Only Blizzard's CORRIDOR ring is a blast, because Blizzard's impact is the line itself. Blizzard's
-- destination bloom, Chill Wind and Mass Chill Wind are extents: every tile of them IS the effect, at
-- full strength, and halving their outer ring would be a different spell wearing the same name. The user
-- ruled on those in as many words - "Chill winds keep 100 and their radius", then "Blizzard o3 keeps 100
-- as well" - so section 8 is a record of a decision, not an argument for one.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE COLUMN, AND WHY ITS DEFAULT DOES THE SEEDING RATHER THAN A ROW-BY-ROW UPDATE.
--
--     splash_damage_pct INTEGER NOT NULL DEFAULT 50 CHECK (splash_damage_pct BETWEEN 0 AND 100)
--
-- The name, type, default and bound were agreed with the server agent BEFORE this file was written; its
-- resolver is being built against this exact spelling and requires world.db >= 84.
--
-- `DEFAULT 50` IS THE USER'S OWN DEFAULT ("by default splash damage should offer 50% of base damage"), so
-- the ALTER's backfill IS the seeding for every row that should be 50 - all fifty-eight existing rows take
-- it, and the only statements below are for the rows that must NOT be 50. That is deliberate and it is the
-- honest shape of the change: writing fifty explicit `SET splash_damage_pct = 50` statements would state
-- the same value twice and invite a later reader to wonder which one was load-bearing. The full ledger of
-- where every row ends up is section 12; the statements cover only the exceptions.
--
-- IT ALSO MEANS A NEW OUTCOME AUTHORED WITHOUT NAMING THE COLUMN GETS THE USER'S RULE FOR FREE, which is
-- the point of a default and the reason the inert rows in section 3 are left at 50 rather than tidied to
-- 100: the day somebody gives one of them a radius, it splashes at 50 without a second migration.
--
-- 100 THEREFORE MEANS SOMETHING AND 50 SOMETIMES MEANS NOTHING, so "which outcomes actually split impact
-- from splash" is not `splash_damage_pct < 100` - that returns forty-five rows, mostly noise. Nor is it
-- `kind = 1 AND radius > 0 AND splash_damage_pct < 100`: that returns 17 and MISSES Bloody Shock Wave's
-- corridor, which splashes at radius 0 because it has arms (section 3D). The honest predicate needs the
-- corridor case spelled out:
--
--     kind = 1 AND splash_damage_pct < 100
--       AND (radius > 0
--            OR (target = 5 AND (SELECT line_width_tiles FROM spells s
--                                 WHERE s.outcome_set_id = spell_outcomes.set_id) > 0))
--
-- which returns the eighteen rows section 12 lists. That it takes a join to ask is a property of the
-- schema, not of this file: the footprint of a corridor row lives in two tables.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. WHERE THE COLUMN IS INERT - CONFIRMED AGAINST THE CODE, NOT ASSUMED.
--
-- A. EVERY OUTCOME AT radius 0, FOR THE FOUR NON-LINE TARGETS. `world_runtime::collect_outcome_tiles`
--    pushes exactly one tile for `caster`, `target_entity` and `target_tile`, and for the two area targets
--    it walks a rectangle of half-extent `radius`, which at 0 is that one tile. One tile is the impact
--    tile, so there is no second tile for a percentage to reach. FIVE damage rows are in this state
--    after this file - magic_missile o1, mass_fire_strike o1, triple_energy_bolt o1, blizzard o4 and
--    ice_strike o1 - and none of them changes behaviour. The sixth radius-0 damage row is Bloody Shock
--    Wave's corridor, which is target 5 and is the subject of D.
--
-- B. EVERY OUTCOME OF A KIND OTHER THAN 1 - twenty-two rows. The column is a DAMAGE percentage and no
--    other kind carries a magnitude that could be scaled by it. Notably the four apply_status rows at
--    radius 2 - Chill Wind o2, Ice Strike o2, Mass Chill Wind o2, Mass Ice Strike o2 - carry the
--    backfilled 50 and are NOT touched. THE FREEZE IS NOT HALVED ON THE RING; there is no such thing as
--    half a status, and a reader comparing one of those rows to the damage row beside it must not
--    conclude otherwise.
--
-- C. A MULTI-STRIKE OUTCOME AT radius 0. `world_runtime::collect_strike_footprint` walks
--    `strike.tile +/- splash_radius`, which at 0 is the strike's own tile - all of them impact tiles. Ice
--    Strike o1 (21 strikes, scatter 2, radius 0) is the only such row and it is unchanged.
--
-- D. A CORRIDOR AT radius 0 IS *NOT* INERT, AND AN EARLIER DRAFT OF THIS HEADER SAID IT WAS. The claim
--    was that the four `spells.line_width_tiles` arms are PATH WIDTH rather than splash and so lie
--    outside the column's reach. THE SERVER AGENT CHECKED IT AGAINST THE RESOLVER THEY WERE WRITING AND
--    IT IS FALSE: in `world_runtime::collect_line_tiles` the splash square degenerates to the spine tile
--    at radius 0, but the arm loop then runs 1..line_width_tiles and paints four tiles per step that are
--    OFF the walked line - and the shipped rule is that anything off the walked line is splash,
--    whatever put it there. So the column bites.
--
--    THE HALVING IS INTENDED AND THE USER RULED IT SO, on the sentence "those are line damage attacks,
--    which means they should have a line of direct damage instead of a single tile": the line is direct,
--    everything beside it is splash. Bloody Shock Wave o1 is the one row in this state and its seeding
--    does not change - it keeps the default 50 - but its BEHAVIOUR does, and section 9 carries the
--    number.
--
--    THE CORRECT RULE, which is what a reader should carry away: a radius-0 outcome is inert only if it
--    is not a corridor, or is a corridor with `line_width_tiles` 0.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. PART ONE: LIGHTNING BOLT LOSES THE DAMAGE ALONG ITS BOLT.
--
-- The spell carried three damage outcomes and the first of them dealt 4..8+6 down the whole corridor:
--
--   ordinal 1   line_caster_to_target   radius 0   4..8+6     <- DELETED: the bolt is a picture
--   ordinal 2   area_around_target      radius 2   4..8+6     <- folded into the impact by section 6
--   ordinal 3   target_tile             radius 0   4..20+18   <- the impact, and now the whole spell
--
-- THE USER'S SENTENCE IS ABOUT WHAT THE ART DEPICTS, not about tuning: the bolt is drawn travelling and
-- the damage was following the drawing. Bloody Shock Wave and Blizzard KEEP their corridor damage and are
-- untouched by this section - they are line attacks, the user named them as such, and the rule in
-- section 1 exempts them by name ("except for line damage spells").
--
-- THE SURVIVOR IS RENUMBERED TO ordinal 1, and that is not tidying. `ordinal` is how a migration NAMES an
-- outcome without depending on an id - 0064 selected the wards with a bare `ordinal = 1` - and a set whose
-- ordinals start at 3 makes that idiom silently select nothing. This is the same reasoning 0079 recorded
-- when it renumbered Cancellation's four survivors, and it is repeated rather than cross-referenced
-- because the next author will be reading whichever file they happened to open.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. PART TWO A: THE SEVEN MULTI-STRIKE OUTCOMES. THEY TAKE THE DEFAULT 50 AND NOTHING ELSE.
--
-- These pay their FULL magnitude on every tile of every strike's square today. They are the user's actual
-- ask and they need no statement in this file - the ALTER's default is their new value.
--
-- WHAT IT COSTS A TARGET STANDING ON THE ANCHOR, computed rather than guessed. A strike scatters uniformly
-- over the (2S+1)^2 square (`world_runtime::roll_strike_points`) and then paints a square of half-extent R
-- around wherever it landed, so the anchor tile is reached by a strike with probability
-- p = ((2*min(S,R)+1) / (2S+1))^2 and is that strike's OWN tile with probability 1/(2S+1)^2. Expected
-- damage on the anchor is therefore N * E * [ 1/(2S+1)^2 + (p - 1/(2S+1)^2) * pct ], and the ratio to
-- today collapses to a single closed form that explains the whole column below:
--
--     new / old  =  0.5 + 0.5 / (2*min(S,R)+1)^2
--
-- E is the midpoint of the range plus the bonus, at MAG 0 (`world_runtime::roll_outcome_magnitude` scales
-- only the roll, never the bonus, so a higher MAG moves both figures together and the ratio drifts only
-- slightly). All seven spells carry hit caps 0/0/0 except Mass Ice Strike, whose
-- max_hits_per_target_per_strike of 2 cannot bind here - one strike paints one tile per target.
--
--   spell                   N   S   R      E    today   after   ratio
--   ---------------------  --  --  --  -----   ------  ------   ------
--   energy_strike           8   1   1    5.5     44.0    24.4    55.6%
--   lightning_strike        6   1   1    7.5     45.0    25.0    55.6%
--   mass_fire_strike (o2)   3   1   1   18.5     55.5    30.8    55.6%
--   mass_ice_strike        33   2   1    4.5     53.5    29.7    55.6%
--   mass_lightning_arrow    5   0   1    7.5     37.5    37.5   100.0%   <- see below
--   mass_magic_missile      8   1   1    7.5     60.0    33.3    55.6%
--   triple_energy_bolt(o2)  3   1   1    5.5     16.5     9.2    55.6%
--
-- IT IS 55.6% AND NOT 50%, on six of the seven, because one strike in nine lands ON the anchor and pays
-- full price. That is the rule working, not a rounding error: min(S,R) is 1 for all six, so the closed
-- form gives 0.5 + 0.5/9 = 5/9 whether the scatter is 1 (Energy Strike) or 2 (Mass Ice Strike).
--
-- MASS LIGHTNING ARROW IS UNAFFECTED ON THE ANCHOR, CONFIRMED RATHER THAN ASSUMED. Its scatter_radius is
-- 0, so `world_runtime::roll_strike_points` rolls range(-0, 0) twice and every one of its five strikes
-- lands on the anchor tile itself. min(S,R) is 0, the closed form gives 0.5 + 0.5/1 = 1.0, and a target on
-- the anchor keeps all 37.5. Only its eight ring tiles halve, from 37.5 to 18.75 - which is precisely the
-- shape the user asked for on this spell ("multiple hits on a single tile but spread damage as well").
--
-- ---------------------------------------------------------------------------------------------------
-- 6. PART TWO B: THE NINE THAT COLLAPSE - AND THE PREMISE THAT DID NOT HOLD FOR SIX OF THEM.
--
-- Nine spells modelled splash as a SECOND damage outcome whose rectangle overlaps the first. The rule in
-- section 1 says one row carries both halves, so the direct row takes `radius 1` and the default 50, and
-- the separate splash row is deleted.
--
-- THE PLANNING NOTE FOR THIS FILE ASSERTED THAT ALL NINE SPLASH ROWS WERE ALREADY HAND-REDUCED. Read off
-- the live world.db (user_version 82, opened with its -wal present) that is true of THREE of them. On the
-- other six the splash row's magnitude triple is BYTE-IDENTICAL to the direct row's:
--
--   spell               direct       splash o2    the splash row is
--   -----------------   ----------   ----------   -----------------
--   energy_bolt         2..8+1       2..8+1       A FULL-STRENGTH COPY
--   fire_ball           2..12+2      2..12+2      A FULL-STRENGTH COPY
--   fire_strike         2..16+3      2..16+3      A FULL-STRENGTH COPY
--   lightning           2..14+6      2..14+6      A FULL-STRENGTH COPY
--   lightning_arrow     2..10+5      2..10+5      A FULL-STRENGTH COPY
--   tremor              3..12+3      3..12+3      A FULL-STRENGTH COPY
--   lightning_bolt      4..20+18     4..8+6       hand-reduced
--   meteor_strike       4..48+18     3..36+0      hand-reduced
--   bloody_shock_wave   5..40+20     5..20+9      hand-reduced
--
-- THAT MATTERS BECAUSE THE SPLASH RECTANGLE INCLUDES THE AIM TILE. On those six the centre pays the base
-- roll TWICE today - which is the exact thing the user's second sentence forbids ("each beat should have a
-- SINGLE tile of base damage") - so the collapse is a DOUBLE-DIP CORRECTION on six spells and a re-banding
-- on three. The 50% the centre loses was never authored; it is an artefact of modelling splash as an
-- overlapping outcome, and it is recorded here so a later reader does not mistake it for a nerf that
-- someone chose.
--
-- BEFORE AND AFTER, expected damage at MAG 0, by distance from the aim tile. Every one of the nine carries
-- hit caps 0/0/0, so nothing below is clipped by `world_runtime::apply_spell_beat`:
--
--   spell               E_dir  E_spl  R |  ctr now -> aft |  d1 now -> aft |  d2 now -> aft
--   -----------------   -----  -----  - |  -------------- |  -------------- |  --------------
--   energy_bolt           6.0    6.0  1 |   12.0 ->  6.0  |    6.0 ->  3.0  |     -   ->  -
--   fire_ball             9.0    9.0  2 |   18.0 ->  9.0  |    9.0 ->  4.5  |    9.0 ->  0.0
--   fire_strike          12.0   12.0  2 |   24.0 -> 12.0  |   12.0 ->  6.0  |   12.0 ->  0.0
--   lightning            14.0   14.0  1 |   28.0 -> 14.0  |   14.0 ->  7.0  |     -   ->  -
--   lightning_arrow      11.0   11.0  1 |   22.0 -> 11.0  |   11.0 ->  5.5  |     -   ->  -
--   lightning_bolt       30.0   12.0  2 |   42.0 -> 30.0  |   12.0 -> 15.0  |   12.0 ->  0.0
--   meteor_strike        44.0   19.5  1 |   63.5 -> 44.0  |   19.5 -> 22.0  |     -   ->  -
--   tremor               10.5   10.5  2 |   21.0 -> 10.5  |   10.5 ->  5.2  |   10.5 ->  0.0
--   bloody_shock_wave    42.5   21.5  2 |   64.0 -> 42.5  |   21.5 -> 21.2  |   21.5 ->  0.0
--
-- THE THREE HAND-REDUCED ONES VALIDATE THE RULE, which is the strongest evidence in this file that half
-- the direct roll is the right number. Their splash bands were tuned by hand against no rule at all, and
-- half the direct roll lands within a quarter of every one of them: Meteor Strike's ring goes 19.5 -> 22.0
-- (+13%) and its whole 3x3 total lands at 100.2% of today; Bloody Shock Wave's ring moves -1%; Lightning
-- Bolt's ring GAINS 25%, because its hand-authored band sat below half. Two spells therefore come out of
-- this file with a STRONGER splash than they went in with.
--
-- FIVE SPELLS SHRINK FROM radius 2 TO radius 1 - fire_ball, fire_strike, tremor, lightning_bolt,
-- bloody_shock_wave - because the user's first sentence says "a 1 tile radius for splash damage" without
-- an exception. Their outer ring is not halved, it is GONE, and their total damage summed over the old
-- 5x5 lands at 19%, 19%, 19%, 45% and 37% of today. That is by far the largest effect in this file and it
-- was put to the user with these figures before the file was written.
--
-- THE DIRECT ROWS ALSO CHANGE `target`, FROM target_entity OR target_tile TO area_around_target, and that
-- is a mechanical requirement rather than a semantic one: `world_runtime::collect_outcome_tiles` reads
-- `radius` for the two area targets ONLY, and pushes a bare single tile for the other two, so a direct row
-- left at target_entity would carry a radius nothing reads. For a DAMAGE outcome the three are otherwise
-- identical - all three resolve to the aim tile and the same occupant sweep runs over it - and the only
-- site in the server that treats target_entity specially is the create_item grant, which is kind 8. The
-- cast still requires an entity where it did before; that is `spells.target_kind`, and this file does not
-- touch it.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. WHAT SECTION 6 HANDS TO THE SERVER AND CANNOT FIX ITSELF: grants_experience.
--
-- The schema records the 1999 rule on that column - experience "for the AIMED roll only and never for
-- splash" - and TODAY THAT RULE IS ENFORCED BY THE TABLE'S SHAPE rather than by any code: the direct row
-- carries grants_experience 1 and the separate splash row carries 0, so splash tiles cannot pay experience
-- because they belong to a different row. Collapsing the pairs destroys that guarantee. One row with
-- grants_experience 1 now covers nine tiles, and unless the resolver gates experience on "this application
-- landed on the impact tile", every splash tile begins paying it the moment this file applies.
--
-- THIS IS A REGRESSION THAT SHIPS WITH THIS MIGRATION AND IS FIXABLE ONLY IN THE SERVER'S HALF. It was
-- sent to the server agent at priority stop, alongside the migration number, before this file was written.
-- It is repeated here because a migration that quietly removes an invariant it cannot restore owes the
-- next reader an explanation of where the invariant went.
--
-- THE GATE THIS FILE ASKED FOR WAS THE WRONG ONE, and the record is more useful than the request. SQL
-- asked for "grant only on the impact tile". The server agent checked that against the live catalogue and
-- refused it: NINE damage outcomes carry grants_experience 1 with no direct sibling at all - chill_wind
-- o1, mass_chill_wind o1, energy_strike o1, lightning_strike o1, mass_ice_strike o1, mass_lightning_arrow
-- o1, mass_magic_missile o1, lightning_bolt o2 and ice_strike o1 - so an impact-tile gate would have paid
-- experience only for a kill on the exact aim tile and Chill Wind would have paid almost nothing.
--
-- WHAT SHIPPED IS `direct || splash_damage_pct == 100`: you are paid for a kill you took the FULL payload
-- for. It fixes exactly the nine rows this file collapses, leaves the whole-area spells of section 8
-- paying everywhere, and is a strict no-op on the database as it stood before this file, because no row
-- authored a falloff until now. THE COLUMN IS THEREFORE PART OF THE EXPERIENCE RULE and not only of the
-- damage rule: seeding a row below 100 silently stops its splash tiles paying experience. That is correct
-- and intended, and it is stated here because nothing in the column's NAME says so.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. PART TWO C: THE FOUR WHOLE-AREA ROWS, RULED BY THE USER.
--
--   blizzard        o1  the corridor      50   radius 1 unchanged   the line is direct, its ring is splash
--   blizzard        o3  the destination  100   radius 1 unchanged   an extent, not a blast
--   chill_wind      o1                   100   radius 2 unchanged   a wind is not a splash
--   mass_chill_wind o1                   100   radius 2 unchanged   a wind is not a splash
--
-- WHAT SEEDING THEM 50 WOULD HAVE COST, so the ruling is legible as a choice: Chill Wind and Mass Chill
-- Wind cover a 5x5, so one tile at 100% and twenty-four at 50% is 52% of today's area damage; shrinking
-- them to radius 1 as well would have taken them to 20%, an 80% cut to a spell nobody asked to change.
-- Their apply_status rows are radius 2 and are not touched, so a shrink would also have left a ring of
-- tiles that freeze without taking damage.
--
-- BLIZZARD o1 AT 50 NEXT TO o3 AT 100 IS COHERENT, checked rather than waved through, because the two rows
-- carry an IDENTICAL magnitude (7..56+16) and a reader will notice they now diverge. As the storm sweeps
-- the corridor the ring beside the spine takes half; at the destination the whole 3x3 takes full and the
-- aimed tile takes o4 on top. That reads as a travelling spell that lands, which is what Blizzard is.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. THE TWO CORRIDORS, AND THE SETTLED RULE FOR WHAT A LINE OUTCOME'S IMPACT SET IS.
--
-- THE RULE, as the server agent implemented it and confirmed back: THE WALKED LINE IS DIRECT AND EVERY
-- TILE OFF IT IS SPLASH, whichever column put that tile in the footprint. `spell_outcomes.radius` and
-- `spells.line_width_tiles` are two ways of widening one corridor and neither of them widens the PATH.
-- One sentence, no asymmetry, and it settles both rows without either of them being a special case.
--
-- BOTH CORRIDORS THEREFORE SPLASH, INCLUDING THE ONE AT radius 0 (section 3D). Per Bresenham step, at
-- MAG 0, with the spine tile paying full and every other tile of the step paying half:
--
--   spell               R   width   tiles/step    today     after    ratio   spine   others
--   -----------------   -   -----   ----------   ------    ------    -----   -----   -----------
--   blizzard      o1    1     1        9 (3x3)    427.5     237.5    55.6%    47.5   47.5 -> 23.75
--   bloody_shock_wave   0     1        5 (plus)   107.5      64.5    60.0%    21.5   21.5 -> 10.75
--   o1
--
-- A TARGET STANDING ON THE WALKED LINE TAKES EXACTLY WHAT IT TOOK BEFORE - 47.5 and 21.5 per step. Only
-- a target standing beside the line loses half. Blizzard walks steps 2..13 and Bloody Shock Wave 2..9,
-- so the corridor totals fall to 55.6% and 60.0% of today respectively.
--
-- BLIZZARD'S ARMS ARE ABSORBED RATHER THAN PAINTED, which is why its per-step footprint is a plain 3x3
-- and not a 3x3 plus four spurs: the arm loop starts at splash + 1, so at radius 1 the four
-- `line_width_tiles` arms are already inside the splash square. That changes which line of code puts
-- those tiles down and changes nothing about what they are worth.
--
-- THE OTHER QUESTION THIS FILE PUT TO THE SERVER IS ALSO SETTLED: the percentage scales the RESOLVED
-- DAMAGE, not the roll alone - `splash_damage_pct` multiplies the whole return of
-- `world_runtime::roll_outcome_magnitude`, which is the scaled roll PLUS `magnitude_bonus`. Every figure
-- in this file is computed on that reading, so Meteor Strike's splash tile pays 22 and not 31.
--
-- THE ARGUMENT THAT DECIDED IT IS WORTH KEEPING, because `magnitude_bonus` is documented as a floor the
-- stat must not multiply and that wording invites the opposite conclusion: consider
-- `splash_damage_pct 0`. Under the roll-only reading a "no splash damage" tile would still pay Meteor
-- Strike's full +18 bonus, which is not what zero can possibly mean. The bonus is protected from the
-- CASTER'S STAT - that is about power scaling - and not from spatial falloff, which is a different axis.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. THE CLIENT'S GROUND PREVIEW, WHICH IS A DIFFERENT AUTHORITY AND MOVES WITH THE FOOTPRINT.
--
-- `spells.area_x_tiles` / `area_y_tiles` are the CLIENT's ground marker and are never read by
-- `world_runtime::collect_outcome_tiles` (spells.md 4.32). They are nonetheless a HALF-EXTENT on the same
-- scale as `radius`, and across every spell in this table they currently agree with the damage footprint.
-- The five spells whose splash shrinks from 2 to 1 carry 2,2 there, so leaving them alone would paint a
-- 5x5 marker over a 3x3 blast on every cast. They are set to 1,1 in section 6 of the statements.
--
-- THIS IS THE ONE CHANGE IN THIS FILE THAT NO AGENT ASKED FOR. It is the SQL agent's own reading, it is a
-- single UPDATE to reverse, and it is kept in its own statement block so that reversing it touches nothing
-- else. The PM was told before the file was written; the client agent has no channel to SQL and learns of
-- it through the report.
--
-- ---------------------------------------------------------------------------------------------------
-- 11. FIVE DESCRIPTIONS BECOME FALSE THE MOMENT THE STATEMENTS ABOVE RUN, AND THREE MORE WERE ALREADY.
--
-- Server-authored content is what a player reads to learn what a spell does, so it moves in the same
-- migration as the behaviour it describes - the rule 0064, 0077 and 0079 all followed. Four descriptions
-- are falsified by this file and one was already false about the same sentence this file rewrites:
--
--   lightning_bolt   "damage to everything in its path"       the path damage is deleted by section 4
--   energy_bolt      "catches everything beside it for as     the splash is now HALF as much, not as
--                     much again"                             much again - the sentence inverts
--   fire_ball        "for two paces around them"              the blast is one pace after section 6
--   tremor           "the ground heaves for two paces"        the blast is one pace after section 6
--   meteor_strike    "within two paces of where it lands"     ALREADY FALSE: its splash row is radius 1
--                                                             and has been since 0071. Fixed here because
--                                                             this file rewrites that exact clause anyway.
--
-- THE NEW PROSE TEACHES THE RULE rather than restating a number, so it survives the next tuning pass: all
-- five now say "a pace around them ... for half as much", which is section 1 in a sentence a player reads.
--
-- fire_strike IS DELIBERATELY LEFT ALONE. "Washes out across everything standing near them" carries no
-- number and no strength claim, so it is still true at radius 1 - and rewriting a true sentence to match
-- its four siblings is a change this file cannot justify.
--
-- THREE PRE-EXISTING ERRORS FOUND AND DELIBERATELY NOT FIXED HERE, because they are about EXTENT and this
-- file does not change the extent of any of the three. Reported to the PM for a follow-up:
--
--   energy_strike        "within two paces"    scatter 1, radius 1 -> the damaged box is ONE pace
--   lightning_strike     "within two paces"    scatter 1, radius 1 -> the damaged box is ONE pace
--   mass_magic_missile   "within three paces"  scatter 1, radius 1 -> the damaged box is ONE pace,
--                                              stale since the spell was cut to 3x3
--
-- ---------------------------------------------------------------------------------------------------
-- 12. THE FULL LEDGER, so the acceptance diff is checkable against numbers rather than against a
-- description. Every figure below was read back off a copy of the live database with this file applied.
--
--     rows in spell_outcomes before                   58
--     rows deleted                                    10   (the 9 splash rows of section 6,
--                                                           plus lightning_bolt's line row, section 4)
--     rows in spell_outcomes after                    48
--
--     splash_damage_pct = 100                          3   blizzard o3, chill_wind o1, mass_chill_wind o1
--     splash_damage_pct = 50 AND IT BITES             18   the 7 multi-strike rows of section 5,
--                                                           the 9 collapsed direct rows of section 6,
--                                                           blizzard o1, bloody_shock_wave o1
--     splash_damage_pct = 50 AND INERT                27   5 radius-0 damage rows + 22 rows of a kind
--                                                           other than 1, per section 3
--                                                     --
--                                                     48   balances
--
--   Cross-checked the other way: 26 damage rows after this file, 20 of them with a radius (17 at 50 and
--   3 at 100) and 6 without; 26 + 22 non-damage = 48.
--
--   BLOODY SHOCK WAVE o1 IS THE ROW THAT MAKES "BITES" AND "radius > 0" DIFFERENT SETS. It is radius 0
--   and it bites, because it is a corridor with arms (sections 3D and 9). So the 18 above is NOT
--   `kind = 1 AND radius > 0 AND splash_damage_pct < 100`, which returns 17 and misses it.
--
-- ROWS THAT MOVE IN ANY OTHER COLUMN: nine (`target`, `radius`), two of those nine again (`ordinal`), five
-- rows of `spells` (`area_x_tiles`, `area_y_tiles`) and five rows of `localization`. Nothing else in
-- world.db differs, and that is the acceptance test rather than a claim: apply to a copy, diff every row
-- of every table, and account for each one that moved.
--
-- ---------------------------------------------------------------------------------------------------
-- 13. RE-RUNNABLE, AND WHY THE DELETE CANNOT EAT A SURVIVOR ON A SECOND PASS.
--
-- Every statement is keyed on a spell name plus a property that the statement itself destroys or leaves
-- alone, so a second application is a no-op rather than damage. The one that needed care is section 3 of
-- the statements: after the collapse a surviving direct row IS an `area_around_target` damage row at
-- radius 1, which is what the deleted splash rows looked like. IT IS DISTINGUISHED BY
-- grants_experience, which is 1 on every survivor and 0 on every row the DELETE removes, and which no
-- statement in this file changes. The predicate can therefore never match a survivor, on this pass or
-- any later one.
--
-- The predicate `kind = 1 AND target = 3 AND grants_experience = 0 AND emits_beats = 0 AND
-- strike_count = 1` was run against the whole live table and returns EXACTLY the nine intended rows and
-- nothing else - not Blizzard o3 (emits_beats 1), not Bloody Shock Wave's corridor (target 5), not any
-- multi-strike row (strike_count > 1). The spell-name list is kept anyway: either half alone would be
-- correct today, and two independent keys are what makes that still true after the next author adds a
-- spell.
--
-- ORDER IS LOAD-BEARING IN ONE PLACE. Section 4's renumber must run AFTER section 3's delete, or Bloody
-- Shock Wave's direct row would be moved to ordinal 2 while a row still occupied it. The statements are
-- in that order and must stay in it.
--
-- ---------------------------------------------------------------------------------------------------
-- 14. CITATIONS ARE BY FUNCTION NAME, NEVER BY LINE NUMBER. Every reference above names
-- `world_runtime::<function>`. The server agent was editing world_runtime.cpp while this file was being
-- written and the line numbers moved by 24 between two reads of the same function an hour apart; 0079's
-- `spell_service.cpp:487` no longer points at what it described. A function name survives the edit.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE COLUMN. Section 2. The default is the seeding: all fifty-eight existing rows take 50, and only
-- the exceptions get a statement.

ALTER TABLE spell_outcomes ADD COLUMN splash_damage_pct INTEGER NOT NULL DEFAULT 50
	CHECK (splash_damage_pct BETWEEN 0 AND 100);

-- ---------------------------------------------------------------------------------------------------
-- 2. LIGHTNING BOLT'S BOLT STOPS DEALING DAMAGE. Section 4. Keyed on the spell's own outcome set, the
-- damage kind and the line target, so it names the one row it means and cannot reach Blizzard's or Bloody
-- Shock Wave's corridors, which live in different sets and are deliberately kept.

DELETE FROM spell_outcomes
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_bolt')
  AND kind = 1
  AND target = 5;

-- ---------------------------------------------------------------------------------------------------
-- 3. THE NINE SPLASH ROWS GO. Section 6, and section 13 for why this cannot bite a survivor. Runs BEFORE
-- the direct rows are updated, so the two never look alike at any point during the migration.

DELETE FROM spell_outcomes
WHERE set_id IN (SELECT outcome_set_id FROM spells WHERE spell_name IN (
		'energy_bolt', 'fire_ball', 'fire_strike', 'lightning', 'lightning_arrow',
		'lightning_bolt', 'meteor_strike', 'tremor', 'bloody_shock_wave'))
  AND kind = 1
  AND target = 3
  AND grants_experience = 0
  AND emits_beats = 0
  AND strike_count = 1;

-- ---------------------------------------------------------------------------------------------------
-- 4. THE NINE DIRECT ROWS TAKE THE SPLASH ONTO THEMSELVES. Section 6. `target` moves to
-- area_around_target because that is the only target `world_runtime::collect_outcome_tiles` reads a radius
-- for; `radius` becomes 1 per the user's "a 1 tile radius for splash damage"; and splash_damage_pct is
-- named explicitly here even though 50 is already the default, because on THESE rows it is a decision
-- rather than a fallback and a later reader must not have to infer it from the ALTER.
--
-- grants_experience is the key and is not written, so this statement stays idempotent and stays distinct
-- from the DELETE above.

UPDATE spell_outcomes
SET target = 3,
	radius = 1,
	splash_damage_pct = 50
WHERE set_id IN (SELECT outcome_set_id FROM spells WHERE spell_name IN (
		'energy_bolt', 'fire_ball', 'fire_strike', 'lightning', 'lightning_arrow',
		'lightning_bolt', 'meteor_strike', 'tremor', 'bloody_shock_wave'))
  AND kind = 1
  AND grants_experience = 1;

-- ---------------------------------------------------------------------------------------------------
-- 5. THE TWO SETS THAT LOST A ROW ABOVE THEM CLOSE THE GAP. Section 4. Written as two explicit statements
-- keyed on the surviving row's grants_experience rather than as arithmetic on `ordinal`: the arithmetic
-- form is not idempotent, and these say plainly which row ends up where. Lightning Bolt lost ordinals 1
-- and 2 and its impact becomes 1; Bloody Shock Wave kept its corridor at 1, lost 2, and its impact
-- becomes 2. MUST RUN AFTER STATEMENT 3.

UPDATE spell_outcomes SET ordinal = 1
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_bolt')
  AND kind = 1 AND grants_experience = 1;

UPDATE spell_outcomes SET ordinal = 2
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'bloody_shock_wave')
  AND kind = 1 AND grants_experience = 1;

-- ---------------------------------------------------------------------------------------------------
-- 6. THE THREE EXTENTS KEEP THEIR FULL STRENGTH. Section 8, ruled by the user. Blizzard is keyed on
-- `target = 3` so it names the destination bloom and leaves the corridor (target 5) at the default 50 and
-- the aimed tile (target 2) inert; the two winds have one damage row each.

UPDATE spell_outcomes
SET splash_damage_pct = 100
WHERE kind = 1
  AND (
		(set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'blizzard') AND target = 3)
		OR set_id IN (SELECT outcome_set_id FROM spells WHERE spell_name IN ('chill_wind', 'mass_chill_wind'))
  );

-- ---------------------------------------------------------------------------------------------------
-- 7. THE CLIENT'S GROUND MARKER FOLLOWS THE FOOTPRINT IT DRAWS. Section 10. Kept in its own block so that
-- reversing it - if the client agent finds these columns mean something else - touches nothing above.

UPDATE spells
SET area_x_tiles = 1,
	area_y_tiles = 1
WHERE spell_name IN ('fire_ball', 'fire_strike', 'tremor', 'lightning_bolt', 'bloody_shock_wave');

-- ---------------------------------------------------------------------------------------------------
-- 8. THE FIVE DESCRIPTIONS THAT NO LONGER DESCRIBE THE SPELL. Section 11. Each carries {damage_min} /
-- {damage_max}, which the tooltip projection fills from the spell's damage outcomes - so the numbers a
-- player reads move with the rows above without any of this prose naming one.

UPDATE localization
SET text = 'Earths a bolt of lightning on the chosen ground for {damage_min} to {damage_max} damage, and everything a pace around it takes half as much. The channel it travels is light and nothing more; it harms nothing on the way.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.lightning_bolt.description';

UPDATE localization
SET text = 'Hurls a bolt of crackling energy at a single foe for {damage_min} to {damage_max} damage, and the discharge catches everything a pace around them for half as much.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.energy_bolt.description';

UPDATE localization
SET text = 'Throws a ball of fire that bursts on a single foe for {damage_min} to {damage_max} damage, the blast scorching everything a pace around them for half as much.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.fire_ball.description';

UPDATE localization
SET text = 'Shakes the earth under a foe for {damage_min} to {damage_max} damage, and the ground heaves a pace around them for half as much.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.tremor.description';

UPDATE localization
SET text = 'Pulls a burning stone out of the heavens onto the chosen ground for {damage_min} to {damage_max} damage, the impact throwing fire a pace in every direction for half as much.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.meteor_strike.description';
