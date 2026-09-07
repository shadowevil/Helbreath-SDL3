-- release: 0.1.1-alpha
-- world.db schema v73: THE STAGGER BECOMES AUTHORED, and eight spells are retuned onto it.
-- `spell_outcomes` gains `strike_step_ms` and `spells` gains `max_hits_per_target_per_strike`. Five more
-- spells become multi-strike, the lightning family gains the splash it was promised, and four projectiles
-- fly 50% faster.
--
-- WHY. The user played the multi-strike spells 0072 shipped and returned nine corrections
-- (design/plans/spells.md 4.50). Verbatim, in the order they were given:
--
--     "Lightning strike happens all at once instead of like Mass Magic Missile. It should be more like
--      slightly staggered strikes."
--     "Energy Strike - Similar to Lightning Strike It happens all at once and only has 4 strikes, where
--      it should be more of like 8 strikes staggered in the damage zone."
--     "Mass Lightning Arrow visually shows multiple hits, but only does one. Also has no splash damage
--      radius of 1."
--     "Lightning spells need to also always have splash damage of radius 1"
--     "Fire strike, Energy Bolt, Mass Magic Missile and Magic Missile projectile travel needs sped up
--      by 50%"
--     "Mass Ice Strike should also have splash damage of a radius of 1 per ice drop. Maximum of 2 hits
--      per target."
--     "The hits are per spawned projectile per target. So if a target is hit by multiple projectiles,
--      hits can be more than 2"
--     "Also Mass Magic Missile needs to be brought down to a 3x3 damage area"
--     "the radius is much too large to be a mass magic missile, with it only dealing damage to a single
--      tile and no splash damage"
--
-- ---------------------------------------------------------------------------------------------------
-- 1. `spell_outcomes.strike_step_ms`, AND THE 4.48 DECISION IT REVERSES.
--
--   strike_step_ms  strike i (0-based, roll order) has i * strike_step_ms added to its arrival offset,
--                   on top of the per-tile distance ramp.  DEFAULT 0, CHECK >= 0
--
-- 4.48 settled that the stagger would be DERIVED and needed no column, and the committed resolver says so
-- in its own comment: "THE STAGGER IS FREE AND DERIVED. beat_offset_of_tile ramps by Chebyshev distance
-- from the CASTER, so a strike that scattered further out is simply due later". That reasoning was sound
-- and the measurement kills it. Inside Energy Strike's 3x3 the widest possible separation between two
-- strikes is 2 tiles, and at its 17 ms/tile ramp 2 tiles is 34 ms; inside Lightning Strike's 5x5 it is
-- 4 tiles at 40 ms/tile, so 160 ms, and only for the two strikes that happen to land in opposite corners.
-- A derived stagger is proportional to the SCATTER BOX, and every box here is small. The user saw exactly
-- what the arithmetic predicts: "happens all at once".
--
-- DEFAULT 0 IS THE ACCEPTANCE TEST, the same way 0072's two defaults were. Zero added to every strike is
-- the single arrival every row has had since multi-strike shipped, so every existing row is unchanged BY
-- CONSTRUCTION rather than by inspection.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. WHERE THE STAGGER VALUES COME FROM, AND WHY NOT ONE NUMBER FROM MASS MAGIC MISSILE.
--
-- The user named Mass Magic Missile as the look the other spells should have. The obvious move is to
-- measure its cadence once and give that number to everything, and it is the wrong one: EVERY SPELL IN
-- THIS FILE ALREADY AUTHORS ITS OWN STAGGER IN ITS OWN ART, and has since before multi-strike existed.
-- 4.33a is the standing rule - the art is the specification for the look, and where the server and the
-- art must agree on a number, the server's is DERIVED FROM THE ART - and 0070 applied it to flight speed.
-- This is the same rule applied to volley rhythm.
--
-- `data/spells.json` (inside stage/client/data/effects.hba; read directly from the shipped archive rather
-- than from an extracted copy, both of which are two months stale) authors `jitter_ms` per spell, and
-- spell_player::jitter_spec::delay_of gives the SCALAR form semantics that are IDENTICAL to this column's:
--
--     if (even) { return step * index; }   // item 0 fires immediately, each next one a step later
--
-- So for the three spells whose art authors a scalar, `strike_step_ms` is a straight READ, not a
-- derivation. The `{min,max}` form is a random window instead, and converts by matching the span.
--
--   spell                 art `count`  art `jitter_ms`   strike_step_ms   span = step * (count - 1)
--   -------------------   -----------  ---------------   --------------   -------------------------
--   energy_strike              8              80               80                560 ms
--   lightning_strike           6             120              120                600 ms
--   mass_lightning_arrow       3             130              130                520 ms   (5 strikes)
--   mass_magic_volley          8       {min 0, max 700}       100                700 ms
--
-- MASS MAGIC MISSILE IS THE CALIBRATION RATHER THAN THE SOURCE, which is how the user's sentence is
-- honoured without inventing anything. Its art draws 8 missiles at random offsets in [0, 700] with item 0
-- pinned to 0, so its EXPECTED span is 700 * 7/8 = 612.5 ms. The three derived spans - 560, 600, 520 - all
-- land on it. The art's authors had already tuned this family to one volley length; the wire was the only
-- thing flattening it.
--
-- WHAT THE CLIENT THEN DOES WITH THESE NUMBERS, stated exactly, because a first draft of this header
-- claimed the derivation made the client's compressor a no-op "by construction" and that was WRONG. The
-- server agent caught it (2026-09-07) and the corrected account is this:
--
-- spell_player::beat_delays has TWO paths, chosen by `travels_from_caster` - whether any projectile layer
-- spawns at the caster rather than over the target:
--
--   TRAVELLING (energy_strike, mass_lightning_arrow, mass_magic_missile). "THE SERVER'S DEADLINE,
--     UNTOUCHED" - no scale and no dither, the offsets pass through verbatim. These three carry a
--     `projectile` block with no `spawn_point`, so they take this path and the step below is exactly the
--     step the player sees.
--
--   NON-TRAVELLING (lightning_strike, whose art has no projectile block at all - only a beam impact).
--     Here the client COMPRESSES whenever the wire span exceeds the art's own authored span:
--
--       const double authored_span = def.jitter.span(def.count);   // step * (count - 1) = 600 ms
--       const double scale = authored_span > 0.0 && wire_span > authored_span ? authored_span / wire_span : 1.0;
--
--     and the wire span is NOT step * (count - 1). Each beat's offset is the distance ramp PLUS the
--     stagger, and two strikes in a 5x5 can differ by 4 tiles of ramp at 40 ms/tile, so the span runs
--     440..760 ms depending on where the strikes fall. Where it exceeds 600 the schedule is scaled down,
--     so lightning_strike's authored 120 ms reads as roughly 95..120 ms on screen.
--
-- THAT IS ACCEPTED RATHER THAN WORKED AROUND, and the derivation is what makes it harmless: the scale is
-- uniform, so ordering and relative spacing survive exactly, and it compresses TOWARD 600 ms - the art's
-- own window, which is the Mass Magic Missile span this file is aiming at in the first place. An invented
-- number would have been scaled toward the same place with less to show for it. If the user ever wants the
-- exact milliseconds on this one spell, the honest lever is the ART's authored jitter, not this column,
-- because the art is what the scale is measured against.
--
-- WHICH SPELLS GET NO STEP, because a zero here is a decision and not an omission:
--
--   triple_energy_bolt, mass_fire_strike   THE USER SAID "AT ONCE". Their own words for both spells are
--       "3 strikes at once" (2026-09-06), their art authors no `count` and no `jitter_ms` at all, and
--       staggering them would contradict an instruction to satisfy a general rule. Step 0.
--   ice_strike, mass_ice_strike   THEIR ART AUTHORS A RANDOM WINDOW, NOT A STEP - {0, 300} over 21 shards
--       and {0, 360} over 33 drops - and they do not travel (`spawn_point: "target"`), so beat_delays
--       takes its second path and already dithers each beat by U(0, max - min) from a SINGLE wire offset.
--       Their storm is therefore correct today and stays correct at step 0. Authoring a step would stack
--       a server stagger on top of the client's dither and roughly DOUBLE the storm's length - 352 ms of
--       wire plus 360 ms of dither against the 360 ms the art asks for. Step 0 preserves the look exactly.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. `spells.max_hits_per_target_per_strike`, AND THE FINDING THAT IT CANNOT BIND TODAY.
--
--   max_hits_per_target_per_strike  how many times ONE strike may hit one target. 0 = uncapped, matching
--                                   the convention its two siblings already use.  DEFAULT 0, CHECK >= 0
--
-- ON `spells` AND NOT ON `spell_outcomes`, beside `hits_per_tick`, `max_hits_per_target_per_tick` and
-- `max_hits_per_target_total` - verified against the live schema, where `spell_outcomes` carries no
-- hit-cap column of any kind. A per-strike number on a spell row is a small oddity; splitting the cap
-- family across two tables would be a larger one.
--
-- The counter RESETS at the start of each strike. `_per_tick` and `_total` keep their cast-wide meaning
-- and still apply on top, so the three COMPOSE rather than replace one another. On a single-strike
-- outcome the whole cast is one strike, so this column and `_per_tick` mean the same thing there, and
-- they are seeded to agree (both 0) rather than left to disagree.
--
-- THE FINDING, AND IT IS THE REASON THIS SECTION IS LONGER THAN THE COLUMN DESERVES: SEEDING 2 ON MASS ICE
-- STRIKE REFUSES NOTHING - IT CANNOT REDUCE ANY CAST - AND IT IS STILL THE RIGHT VALUE. The user's
-- correction scopes the cap to one projectile - "The hits are per spawned projectile per target" - and
-- collect_strike_footprint walks each strike's clipped box with two nested loops that visit every tile in
-- it exactly once:
--
--     for (int y = from_y; y <= to_y; ++y)
--         for (int x = from_x; x <= to_x; ++x)
--             tiles.push_back({x, y});
--
-- So ONE strike pushes a given tile AT MOST ONCE, and a STATIONARY victim occupies one tile and takes
-- exactly one hit per strike. min(1, 2) is 1, so the cap subtracts nothing and the per-strike divisor is
-- identical to the plain expected-hits divisor. THE MAGNITUDE BELOW IS NOT COMPENSATED FOR A CAP THAT
-- NEVER FIRES.
--
-- BUT 2 IS NOT AN ARBITRARY INERT NUMBER, IT IS THE TIGHTEST SAFE ONE, and this is the server agent's
-- finding rather than this side's (2026-09-07, confirmed against step_occupancy). A victim MID-STEP
-- straddles two tiles, and both can fall inside one strike's box - so one strike can produce TWO
-- applications on a moving target, each a partial share, together summing to one full hit. That is
-- behaviour `max_hits_per_target_per_tick` already has. Therefore:
--
--   cap 2   refuses nothing, on a stationary or a moving target alike.
--   cap 1   would be ACTIVELY WRONG here: it would refuse the origin half of a straddling target's step
--           and leave a moving target taking a partial share where a standing one takes a full hit.
--
-- So the value seeded is both what was asked for and the only safe one, and the divisor is unaffected
-- either way because the two partial shares sum to one hit. The cap would only start REFUSING work the
-- day one strike carried two full damage applications over the same tile - Energy Bolt's
-- aimed-hit-plus-splash shape made multi-strike, which no row in the catalogue is yet. Both sides
-- checked this independently rather than each assuming the other had.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. "LIGHTNING SPELLS" CANNOT BE FOUND BY ELEMENT, AND THIS IS THE ONE PLACE THE BRIEF WAS WRONG.
--
-- The instruction was to resolve the lightning family by `spells.element` rather than from memory. Doing
-- so is what disproves it. `element` is the 1999 Attr column and its value 2 is AIR, not lightning; the
-- live table has ELEVEN spells at element 2:
--
--   lightning by name (5)   lightning_arrow, lightning, mass_lightning_arrow, lightning_strike,
--                           lightning_bolt
--   NOT lightning (6)       energy_bolt, magic_missile, triple_energy_bolt, energy_strike,
--                           mass_magic_missile, bloody_shock_wave
--
-- Giving all eleven a radius-1 splash would hand Magic Missile - a circle-1, 1..8 spell - an area of
-- effect, which the user did not ask for and would not want.
--
-- THE ART WAS TRIED AS A SECOND DISCRIMINATOR AND IS ALSO WRONG. Only three entries in `spells.json`
-- draw a `beam` block: lightning, lightning_bolt and lightning_strike. It misses both Lightning Arrows,
-- because a lightning ARROW is authored as a travelling `magic_missile` sprite rather than as a bolt.
--
-- So the only discriminator that matches the user's sentence is the NAME, and the five spells are named
-- explicitly below - which is what this file's re-runnability convention requires in any case. The
-- instruction is read as a FLOOR ("always have ... radius 1"), not a ceiling, so:
--
--   lightning_arrow        gains an ordinal 2 splash at radius 1        <- new, below
--   lightning              gains an ordinal 2 splash at radius 1        <- new, below
--   mass_lightning_arrow   gains a per-strike splash at radius 1        <- new, below
--   lightning_strike       already per-strike radius 1 since 0072       UNCHANGED
--   lightning_bolt         its ordinal 2 is ALREADY an area at radius 2 UNCHANGED, and deliberately:
--       shrinking it to 1 to satisfy the word "always" would be a nerf the user asked for nowhere. It
--       exceeds the floor; it is not in breach of it.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE DAMAGE BUDGET. Every change in this file moves the expected hits on a centre target, and the
-- divisor method 0071 and 0072 established is applied to all of them.
--
-- THE DIVISOR IS THE EXPECTED NUMBER OF STRIKES COVERING THE ANCHOR TILE, re-derived from the committed
-- resolver rather than carried over: a strike covers the anchor iff |anchor - strike| <= radius on both
-- axes (the clip to the scatter box cannot exclude the anchor, which is the box's own centre), and the
-- strike position is uniform on [-scatter, +scatter] per axis. So
--
--     E[hits on centre] = strike_count * (2 * min(radius, scatter_radius) + 1)^2 / (2 * scatter_radius + 1)^2
--
-- computed in exact rational arithmetic, not sampled. For an aimed hit plus an area splash the divisor is
-- 2, because `area_around_target` includes its own centre (0071 established this and it is unchanged).
--
-- EXPECTED DAMAGE ON A CENTRE TARGET, at MAG 0 and MAG 150, counting ALL of a spell's outcomes:
--
--                            divisor         MAG 0                     MAG 150
--   -----------------------  -------------   -----------------------   -----------------------
--   energy_strike             5    -> 8      42.50 -> 44.00   +3.5%    52.73 -> 53.09   +0.7%
--   mass_lightning_arrow      1    -> 5      37.50 -> 37.50   EXACT    45.45 -> 45.45   EXACT
--   lightning_arrow           1    -> 2      22.00 -> 22.00   EXACT    27.45 -> 27.45   EXACT
--   lightning                 1    -> 2      28.00 -> 28.00   EXACT    35.27 -> 35.27   EXACT
--   mass_magic_missile        1    -> 8      58.00 -> 60.00   +3.4%    70.73 -> 72.73   +2.8%
--   mass_ice_strike           1    -> 11.88  56.50 -> 53.46   -5.4%    70.82 -> 66.96   -5.4%
--   ice_strike                1    ->  0.84  29.50 -> 24.78  -16.0%    37.45 -> 31.46  -16.0%  see 6
--   lightning_strike          2.16 -> 2.16   unchanged - only its stagger moves
--   mass_fire_strike / triple_energy_bolt    untouched by this file; 0072's figures still stand
--
-- Three of the seven are EXACT at every MAG, because their ideal roll mean and ideal bonus both landed on
-- integers. The rest round, and the rounding rule is 0072's: divide the ROLL BAND as closely as integers
-- allow and let the BONUS carry the residue, because roll_outcome_magnitude scales the roll and adds the
-- bonus afterwards, so a residue parked in the bonus is a fixed number of hit points at every MAG rather
-- than a percentage that grows with the caster.
--
-- ENERGY STRIKE IS THE ONE ROW WHERE THAT RULE WAS NOT FOLLOWED, and it is named rather than buried. Its
-- ideal roll mean is 2.8125 and a roll mean can only be a half-integer, so neither 2.5 nor 3.0 is exact.
-- Band 1..5 + bonus 2 keeps the roll term closer and reads -5.9% at MAG 0; band 1..4 + bonus 3 reads
-- +3.5% at MAG 0 and +0.7% at MAG 150. The second is chosen because MAG 0..150 is the bracket the user is
-- actually casting in, and it is the same choice 0072 made for this spell when it refused a "mechanical
-- rounding [that] would have shipped a 9.6% NERF". THE PRICE, stated: the two curves cross at MAG 198 and
-- above it the new band is the weaker one, reaching about -1% at MAG 300 and -3% at MAG 500. That is a
-- knowing exception for one row, not a new rule.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. ICE STRIKE WHIFFS 42% OF ITS CASTS AFTER THIS FILE, AND THAT IS THE LOUDEST THING IN IT.
--
-- Stated at the top of its own section because the user is playing this spell and will meet it within
-- minutes. Ice Strike is converted to 21 strikes over its 5x5 with radius 0 - no splash, which is what
-- the user specified for this one spell - and radius 0 means EACH STRIKE HITS EXACTLY ONE TILE:
--
--   E[hits on the clicked tile] = 21 * 1/25 = 0.84        (was exactly 1, guaranteed)
--   P(no strike lands on the clicked tile) = (24/25)^21 = 42.43%
--
-- So a spell that could not miss now misses the tile the player clicked in two casts out of five. Its
-- mean falls 16% as well, and the magnitude is deliberately NOT scaled up to compensate: 0072's rule is
-- that a divisor below 1 cannot be corrected without inventing a number, which is the one thing these
-- files do not do.
--
-- THE TOTAL OUTPUT IS ROUGHLY PRESERVED - 21 tile-hits scattered over 25 tiles against 25 guaranteed ones,
-- so 0.84x - and what actually changes is that a UNIFORM area became a LOTTERY. That follows from the
-- systemic rule this conversion was ordered under (a spell whose art throws many projectiles must throw
-- many strikes, so every projectile the player sees is a hit that happened), and it is the correct reading
-- of that rule; it is simply expensive here, because Ice Strike is the one converted spell that is not
-- allowed a splash to smooth the distribution.
--
-- ITS CHILLED RIDER IS NOT CONVERTED and stays one area application over the full 5x5 (ordinal 2, radius
-- 2, single strike) - a target should be chilled once, not twenty-one times, and its reapply policy
-- refuses the repeat anyway. THE ODDITY THAT FOLLOWS IS REAL AND IS FLAGGED: a target can now be CHILLED
-- WITHOUT BEING DAMAGED, on the 42% of casts where no shard lands on their tile. The status area is
-- guaranteed; the damage area is not.
--
-- TWO WAYS BACK, EITHER OF THEM ONE STATEMENT, so the user can answer this in one sentence:
--   - revert only Ice Strike: strike_count 1, scatter_radius 0, radius 2, emits_beats 2. Everything else
--     in this file stands. The art keeps drawing 21 shards for one hit, which is the fault that provoked
--     the conversion.
--   - or fix it from the ART side instead: lower `ice_strike`'s authored `count` so the sprites match the
--     one application. That is the client's to do and it satisfies the same rule from the other end.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. THE OTHER REACH CHANGES, named the way 0072 named Mass Fire Strike's 44% centre loss.
--
--   MASS MAGIC MISSILE LOSES 40 OF ITS 49 DAMAGED TILES. radius 3 (a 7x7) becomes scatter 1 (a 3x3), on
--   the user's own words - "the radius is much too large to be a mass magic missile" and "brought down to
--   a 3x3 damage area". Its centre damage is conserved to +3.4%, so this is a pure reach cut and a large
--   one. Reversible in one UPDATE if the reach is wanted back with the strikes kept.
--
--   MASS MAGIC MISSILE'S PICTURE IS THE ACTUAL FAULT, and shrinking it alone would not have fixed it. Its
--   `emits_beats` was 2 (one beat at the aim), so its art's eight authored sub-sprites were DECORATION on
--   a single beat: eight missiles, one damage application, no splash - exactly what the user reported.
--   strike_count 8 is the art's own `count`, so sprites become beats (4.42) and every missile the player
--   sees is now a hit that happened.
--
--   ITS SCATTER IS THE ONE PLACE THE ART IS DELIBERATELY NOT FOLLOWED. `mass_magic_volley` authors
--   `spread.radius 2.5`, which would be a 5x5 at least. The user is explicitly correcting that spread, so
--   their 3x3 wins over 4.33a here, and the ART IS NOW WRONG BY 2.5 TILES AGAINST THE DATA - the client
--   should bring `spread.radius` down to 1.0 to match. That is a client change, it is not made here, and
--   it is reported rather than left to be discovered.
--
--   MASS LIGHTNING ARROW'S STRIKE COUNT IS 5 AND ITS ART SAYS 3, which is the second art-versus-data
--   disagreement and is resolved the other way. 5 is Magic.cfg #56's own dice count (`5 6 20` - five dice
--   of six plus twenty), and 20 / 5 = 4 exactly, so five strikes of 1..6+4 reproduce 5..30+20 to the point
--   AND restore 1999's 5d6 curve that 0059's range conversion had flattened. Exact conservation beats a
--   count that the art applies to volley REPEATS rather than to impacts. The consequence is that its five
--   beats will each play a `count 3` volley - 15 sprites for 5 hits - so the client should drop that
--   `count` to 1. Also reported, not silently absorbed.
--
--   MASS ICE STRIKE keeps its 5x5 exactly (scatter 2 is what radius 2 was) and gains the per-drop splash
--   the user asked for. Its centre goes from ONE application to 11.88, which is the largest multiplier in
--   the file, and the magnitude is divided to match at a consistent -5.4%.
--
-- CHILL WIND AND MASS CHILL WIND ARE NOT CONVERTED, on the user's explicit rejection of multiple gusts:
-- "they authored chill wind, which is spawning a bunch of mini-chill winds instead of a single one". One
-- gust over a 5x5 is correct and neither spell is named below.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. FLIGHT SPEED +50%, AND WHICH WAY THE COLUMN READS.
--
-- `spells.beat_step_ms` IS MILLISECONDS PER TILE (0066, 0070). It is a duration, not a speed, so FASTER IS
-- A SMALLER NUMBER and +50% speed is a division by 1.5. Written out because moving it the wrong way would
-- look identical in a diff and be exactly backwards in play:
--
--   spell                 was  now   13-tile flight
--   -------------------   ---  ---   ------------------------------
--   fire_strike            50   33   650 ms -> 429 ms   (1.515x)
--   energy_bolt            42   28   546 ms -> 364 ms   (1.500x)
--   magic_missile          42   28   546 ms -> 364 ms   (1.500x)
--   mass_magic_missile     42   28   546 ms -> 364 ms   (1.500x)
--
-- 42 / 1.5 = 28 exactly. 50 / 1.5 = 33.33 and rounds to 33, which is 1.5% fast - the wire field is an
-- integer and 33 is the nearest it can express.
--
-- THE 22.0 TYPO IS STILL IN THE ART AND STILL NOT ABSORBED. 0070 recorded that `mass_magic_volley` - the
-- one entry whose name differs from its spell's - authors `speed_tiles 22.0` where its whole family
-- authors 24.0, ruled it a typo, and took the family's 42 rather than the literal 45. That typo is
-- UNCHANGED in the shipped archive (re-read for this file, not assumed), so 28 above is 42 / 1.5 and
-- derives from the family's 24.0. Read literally the art would give 1000/22 = 45, and 45 / 1.5 = 30. The
-- one-row, 8% disagreement 0070 declared is therefore carried forward unchanged rather than quietly
-- absorbed into a speed change, and correcting the art remains the client's to do.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. `emits_beats`: FOUR ROWS MOVE 2 -> 1, AND NONE OF THEM CHANGES WHAT THE COLUMN MEANS.
--
-- Mode 2 (`single_at_aim`) is a DEAD VALUE on a multi-strike row - the resolver draws one beat per strike
-- and discards the mode, as 0072 established - so the three rows this file makes multi-strike are moved to
-- 1 so the table states what happens instead of retaining a value the reader throws away:
-- mass_magic_missile o1, ice_strike o1 and mass_ice_strike o1. The column's type, default and CHECK are
-- untouched; 0073 only writes values into it.
--
-- The two ice spells' ordinal 2 (`apply_status`, the chilled rider) STAYS AT 0. Mode 0 is not dead - it
-- still means draw nothing - so it is a live value and changing it would add pictures nobody asked for.
--
-- TRIPLE ENERGY BOLT'S ordinal 2 IS LEFT AT 0, unchanged and unresolved, exactly as 0072 left it. Its
-- three strikes still draw nothing. The user has not ruled on it and the question is with them.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. WHAT THIS FILE DELIBERATELY DOES NOT TOUCH.
--
--   BLIZZARD          untouched, as every migration since 0055 has left it: hand-tuned by eye, signed off.
--   THE TWO CHILL WINDS  the user rejected multiple gusts explicitly (section 7).
--   LIGHTNING BOLT / BLOODY SHOCK WAVE  their ordinal 1 is a corridor, and spell_service strips the
--                     multi-strike pair off a `line_caster_to_target` row at load because a corridor has
--                     no single anchor to scatter around. No corridor row is named below and none should
--                     ever author the pair.
--   METEOR STRIKE     0071 gave it a point plus a splash and nothing since has been asked of it.
--   MASS FIRE STRIKE / TRIPLE ENERGY BOLT  geometry and magnitude untouched; the user said "at once", so
--                     they do not even take a stagger (section 2).
--   THE CAST-WIDE CAPS  `max_hits_per_target_per_tick` and `_total` stay 0 (uncapped) on every spell. The
--                     user's correction moved this cap to per-strike scope precisely so the cast-wide
--                     ones would not be used for it, and seeding 2 into one of them would cap a whole
--                     33-drop volley at 2 - the opposite of what was asked.
--   EVERY OTHER SPELL is unmentioned. Every statement below resolves its set through `spells.spell_name`,
--                     so no row outside the ones named can move.
--
-- ---------------------------------------------------------------------------------------------------
-- RE-RUNNABLE, and keyed on `spell_name` the way 0069, 0071 and 0072 all chose: outcome ids are internal
-- plumbing and a set id says nothing about which spell it means, so every statement can be checked against
-- the names in this header. Every seeding statement is an unconditional UPDATE writing ABSOLUTE values, so
-- it reaches the same state from any start including a re-run of itself. The two INSERTs carry
-- ON CONFLICT(id) DO UPDATE so a second application converges rather than duplicating a splash; 160 and
-- 161 are the next free ids (0071 took 159, and the live world.db at schema v72 was read to confirm 159 is
-- still the maximum before these were claimed). The two ALTER TABLEs are the only non-idempotent
-- statements, and the migration runner applies a file exactly once (schema_migrations).
--
-- VERIFIED ON A COPY OF THE LIVE world.db (schema v72, taken with its -wal and -shm sidecars as
-- claude_docs/environment.md requires), exactly as 0071 and 0072 were: applied to the copy and the whole
-- `spells` and `spell_outcomes` tables diffed row by row against the same copy unmigrated. Nothing outside
-- the rows named in this header moves.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE TWO COLUMNS. Both added at the END of their tables, so `SELECT *` keeps the column order every
-- existing reader already sees and an unmigrated database simply lacks them.

