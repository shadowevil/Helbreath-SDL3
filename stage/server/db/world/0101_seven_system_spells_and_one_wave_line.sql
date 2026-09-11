-- release: 0.1.1-alpha
-- world.db schema v101: THE FOUR SYSTEM-SPELL COLUMNS, SEVEN SEEDED SPELLS, AND EARTH SHOCK WAVE
-- FINALLY DRAWING ONE LINE. Four columns are added to `status_effects`, three statuses and seven spells
-- are seeded, Cancellation gains three removals, and exactly ONE existing value moves - Earth Shock
-- Wave's corridor from beat mode 1 to beat mode 3. Section 9 names every row this file touches.
--
-- WHY. spells.md 4.50 items 20-31, the user's own specification of the remaining catalogue, plus the
-- residual 0100 section 4 measured and reported rather than guessed at:
--
--   item 20  Invisibility        "additively blends the player character with a white/yellow hue,
--                                making them slightly transparent and hides them from enemy players or
--                                entities. Footstep particles and sounds are not muted or hidden."
--   item 21  Detect Invisibility "to reveal players nearby (5x5 area from target tile) that are
--                                invisible."
--   item 22  Confuse Language    "jumbles the players incoming and outgoing chat messages. It makes it
--                                impossible to see what other players are saying anywhere for 15s."
--   item 23  Confusion           "makes spells harder to cast for 30s. Mostly just reducing their
--                                probability of casting."
--   item 24  Mass Confusion      "same as Confusion, except it's an AoE spell, in a 5x5 area from the
--                                target tile."
--   item 29  Possession          "takes any top ground item and pulls it into their inventory as if
--                                they were standing on the tile and using pickup. This includes when
--                                another player is standing on said item. It's like a thief spell."
--   item 31  Armor Break         "an attack on players equipped items. This deals a small amount of
--                                damage but deals 25% total per item durability on 3 random items. So 4
--                                strikes of this can potentially strip an item off of the player."
--
-- and, on the wave, the user on the build carrying 0095-0099: "Earth Shock Wave is supposed to be a
-- single line of continuously repeated art unlike blizzards."
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE FOUR COLUMNS ON `status_effects`, AND WHY EVERY DEFAULT IS THE PRE-MIGRATION BEHAVIOUR.
--
--   cast_success_modifier_pct  INTEGER  DEFAULT 0    Confusion / Mass Confusion (items 23-24)
--   jumbles_chat               INTEGER  DEFAULT 0    Confuse Language (item 22)
--   hides_from_enemies         INTEGER  DEFAULT 0    Invisibility (item 20)
--   inverts_movement           INTEGER  DEFAULT 0    Illusion Movement (item 27)
--
-- THE SERVER ALREADY READS ALL FOUR AND ALREADY WARNS FOR EACH BY NAME WHEN IT CANNOT FIND ONE
-- (spell_service.cpp:361). Its loader takes `SELECT *` and reads named cells, so a world.db without
-- these columns is not broken by them - it reads each as 0, and 0 is exactly "no penalty, no jumble,
-- nobody hidden, nobody reversed". The three FACTOR columns on this table cannot do that (a factor's
-- neutral value is 1.0 and an absent column reads 0.0), which is why they need a presence test and
-- these four do not. The binary and this file may therefore land in either order.
--
-- `inverts_movement` IS SEEDED NOWHERE AND THAT IS DELIBERATE. Illusion Movement (item 27) is not in
-- this file - it is a later migration - and the column is added now because the server loads it now.
-- It is also the one column here the server deliberately never ACTS on: inverting a player's movement
-- is a transform on the CLIENT'S INPUT, and a server that tried to enforce it would be second-guessing
-- keystrokes it does not see (world_runtime.h:1211). The column exists so the status can say it, the
-- gate can carry it, and the client can be told.
--
-- THE SERVER'S WARNING TEXT NAMES THE WRONG MIGRATION and must be corrected by the server agent:
-- spell_service.cpp:370-372 says these four arrive in "world.db 0100". 0100 is the Earth Shock Wave and
-- aura file and adds no column at all. THEY ARRIVE IN 0101 - this file. Reported to the PM with it; it
-- is one string and no behaviour.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. EARTH SHOCK WAVE DRAWS ITS SPINE AND NOTHING ELSE. ONE UPDATE, NO SCHEMA CHANGE.
--
-- 0100 section 4 recorded the residual honestly and named the fix rather than attempting it: "a beat
-- mode that draws an outcome's DIRECT tiles only. A corridor's direct tiles are exactly its walked
-- spine, one per step - the logged casts report '6 of 54 tiles direct' and '4 of 36 tiles direct' - so
-- such a mode draws ONE line of 6 and 4 beats, swept by the same beat_step_ms ramp, with the damage
-- footprint untouched." The server has now built it: `beat_mode_direct_only = 3`
-- (spell_service.h:92), and `beat_mode_draws_tile` answers true only for a tile the collector itself
-- marked `tile_source::direct` (:117).
--
-- NO COLUMN CHANGES AND THAT IS BY EARLIER DESIGN. 0069 rebuilt `emits_beats` as
-- `CHECK (emits_beats >= 0)` - an open floor rather than an enumeration - precisely so that a fourth
-- value would not need a table rebuild. It does not. This is one UPDATE on one row.
--
-- THE MEASURED EFFECT, from 0100's own two logged casts: o1's corridor drops from 24 and 22 drawn
-- tiles to 6 and 4 - one beat per walked step, which is the single line of continuously repeated art
-- the user asked for. THE DAMAGE FOOTPRINT DOES NOT MOVE BY ONE TILE: `emits_beats` is read in the
-- beat block alone and no application anywhere consults it, so the per-step 3x3 that 0092 fitted the
-- band to is exactly as it was.
--
-- DEPLOY ORDER MATTERS IN ONE DIRECTION ONLY, and it is the PM's to hold: THE BINARY MUST LAND BEFORE
-- OR WITH THIS FILE. A row carrying 3 in front of an older server is repaired to `per_tile` at load
-- with a warning per boot (`is_known_beat_mode` refuses it), so the wave silently goes back to drawing
-- its three-wide band. The reverse - a new binary against a world.db still at 100 - is a harmless
-- no-op, because nothing carries 3 until this file runs.
--
-- O3 STAYS AT MODE 2, AND 0100'S REASON FOR IT HAS EXPIRED. This is the paragraph a future reader
-- needs, because the argument that put it there is no longer true:
--
--   0100 SECTION 3 ARGUED that o3's beat "costs nothing in a normal cast", because "the corridor has
--   already claimed the aim tile by then - collect_line_tiles breaks within Chebyshev 1 of the aim and
--   paints a 3x3 around that step, which always contains the aim". THAT REASONING CAME FROM THE SPLASH
--   SQUARE, and under `direct_only` o1 no longer draws its splash square - it draws only the walked
--   spine, and the aim tile is never a walked step (0092 section 8: the walk breaks BEFORE reaching
--   it). So the aim tile is no longer claimed by the corridor, and o3's beat now survives in EVERY
--   cast rather than in the one cast with no corridor at all.
--
--   IT IS KEPT ANYWAY, on the server agent's recommendation and for two reasons. The visible cost is
--   ONE extra beat, on the aim tile, at the end of a line that was already sweeping towards it - it
--   reads as the line reaching one tile further, not as a burst, and o2 (the thing that DID read as a
--   burst) has been dark since 0100. And mode 2 is still the only thing standing between a self-aimed
--   cast and an invisible spell that deals damage: `collect_line_tiles` returns immediately when the
--   aim is the caster's own tile ("aimed at your own feet: there is no corridor",
--   world_runtime.cpp:6270), this spell is GROUND with `can_target_self 1` under 0082's uniform
--   targeting, and with o1 drawing nothing and o2 already at 0, mode 0 on o3 would leave the whole
--   cast drawing NOTHING while still applying o2's 3x3 and o3's tile. That is the failure 0085
--   section 3 stopped to name.
--
--   RECORDED HERE SO NOBODY RE-DERIVES IT. The row is correct for a different reason than the one
--   written on it in 0100, and a reader who checks 0100's arithmetic against `direct_only` will find it
--   fails and conclude the row is stale. It is not.
--
-- O2 IS NOT TOUCHED. It went to 0 in 0100 and stays there.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE SEVEN SPELLS, AND THE BOOK PAGE THEY LAND ON.
--
-- spells.md's "THE BOOK HAS NO SLACK LEFT" is binding here: the page holds 8 rows and the finished
-- 64-spell catalogue projects to c0 3 | c1 6 | c2 8 | c3 8 | c4 7 | c5 8 | c6 8 | c7 7 | c8 6 | c9 3,
-- with FOUR circles landing on exactly 8. A misplacement does not crowd a page, it makes a spell
-- unreachable. The assignment below is the one that fits, and the nine spells still unseeded are
-- listed with it so the fit can be checked rather than trusted.
--
--   spell                INT   circle   why that page
--   ------------------   ---   ------   -------------------------------------------------------------
--   possession            26     c2     c2 runs 20-32; 26 sits mid-page beside Fire Ball and Hold
--                                       Person, which are also 26
--   invisibility          30     c2     c2 closes at 8 with this row
--   detect_invisibility   30     c3     c3 runs 33-38 and had two slots; this takes one, Summon
--                                       Creature (38) takes the other. THE PAIR IS SPLIT BY ONE PAGE
--                                       and that is the cost of monotonic INT: putting both on c2 would
--                                       have pushed Possession (26) onto c3, a 7-point outlier on a
--                                       page of 33-38, to spare a 3-point one. Cosmetic either way -
--                                       both unlock at INT 30 whichever page they print on.
--   confuse_language      42     c4     c4 runs 45-48 and is projected to 7, not 8; 42 is the only
--                                       remaining spell between c3's 38 and c4's 45
--   confusion             75     c6     spells.md names c6's four completers: Scan (70), Confusion
--                                       (75), Armor Break (97), Resurrection (100)
--   armor_break           97     c6     C6, NOT C7. Restated by the server agent and required by the
--                                       book-slack section: c7 finishes at 7 WITHOUT Armor Break and
--                                       Resurrection, and putting either there makes nine.
--   mass_confusion       130     c7     c7 runs 105-135 and had exactly one slot; 130 fills it
--
-- CIRCLE COUNTS AFTER THIS FILE, against the projection. 48 spells become 55; nine remain.
--
--   circle  before  +this  after  projected  still to come
--   c0         3       -     3        3      -
--   c1         4       -     4        6      Recall (20), Stamina Drain (22)
--   c2         6      +2     8 FULL   8      -
--   c3         6      +1     7        8      Summon Creature (38)
--   c4         6      +1     7 FULL   7      -
--   c5         8       -     8 FULL   8      -
--   c6         4      +2     6        8      Scan (70), Resurrection (100)
--   c7         6      +1     7 FULL   7      -
--   c8         3       -     3        6      Illusion (150), Illusion Movement (160),
--                                            Mass Illusion (180)
--   c9         2       -     2        3      Mass Illusion Movement (200)
--
-- NO CIRCLE EXCEEDS 8 AND NONE WOULD IF EVERY REMAINING SPELL LANDED WHERE THE TABLE PUTS IT. Four
-- pages are now at the cap (c2, c4, c5, c7) and a fifth closes when Summon Creature lands. THERE IS NO
-- HEADROOM ANYWHERE except c8 and c9, and both are spoken for.
--
-- THE 1999 NUMBERS ARE TAKEN WHOLE except where the user overrode them, and each override is named:
--
--   spell                Magic.cfg #  mana  ReqInt  Cost   Last     seeded duration
--   ------------------   -----------  ----  ------  -----  -------  ----------------------------------
--   possession               26         25     26     500  0        -
--   invisibility             32         31     30     800  60 s     60 s   (agrees)
--   detect_invisibility      34         33     30     700  0        -
--   confuse_language         42         40     42    1300  120 s    15 s   USER OVERRIDE (item 22)
--   confusion                62         78     75    7500  20 s     30 s   USER OVERRIDE (item 23)
--   armor_break              66         90     97   20000  0        -
--   mass_confusion           71        125    130   15000  60 s     30 s   USER OVERRIDE - item 24 is
--                                                                          "same as Confusion", and 30
--                                                                          is what Confusion now is
--
-- CATEGORY, WHERE IT DIVERGES FROM 1999. `category` drives four things and only four (the entity-aimed
-- attack-permission gate, the no-damage-zone refusal, the ground-field offensive flag, and the ward
-- gate's mirror of the resolver), so the choice is cheap - but 0081 section 4 is explicit that a value
-- here is a POSITIVE STATEMENT and not a default, so each divergence is stated:
--
--   invisibility          1999 Category 1 -> ours 0 SUPPORT. It applies a boon and harms nobody. This
--                         is Berserk's precedent exactly (1999 Category 1, seeded 0 by 0097).
--   detect_invisibility   1999 Category 0 -> ours 1 OFFENSIVE. It takes a deliberate status off an
--                         unwilling target, which is the shape 0079's user ruling made Cancellation
--                         offensive for. Mechanically free today: the cast-time permission gate is
--                         entity-aimed only and this spell aims at GROUND, and the zone gate is
--                         exempted below. A one-line UPDATE if the user prefers the 1999 reading.
--
-- CASTABLE IN A NO-DAMAGE ZONE. 0081's rule is that the flag describes the SPELL, so all five spells
-- here that carry no damage outcome are exempted - and the sixth is not, deliberately:
--
--   POSSESSION IS REFUSED IN A NO-DAMAGE ZONE (flag 0) EVEN THOUGH IT DEALS NO DAMAGE. Stated because
--   it is the one row here that does not follow from the column's name. A safe zone that forbids
--   violence and permits theft is not a safe zone, and this spell takes another player's property off
--   the floor from range. 0081 section 5 measured that no no-damage zone exists in the game today - all
--   79 maps allow damage and no compiled map carries a nodamage tile - so this changes nothing in play
--   and is a statement about what the spell IS. Reversible in one line.
--
--   ARMOR BREAK IS REFUSED because it carries a damage outcome, which 0081 section 6 names as the
--   configuration fault the default exists to prevent.
--
-- BEAT_STEP_MS IS 0 ON ALL SEVEN, under 4.51's rule: the caster-to-tile ramp is paid only by a spell
-- whose projectiles actually cross the ground from the caster's hand. None of these seven does. Armor
-- Break is the only one with any claim to it and it has none: the effect happens ON the victim's gear,
-- not in the air between. THE DISCRIMINATOR IS THE ART, which lives in data/spells.json inside a
-- compressed .hba and cannot be read from here - so if `armor_break` turns out to author
-- `travels_from_caster`, this is a one-line UPDATE, exactly as 0095 flagged for Earthworm Strike.
--
-- SEVEN DISPLAY IDS ARE NAMED AFTER THEIR SPELLS AND NONE OF THEM IS VERIFIED TO EXIST. `display_id` is
-- the client's string-keyed display catalog and the server never validates it; an unknown id is the
-- client's problem and shows nothing. That is 0095's practice and its cost is the same: the client
-- agent has seven entries to author, or these are seven silent spells. Reported to the PM.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. CONFUSION'S NUMBER, AND THE ARITHMETIC THAT FORCES IT TO BE LARGE.
--
-- THE ROLL IT MODIFIES (world_runtime.cpp:6116):
--
--   success_chance = clamp(100 + (INT - 50) / 2 + cast_success_modifier_pct, 5, 100)
--
-- with `spell_mastery_default` 100 standing in for a magic-skill mastery that does not exist yet. The
-- 100 and the INT term are BOTH ADDED BEFORE THE CLAMP, so a caster arrives at the clamp already
-- holding (INT - 50) / 2 points of headroom that the modifier must spend before it does anything at
-- all. CALL THAT HEADROOM h:
--
--   INT      30    50    75   100   130   150   200
--   h       -10     0    12    25    40    50    75
--
-- THE SERVER FLAGGED THE TRAP AND IT IS REAL: AT INT 100 A MODIFIER OF -20 IS A COMPLETE NO-OP. It
-- takes 100 + 25 - 20 = 105 back to 100 and not one point below it. So is -25 (exactly 100). A seeded
-- value that does nothing is precisely the authored-but-inert shape hard rule 9 exists to catch, and it
-- would have been invisible: the spell would land, the icon would show, the timer would run, and every
-- cast would succeed.
--
-- THE FLOOR ON A VALUE THAT BITES EVERYBODY IS -76, AND IT IS FIXED BY A CONSTANT THIS FILE CANNOT
-- MOVE. `combat_config.h:201` sets `stat_cap_per = 200` - the per-stat hard cap, and the ceiling on any
-- character's Intelligence. The most resistant caster the game can produce therefore holds h = 75, so
-- any modifier weaker than -76 leaves that caster at 100% and immune. -75 is exactly the break-even and
-- is the worst possible value to seed: it looks like a strong number and does nothing to the only
-- casters the spell is aimed at.
--
-- SEEDED: -100, chosen so that the strongest caster in the game loses exactly one cast in four.
--
--   100 + 75 - 100 = 75.  A quarter of the top caster's attempts fail; nobody in the game is immune.
--
-- WHAT IT DOES ACROSS THE LADDER, so the whole shape is on the record and not just the anchor:
--
--   caster INT      30    50    75   100   130   150   200
--   chance %         5     5    12    25    40    50    75
--
-- THE LOW END IS HARSH AND THAT IS THE HONEST CONSEQUENCE, not an oversight. The clamp makes this
-- modifier asymmetric by construction: it is a flat subtraction against a defence that scales with INT,
-- so a caster who has not bought Intelligence has nothing to absorb it with. Three things make that
-- acceptable rather than merely tolerated. A fizzle COSTS NO MANA - the roll sits above the mana spend
-- (world_runtime.cpp:6122), so the price of being confused is tempo and not resources. The 5% FLOOR IS
-- NEVER REMOVED - it is the original's own rule and `spell_success_min_pct` is inside the clamp, so no
-- pile of confusions can make a cast certain to fail. And a character at INT 30 is not a caster; the
-- spell is aimed squarely at the people who are.
--
-- ONE STATUS, NOT TWO, AND THEREFORE ONE NUMBER. Item 24 is "same as Confusion, except it's an AoE
-- spell", so Mass Confusion applies status 15 at the same -100 for the same 30 s over a 5x5. The server
-- FOLDS this column additively across live statuses (world_runtime.cpp:4946, and its self-test checks
-- that two confusions make -80 from -40), but `reapply_policy` 0 (refuse) means these two spells can
-- never stack on one victim - a second cast on an already-confused target does nothing. The additive
-- fold is the mechanism waiting for a second, different status that carries this column; it is not
-- something the content can reach today.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. ARMOR BREAK: TWO NUMBERS FOR THE DURABILITY, AND A DAMAGE BAND THAT IS DELIBERATELY OFF THE CURVE.
--
-- THE DURABILITY HALF IS EXACT AND MUST STAY EXACT. `outcome_kind 15 damage_durability` reads
-- `magnitude` as the PERCENT OF MAXIMUM durability taken off each piece and `quantity` as how many worn
-- pieces are picked at random (shared/game/spell.h:254). Seeded 25 and 3, straight off the user's
-- sentence.
--
--   PERCENT OF MAXIMUM, NOT OF REMAINING, is what makes "4 strikes of this can potentially strip an
--   item" true. Off the remaining value, four bites of 25% leave 32% of the bar and strip nothing ever.
--   The user's own arithmetic is the specification of which one this is, and the resolver implements
--   maximum (world_runtime.cpp:10687).
--
--   AND THE PERCENT MUST NOT SCALE WITH MAG, which is the one authoring trap on this row.
--   `roll_outcome_magnitude` applies `scale_stat` to whatever it is given, so seeding scale_stat 5 here
--   would make the bite 42% at 200 MAG and THREE strikes would strip a piece - the user's four would be
--   wrong. `scale_stat 0` and `scale_percent_per 0.0`, with magnitude_min = magnitude_max = 25, is what
--   makes it a flat quarter for every caster. This is the ONE damage-carrying spell in the catalogue
--   with an unscaled magnitude on any row, so it will read as an omission. It is not.
--
--   THE BREAK IS NOT SEEDED AND MUST NOT BE. An item worn to zero unequips itself at the point
--   durability reaches zero, which is a system rule every wear source inherits; this outcome spends
--   durability through that same path. "Four strikes strip an item" is a consequence, not a feature
--   anybody authored twice.
--
-- THE DAMAGE HALF. 0092's curve, evaluated for this spell:
--
--   target_damage = 1.333375 * (required_int * mana_cost) ^ 0.481382
--   armor_break:  97 * 90 = 8730  ->  105.22 per target at 200 MAG
--
-- AND THAT IS NOT WHAT IS SEEDED, because the user's sentence says "a small amount of damage" and 105
-- is Earthworm Strike's neighbour. The conflict is worth stating plainly rather than resolving
-- silently, BECAUSE 1999 IS ON THE CURVE'S SIDE: Magic.cfg gives Armor Break the triple `7 6 17` twice,
-- which is Earthworm Strike's triple EXACTLY, at the same ReqInt 97 and the same earth attribute. The
-- original thought this spell hit as hard as its twin and charged 20000 gold for the durability on top.
-- The user's sentence overrides it, and this file follows the user.
--
--   SEEDED TARGET: 25.0 per target at 200 MAG - ONE QUARTER of Earthworm Strike, the spell 1999 made it
--   a twin of. That is the anchor, and it is chosen because it is the only one available that is not
--   taste: a quarter of the twin, rather than a fraction of a curve the spell has been taken off.
--
--   THE BAND FOLLOWS BY 0095'S METHOD, unchanged. `multiplier = target / reference_measured`, applied
--   to the reference band's endpoints and rounded OUTWARD:
--
--     spell        copies             reference band  reference lands  multiplier  band    lands
--     armor_break  earthworm_strike   34-86           100.00           0.2500      8-22    25.00
--
--   MULTIPLICITY IS IDENTICAL, which is what makes earthworm_strike the right reference: a victim of
--   either takes exactly ONE full roll (Earthworm Strike's victim stands on the impact tile of an
--   area_around_target, so its 50% splash prices the ring around them; Armor Break's victim is the
--   named target of a radius-0 row, so no splash is read at all). Re-simulated through
--   `roll_outcome_magnitude`'s own `lround(roll * (1 + MAG * 0.33333 / 100))` over every value of the
--   band: the mean of lround(r * 1.66666) for r = 8..22 is 375 / 15 = 25.00 EXACTLY, so the outward
--   rounding costs nothing here at all.
--
--   THE 25% AND THE QUARTER ARE A COINCIDENCE. The durability figure is the user's and the damage
--   multiplier is derived from a different quantity entirely; neither implies the other, and moving one
--   does not move the other.
--
-- WHERE IT LANDS, per target at 200 MAG, against its own circle and the bottom of the ladder:
--
--   c1  energy_bolt 23.3 | ARMOR BREAK 25.0 | c2 fire_ball 31.6
--   c6  ARMOR BREAK 25.0 | energy_strike 75.6 | mass_fire_strike 86.7 | mass_chill_wind 94.2 |
--       earthworm_strike 100.0
--   c7  lightning_strike 117.3 | bloody_shock_wave 125.2 | mass_ice_strike 132.9
--
-- SO A CIRCLE-6 SPELL NOW DEALS LESS THAN A CIRCLE-1 ONE BY A WHISKER, AND THAT IS THE INTENT. 0092
-- section 5 already warned that an authored band stopped being a legible measure of strength once
-- multiplicity varied; this goes further and puts the LANDED figure out of circle order too. The reason
-- is in the row next to it: Armor Break's payload is not damage, it is a quarter of three pieces of
-- someone's kit, and 1999 priced that at 20000 gold - more than any other circle-6 spell and more than
-- most of circle 7.
--
-- 0092'S MONOTONICITY GUARANTEE IS NOT AFFECTED, and it was checked rather than assumed. That guarantee
-- holds over spells ON the curve; Armor Break is off it, exactly as 0094's six field spells are, and is
-- excluded from the product table for the same reason. WORTH RECORDING ANYWAY: its product 8730 sits
-- cleanly between earthworm_strike's 7760 (c6) and lightning_strike's 11070 (c7), so putting it ON the
-- curve would NOT have broken monotonicity either. The only reason it is off the curve is the user's
-- sentence, and nothing arithmetic forced it.
--
--   c0 96 | c1 360 | c2 702 | c3 1122 1216 1224 | c4 1800 2024 2304 | c5 2900 3300 3540 |
--   c6 4355 6000 6930 7760 [8730 excluded] | c7 11070 12600 14160 | c8 19200 26560 | c9 33150 36000
--
-- ORDINAL 1 IS THE DAMAGE AND ORDINAL 2 IS THE DURABILITY, which is the catalogue's standing rule (a
-- target killed by the damage is not left as a frozen corpse). Only the damage row spends hit budget -
-- `spends_hit_budget` is `kind == damage` - so the uniform cap of 3 is nowhere near either row.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. CANCELLATION GAINS THREE REMOVALS, TAKING IT FROM NINE TO TWELVE.
--
-- 0079's rule, set by the user: "It should not strip any effect statuses, only deliberate statuses."
-- The axis is whether the status was the POINT of what applied it or a rider a damaging spell left
-- behind. ALL THREE NEW STATUSES PASS THE ONLY TEST 0079 OFFERS - each IS its spell entirely.
-- Invisibility has no damage roll, Confuse Language has no damage roll, Confusion has no damage roll;
-- there is no "rider" reading available for any of them.
--
-- 1999 AGREES ON INVISIBILITY specifically: the handler quoted in 0068's header cleared "invisibility,
-- illusion, the two defense shields, magic protection, arrow protection, illusion movement, berserk and
-- ice". The user's rule and the original land in the same place again.
--
-- CANCELLATION IS NOW THE ANSWER TO INVISIBILITY ON ONE TARGET AND DETECT INVISIBILITY IS THE ANSWER
-- OVER AN AREA, which is not a duplication worth removing: one costs INT 135 and names a single victim,
-- the other costs INT 30 and sweeps a 5x5. Both existing is the 1999 shape.
--
-- TWELVE REMOVALS ALL FIRE UNDER A CAP OF 3 for the reason 0097 section 5 recorded: the hit budget is
-- spent only by `kind == damage`, and Cancellation carries no damage outcome at all.
--
-- 0097 FLAGGED THE PER-ROW LIST AS REACHING ITS LIMIT and this file is the next turn of it: twelve
-- deliberate statuses, twelve rows, still complete - and four more spells in 4.50 (Illusion, Mass
-- Illusion, Illusion Movement, Mass Illusion Movement) will each want one. `remove_status` is still an
-- exact-id match, so A STATUS IS NOT STRIPPED UNLESS A ROW NAMES IT. The `status_effects.status_class`
-- column 0079 proposed and did not build would replace all twelve with one; it needs a new arm of the
-- `remove_status` resolver, which is server code, so it is not attempted here.
--
-- THE THREE STATUSES NOT IN CANCELLATION'S LIST ARE STILL chilled, poison AND burn - the three effect
-- riders. Cure remains the answer to poison. That set has not changed since 0097.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. THE STATUS ROWS: SHAPE, POLICY, AND THE EMPTY DISPLAY IDS.
--
-- `exclusive_group` 0 ON ALL THREE. The only non-zero group in the table is group 1, the five wards,
-- and it exists so a player cannot silently downgrade one protection by casting another. None of these
-- three is a protection and none excludes another: a target can reasonably be invisible, babbling and
-- confused at once, and refusing the second because the first is running would be a cast gate nobody
-- asked for (0097 section 6 walked exactly this for the two holds).
--
-- `reapply_policy` FOLLOWS 0097'S SPLIT: afflictions REFUSE (0), boons REFRESH (1). So `babbling` and
-- `confused` are 0 - a second cast on an already-affected target does nothing and the caster has thrown
-- the mana away, which is 1999's default and the same deal Hold Person, Paralyze and Inhibition
-- Casting take - and `invisible` is 1, matching Berserk and the wards, so re-casting it on yourself
-- tops the 60 s back up.
--
-- `breaks_on_damage` 0 ON ALL THREE, and for `invisible` that is a decision rather than a default. Item
-- 20 says nothing about being struck; what it does say is that "footstep particles and sounds are not
-- muted or hidden", which is the counterplay the user chose and it is a DETECTION counterplay, not a
-- damage one. Making it break on damage would add a second one nobody asked for. Detect Invisibility,
-- Cancellation and the 60 s clock are the three ways out.
--
-- `display_id` IS EMPTY ON ALL THREE, which is 0097's practice and its reason: 0100 section 6 recorded
-- that every UNUSED effect sheet the client has sampled carries all-zero pivots and draws a blob
-- growing down and to the right, so an unverified id is worse than none. Invisibility in particular
-- does not want an aura at all - item 20 asks for a RENDER TREATMENT on the character ("additively
-- blends the player character with a white/yellow hue, making them slightly transparent"), which is a
-- client authoring task keyed off the status, not a sheet this column can name.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. THE DESCRIPTIONS, AND THE TOKENS THEY MAY AND MAY NOT USE (0089'S RULE).
--
-- 0089 exists because a re-authored ladder left six descriptions describing spells that no longer
-- existed. Every number in the prose below is true of the rows in this file, and every placeholder is
-- one the client actually binds:
--
--   SPELL descriptions may weave {mana}, {required_int}, {required_spirit}, {element} (always), plus
--   {damage_min} / {damage_max} when the spell has a damage row and {status_duration} when it applies a
--   status (in_game_screen.cpp:3795-3804, spell_book_dialog.cpp:744-749).
--   STATUS descriptions may weave {remaining}, {defense_bonus}, {magic_protection_pct} and {stacks},
--   and nothing else (status_icon_bar.cpp:438). {status_duration} is deliberately NOT offered there.
--
-- AN UNBOUND TOKEN RENDERS VERBATIM rather than vanishing, which is why this matters. A FINDING WHILE
-- CHECKING IT, reported and NOT fixed here because it is outside this task: FOUR status descriptions
-- already in the database ask for tokens the client cannot bind, and print them raw -
-- `status_effect.chilled.description` uses {slow_pct}, `status_effect.poison.description` and
-- `status_effect.burn.description` both use {tick_interval}, and `status_effect.arrow_protection.
-- description` uses {arrow_protection_pct}. Only the last of the four is documented as known
-- (status_icon_bar.cpp records why it stays unbound). The other three are not, and each currently shows
-- a player a literal brace-wrapped token in a tooltip. It is a one-statement fix in a later migration
-- (write the literal numbers) or a client change (bind the tokens); it is the PM's to route.
--
-- NO DESCRIPTION ALREADY IN THE BOOK BECOMES UNTRUE. The only existing value this file moves is Earth
-- Shock Wave's o1 `emits_beats`, and `spell.earth_shock_wave.description` states the damage along the
-- length, the half-damage a pace to either side, and that the far end "is struck three times over" -
-- three DAMAGE facts, and `emits_beats` changes no application by a single tile. This is the same
-- check 0100 section 7 ran on the same row for the same reason.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. EVERY ROW THIS FILE TOUCHES, AND THE PROOF THAT NOTHING ELSE MOVES.
--
--   ADDED   status_effects            4 columns (section 1), every existing row taking the default
--   ADDED   status_effects            3 rows, ids 13-15
--   ADDED   spell_outcome_sets        7 rows, ids 55-61
--   ADDED   spells                    7 rows, ids auto-assigned from 49
--   ADDED   spell_outcomes           11 rows, ids 204-214 (8 for the new spells, 3 for Cancellation)
--   ADDED   localization             20 rows (7 spell name + description, 3 status name + description)
--   CHANGED spell_outcomes.emits_beats  id 189 (earth_shock_wave o1, the corridor)   1 -> 3
--
-- ONE VALUE CHANGES IN THE WHOLE DATABASE. Everything else is an INSERT at an id that did not exist.
--
-- PROVED RATHER THAN ASSERTED, on 0097's method: this file was applied to a snapshot of the live
-- bin/server/data/world.db (user_version 100, WAL and SHM copied together, taken read-only), and every
-- row of every table was diffed column by column against the same snapshot unmigrated.
--
--     RESULT: 1 row changed (spell_outcomes 189, emits_beats 1 -> 3), 0 rows removed. Added: 7 spells,
--     11 spell_outcomes, 7 spell_outcome_sets, 3 status_effects, 20 localization. 48 -> 55 spells,
--     80 -> 91 outcomes, 12 -> 15 statuses, 404 -> 424 localization rows. `PRAGMA foreign_key_check`
--     and `PRAGMA integrity_check` both clean on the migrated copy. The only other difference is the
--     schema_migrations / user_version bookkeeping and the four new columns reading their defaults on
--     the twelve pre-existing status rows.
--
-- NAMED EXPLICITLY BECAUSE THEY ARE THE ROWS MOST LIKELY TO BE ASSUMED COLLATERAL AND ARE NOT:
-- Blizzard's four outcomes and every one of its geometry columns; earth_shock_wave's o2 (190) and o3
-- (191), both left exactly as 0100 set them; earth_shock_wave's `beat_step_ms 27`; every band, radius,
-- cap, chance, mana cost, INT requirement, duration and circle already in the catalogue; status effects
-- 1-12 including status 8's `display_id`; every existing row of `status_effect_damage_modifiers`; and
-- Cancellation's nine existing outcomes, which keep their ids and ordinals while three are appended.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. RE-RUNNABLE, WITH THE ONE HONEST EXCEPTION EVERY ADD COLUMN IN THIS TREE CARRIES.
--
-- The four `ALTER TABLE ... ADD COLUMN` statements are not idempotent - a re-run raises "duplicate
-- column name" - and do not need to be: a migration file is applied exactly once per database, guarded
-- by `schema_migrations` and `PRAGMA user_version`. Each is legal under SQLite's ADD COLUMN
-- restrictions: NOT NULL with a non-null literal default, no PRIMARY KEY or UNIQUE, no foreign key, and
-- a CHECK the default satisfies.
--
-- Everything else converges from any starting state. Every INSERT carries ON CONFLICT DO UPDATE on its
-- natural key. The one UPDATE is 0085's and 0100's form - NOT keyed on the old value, so it plainly
-- sets 3 where 3 already is, and its predicate describes WHICH ROW this is rather than what it happened
-- to hold. Row identity is carried by the SHAPE, which is unique within the set:
--
--   o1  kind 1 damage, target 5 line_caster_to_target  <- the only line row in outcome set 47
--   o2  kind 1 damage, target 3 area_around_target     <- matched by neither term
--   o3  kind 1 damage, target 2 target_tile            <- matched by neither term
--
-- The set is reached through `spells.spell_name`, which is UNIQUE, so a renumbered outcome set does not
-- break the file and no literal outcome id appears in a WHERE clause.

-- ---------------------------------------------------------------------------------------------------
-- THE FOUR COLUMNS. Section 1. Every default is the pre-migration behaviour, and every one of them is
-- the type's own zero - which is why none of the four needs the presence test the factor columns take.

ALTER TABLE status_effects ADD COLUMN cast_success_modifier_pct INTEGER NOT NULL DEFAULT 0;

ALTER TABLE status_effects ADD COLUMN jumbles_chat INTEGER NOT NULL DEFAULT 0
	CHECK (jumbles_chat IN (0, 1));

ALTER TABLE status_effects ADD COLUMN hides_from_enemies INTEGER NOT NULL DEFAULT 0
	CHECK (hides_from_enemies IN (0, 1));

ALTER TABLE status_effects ADD COLUMN inverts_movement INTEGER NOT NULL DEFAULT 0
	CHECK (inverts_movement IN (0, 1));

-- NO CHECK ON cast_success_modifier_pct, DELIBERATELY. It is a signed shift on a roll that is already
-- clamped to [5, 100] at the point of use, so there is no value of it that can produce an illegal
-- chance - and a bound here would be a second, weaker copy of a clamp the server already owns. Section
-- 4: the floor that matters is a DESIGN floor (-76, from the INT 200 stat cap), not a data one, and a
-- CHECK cannot express it because it depends on the victim.

-- ---------------------------------------------------------------------------------------------------
-- EARTH SHOCK WAVE'S CORRIDOR DRAWS ITS SPINE. Section 2. `emits_beats` 3 is `direct_only`: one beat
-- per walked step and none on the tiles splashed around them, so the 3x9 band becomes one line. The
-- damage footprint is untouched. THE BINARY MUST LAND BEFORE OR WITH THIS.

UPDATE spell_outcomes
SET emits_beats = 3
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'earth_shock_wave')
  AND kind = 1
  AND target = 5;

-- ---------------------------------------------------------------------------------------------------
-- THE STATUSES. Ids 13-15; 12 (inhibited) is the highest in use. Sections 4 and 7.

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            damage_floor_hp, defense_bonus, display_id, speed_modifier_factor,
                            breaks_on_damage,
                            cast_success_modifier_pct, jumbles_chat, hides_from_enemies,
                            inverts_movement)
