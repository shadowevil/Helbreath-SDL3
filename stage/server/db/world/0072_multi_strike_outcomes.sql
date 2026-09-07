-- release: 0.1.1-alpha
-- world.db schema v72: MULTI-STRIKE. `spell_outcomes` gains `strike_count` and `scatter_radius`, and four
-- spells are reseeded onto them. An outcome stops being one point with one radius around it and becomes N
-- strikes scattered in a square, each splashing `radius` around ITSELF - which is the only shape that can
-- express "three strikes somewhere in a 9x9, each splashing" at all.
--
-- WHY. User, 2026-09-06, naming four spells the schema could not describe (design/plans/spells.md 4.48):
--
--     "Mass Lightning Arrow should be sending out a staggered volley of strikes with splash damage.
--      Lightning Strike should be a volley of lightning strikes in random radius 2 with splash damage.
--      Mass Fire Strike needs to be 3 strikes at once in 3 tiles of the 9x9 tile set with splash damage
--      for each. Triple Energy Bolt also needs to be 3 strikes at once of Energy Bolt with the splash
--      damage"
--
-- and again on 2026-09-07, giving the two F2 shapes 4.49 could not close (0071 closed Meteor Strike and
-- deliberately left these two, saying so in its own header):
--
--     "energy strike - should have a 3x3 damage area with splash damage per strike.
--      Lightning Stike - should have a 4x4 damage area with splash damage per strike"
--
-- APPROVED: "Yes build it" (user, 2026-09-07). 4x4 is not expressible - `radius` is a HALF-extent, so it
-- makes odd squares only - and the user settled that too: "5x5 is fine". Lightning Strike is scatter 2.
--
-- ---------------------------------------------------------------------------------------------------
-- THE TWO COLUMNS, AND WHY THEY ARE SAFE TO ADD TO A LIVE TABLE.
--
--   strike_count    how many strikes.        DEFAULT 1, CHECK >= 1
--   scatter_radius  the square they land in. DEFAULT 0, CHECK >= 0
--
-- THE DEFAULTS ARE THE ACCEPTANCE TEST. One strike scattered over nothing is precisely the single point
-- every outcome has resolved at since 0055, so every row written before these columns existed is unchanged
-- BY CONSTRUCTION rather than by inspection - and the server's resolver does not even enter the
-- multi-strike path for such a row. Proved rather than asserted: this file was applied to a copy of the
-- live world.db (schema v70 + 0071) and the whole `spell_outcomes` and `spells` tables diffed row by row
-- against the same copy unmigrated. Four outcome rows and two spell rows differ. Nothing else moves.
--
-- LOWER-BOUND CHECKS, NOT ENUM LISTS, which is the convention 0058 set and 0069 confirmed when it
-- rebuilt `emits_beats` specifically to replace an `IN (0, 1)` ceiling with a floor. A count and a radius
-- are open quantities: the day a spell wants eleven strikes, a CHECK naming today's values would have to
-- be rebuilt, and a rebuilt CHECK on a live table is a far larger event than the number that provoked it.
-- The real ceiling lives in the READER, where it belongs: spell_service clamps to `max_strike_count`,
-- which static_asserts equal to `net::max_spell_beats` (256) because each strike is one beat and a count
-- above what the wire can carry cannot be DRAWN however faithfully it resolves.
--
-- ---------------------------------------------------------------------------------------------------
-- WHAT THE THREE NUMBERS MEAN TOGETHER. Agreed with the server agent BEFORE this file was written, and
-- read back out of its committed code rather than taken on trust (world_runtime.cpp roll_strike_points
-- and collect_strike_footprint, spell_service.h "WHAT MULTI-STRIKE MEANS, IN ONE PLACE"):
--
--   1. `strike_count` strikes are rolled ONCE per cast, uniformly and independently in x and y over
--      [-scatter_radius, +scatter_radius] around the outcome's own anchor - the caster for the two
--      caster-centred targets, the resolved aim for everything else. A square, not a disc, because
--      scatter_radius is a half-extent like every other area this schema carries.
--   2. `radius` STOPS being the outcome's footprint and becomes EACH STRIKE'S OWN SPLASH.
--   3. THE SCATTER SQUARE IS THE OUTCOME'S WHOLE DAMAGED AREA, and each splash is CLIPPED INTO IT (PM,
--      2026-09-07). A strike near the edge splashes inward only; nothing wraps and nothing extends.
--
-- RULE 3 IS WHAT MAKES THE USER'S SENTENCE SATISFIABLE. "A 3x3 damage area with splash damage per strike"
-- is a contradiction without it: scatter 1 plus splash 1 is a 5x5, so the promised 3x3 could not also
-- hold a per-strike splash. With the clip, `scatter_radius` is a single unambiguous thing - the size the
-- player is promised - and the per-strike splash decides only how the hits are DISTRIBUTED inside it.
--
-- TWO CONSEQUENCES OF THE CLIP THAT ARE NOT OBVIOUS AND ARE THEREFORE AUTHORING RULES HERE:
--
--   - `radius` GREATER THAN `scatter_radius` IS INERT. Everything past the box edge is clipped away, so
--     authoring radius 2 inside a scatter of 1 states a number that can never take effect. Every row
--     below keeps radius <= scatter_radius, and that is why Mass Lightning Arrow could not simply be
--     given "radius 1" over its live scatter of 0 - it would have been a decorative column value.
--   - `radius` EQUAL TO `scatter_radius` MAKES THE CENTRE TILE CERTAIN. Wherever a strike falls in the
--     box, the centre is within `radius` of it, so a target on the aim tile takes ALL N strikes, every
--     cast, with no variance at all. That is Energy Strike and Triple Energy Bolt below, and it is the
--     single largest term in the damage arithmetic that follows.
--
-- ---------------------------------------------------------------------------------------------------
-- THE DAMAGE BUDGET, WHICH IS THE HAZARD THIS FILE EXISTS TO NOT GET WRONG.
--
-- N strikes each splashing is NOT one splash. A target standing on the aim tile can sit inside several
-- strikes' splashes at once, and the resolver deliberately does not de-duplicate them - "splash damage
-- per strike" is the request and collapsing the overlap would make a volley worth LESS the tighter it
-- landed. Nothing else trims it either: `max_hits_per_target_per_tick` and `max_hits_per_target_total`
-- are BOTH 0 (uncapped) on all five spells named in this file, read from the live rows and not from
-- memory, so a centre target really does take every roll that reaches it. Uncapped is what 1999 seeded
-- and what Blizzard still relies on; capping these four to paper over an authoring choice would change a
-- shared mechanic to fix a local number, so the correction goes in the MAGNITUDE instead.
--
-- THE DIVISOR IS THE EXPECTED NUMBER OF STRIKES THAT COVER THE CENTRE TILE:
--
--     E[hits on centre] = strike_count * (2 * min(radius, scatter_radius) + 1)^2 / (2 * scatter_radius + 1)^2
--
-- computed exactly (rational arithmetic over every scatter position, against the server's own committed
-- geometry), not sampled:
--
--     energy_strike       5 * 9/9  = 5.00      triple_energy_bolt  3 * 9/9  = 3.00
--     lightning_strike    6 * 9/25 = 2.16      mass_fire_strike    3 * 9/81 = 0.33
--
-- This is the same reasoning 0071 used to divide Meteor's seven dice four-and-three across two outcomes:
-- ONE roll's worth of damage arrives on the clicked tile before and after, and the split is arithmetic
-- rather than taste. Where the divisor is BELOW 1 the outcome cannot grow, so its magnitude is left
-- exactly alone - scaling it UP to compensate would be inventing a number, which is the one thing this
-- file will not do.
--
-- HOW A DIVIDED BAND IS ROUNDED, stated because two of the four do not divide evenly. The ROLL BAND is
-- divided as closely as integers allow, and then the BONUS absorbs the residue - which is 0071's device
-- ("the guaranteed floor staying whole on the strike") pointed at rounding instead of at splitting. The
-- bonus is the right place for it because `roll_outcome_magnitude` scales the ROLL and adds the bonus
-- afterwards, so a residue parked in the bonus is a fixed number of hit points at every MAG rather than a
-- percentage that grows with the caster.
--
-- EXPECTED DAMAGE ON A CENTRE TARGET, BEFORE AND AFTER, at MAG 0 and at MAG 150 (the scaling is linear in
-- the roll, so these two bracket every caster). ALL of a spell's outcomes are counted, so the two rows
-- that keep an aimed hit carry it here:
--
--                          MAG 0            MAG 150            band on the centre tile, MAG 0
--   energy_strike      41.50 -> 42.50    52.64 -> 52.73     24..59  ->  25..60
--   lightning_strike   48.00 -> 47.52    60.73 -> 60.28     27..69  ->  0..192 (see RELIABILITY)
--   triple_energy_bolt 23.50 -> 23.50    31.91 -> 31.91      9..35  ->   9..35   EXACT
--   mass_fire_strike   86.00 -> 48.33   111.45 -> 62.12     see MASS FIRE STRIKE below
--
-- Energy Strike is 2.4% high at MAG 0 and 0.2% high at MAG 150 - the error SHRINKS as the caster grows,
-- because the over-supplied part is the unscaled bonus and the under-supplied part is the scaled roll.
-- Lightning Strike is 1.0% low at every MAG. Triple Energy Bolt is exact at every MAG.
--
-- ---------------------------------------------------------------------------------------------------
-- THE FOUR ROWS, ONE AT A TIME. Every "before" figure was read from the live world.db (schema v70) with
-- 0071 applied on top, so Energy Strike's before is the 3x3 that 0071 left, not the 5x5 that preceded it.
--
-- ENERGY STRIKE (outcome 133), strike_count 5, scatter_radius 1, radius 1, magnitude 7..42+17 -> 1..8+4.
--
--   The user asked for a 3x3 with splash per strike, and 0071 delivered the 3x3 while explicitly refusing
--   to fake the splash: "its splash arrives with multi-strike or not at all". This is that arrival. The
--   damaged area does not move - scatter 1 is the same nine tiles radius 1 covered - so 0071's shape
--   correction is preserved exactly and NOT silently widened.
--
--   THE CENTRE TAKES ALL FIVE STRIKES with certainty (radius equals scatter_radius, see above), so the
--   divisor is exactly 5 and there is no variance to report. 7/5, 42/5 and 17/5 are 1.4, 8.4 and 3.4 and
--   none of them is an integer, so this row CANNOT be conserved exactly; 1..8 is the closest band (5 and
--   40 against 7 and 42, both 2 low, and every other rounding is further out), and the bonus takes 4
--   rather than 3 to carry the residue: 5 x 4 = 20 against 17 is +3, which very nearly cancels the band's
--   -2/-2 and lands the five-strike sum on 25..60 against 24..59. Bonus 3 would have been the mechanical
--   rounding and would have shipped a 9.6% NERF; it is named here so the choice is auditable rather than
--   looking like a typo.
--
--   THE CURVE TIGHTENS, the same way 0071 said Meteor's would and for the same reason: five uniform rolls
--   summed is not one uniform roll. The band widens by a point at each end while the mass concentrates
--   near 42.5. 0055's rule is that data declares the RANGE and code owns the curve, so this is worth
--   saying out loud - multi-strike is the second way data can move a curve, after authoring two outcomes
--   on one tile.
--
-- LIGHTNING STRIKE (outcome 134), strike_count 6, scatter_radius 2, radius 2 -> 1, magnitude 7..49+20 ->
-- 3..23+9.
--
--   strike_count 6 is NOT a chosen number: the client's own art for this spell is `count 6,
--   spread.radius 1.5` - "one strike that forks itself six ways", which is how 0069 described it when it
--   read the same file to pick the beat modes. Six forks in the picture become six strikes in the damage,
--   which is 4.48's "N strikes means N beats means N sprites" working with the grain.
--
--   THE DAMAGED AREA IS UNCHANGED AT 5x5. `radius` moving 2 -> 1 is not a shrink: the box is now
--   `scatter_radius`, and 2 is exactly what it was. What changes is that the 5x5 is covered SPARSELY -
--   6 strikes splashing 3x3 each, clipped into the 25 tiles - instead of uniformly.
--
--   RELIABILITY: THIS IS THE ONE BEHAVIOURAL CHANGE A PLAYER WILL FEEL BEFORE THEY FEEL A NUMBER. The
--   centre is covered by 9 of the 25 scatter positions, so each strike reaches it with p = 0.36 and the
--   hit count on the clicked tile is Binomial(6, 0.36): 0 hits 6.9% of the time, 1 hit 23.2%, 2 hits
--   32.6%, 3 hits 24.5%, 4+ hits 12.9%. The MEAN is conserved to within 1%, but a 123-INT, 35,000-gold
--   spell now misses the tile the player clicked about one cast in fifteen, where before it could not.
--   Lightning Strike has no aimed outcome to fall back on - its area IS the whole spell - so that 6.9% is
--   a whiff, not a reduced hit. Flagged rather than buried: it follows directly from the user's own
--   "a volley of lightning strikes in random radius 2", and the alternative that removes it (radius 2, so
--   every strike covers the centre) would make the volley's scatter invisible in the damage.
--
--   The band 3..23 is 7/2.16 and 49/2.16 rounded, and the bonus 9 is then chosen to land the mean:
--   2.16 x (13 + 9) = 47.5 against 48.0. Bonus 10 would give 49.7, further out.
--
-- TRIPLE ENERGY BOLT (outcome 125, ordinal 2 - the splash), strike_count 3, scatter_radius 1, radius
-- 2 -> 1, magnitude 3..24+3 -> 1..8+1. The ordinal 1 aimed hit is UNTOUCHED.
--
--   "3 strikes at once of Energy Bolt with the splash damage" - so the SPLASH is what becomes the volley
--   and the aimed bolt stays the aimed bolt. Energy Bolt's own splash is radius 1 (a designed 1999
--   deviation, 0059), which is where this row's radius 1 comes from rather than from a preference.
--
--   THE ONLY EXACT DIVISION IN THE FILE, and it is exact three times over: 3 dice / 3 strikes = 1 die,
--   24 / 3 = 8, and the bonus 3 / 3 = 1 with nothing left over. Three strikes of 1..8+1 sum to 3..24+3,
--   which is the row it replaces to the point. It also RESTORES 1999's own curve: Magic.cfg gives Triple
--   Energy Bolt's second triple as `3 8 3`, three dice of eight, and 0059's range conversion necessarily
--   flattened that to a uniform 3..24. Three separate 1..8 rolls summed is 3d8 again. That is a happy
--   accident of the arithmetic, not the reason for it.
--
--   WHAT SHRINKS, said plainly: the splash's footprint goes from 25 tiles to 9, because scatter 1 is a
--   3x3. Its total damage output across the whole footprint falls to 0.22x - the box is 0.36x the tiles
--   and the off-centre tiles take fewer than three hits each. The CLICKED TARGET is unchanged to the
--   point; everything around it takes far less. That is the user's own spec ("3 strikes ... of Energy
--   Bolt"), and it is reversible in one UPDATE if the wider box is wanted back at scatter 2.
--
-- MASS FIRE STRIKE (outcome 127, ordinal 2 - the splash), strike_count 3, scatter_radius 4, radius
-- 2 -> 1, MAGNITUDE UNTOUCHED at 7..70+18. The ordinal 1 aimed hit is UNTOUCHED. emits_beats 0 -> 1.
--
--   "3 strikes at once in 3 tiles of the 9x9 tile set with splash damage for each" is the user's own
--   geometry and scatter_radius 4 is that 9x9. Three strikes splashing 3x3 each cover at most 27 of the
--   81 tiles, so this is the one row where the scatter genuinely scatters.
--
--   ITS MAGNITUDE IS NOT DIVIDED, because its divisor is 0.33 and dividing by less than one is
--   multiplying. The centre is covered by 9 of 81 scatter positions, so the splash reaches the clicked
--   tile only 1 cast in 3 (Binomial(3, 1/9): 0 hits 70.2%, 1 hit 26.3%, 2 hits 3.3%).
--
--   SO THIS SPELL GETS WEAKER ON THE TILE THE PLAYER CLICKED, AND BY A LOT: 86.0 -> 48.3 expected at MAG
--   0, a 44% drop, and 111.4 -> 62.1 at MAG 150. It is stated here at the top of its own paragraph
--   because it is the loudest consequence in the file and the user is playing this spell. Three things
--   are worth having beside it before anyone reaches for a compensating number:
--     - THE SPELL IS NOT WEAKER OVERALL. Its total output over the whole footprint is 0.93x - 23.1
--       tile-hits spread over 81 tiles against 25 over 25. It trades concentration for reach, which is
--       exactly what was asked for.
--     - IT NEVER WHIFFS. Ordinal 1 is an aimed entity hit at 5..30+12 and is untouched, so the clicked
--       target always takes at least 29.5 expected.
--     - COMPENSATING WOULD BE INVENTING. Nothing in the live row, in Magic.cfg #61 (`5 6 12` / `7 10 18`)
--       or in the user's words supplies a larger number, and 4.48's own instruction is to divide where it
--       grows, not to top up where it shrinks. If the drop is unwanted, the honest fix is a smaller
--       scatter or a fourth strike, decided by the user - one UPDATE either way.
--
--   ITS SPLASH MUST NOW DRAW, which is the only `emits_beats` change in this file that a player will SEE.
--   0069 set this row to mode 0 on a reason that multi-strike has just invalidated: "their ordinal 1
--   aimed hit already draws one bolt or one fireball at the clicked tile", which was true while the
--   splash was a 5x5 centred on that same tile. It is not true of three strikes anywhere in an 81-tile
--   box - the damage no longer reliably contains the drawn tile at all, and a player would see one
--   fireball on their cursor while a creature nine tiles away died with no picture on it. Mode 1 emits
--   one beat per strike, at the tiles that are actually struck. This is the ONLY row whose picture
--   multi-strike breaks; the emits_beats section below says what happens to the other three.
--
-- ---------------------------------------------------------------------------------------------------
-- `emits_beats` AND MULTI-STRIKE: THREE ROWS MOVE, AND ONLY ONE OF THEM CHANGES ANYTHING.
--
-- 4.48 predicted that authoring `strike_count` would make mode 2 unnecessary for these spells, on the
-- reasoning that N strikes are N beats. THE BUILT RESOLVER CONFIRMS IT, and more strongly than predicted:
-- a multi-strike outcome emits ONE BEAT PER STRIKE, at the strike tiles, and `emits_beats 2`
-- (`single_at_aim`) is simply IGNORED on such a row - "one beat at the aim" cannot describe a volley that
-- scattered away from the aim (server agent, 2026-09-07, on the resolver as built). Mode 0 is unaffected
-- and still means draw nothing. Beat de-duplication remains per TILE, so two strikes landing on one tile
-- draw one picture, because there is one tile.
--
-- SO MODE 2 BECOMES A DEAD VALUE ON THE TWO ROWS THAT CARRY IT the moment this file gives them a strike
-- count. Both are moved to 1, and both moves are NO-OPS IN PLAY - the resolver already draws N beats
-- whatever the column says - taken so the table states what happens instead of retaining a value the
-- reader discards. A dead value that a later author copies onto a NEW row is how a column loses its
-- meaning one migration at a time.
--
--   energy_strike o1      2 -> 1.  Draws 5 beats either way. Art `count 8, spread.radius 1.5` per beat.
--   lightning_strike o1   2 -> 1.  Draws 6 beats either way. Art `count 6, spread.radius 1.5` per beat.
--
-- THE THIRD MOVE IS THE ONLY ONE A PLAYER SEES: mass_fire_strike o2, 0 -> 1, for the reason given in its
-- own paragraph above - it is the one row whose damage multi-strike moved OFF the tile its sibling draws.
--
--   triple_energy_bolt o2  LEFT AT 0, deliberately. Mode 0 is not dead - it still means draw nothing -
--                     so unlike the two 2s this is a live value and changing it would ADD up to three
--                     beats to a spell whose look 0069 tuned and the user signed off. Its damage box
--                     SHRINKS from 5x5 to 3x3 around the aim its ordinal 1 already draws, so the
--                     mismatch mode 0 accepts gets strictly smaller rather than larger. FLAGGED, not
--                     settled: the user's words are "3 strikes at once of Energy Bolt", and three
--                     strikes drawing nothing is arguably not that. It is one UPDATE the day it is
--                     wanted, and it is a look rather than a number, so it belongs to whoever is
--                     watching the screen.
--
-- The rule this file applies, so a later reader can apply the same one: a beat mode is changed where the
-- old value has become UNREADABLE (the two 2s), or where multi-strike moved the damage OFF the tiles that
-- were being drawn (Mass Fire Strike). It is not changed on taste. THE COLUMN'S MEANING IS UNTOUCHED - no
-- CHECK, no default, no reinterpretation; 0072 only writes values into it.
--
-- NONE OF THE FOUR ROWS IS A CORRIDOR. All four are `target` 3 (`area_around_target`), which matters
-- because spell_service REPAIRS the multi-strike pair back to 1/0 with a boot warning on a
-- `line_caster_to_target` row - a corridor has no single anchor to scatter around. Nothing below can trip
-- that path, and no future row should author the pair on a line outcome.
--
-- ---------------------------------------------------------------------------------------------------
-- MASS LIGHTNING ARROW IS NOT SEEDED, AND THIS IS THE FILE'S ONE NAMED GAP.
--
-- The user asked it for "a staggered volley of strikes with splash damage" and it is the fourth spell
-- 4.48 names, so its absence below is a decision and not an oversight. Its live row is a SINGLE outcome:
-- `target_entity`, radius 0, no area of any kind, `spells.area_x_tiles` / `area_y_tiles` both 0 and
-- `area_shape` 0 (point). A volley needs three numbers and the row supplies none of them:
--
--   THE STRIKE COUNT is derivable and is the only one that is - Magic.cfg #56 reads `5 6 20`, five dice
--   of six plus twenty, and 20 / 5 = 4 exactly, so five strikes of 1..6+4 would reproduce 5..30+20 to the
--   point and restore 1999's 5d6 curve as a bonus. That half works perfectly.
--   THE SCATTER RADIUS DOES NOT EXIST. Magic.cfg gives it `range23 1 1`, which is the same filler
--   Magic-Missile, Heal and Lightning-Arrow all carry and which 0068 correctly read as "single target
--   despite the name". The client art supplies nothing either - 0069 classed it among "every single-tile
--   row ... one tile, one beat, nothing to decide". Any value would be invented.
--   THE SPLASH RADIUS DOES NOT EXIST for the same reason, and under the clip rule it could not be
--   authored above the scatter anyway.
--
-- AND AT scatter_radius 0 MULTI-STRIKE WOULD DELIVER NEITHER HALF OF THE REQUEST. All five strikes land
-- on the anchor, so: the beat set keyed by tile collapses them to ONE beat (no volley to see), the
-- stagger - which 4.48 settled as DERIVED from each tile's own distance ramp rather than an authored
-- column - is identically zero because every strike is the same distance away (nothing to stagger), and
-- there is no splash. It would be five columns of churn for a spell that behaves, looks and reads exactly
-- as it does today.
--
-- SO IT KEEPS THE DEFAULTS, 1 and 0, and the gap is named instead of guessed - which is 0071's own rule
-- ("a second area outcome at a bigger radius would LOOK like a per-strike splash in a changelog and be a
-- plain wider box in play"). THE DECISION THIS NEEDS FROM THE USER, stated so it can be answered in one
-- sentence: giving it scatter_radius 1 and radius 1 with five strikes of 1..6+4 conserves its damage on
-- the aimed target EXACTLY and produces a real staggered volley over a 3x3 - but it turns a single-target
-- spell into an area spell, and the eight tiles around the target go from taking nothing to taking about
-- 37 expected each. That is a design change, not a data correction, so it is not made here.
--
-- ---------------------------------------------------------------------------------------------------
-- WHAT THIS FILE DELIBERATELY DOES NOT TOUCH.
--
--   METEOR STRIKE   0071 gave it a point plus a splash and the user asked for nothing more. Its splash is
--                   ONE area around ONE point, which is what an outcome has always been; multi-strike is
--                   not owed to it and adding a scatter would undo 0071 the day after it landed.
--   ICE STRIKE      already what 4.49 asks for - one 5x5 damage area plus its chilled rider, no splash.
--                   Its remaining fault is that the ART draws a smaller burst, which is a client change
--                   and is already dispatched.
--   BLIZZARD        untouched, as every migration since 0055 has left it: hand-tuned by eye, signed off.
--   THE HIT CAPS    `max_hits_per_target_per_tick` / `_total` stay 0 (uncapped) everywhere. They are the
--                   mechanism 1999 relies on for Blizzard's triple-roll and are the wrong lever for a
--                   magnitude problem (see THE DAMAGE BUDGET).
--   EVERY OTHER SPELL is unmentioned. Every statement below resolves its set through `spells.spell_name`,
--                   so no row outside the four named can move.
--
-- ---------------------------------------------------------------------------------------------------
-- RE-RUNNABLE. Every seeding statement is an UPDATE keyed on `spell_name` - the form 0069 and 0071 both
-- chose, because outcome ids are internal plumbing and a set id says nothing about which spell it means,
-- so a reader can check each statement against the four names in the header. No INSERT is needed: all
-- four rows already exist. The two ALTER TABLEs are the only statements that are not idempotent, and the
-- migration runner applies a file exactly once (schema_migrations).

-- ---------------------------------------------------------------------------------------------------
-- 1. THE COLUMNS. Added at the END of the table, so `SELECT *` keeps the column order every existing
-- reader already sees and an unmigrated database simply lacks them - which spell_service detects by
-- PRESENCE and reports at boot, rather than reading a missing column as a silent 0.

ALTER TABLE spell_outcomes ADD COLUMN strike_count INTEGER NOT NULL DEFAULT 1
	CHECK (strike_count >= 1);

ALTER TABLE spell_outcomes ADD COLUMN scatter_radius INTEGER NOT NULL DEFAULT 0
	CHECK (scatter_radius >= 0);

-- ---------------------------------------------------------------------------------------------------
-- 2. THE CLIENT'S GROUND PREVIEW, moved to the SCATTER BOX - which is now the damaged area, so it is the
-- number the preview has to draw. These are never read by the resolver (world_runtime.cpp says so where
-- collect_outcome_tiles begins), which is exactly why they have to be moved by hand: 0071 exists partly
-- because a preview left behind re-creates the drawn-versus-damaged mismatch pointing the other way.
--
-- All four are restated, including the two that are already correct (energy_strike took 1/1 in 0071,
-- lightning_strike has been 2/2 since 0068), so this file states the whole preview contract rather than
-- only its delta - the two no-ops produce no diff.

UPDATE spells
SET area_x_tiles = 1,
    area_y_tiles = 1
WHERE spell_name IN ('energy_strike', 'triple_energy_bolt');

UPDATE spells
SET area_x_tiles = 2,
    area_y_tiles = 2
WHERE spell_name = 'lightning_strike';

UPDATE spells
SET area_x_tiles = 4,
    area_y_tiles = 4
WHERE spell_name = 'mass_fire_strike';

-- ---------------------------------------------------------------------------------------------------
-- 3. ENERGY STRIKE, ordinal 1: five strikes over the 3x3 that 0071 gave it, each splashing inside it.
-- The magnitude is 7..42+17 divided five ways, with the bonus carrying the rounding residue (header).
-- emits_beats 2 -> 1 states what the row already does: a multi-strike outcome draws one beat per strike,
-- so `single_at_aim` is discarded by the resolver and keeping it would leave a dead value in the table.

UPDATE spell_outcomes
SET strike_count = 5,
    scatter_radius = 1,
    radius = 1,
    magnitude_min = 1,
    magnitude_max = 8,
    magnitude_bonus = 4,
    emits_beats = 1
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_strike');

-- ---------------------------------------------------------------------------------------------------
-- 4. LIGHTNING STRIKE, ordinal 1: six strikes - the six forks its own art already draws - over the same
-- 5x5 it has always damaged, now covered sparsely. radius 2 -> 1 is the per-strike splash, NOT a shrink:
-- the box is scatter_radius and it is unchanged. Magnitude divided by 2.16, the expected hits on centre.
-- emits_beats 2 -> 1 for the same reason as Energy Strike: the value had stopped being read.

UPDATE spell_outcomes
SET strike_count = 6,
    scatter_radius = 2,
    radius = 1,
    magnitude_min = 3,
    magnitude_max = 23,
    magnitude_bonus = 9,
    emits_beats = 1
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_strike');

-- ---------------------------------------------------------------------------------------------------
-- 5. TRIPLE ENERGY BOLT, ordinal 2 - THE SPLASH ONLY. Three strikes of Energy Bolt's own radius 1, and
-- the only exact division in the file: 3..24+3 splits three ways into 1..8+1 with nothing left over,
-- restoring 1999's `3 8 3` as three real dice. Ordinal 1, the aimed bolt, is not named and does not move.

UPDATE spell_outcomes
SET strike_count = 3,
    scatter_radius = 1,
    radius = 1,
    magnitude_min = 1,
    magnitude_max = 8,
    magnitude_bonus = 1
WHERE ordinal = 2
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'triple_energy_bolt');

-- ---------------------------------------------------------------------------------------------------
-- 6. MASS FIRE STRIKE, ordinal 2 - THE SPLASH ONLY. Three strikes in the user's 9x9, each splashing 3x3
-- into it. THE MAGNITUDE IS DELIBERATELY UNTOUCHED: its divisor is 0.33, and dividing by less than one is
-- multiplying (header). Its ordinal 1 aimed hit is not named and does not move.

UPDATE spell_outcomes
SET strike_count = 3,
    scatter_radius = 4,
    radius = 1
WHERE ordinal = 2
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_fire_strike');

-- ---------------------------------------------------------------------------------------------------
-- 7. MASS FIRE STRIKE, ordinal 2: IT MUST NOW DRAW. The only emits_beats move in this file that changes
-- what a player sees - the two above it are dead-value corrections - and the only row whose 0069
-- justification multi-strike invalidated: its damage no longer reliably contains the tile its sibling
-- draws on (header). Kept SEPARATE from statement 6 so the visual change is its own line in any diff and
-- can be reverted on its own without disturbing the geometry.

UPDATE spell_outcomes
SET emits_beats = 1
WHERE ordinal = 2
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_fire_strike');