ALTER TABLE spell_outcomes ADD COLUMN strike_step_ms INTEGER NOT NULL DEFAULT 0
	CHECK (strike_step_ms >= 0);

ALTER TABLE spells ADD COLUMN max_hits_per_target_per_strike INTEGER NOT NULL DEFAULT 0
	CHECK (max_hits_per_target_per_strike >= 0);

-- ---------------------------------------------------------------------------------------------------
-- 2. THE CLIENT'S GROUND PREVIEW, moved to the area each spell now actually damages. Never read by the
-- resolver (world_runtime.cpp says so where collect_outcome_tiles begins) - which is exactly why it has to
-- be moved by hand, or the drawn-versus-damaged mismatch 0071 exists to close reopens pointing the other
-- way. `area_shape` moves from 0 (point) to 1 (rect) on the three spells that stop being points.

UPDATE spells
SET area_shape = 1,
    area_x_tiles = 1,
    area_y_tiles = 1
WHERE spell_name IN ('lightning_arrow', 'lightning', 'mass_lightning_arrow');

-- Mass Magic Missile's 7x7 preview follows its damage down to the 3x3 the user asked for. Its
-- `area_shape` is already 1.

UPDATE spells
SET area_x_tiles = 1,
    area_y_tiles = 1
WHERE spell_name = 'mass_magic_missile';