VALUES
	-- INVISIBILITY's status (item 20). positive 1 and reapply 1 (refresh), the boon shape. It gates
	-- NOTHING - the four blocks_* stay 0 - because being unseen takes nothing away from the person who
	-- is unseen. `hides_from_enemies` is read against the OBSERVER's relationship, so allies still see
	-- them, and the footsteps are not this column's business at all.
	(13, 'invisible', 1, 0, 1, 1,
	 0, 0, 0, 0, 0,
	 0, 0, '', 1.0,
	 0,
	 0, 0, 1, 0),

	-- CONFUSE LANGUAGE's status (item 22). `jumbles_chat` alone: the mouth is the only thing affected,
	-- and the server scrambles BOTH directions off this one flag - a message is jumbled if the speaker
	-- carries it or the listener does (world_runtime.cpp:13445), which is what makes the user's "both
	-- incoming and outgoing" one column instead of two.
	(14, 'babbling', 0, 0, 0, 1,
	 0, 0, 0, 0, 0,
	 0, 0, '', 1.0,
	 0,
	 0, 1, 0, 0),

	-- CONFUSION's status (items 23-24), shared by Confusion and Mass Confusion. -100 is derived in
	-- section 4 and is NOT a round number picked for looking serious: any value weaker than -76 is a
	-- no-op against a caster at the INT 200 stat cap, and -100 is the value at which that caster loses
	-- exactly one attempt in four.
	(15, 'confused', 0, 0, 0, 1,
	 0, 0, 0, 0, 0,
	 0, 0, '', 1.0,
	 0,
	 -100, 0, 0, 0)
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
	cast_success_modifier_pct = excluded.cast_success_modifier_pct,
	jumbles_chat = excluded.jumbles_chat,
	hides_from_enemies = excluded.hides_from_enemies,
	inverts_movement = excluded.inverts_movement;

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Ids 55-61; 54 (celebrating_light) is the highest in use.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(55, 'invisibility'),
	(56, 'detect_invisibility'),
	(57, 'confuse_language'),
	(58, 'confusion'),
	(59, 'mass_confusion'),
	(60, 'possession'),
	(61, 'armor_break')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS. `id` is omitted (0060 put the catalog on auto-increment), `duration_ms` is omitted (0093
-- retired its meaning), and `required_spirit` is omitted (0096's default 0 - Resurrection is the only
-- spell in 4.50 that wants it and it is not in this file). Section 3 for every circle and category.