-- ---------------------------------------------------------------------------------------------------
-- 3. THE STAGGER. Each value is the spell's own authored `jitter_ms` step, read from the shipped art
-- (header section 2). Written as four statements rather than one CASE so each spell's number sits beside
-- its own name in any diff.

UPDATE spell_outcomes SET strike_step_ms = 80
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_strike');

UPDATE spell_outcomes SET strike_step_ms = 120
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_strike');

UPDATE spell_outcomes SET strike_step_ms = 130
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_lightning_arrow');

UPDATE spell_outcomes SET strike_step_ms = 100
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_magic_missile');

-- ---------------------------------------------------------------------------------------------------
-- 4. ENERGY STRIKE, ordinal 1: 5 strikes -> 8, the count its own art has always authored. Its 3x3 and its
-- per-strike splash are unchanged, so the damaged area does not move at all. The magnitude is divided by
-- 8/5; band 1..4 + bonus 3 rather than the roll-exact 1..5 + 2, for the reason given in the header.

UPDATE spell_outcomes
SET strike_count = 8,
    magnitude_min = 1,
    magnitude_max = 4,
    magnitude_bonus = 3
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'energy_strike');

-- ---------------------------------------------------------------------------------------------------
-- 5. MASS LIGHTNING ARROW, ordinal 1: the gap 0072 named and refused to guess at, now that the user has
-- answered it. Five strikes of 1..6+4 over a 3x3, each splashing radius 1 into it - which conserves the
-- aimed target's damage EXACTLY at every MAG and restores 1999's 5d6 (Magic.cfg #56, `5 6 20`).
--
-- `target` 1 -> 3 is a truthfulness change and not a behavioural one, the same kind 0071 made for Meteor:
-- multi_strike_anchor returns the resolved aim for target_entity and area_around_target alike, and the
-- multi-strike path never calls collect_outcome_tiles, so the two values resolve identically here. 3 is
-- what every other multi-strike row carries and what an area outcome should say.
--
-- `spells.target_kind` STAYS 1 (entity). The spell is still aimed at a creature and the volley scatters
-- around it; changing target_kind would change the cursor and what a click means, which nobody asked for.

UPDATE spell_outcomes
SET target = 3,
    strike_count = 5,
    scatter_radius = 1,
    radius = 1,
    magnitude_min = 1,
    magnitude_max = 6,
    magnitude_bonus = 4
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_lightning_arrow');

-- ---------------------------------------------------------------------------------------------------
-- 6. LIGHTNING ARROW: the aimed hit is halved and the other half becomes a radius-1 splash. 4..20+10
-- divides exactly two ways into 2..10+5, so the aimed target's damage is unchanged at EVERY MAG and the
-- eight tiles around it go from taking nothing to taking the same 2..10+5.
--
-- This is Energy Bolt's shape verbatim (0059) - an aimed roll plus an undrawn splash that pays no
-- experience - and it is where every column in the new row comes from rather than from a preference.

UPDATE spell_outcomes
SET magnitude_min = 2,
    magnitude_max = 10,
    magnitude_bonus = 5
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning_arrow');

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            roll_group, roll_weight,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, item_id, status_effect_id, creature_id, quantity,
                            grants_experience, emits_beats)
SELECT 160, outcome_set_id, 2, 1, 3, 1, 100,
       0, 1,
       2, 10, 5,
       5, 0, (1.0 / 3.3),
       0, 0, NULL, NULL, NULL, 1,
       0, 0
FROM spells
WHERE spell_name = 'lightning_arrow'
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
-- 7. LIGHTNING: the same split, and it divides exactly too. 4..28+12 becomes two rows of 2..14+6.

UPDATE spell_outcomes
SET magnitude_min = 2,
    magnitude_max = 14,
    magnitude_bonus = 6
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'lightning');

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            roll_group, roll_weight,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, item_id, status_effect_id, creature_id, quantity,
                            grants_experience, emits_beats)
SELECT 161, outcome_set_id, 2, 1, 3, 1, 100,
       0, 1,
       2, 14, 6,
       5, 0, (1.0 / 3.3),
       0, 0, NULL, NULL, NULL, 1,
       0, 0
FROM spells
WHERE spell_name = 'lightning'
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
-- 8. MASS MAGIC MISSILE, ordinal 1: eight missiles that are eight HITS. Its art has authored `count 8`
-- all along while `emits_beats 2` collapsed them into one application - eight sprites, one damage number,
-- which is exactly what the user reported. radius 3 -> scatter 1 is the 3x3 they asked for; radius 1 is
-- the per-missile splash, clipped into that box. 40 of its 49 damaged tiles go (header section 7).