INSERT INTO spells (spell_name, display_id, outcome_set_id,
                    behaviour, target_kind, area_shape, element, category,
                    required_int, required_level, mana_cost, circle, learnable, buyable, learn_cost,
                    cast_ms, cooldown_ms,
                    cast_range_tiles, area_x_tiles, area_y_tiles,
                    line_start_tiles, line_length_tiles, line_width_tiles,
                    tick_count, tick_interval_ms, hits_per_tick,
                    max_hits_per_target_per_tick, max_hits_per_target_total,
                    max_hits_per_target_per_strike, retarget_each_tick,
                    can_target_self, can_target_friendly, can_target_enemy, requires_wand,
                    beat_step_ms, castable_in_no_damage_zone)
VALUES
	-- POSSESSION. Magic.cfg #26: mana 25, ReqInt 26, cost 500, no Attr. GROUND-aimed because the TILE is
	-- the whole target - "this includes when another player is standing on said item" is the user saying
	-- occupancy is irrelevant. The ONE spell here refused in a no-damage zone despite dealing no damage
	-- (section 3).
	('possession', 'possession', 60,
	 2, 2, 0, 0, 1,          -- direct, GROUND, point, no element, offensive
	 26, 0, 25, 2, 1, 1, 500,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 0),                  -- ndz 0: a safe zone that permits theft is not a safe zone

	-- INVISIBILITY. Magic.cfg #32: mana 31, ReqInt 30, cost 800, Last 60 (which the user restated), no
	-- Attr. TILE-AIMED and SUPPORT, exactly as Berserk is - it applies a boon and harms nobody.
	('invisibility', 'invisibility', 55,
	 2, 2, 0, 0, 0,          -- direct, GROUND, point, no element, SUPPORT
	 30, 0, 31, 2, 1, 1, 800,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- DETECT INVISIBILITY. Magic.cfg #34: mana 33, ReqInt 30, cost 700, no Attr. A 5x5 FROM THE AIM, so
	-- area_x / area_y 2 - these are the HALF-extents the client draws its ground preview from, and the
	-- resolver reads the outcome's radius 2 to match. Offensive by 0079's ruling, exempt from the zone
	-- by Cancellation's precedent (section 3).
	('detect_invisibility', 'detect_invisibility', 56,
	 2, 2, 1, 0, 1,          -- direct, GROUND, rect preview, no element, offensive
	 30, 0, 33, 3, 1, 1, 700,
	 1280, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- CONFUSE LANGUAGE. Magic.cfg #42: mana 40, ReqInt 42, cost 1300, no Attr. 15 s, OVERRIDING
	-- Magic.cfg's 120 - the user's item 22. Entity-aimed, like every other affliction that names one
	-- victim.
	('confuse_language', 'confuse_language', 57,
	 2, 1, 0, 0, 1,          -- direct, ENTITY, point, no element, offensive
	 42, 0, 40, 4, 1, 1, 1300,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- CONFUSION. Magic.cfg #62: mana 78, ReqInt 75, cost 7500, no Attr. 30 s, OVERRIDING Magic.cfg's 20
	-- - the user's item 23. Its whole content is status 15; section 4 is where its number comes from.
	('confusion', 'confusion', 58,
	 2, 1, 0, 0, 1,          -- direct, ENTITY, point, no element, offensive
	 75, 0, 78, 6, 1, 1, 7500,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- ARMOR BREAK. Magic.cfg #66: mana 90, ReqInt 97, cost 20000, earth (Attr 1). CIRCLE 6, NOT 7 -
	-- section 3. Two outcomes, and section 5 is where both sets of numbers come from.
	('armor_break', 'armor_break', 61,
	 2, 1, 0, 1, 1,          -- direct, ENTITY, point, EARTH, offensive
	 97, 0, 90, 6, 1, 1, 20000,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 0),                  -- ndz 0: it carries a damage outcome

	-- MASS CONFUSION. Magic.cfg #71: mana 125, ReqInt 130, cost 15000, no Attr. "Same as Confusion,
	-- except it's an AoE spell, in a 5x5 area from the target tile" - so the same status 15 for the same
	-- 30 s, over Mass Chill Wind's geometry.
	('mass_confusion', 'mass_confusion', 59,
	 2, 2, 1, 0, 1,          -- direct, GROUND, rect preview, no element, offensive
	 130, 0, 125, 7, 1, 1, 15000,
	 1280, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1)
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
	max_hits_per_target_per_strike = excluded.max_hits_per_target_per_strike,
	retarget_each_tick = excluded.retarget_each_tick,
	can_target_self = excluded.can_target_self,
	can_target_friendly = excluded.can_target_friendly,
	can_target_enemy = excluded.can_target_enemy,
	requires_wand = excluded.requires_wand,
	beat_step_ms = excluded.beat_step_ms,
	castable_in_no_damage_zone = excluded.castable_in_no_damage_zone;

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOMES. Ids 204-214; 203 is the highest in use. `quantity` is listed explicitly because Armor
-- Break's durability row is the first in the catalogue where it means something other than a create or
-- summon count.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id, quantity,
                            grants_experience, emits_beats, splash_damage_pct)
VALUES
	-- POSSESSION. `steal_ground_item` (kind 14) on the aimed TILE. It names no item and no quantity -
	-- it takes whatever the top of the tile happens to be, which is the whole spell - and it resolves
	-- above the occupant loop, so it works on empty ground and it does not care who is standing there.
	-- emits_beats 2 (single_at_aim), Celebrating Light's mode: one beat at the tile, which is the whole
	-- footprint anyway.
	(209, 60, 1, 14, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,      0, 0, NULL, 1,  0, 2, 50),

	-- INVISIBILITY. 60 s of status 13 on whoever stands on the aimed tile, which for a self-cast is the
	-- caster. Berserk's shape exactly.
	(204, 55, 1,  6, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  60000, 0,   13, 1,  0, 1, 50),

	-- DETECT INVISIBILITY. `remove_status` (kind 7) of status 13 over a 5x5 centred on the AIM, not on
	-- the caster - radius 2 on an area_around_target. IT REVEALS FRIEND AND ENEMY ALIKE: remove_status is
	-- an exact-id match applied to every occupant, so an allied scout in the square loses it too. That is
	-- what a detection pulse is, and it is stated here because nothing else in the row says so.
	-- emits_beats 2: one pulse at the aim rather than twenty-five, the convention every 5x5 in the
	-- catalogue uses on its drawing row.
	(205, 56, 1,  7, 3, 2, 100,   0, 0, 0,  0, 0, 0.0,      0, 0,   13, 1,  0, 2, 50),

	-- CONFUSE LANGUAGE. 15 s of status 14 on one named victim. The user's override of Magic.cfg's 120
	-- lives HERE, on the outcome, because that is where a status rider's duration lives.
	(206, 57, 1,  6, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  15000, 0,   14, 1,  0, 1, 50),

	-- CONFUSION. 30 s of status 15 on one named victim.
	(207, 58, 1,  6, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  30000, 0,   15, 1,  0, 1, 50),

	-- MASS CONFUSION. The same status for the same 30 s over a 5x5 from the aim. One row, one status,
	-- one number - which is what "same as Confusion, except it's an AoE spell" means in data.
	(208, 59, 1,  6, 3, 2, 100,   0, 0, 0,  0, 0, 0.0,  30000, 0,   15, 1,  0, 2, 50),

	-- ARMOR BREAK, ORDINAL 1: THE DAMAGE. Band 8-22 at the uniform MAG rate, which lands 25.0 per target
	-- at 200 MAG - a quarter of Earthworm Strike, its 1999 twin (section 5). radius 0 on a target_entity
	-- row, so splash_damage_pct is never read; it carries the catalogue's 50 for uniformity only.
	(210, 61, 1,  1, 1, 0, 100,   8, 22, 0,  5, 0, 0.33333,  0, 0, NULL, 1,  1, 2, 50),

	-- ARMOR BREAK, ORDINAL 2: THE DURABILITY. magnitude 25 = the PERCENT OF MAXIMUM durability taken off
	-- each piece; quantity 3 = how many worn pieces are picked at random. scale_stat 0 AND
	-- scale_percent_per 0.0 ARE THE LOAD-BEARING VALUES HERE - a MAG-scaled percentage would be 42% at
	-- 200 MAG and the user's "4 strikes can strip an item" would be wrong (section 5). The band is
	-- min = max = 25 so the roll is a constant. emits_beats 0: the damage row above draws.
	(211, 61, 2, 15, 1, 0, 100,  25, 25, 0,  0, 0, 0.0,      0, 0, NULL, 3,  0, 0, 50),

	-- CANCELLATION GAINS THREE, at ordinals 10-12 following the nine it already carries. Section 6: all
	-- three statuses are DELIBERATE by 0079's test - each is the entire content of its own spell.
	-- `remove_status` spends no hit budget, so the uniform cap of 3 does not clip the twelfth any more
	-- than it clipped the ninth.
	(212, 34, 10, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,      0, 0,   13, 1,  0, 1, 50),
	(213, 34, 11, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,      0, 0,   14, 1,  0, 1, 50),
	(214, 34, 12, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,      0, 0,   15, 1,  0, 1, 50)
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
	splash_damage_pct = excluded.splash_damage_pct;

-- ---------------------------------------------------------------------------------------------------
-- THE LOCALIZATION. Section 8: every number below is true of the rows above, and every placeholder is
-- one the client binds. Namespace `spell` for the book, `status_effect` for the icon tooltip; both are
-- delivered by the content cache and neither is ever resolved onto the wire.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.possession.name', 'enUS', 'Possession', strftime('%s', 'now') * 1000),
	('spell.possession.description', 'enUS',
	 'Reaches out to a chosen tile and lifts whatever lies on top of it straight into your bag, exactly as though you had walked over and picked it up yourself. It does not care in the least that somebody is standing on it.',
	 strftime('%s', 'now') * 1000),

	('spell.invisibility.name', 'enUS', 'Invisibility', strftime('%s', 'now') * 1000),
	('spell.invisibility.description', 'enUS',
	 'Draws the light around whoever stands on the chosen tile until the eye slides off them, for {status_duration}. No enemy can see them at all - but their feet still fall where they fall, and the dust and the sound of it are not hidden from anyone who thinks to look down.',
	 strftime('%s', 'now') * 1000),

	('spell.detect_invisibility.name', 'enUS', 'Detect Invisibility', strftime('%s', 'now') * 1000),
	('spell.detect_invisibility.description', 'enUS',
	 'Throws a hard light over the five tiles by five centred on the chosen tile. Whatever is hidden inside that square is hidden no longer - the concealment is not pierced for a moment, it is broken outright, and it breaks for friend and foe alike.',
	 strftime('%s', 'now') * 1000),

	('spell.confuse_language.name', 'enUS', 'Confuse Language', strftime('%s', 'now') * 1000),
	('spell.confuse_language.description', 'enUS',
	 'Takes the words of a single foe apart for {status_duration}. Nothing they say reaches anybody unmangled, and nothing said to them arrives whole either.',
	 strftime('%s', 'now') * 1000),

	('spell.confusion.name', 'enUS', 'Confusion', strftime('%s', 'now') * 1000),
	('spell.confusion.description', 'enUS',
	 'Fogs a single mind for {status_duration}, so that spells slip away half-spoken. A hundred points come off the chance of any cast succeeding, less half a point for each point of Intelligence the caster holds above 50 - so the sharpest mind in the world is still left failing one attempt in four, and a dull one barely casts at all.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_confusion.name', 'enUS', 'Mass Confusion', strftime('%s', 'now') * 1000),
	('spell.mass_confusion.description', 'enUS',
	 'The same fog over the five tiles by five centred on the chosen tile, and for the same {status_duration}. Everyone caught inside loses the same hundred points off every cast, and keeps back the same half point of it for each point of Intelligence above 50.',
	 strftime('%s', 'now') * 1000),

	('spell.armor_break.name', 'enUS', 'Armor Break', strftime('%s', 'now') * 1000),
	('spell.armor_break.description', 'enUS',
	 'Strikes a single foe for {damage_min} to {damage_max} damage, which is a small blow and not the point of the spell. The point is what it does to what they are wearing: three pieces of it, chosen at random, each lose a quarter of their full durability - so four castings will break a piece off a body outright.',
	 strftime('%s', 'now') * 1000),

	('status_effect.invisible.name', 'enUS', 'Invisible', strftime('%s', 'now') * 1000),
	('status_effect.invisible.description', 'enUS',
	 'Unseen by enemies for 60 seconds. Allies still see them plainly, and so does anybody watching the ground - the footfalls and the dust they raise are not hidden. Detect Invisibility and Cancellation both end it early.',
	 strftime('%s', 'now') * 1000),

	('status_effect.babbling.name', 'enUS', 'Babbling', strftime('%s', 'now') * 1000),
	('status_effect.babbling.description', 'enUS',
	 'Every word in and every word out comes apart on the way. For 15 seconds nothing this mouth says arrives whole, and nothing said to it is understood.',
	 strftime('%s', 'now') * 1000),

	('status_effect.confused.name', 'enUS', 'Confused', strftime('%s', 'now') * 1000),
	('status_effect.confused.description', 'enUS',
	 'The mind will not hold a spell together for 30 seconds. A hundred points are struck off the chance of any cast succeeding, less half a point for each point of Intelligence above 50 - and however deep the fog gets, a cast is never certain to fail.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