UPDATE spell_outcomes
SET strike_count = 8,
    scatter_radius = 1,
    radius = 1,
    magnitude_min = 1,
    magnitude_max = 6,
    magnitude_bonus = 4,
    emits_beats = 1
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_magic_missile');

-- ---------------------------------------------------------------------------------------------------
-- 9. ICE STRIKE, ordinal 1: 21 shards, one per sprite its art draws, over the same 5x5. radius 0 because
-- the user specified NO splash for this one spell. THE MAGNITUDE IS UNTOUCHED - its divisor is 0.84 and
-- scaling up to correct a divisor below 1 would be inventing a number.
--
-- READ SECTION 6 OF THE HEADER BEFORE JUDGING THIS STATEMENT: it costs a 42% whiff on the clicked tile,
-- it is the loudest consequence in the file, and it reverts in one UPDATE.
--
-- Its ordinal 2 (the chilled rider) is not named here and does not move: one status application over the
-- whole 5x5, as before.

UPDATE spell_outcomes
SET strike_count = 21,
    scatter_radius = 2,
    radius = 0,
    emits_beats = 1
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'ice_strike');

-- ---------------------------------------------------------------------------------------------------
-- 10. MASS ICE STRIKE, ordinal 1: 33 drops, the count its art authors, over the same 5x5 (scatter 2 is
-- exactly what radius 2 was), each splashing radius 1 into it. The largest multiplier in the file - one
-- application on a centre target becomes 11.88 - so the magnitude is divided to match, at a consistent
-- -5.4% at every MAG. Its ordinal 2 (chilled) is not named and stays one area application.

UPDATE spell_outcomes
SET strike_count = 33,
    scatter_radius = 2,
    radius = 1,
    magnitude_min = 1,
    magnitude_max = 4,
    magnitude_bonus = 2,
    emits_beats = 1
WHERE ordinal = 1
  AND set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'mass_ice_strike');

-- ---------------------------------------------------------------------------------------------------
-- 11. MASS ICE STRIKE'S PER-STRIKE HIT CAP. Seeded exactly as asked. It refuses nothing - one strike can
-- only reach a given tile once - but it is the TIGHTEST SAFE value rather than a dead one: a cap of 1
-- would wrongly refuse the origin half of a moving target's step (header section 3). Kept as its own
-- statement so the finding has its own line in any diff and can be removed without disturbing the
-- geometry above it. Its cast-wide caps stay 0.

UPDATE spells
SET max_hits_per_target_per_strike = 2
WHERE spell_name = 'mass_ice_strike';

-- ---------------------------------------------------------------------------------------------------
-- 12. FLIGHT SPEED +50%. `beat_step_ms` is MILLISECONDS PER TILE, so these numbers go DOWN to make the
-- projectiles arrive sooner (header section 8). 42 / 1.5 = 28 exactly; 50 / 1.5 rounds to 33.

UPDATE spells SET beat_step_ms = 33
WHERE spell_name = 'fire_strike';

UPDATE spells SET beat_step_ms = 28
WHERE spell_name IN (
	'energy_bolt',
	'magic_missile',
	'mass_magic_missile');
