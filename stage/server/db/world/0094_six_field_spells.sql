-- release: 0.1.1-alpha
-- world.db schema v94: THE SIX FIELD SPELLS - Fire Wall, Fire Field, Poison Cloud, Spike Field, Ice
-- Storm and Cloud Kill. This is the CONTENT half of the ground-field venture: six `spells` rows, six
-- placement outcome sets, six payload outcome sets, fifteen `spell_outcomes` rows and twelve
-- localization rows. No column is added, dropped or altered, and no row that existed before this file
-- is written to.
--
-- 0093 built the mechanism and seeded nothing; this file is the switch. design/plans/ground_fields.md
-- section 10 step 3 is the instruction to split them, and its reason is 0067's restated: switching on a
-- dormant loop is worth being able to point at, and worth being able to revert on its own. Until this
-- file lands not one row in the database has `field_shape != 0`, and the whole field mechanism - the
-- second 20 Hz sweep, the two wire messages, the client's live-instance registry - runs on nothing.
--
-- WHY. User, 2026-09-07, naming the six type-14 spells of `Magic.cfg` as one venture (spells.md 4.50,
-- items 9-14), and adding the one requirement that made the schema move:
--
--     "these are square specific field spells, so we might need to add the ability to specify width and
--      height columns, used by only the field type spells."
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE TRAP THIS FILE EXISTS TO NOT FALL INTO: `field_shape` IS INVERTED AGAINST `Magic.cfg`'s Value11.
--
-- 0093's header carries the full argument; the operative sentence is that BOTH VALUES ARE LEGAL IN BOTH
-- SCHEMES, so a straight transcription of Value11 produces rows that load, resolve, draw and are
-- silently wrong. reference/original/HGServer/Game.cpp:19554 is unambiguous:
--
--     switch (m_pMagicConfigList[sType]->m_sValue11) {
--     case 1:   // wall - type
--     case 2:   // Field
--
--   1999:  1 = wall,  2 = field
--   ours:  1 = rect,  2 = wall        THE CONVERSION IS 1 <-> 2, EVERY TIME.
--
-- THE SWAP IS DONE EXPLICITLY HERE AND IS SHOWN RATHER THAN ASSERTED. Value11 IS NOT READ AT ALL BELOW;
-- every shape comes from the ground_fields.md section 7 seed table, which is already written in OUR
-- numbering. The table, with both columns side by side so the swap is checkable by eye:
--
--   spell           Magic.cfg triple   Value11  1999 means   OUR field_shape   this file writes
--   Fire Wall        1  1  2              1       wall         2 = wall              2
--   Fire Field       1  2  1              2       field        1 = rect              1
--   Poison Cloud    10  2  1              2       field        1 = rect              1
--   Spike Field      9  2  2              2       field        1 = rect              1
--   Ice Storm        8  1  0              1       (never read - Game.cpp:19608 has its own case)  1
--   Cloud Kill      10  2  2              2       field        1 = rect              1
--
-- FIRE WALL IS THE ONLY WALL. Had Value11 been copied straight across, Fire Wall would have become a
-- 5x1 RECT laid on the map axes and Fire Field a WALL five deep across the cast - one wrong shape each,
-- both of which resolve, draw and look plausible. Ice Storm's Value11 of 1 is inert in the original and
-- is inert here for a different reason: a 1x1 rect and a 1-cell wall place the identical single cell, so
-- the value cannot be observed. It is authored as a rect because a one-tile wall is a contradiction.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. `field_width` / `field_height` ARE FULL TILE COUNTS. NOT HALVED, NOT HALF-EXTENTS.
--
-- The one place in this schema where that is true (0093 section 2 argues why it was acceptable here and
-- refused for the strike spells at 4.49 BLOCKER 1). So the seed table's "5 x 1" is written as 5 and 1,
-- and its "3 x 3" as 3 and 3. An author who halves them out of habit gets a 1x1 Fire Field and a 1-cell
-- Fire Wall - a spell that places a single tile and looks merely weak.
--
-- The offsets the server derives (world_runtime.cpp collect_field_cell_offsets): width 5 -> -2..+2,
-- width 3 -> -1..+1, width 1 -> 0..0. An even count would put its extra cell on the POSITIVE side; none
-- is authored here, so that rule is untested by this file and is stated so nobody assumes it is proven.
--
-- `field_height` IS UNREAD ON A WALL and the validator says so. Fire Wall is written with height 1
-- anyway, because the seed table describes it as 5 x 1 and a 0 there would read as "not authored yet"
-- rather than as "a wall is a line".
--
-- ---------------------------------------------------------------------------------------------------
-- 3. WHERE EVERY NUMBER COMES FROM. reference/original/Files/GameConfigs/Magic.cfg, lines 34, 35, 40,
-- 48, 49 and 65, re-read for this migration rather than taken from any summary:
--
--   Num Name  Type Delay Last Mana range23 effect456 effect789 effect101112 ReqInt Cost Category Attr
--
--   40  Fire-Wall      14  0  30   42   1 1   2 8 0   2 8 0    1  1 2      45   1200  1  3
--   41  Fire-Field     14  0  30   48   1 1   2 8 0   2 8 0    1  2 1      48   1400  1  3
--   46  Poison-Cloud   14  0  30   48   1 1   0 15 0  0 0 0    10 2 1      49   1800  1  1
--   54  Spike-Field    14  0  30   56   1 1   2 8 0   2 8 0    9  2 2      56   2300  1  1
--   55  Ice-Storm      14  0  30   58   1 1   4 0 0   0 0 0    8  1 0      59     -1  1  4
--   73  Cloud-Kill     14  0  30  130   1 1   0 40 0  0 0 0    10 2 2     120  20000  1  1
--
-- WHAT IS TAKEN: ReqInt, ManaCost, Cost, Attr (the element), Category, and - for the first time in this
-- catalogue - `Last`.
--
-- WHAT IS NOT TAKEN, AND THIS IS THE SECOND TRAP: THE effect456 / effect789 TRIPLES ARE DEAD DATA FOR
-- BEHAVIOUR 14. Every one of the six above carries a triple, and not one of them is read by
-- DEF_MAGICTYPE_CREATE_DYNAMIC. The damage lives in the HANDLER - DynamicObjectEffectProcessor,
-- Game.cpp:30420 - which hardcodes it per object type. Only Poison Cloud's and Cloud Kill's `Value5` is
-- read at all, and it is a POISON LEVEL rather than a magnitude (section 6). Anyone who transcribes
-- `2 8 0` into a 2-16 band will have invented a number the original never had. This is the same shape as
-- 0055's `Last = 20` finding for Blizzard and 0068's for Poison, and it is now three for three.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. `Last` IS NOT DEAD DATA HERE, AND IT IS WHERE THE 30 SECONDS COMES FROM.
--
-- Worth stating precisely because 0055 taught the opposite lesson about the same column. For Blizzard,
-- `Last = 20` is never read and carrying it forward would have invented a twenty-second freeze. For
-- behaviour 14 it IS read, at every placement call (Game.cpp:19569, :19575, :19579, :19591, :19610):
--
--     iAddDynamicObjectList(..., m_pMagicConfigList[sType]->m_dwLastTime*1000);
--
-- and iAddDynamicObjectList stores it as the object's lifetime. All six carry `Last = 30`, so
-- duration_ms 30000 on every placement row is a QUOTATION, not a design choice. The client's staged art
-- already holds the same 30000 in its middle stage (ground_fields.md section 1), which is the picture
-- and the mechanism agreeing without either being derived from the other.
--
-- The per-cell jitter the original added at the same call - `if (dwLastTime != 0) dwLastTime +=
-- iDice(1,4)*1000` (Game.cpp:25543), so a wall dies raggedly instead of blinking out - is the SERVER's,
-- applied on top of this column. It is not authored here and must not be baked into the 30000.
--
-- `tick_ms` 1000 is the 1999 gate, read out of Game.cpp:47089 rather than chosen. It lives in data
-- precisely so it is tunable without another migration.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE DAMAGE IS NOT ON 0092'S CURVE, AND IT IS NOT MEANT TO BE. MEASURED, NOT ASSERTED.
--
-- 0092 re-derived every band in the catalogue from `damage = 1.333375 * (required_int * mana_cost) ^
-- 0.481382`, fitted to a PER-CAST, per-target figure at 200 MAG. These six are per-tick over thirty
-- ticks, which is a different damage model, so the curve is NOT applied to them. What it would have
-- predicted is recorded anyway, because that comparison is the only way to see where they sit:
--
--   spell          INT  mana  product   curve says   per tick @200 MAG   30 ticks   ratio
--   Fire Wall       45    42     1890         50.4                5.83      175.0    3.5x
--   Fire Field      48    48     2304         55.4                5.83      175.0    3.2x
--   Poison Cloud    49    48     2352         56.0                5.83      175.0    3.1x  + venom
--   Spike Field     56    56     3136         64.3                8.33      250.0    3.9x
--   Ice Storm       59    58     3422         67.0               18.33      550.0    8.2x
--   Cloud Kill     120   130    15600        139.2                7.50      225.0    1.6x  + venom
--
-- (per tick = mean of the band x 1.66666, the MAG-200 factor `1 + 200 * 0.33333 / 100`, matching
-- roll_outcome_magnitude's own order of operations. The bands are the 1999 dice, section 7.)
--
-- THE RATIO IS THE PRICE OF STANDING STILL FOR THIRTY SECONDS and nobody does. A field is area denial;
-- crossing one costs two or three ticks, not thirty. But three of the six are worth naming out loud:
--
--   ICE STORM AT 8.2x IS THE OUTLIER OF THE FILE. Its band is the 1999 `dice(3,3)+5` and its 5x5 reach
--   is the 1999 area, so every input is a quotation - but it is the only one of the six whose damage is
--   both the highest per tick AND spread over 25 tiles from a single drawn cell. If one number in this
--   file is reviewed first, it is this one. ground_fields.md 6d asked for exactly that review pass.
--   CLOUD KILL AT 1.6x IS THE ONLY ONE NEAR ITS PREDICTION, because its INT-by-mana product is six times
--   the next spell's. Its 5x5 makes it the widest hazard in the game regardless.
--   SPIKE FIELD OUT-DAMAGES BOTH FIRES because 1999 gave it `dice(2,4)` against their `dice(1,6)`, and
--   in 1999 it only ever fired on the step ONTO the tile. As a 1 Hz tick that band is worth more than
--   it was. Flagged rather than adjusted - the deviation is section 8's, the number is the original's.
--
-- THE 0092 MONOTONICITY GUARANTEE SURVIVES THIS FILE, and it had to be checked rather than assumed:
-- 0092 section 2 states that its zero circle-order violations depend on `required_int * mana_cost` being
-- monotone in circle across the seeded content, and that "IF A LATER SPELL IS SEEDED WHOSE INT-BY-MANA
-- PRODUCT STRADDLES A CIRCLE BOUNDARY, THIS FILE'S GUARANTEE DIES WITH IT". Re-run over all 27 spells
-- that now carry a damage row - the 21 that 0092 fitted plus these six, whose damage lives one hop away
-- on a payload set - the products by circle are:
--
--   c0     96 | c1    360 | c2    702 | c3   1122 1216 1224 | c4   1800 1890 2024 2304 2304
--   c5   2352 2900 3136 3300 3422 3540 | c6   4355 6000 6930 | c7  11070 12600 14160 15600
--   c8  19200 26560 | c9  33150
--
-- STILL STRICTLY INCREASING WITH NO CROSSING - every circle's products sit entirely above the previous
-- circle's, exactly as 0092 measured before these six existed. NO PRODUCT STRADDLES A CIRCLE BOUNDARY,
-- so 0092's guarantee is intact and no existing band needs re-deriving. (The six do not sit on the
-- curve at all - section 5 - so they could not have inverted it; the check is run because the property
-- 0092 depends on is a property of the CONTENT, and this file is content.)
--
-- ---------------------------------------------------------------------------------------------------
-- 6. THE POISON RIDERS ARE CONVERTED, NOT TRANSCRIBED: 12 AND 18, WHERE `Value5` SAYS 15 AND 40.
--
-- ground_fields.md section 7's seed table carries 15 and 40 for these two, straight out of Magic.cfg's
-- `Value5`. THOSE ARE 1999 POISON LEVELS ON A TWELVE-SECOND TICK, AND OUR POISON TICKS ONCE A SECOND, so
-- copying them across would not have preserved the original's venom - it would have multiplied it by the
-- cadence change, twelvefold. Measured, not inferred:
--
--   1999   DEF_POISONTIME = 12000 (HGServer/Game.h:67). PoisonEffect rolls iDice(1, level) once per
--          twelve seconds. Poison Cloud's level is 15, Cloud Kill's is 40.
--   ours   migration 0088 re-based poison onto a ONE-SECOND tick (status_effects.default_tick_ms
--          12000 -> 1000) and, in the same file, re-authored the two poison SPELLS' magnitudes for the
--          new cadence from the user's own table: Poison 15 -> 12, Mass Poison 40 -> 18.
--
-- THE 1999 PAIR (15, 40) IS THE SAME PAIR THE POISON AND MASS POISON SPELLS CARRY - 0068 read them out
-- of Magic.cfg's `1 15 0` and `1 40 0` - SO THE CONVERSION FOR THIS EXACT PAIR ALREADY EXISTS AND THIS
-- FILE APPLIES IT RATHER THAN INVENTING ONE. Poison Cloud takes 12 and Cloud Kill 18, which makes the
-- four venoms in the game two numbers rather than four: the field pair now sits on the live rows for
-- `poison` (magnitude 12) and `mass_poison` (18) exactly, same duration 8000, same status 6, same MAG
-- rate. Verified against world.db before this file was written, not assumed from 0088's header.
--
-- THIS IS A CONVERSION, NOT A BALANCE CHOICE, and the difference matters because a balance choice would
-- have been the user's to make. Transcribing a pre-conversion number onto a post-conversion tick is the
-- same class of fault as the `damage_type` renumber that silently left Magic Protection mitigating
-- nothing (0078, fixed by 0080, and hard-rules rule 9's own motivating case): the row loads, resolves
-- and draws, and only the arithmetic is wrong. Section 12's boot validator cannot catch it either - a
-- magnitude is wrong-but-named, legal to both languages, which is exactly what rule 9 says no automatic
-- check can see.
-- WHAT WAS AVOIDED, at 200 MAG, standing in the field for its whole life (the poison is re-applied every
-- tick and `poison` is reapply_policy 2 = overwrite), against what is authored below:
--
--                    field   venom top/s   tick mean   x30 s   +8 s residue   TOTAL
--   Poison Cloud  15  175         25          13.0       390        104        ~669   would have been
--                 12  175         20          10.5       315         84        ~574   AUTHORED
--   Cloud Kill    40  225         67          34.0      1020        272       ~1517   would have been
--                 18  225         30          15.5       465        124        ~814   AUTHORED
--
-- (top = magnitude x the MAG-200 factor 1.66666, lrounded, matching roll_outcome_magnitude; each tick
-- then rolls 1..top, mean (1+top)/2, and the floor of 1 is the resolver's hardcoded one - 0088 sect. 1.
-- The two residue figures are 0088's own "~84 and ~124 over the eight seconds", arrived at there from
-- the same two magnitudes, which is the cross-check that this pair is the pair 0088 authored.)
--
-- A 1067 HP warrior would have died twice over inside one un-converted Cloud Kill. At 18 the cloud is
-- still the deadliest thing on the ground and no longer a factor of two past everything else in the book.
--
-- DO NOT "RESTORE" 15 AND 40 ON THE STRENGTH OF SEEING THEM IN Magic.cfg OR IN THE SEED TABLE. The one
-- place 1999's 40 is still read is section 7's DICE BRANCH - `iV1 >= 20` picks iDice(1,8) for Cloud Kill
-- - and that test is against the ORIGINAL's level, never against the magnitude authored here.
--
-- WHAT IS NOT IN DOUBT about the two riders: the DURATION is 8000 and the tick is the status's own 1000,
-- which is 0088's "every poison has the same shape" applied without exception; the scaling is MAG at
-- 0.33333, matching the two poison spells; and Cloud Kill's rider sits at ordinal 2 behind its damage,
-- so a victim the tick just killed is never left as a poisoned corpse.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. THE BANDS, AND HOW THE 1999 DICE CONVERT.
--
-- spells.md 4.16: min = dice, max = dice x faces, and the bonus is held SEPARATE because scaling
-- multiplies the roll. The dice are read out of DynamicObjectEffectProcessor and the move handler, not
-- out of Magic.cfg (section 3):
--
--   FIRE     (Fire Wall, Fire Field)   iDice(1,6)      -> 1-6    Game.cpp:30699
--   PCLOUD   (Poison Cloud)            iDice(1,6)      -> 1-6    Game.cpp:30449, the iV1 < 20 branch
--   PCLOUD   (Cloud Kill)              iDice(1,8)      -> 1-8    Game.cpp:30450, the iV1 >= 20 branch,
--            picked by the ORIGINAL's poison level of 40 and not by the converted 18 this file authors
--            for the rider - the branch test reads Magic.cfg, the rider is ours (section 6).
--   SPIKE    (Spike Field)             iDice(2,4)      -> 2-8    Game.cpp:1365, the step-on handler
--   ICESTORM (Ice Storm)               iDice(3,3) + 5  -> 3-9 +5 Game.cpp:30555
--
-- ICE STORM'S +5 IS FOLDED INTO THE BAND AS 8-14 RATHER THAN KEPT AS A `magnitude_bonus`, and that is
-- 0087's rule rather than a shortcut: it set `magnitude_bonus` to 0 on every row in the catalogue,
-- because the user described every band as "band + MAG bonus" - i.e. the MAG scaling IS the bonus - and
-- the arithmetic of their two anchors admits no other solution. A bonus of 5 here would be the only
-- non-zero bonus in the database and would be the one number MAG does not lift. So 8-14, bonus 0, and
-- the whole band scales. (This is why Ice Storm reads 18.33 per tick at 200 MAG in section 5 rather than
-- 15.0: the +5 scales now, where in 1999 nothing did.)
--
-- ---------------------------------------------------------------------------------------------------
-- 8. WHAT DELIBERATELY DIVERGES FROM 1999. Six items, each flagged rather than smuggled in.
--
-- (a) A CELL DAMAGES ITS OWN TILE. 1999's FIRE and PCLOUD damaged a 3x3 around EACH object, so a 5-cell
--     Fire Wall harmed a 7x3 region and a target at the wall's centre sat inside three objects' 3x3s -
--     three d6 a second, about 315 over thirty seconds, from a picture five tiles wide. That is the lie
--     4.33 exists to prevent. Every payload here is `target_tile` at radius 0 except Ice Storm, whose
--     wide tick IS the spell and is authored as data where a reader can see it.
--
-- (b) SPIKE FIELD TICKS. In 1999 SPIKE was not in the sweep at all: it fired from the player MOVE
--     handler, on the step ONTO the tile, so standing still on spikes was free and NPCs never triggered
--     it. Seeded here as a 1 Hz tick like the other five. This is an improvement, not a transcription -
--     standing on spikes hurts, and creatures bleed on them where 1999's never did - and it is the
--     reason its 2-8 band is worth more than it was (section 5).
--
-- (c) ICE STORM'S RIDER IS `chilled` FOR 2 SECONDS, NOT A 20-SECOND FREEZE. 1999 registered the release
--     at `dwTime + 20*1000` (Game.cpp:30584). 0077 renamed the status to `chilled` and 0088 set EVERY
--     chill in the catalogue to 2000 ms, keyed on the status id so it reaches every rider. A 20000 here
--     would be the only chill in the game that is not two seconds. It is not weaker than it sounds: the
--     cell re-applies every second, so a body inside the storm is chilled continuously and for two
--     seconds after leaving. `chilled` is reapply_policy 0 (refuse), so the re-application is a no-op
--     while one is live and takes effect on the tick after it lapses - measured, and the reason the
--     policy is left alone rather than changed to refresh for this one spell.
--
-- (d) THE FIELD PAYS EXPERIENCE. 1999 credited a field kill to the VICTIM - `NpcKilledHandler(sOwnerH,
--     cOwnerType, sOwnerH, 0)` with the last damage forced to 0, whose own comment says it was to stop
--     players farming drops with fields - so nobody got the experience. Every damage row here carries
--     `grants_experience 1`, following 0068's deviation 1: "splash never pays" describes a splash that
--     accompanies an aimed roll, and where the area IS the whole outcome, it pays. The server still
--     pays nobody when the caster has logged out, which is the honest half of the 1999 behaviour.
--
-- (e) NO PER-PLACEMENT CRIMINAL BRAND. 1999 called bAnalyzeCriminalAction per tile at placement, before
--     anything was standing in the field, so laying a wall in a doorway was itself a crime. We brand on
--     the KILL (user, 2026-09-07), which the shared damage path already does, so this file authors
--     nothing for it and the correct amount of field-specific branding data is zero.
--
-- (f) THE CASTER BURNS IN THEIR OWN FIELD. Not a divergence from 1999 - which had no owner check either
--     - but worth stating because it is a consequence of 0082 rather than of this file: all three
--     `can_target_*` columns are 1 on all thirty-four existing spells and on these six, and ally and
--     self protection now live in the per-player safe-attack mode. With safe attack ON the placer is
--     skipped for the field's whole life, judged from the snapshot taken at placement; toggling it
--     afterwards does not reach a field already on the ground.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. THE DESCRIPTIONS CARRY LITERAL NUMBERS, BECAUSE NO PLACEHOLDER RESOLVES FOR A FIELD SPELL.
--
-- MEASURED IN THE CODE, NOT ASSUMED. cache_service.cpp load_spells builds its tooltip numbers by walking
-- the spell's OWN `outcome_set_id` and taking the first `damage` and first `apply_status` rows. A field
-- spell's own set holds exactly one row and it is a `place_field` - the damage lives one hop away, on
-- the set named by `field_outcome_set_id`, which that walk does not follow. So `has_damage` is false and
-- `tooltip_damage_max` is 0, and in_game_screen.cpp:3496 pushes the substitution values ONLY when
-- `tooltip_damage_max > 0`. The consequence is not a wrong number, it is a raw one: the book would print
-- the literal text "{damage_min}" on the page.
--
-- Hence prose with the numbers written out, which also satisfies the rule 0089 was written to restore -
-- a description states what the spell actually does - and the PM's requirement that a field's
-- description name its DURATION and its PER-SECOND effect. THE COST IS THAT A BAND CHANGE MUST CHANGE
-- ITS SENTENCE TOO; the fix, if that ever bites, is for the cache to follow `field_outcome_set_id` when
-- the spell's own set has no damage row, which is a server change and is reported rather than assumed.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. SIX PAYLOAD SETS, NOT FOUR.
--
-- ground_fields.md section 10 step 3 counts "four payload sets", on the reading that Fire Wall and Fire
-- Field are the same 1-6 damage row and could share one. They are given one each instead, for one
-- reason: 6d requires a review pass on ONE field before the other five are tuned, and a shared set makes
-- that impossible - every tweak to Fire Wall would silently move Fire Field with it. Six sets cost six
-- rows and make each of the six spells independently tunable, which is what the review pass needs.
--
-- ---------------------------------------------------------------------------------------------------
-- 11. THE COLUMNS WITH NO 1999 ANALOGUE, listed so none is smuggled in.
--
--   circle              Assigned by where each spell's `required_int` falls in the ladder 0086
--                       re-authored BY HAND from the user's own table. Read off the live rows, the
--                       occupied INT range of each page is 12 / 22-26 / 20-32 / 33-38 / 45-48 / 50-60 /
--                       67-77 / 105-135 / 160-166 / 195 - the c1/c2 overlap is REAL and not a typo
--                       (arrow_protection sits on page 2 at INT 20 while stamina_recovery sits on page
--                       1 at 22), which is what "the user's grouping, not a banding" means in practice.
--                       So 45 and 48 are circle 4, 49, 56 and 59 are circle 5, and 120 is circle 7.
--                       NOT a re-derived quantile banding - 0086 threw that away - so this is a
--                       placement INTO the user's grouping, and the book's shape becomes
--                       3/3/5/5/6/7/3/5/2/1 across circles 0-9. Circle 5 carrying seven spells is the
--                       lumpiest page in the book and is reported rather than smoothed: re-banding is
--                       the user's call, not a migration's.
--   cast_ms 1280        the 16-frame cast animation, the shared default. 1999 has no per-spell cast time.
--   cast_range_tiles 13 the shared spell_view_range_tiles floor, as every spell since 0059.
--   requires_wand 1     inherited from the catalogue, not from Magic.cfg, which has no such column.
--   behaviour 2         `direct`. A field needs no bespoke geometry: the placement outcome is applied at
--                       the aim and the shape lives on the outcome row. `ice_linear` (1) is Blizzard's
--                       corridor walk and is not what these do.
--   target_kind 2       GROUND. All six aim at a place, not at a body - there is no aimed entity roll
--                       for a click to mean, and 1999 placed every one of them at dX/dY.
--   beat_step_ms 0      WRITTEN EXPLICITLY, and it is the one column here where omitting it would be
--                       wrong: 0066 gave it DEFAULT 40, so an omitted column asserts a 40 ms flight
--                       cadence for a spell where NOTHING FLIES FROM THE CASTER (4.51). The placement
--                       row emits no beats at all, so 40 would be a cadence for a volley that does not
--                       exist.
--   castable_in_no_damage_zone 0   as every offensive spell. The per-cell placement gate skips
--                       `is_nodamage` tiles as well, so this is belt and braces at two levels.
--   splash_damage_pct   INERT on five of the six: a `target_tile` payload only ever resolves on the
--                       cell itself, where the server's `direct` test is true and no falloff applies.
--                       Ice Storm's area row is the exception and is written 100, because 1999's storm
--                       dealt the SAME iDice(3,3)+5 to all twenty-five tiles with no falloff - the
--                       default 50 would have quietly halved twenty-four of them.
--   emits_beats 0       on every row in this file. The placement row: THE CELLS ARE THE PICTURE, each
--                       streamed as its own `ground_field_appeared`, which is a live object with a
--                       lifetime where a beat is a one-shot render event a player walking into view ten
--                       seconds later would never receive. The payload rows: a field tick broadcasts
--                       `spell_hit` and never a beat, so the column is unread there; 0 is the truthful
--                       value and stops a reader concluding a field draws a volley.
--   area_x/area_y_tiles the CLIENT's footprint, and HALF-extents - the one convention `field_width` and
--                       `field_height` deliberately do not follow. Authored to match the FOOTPRINT THE
--                       SERVER DAMAGES (in_game_screen.cpp:4193 names it that): 2/0 for Fire Wall's
--                       5x1, 1/1 for the two 3x3s, 2/2 for the three 5x5s. ICE STORM IS AUTHORED 2/2
--                       AGAINST A SINGLE DRAWN CELL, on purpose: its damage really is a 5x5 and the
--                       preview must say what will be hit, not what will be seen. That divergence is
--                       ground_fields.md finding 3, named rather than accidental. All six emit no
--                       beats, so nothing in the client reads these two columns today - they are
--                       authored for the ground preview that will.
--   area_shape 1        `rect` on all six, INCLUDING Fire Wall. The enum has no `wall` member and
--                       adding one would be a shared-code change for a column the resolver never reads
--                       (4.32); `line` (3) is worse than rect, because in this enum a line means a
--                       corridor from the caster to the target and a fire wall is perpendicular to one.
--                       A 5x1 rect states the right dimensions and loses only the rotation, which lives
--                       on `field_shape = wall` where the server actually reads it.
--   display_id          the spell's own snake_case name for all six. ground_fields.md section 1 records
--                       that all six entries already exist in the client's data/spells.json and all
--                       four sheets are baked - `fire_wall` and `fire_field` on `fire_column_2`,
--                       `poison_cloud` and `cloud_kill` on `cloud_green`, `spike_field` on
--                       `particles_blue`, `ice_storm` on `tornado`. That file lives inside effects.hba
--                       and cannot be read from a migration, so this is the plan's measurement rather
--                       than this file's. An id the client does not know costs the spell its visual and
--                       nothing else, and is repaired by one UPDATE.
--   learn_cost / buyable  Cost -1 means NOT FOR SALE (4.22), so ICE STORM alone takes `buyable 0,
--                       learn_cost 0` while staying learnable. The other five carry their Magic.cfg
--                       prices.
--   spells.duration_ms  NOT WRITTEN, and its absence from the column list is deliberate. 0093 retired
--                       it: "do not write to spells.duration_ms, and do not read it. A field's lifetime
--                       is spell_outcomes.duration_ms on the place_field row." These six are the exact
--                       spells that column was created for, so this file is the first one that could
--                       have used it and the one place the retirement had to hold.
--
-- ---------------------------------------------------------------------------------------------------
-- 12. WHAT THE BOOT VALIDATOR WILL CHECK, AND HOW EVERY ROW BELOW SATISFIES IT.
--
-- Agreed with the server agent and implemented in spell_service.cpp. A `place_field` row must carry
-- `field_shape != 0`, `field_width > 0`, `field_height > 0` when the shape is a rect, `duration_ms > 0`,
-- `tick_ms > 0` and a NON-NULL `field_outcome_set_id`; the referenced payload set must exist and every
-- row in it must target `target_tile` or `area_around_target` and must not be `create_item` or
-- `place_field`. A row that fails is DROPPED and logged, never resolved wrong.
--
--   six placement rows   shape 1 or 2, width 5/3/3/5/1/5, height 1/3/3/5/1/5, duration 30000,
--                        tick 1000, payload set 41-46, all non-null and all existing.
--   nine payload rows    seven `target_tile` (2) and two `area_around_target` (3); six `damage` (1) and
--                        three `apply_status` (6). No `create_item`, no nested `place_field`.
--
-- 13. RE-RUNNABLE. The outcome sets and outcomes carry explicit ids and `ON CONFLICT(id)`; the spells
-- converge on `spell_name` (0060's rule - the id is auto-increment and nobody chooses it); the
-- localization rows converge on `(key, locale)`. A second application writes the same bytes. THE ID
-- BLOCKS: outcome sets 35-46 (34 was the highest), outcomes 170-188 (160 was the highest, and the gap
-- keeps this file's two blocks visibly separate from 0088's).

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Twelve: one PLACEMENT set per spell, which is what `spells.outcome_set_id` points
-- at, and one PAYLOAD set per spell, which is what its `place_field` row points at and what the field
-- applies at each cell on each tick. The `_payload` suffix is the whole distinction and it is worth the
-- five characters: a set that is never a spell's own set reads as an orphan otherwise.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(35, 'fire_wall'),
	(36, 'fire_field'),
	(37, 'poison_cloud'),
	(38, 'spike_field'),
	(39, 'ice_storm'),
	(40, 'cloud_kill'),
	(41, 'fire_wall_payload'),
	(42, 'fire_field_payload'),
	(43, 'poison_cloud_payload'),
	(44, 'spike_field_payload'),
	(45, 'ice_storm_payload'),
	(46, 'cloud_kill_payload')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS. `id` is omitted (0060) and `duration_ms` is omitted (0093's retirement, section 11).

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
	-- FIRE WALL. Magic.cfg #40: mana 42, ReqInt 45, cost 1200, fire (Attr 3). THE ONLY WALL of the six.
	-- area 2/0 is its 5x1 as half-extents; the rotation is on the outcome row (section 1).
	('fire_wall', 'fire_wall', 35,
	 2, 2, 1, 3, 1,          -- direct, GROUND, rect preview, fire, offensive
	 45, 0, 42, 4, 1, 1, 1200,
	 1280, 0,
	 13, 2, 0,
	 0, 0, 0,
	 1, 0, 1,                -- ONE resolution: the cast places the field and retires. The REPEAT is the
	 0, 0, 0, 1,             -- field's own, and none of the cast-scoped caps apply to it (6c).
	 1, 1, 1, 1,
	 0, 0),                  -- beat_step_ms 0: nothing flies from the caster (4.51)

	-- FIRE FIELD. Magic.cfg #41: mana 48, ReqInt 48, cost 1400, fire. Same flame as Fire Wall, hence the
	-- same field_group on its outcome row.
	('fire_field', 'fire_field', 36,
	 2, 2, 1, 3, 1,
	 48, 0, 48, 4, 1, 1, 1400,
	 1280, 0,
	 13, 1, 1,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 0, 1,
	 1, 1, 1, 1,
	 0, 0),

	-- POISON CLOUD. Magic.cfg #46: mana 48, ReqInt 49, cost 1800, earth (Attr 1).
	('poison_cloud', 'poison_cloud', 37,
	 2, 2, 1, 1, 1,
	 49, 0, 48, 5, 1, 1, 1800,
	 1280, 0,
	 13, 1, 1,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 0, 1,
	 1, 1, 1, 1,
	 0, 0),

	-- SPIKE FIELD. Magic.cfg #54: mana 56, ReqInt 56, cost 2300, earth. 5x5 - its Value12 is 2, a
	-- half-extent in the original, which is five across (section 3).
	('spike_field', 'spike_field', 38,
	 2, 2, 1, 1, 1,
	 56, 0, 56, 5, 1, 1, 2300,
	 1280, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 0, 1,
	 1, 1, 1, 1,
	 0, 0),

	-- ICE STORM. Magic.cfg #55: mana 58, ReqInt 59, cost -1 so buyable 0, water (Attr 4). ONE drawn cell
	-- and a 5x5 tick: area 2/2 is the DAMAGE, not the picture (section 11).
	('ice_storm', 'ice_storm', 39,
	 2, 2, 1, 4, 1,
	 59, 0, 58, 5, 1, 0, 0,
	 1280, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 0, 1,
	 1, 1, 1, 1,
	 0, 0),

	-- CLOUD KILL. Magic.cfg #73: mana 130, ReqInt 120, cost 20000, earth. The widest hazard in the game.
	('cloud_kill', 'cloud_kill', 40,
	 2, 2, 1, 1, 1,
	 120, 0, 130, 7, 1, 1, 20000,
	 1280, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 0, 1,
	 1, 1, 1, 1,
	 0, 0)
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
-- THE SIX PLACEMENT ROWS. One per spell, `kind` 12 (`place_field`), and the only rows in the database
-- with a non-zero `field_shape`.
--
-- `target` is 2 (`target_tile`) and `radius` 0 on all six. THE RESOLVER READS NEITHER: a place_field
-- outcome is handled above the footprint collection and then skipped entirely (world_runtime.cpp:7075),
-- so it collects no tiles and schedules no applications. 2 is written because it is the truthful
-- description - the field is laid at the aim tile - and a caster-centred or entity target here would
-- read as a claim the code does not make.
--
-- `magnitude` is 0 and `scale_stat` is `none`: a placement harms nobody. All the harm is in the payload
-- set, one hop away. `grants_experience` is 0 for the same reason - there is no roll to pay for.
--
-- THE FIELD GROUP is the stacking key `(map, tile, field_group)`, one cell per tile per group, newest
-- wins. It is authored so that FIELDS SHARING AN EFFECT SHARE A GROUP, which is what makes the server's
-- key agree with what the client draws: the client matches its live instances BY EFFECT and the server
-- does not know effects, so keying on the spell instead would let a Fire Wall cast over a Fire Field -
-- both drawing `fire_column_2` - show ONE flame and tick TWICE.
--
--   group 1  fire_wall + fire_field       both `fire_column_2`
--   group 2  poison_cloud + cloud_kill    both `cloud_green`
--   group 3  spike_field                  `particles_blue`
--   group 4  ice_storm                    `tornado`
--
-- Two DIFFERENT groups overlapping is not exclusive: a target inside a Fire Field and a Poison Cloud
-- takes both, every tick. 4.46's one-ward rule does not apply - exclusivity exists to stop a player
-- silently downgrading their own buff, and a hazard is not a buff.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id,
                            grants_experience, emits_beats,
                            field_shape, field_width, field_height, field_group, field_outcome_set_id)
VALUES
	-- FIRE WALL: shape 2 = WALL, five cells laid ACROSS the cast direction. The direction is the
	-- server's `direction_to`, not 1999's cGetNextMoveDir, so the drawn pattern and the damaged pattern
	-- are the same list (staged.md:117-120). field_height is unread on a wall (section 2).
	(170, 35, 1, 12, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  30000, 1000, NULL,  0, 0,   2, 5, 1, 1, 41),

	-- FIRE FIELD: 3x3 centred on the aim.
	(171, 36, 1, 12, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  30000, 1000, NULL,  0, 0,   1, 3, 3, 1, 42),

	-- POISON CLOUD: 3x3.
	(172, 37, 1, 12, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  30000, 1000, NULL,  0, 0,   1, 3, 3, 2, 43),

	-- SPIKE FIELD: 5x5.
	(173, 38, 1, 12, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  30000, 1000, NULL,  0, 0,   1, 5, 5, 3, 44),

	-- ICE STORM: ONE cell. 1999 never reached the shape switch for it (Game.cpp:19608 places a single
	-- object at the aim), and the width of the SPELL is on its payload row's radius instead.
	(174, 39, 1, 12, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  30000, 1000, NULL,  0, 0,   1, 1, 1, 4, 45),

	-- CLOUD KILL: 5x5, and 25 cells is the largest field in the file - well inside the server's
	-- max_field_cells clamp of 64, which exists so a mis-authored 40x40 cannot flood the wire.
	(175, 40, 1, 12, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  30000, 1000, NULL,  0, 0,   1, 5, 5, 2, 46)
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
	grants_experience = excluded.grants_experience,
	emits_beats = excluded.emits_beats,
	field_shape = excluded.field_shape,
	field_width = excluded.field_width,
	field_height = excluded.field_height,
	field_group = excluded.field_group,
	field_outcome_set_id = excluded.field_outcome_set_id;

-- ---------------------------------------------------------------------------------------------------
-- THE NINE PAYLOAD ROWS. What one CELL applies, once per `tick_ms`, as if the cell were the aim.
--
-- No new outcome vocabulary: six `damage` rows and three `apply_status` rows, the same shapes the
-- catalogue has used since 0055. `field_shape` is 0 on every one of them - a payload row is an ordinary
-- outcome, and a field inside a field never terminates (the validator refuses it).
--
-- `scale_stat` is `magic` (5) at 0.33333 on every damage row and on the two poison riders, which is the
-- uniform rate 0087 and 0088 set across the whole catalogue. The chill rider scales nothing, because a
-- duration is not a quantity (0088 section 1).
--
-- THE ORDINAL IS LOAD-BEARING on the three spells that carry a rider, and it is Blizzard's rule exactly:
-- the damage resolves first, so a victim the tick just killed is never left as a poisoned or frozen
-- corpse. The server skips a status on a corpse, and the ordinal is what makes that reachable.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id,
                            splash_damage_pct, grants_experience, emits_beats)
VALUES
	-- FIRE WALL and FIRE FIELD: iDice(1,6) on the cell's own tile. Two identical rows in two sets rather
	-- than one shared set, so the review pass can move one without the other (section 10).
	(180, 41, 1, 1, 2, 0, 100,   1,  6, 0,  5, 0, 0.33333,  0, 0, NULL,   50, 1, 0),
	(181, 42, 1, 1, 2, 0, 100,   1,  6, 0,  5, 0, 0.33333,  0, 0, NULL,   50, 1, 0),

	-- POISON CLOUD: iDice(1,6), then the venom. 12 is 1999's poison LEVEL of 15 carried onto our
	-- one-second tick by 0088's own mapping (section 6), which is why it lands on the `poison` spell's
	-- magnitude exactly: this number is the top of a PER-SECOND roll where 1999's was the top of a
	-- per-twelve-second one.
	(182, 43, 1, 1, 2, 0, 100,   1,  6, 0,  5, 0, 0.33333,  0, 0, NULL,   50, 1, 0),
	(183, 43, 2, 6, 2, 0, 100,  12, 12, 0,  5, 0, 0.33333,  8000, 0,  6,  50, 0, 0),

	-- SPIKE FIELD: iDice(2,4). No rider - 1999's spikes only ever did damage.
	(184, 44, 1, 1, 2, 0, 100,   2,  8, 0,  5, 0, 0.33333,  0, 0, NULL,   50, 1, 0),

	-- ICE STORM: the 5x5 tick around a single drawn tornado - `area_around_target` at radius 2, the one
	-- place in this file where a cell reaches past its own tile, and the only row that needs
	-- splash_damage_pct 100 (1999 dealt the same roll to all twenty-five tiles, section 11). The chill
	-- covers the same square, at 0088's uniform two seconds (section 8c).
	(185, 45, 1, 1, 3, 2, 100,   8, 14, 0,  5, 0, 0.33333,  0, 0, NULL,  100, 1, 0),
	(186, 45, 2, 6, 3, 2, 100,   0,  0, 0,  0, 0, 0.0,      2000, 0,  1,  50, 0, 0),

	-- CLOUD KILL: iDice(1,8) - the `iV1 >= 20` branch of the same 1999 handler, chosen by the ORIGINAL's
	-- level of 40 and not by the 18 below - then the stronger venom. 18 is that same 40 converted onto
	-- the one-second tick (section 6), so it is `mass_poison`'s magnitude exactly: the strongest venom in
	-- the game, half again as hard as Poison Cloud's, which is the relation 1999 drew between the two.
	(187, 46, 1, 1, 2, 0, 100,   1,  8, 0,  5, 0, 0.33333,  0, 0, NULL,   50, 1, 0),
	(188, 46, 2, 6, 2, 0, 100,  18, 18, 0,  5, 0, 0.33333,  8000, 0,  6,  50, 0, 0)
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
	splash_damage_pct = excluded.splash_damage_pct,
	grants_experience = excluded.grants_experience,
	emits_beats = excluded.emits_beats;

-- ---------------------------------------------------------------------------------------------------
-- NAMES AND DESCRIPTIONS. Server-authored content, so the unified localization table (0029) under the
-- `spell` namespace, delivered by the content cache and never resolved onto the wire.
--
-- NO NAMED PLACEHOLDERS, uniquely in this catalogue, and section 9 is the measurement behind that: the
-- cache resolves its tooltip numbers from the spell's OWN outcome set, a field spell's own set holds
-- only a `place_field` row, and the client pushes no substitution values at all when the resolved
-- damage is 0 - so "{damage_min}" would print verbatim on the page. The numbers are therefore written
-- into the prose, which is also what makes them true (0089's rule) and what lets each description name
-- its DURATION and its PER-SECOND effect, as a field's description must.
--
-- The bands quoted are the AUTHORED ones, pre-MAG-scaling, which is the same thing every other
-- description in the book quotes - the cache cannot know the reader's MAG, so a scaled figure would be
-- a lie to every character but one.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.fire_wall.name', 'enUS', 'Fire Wall', strftime('%s', 'now') * 1000),
	('spell.fire_wall.description', 'enUS',
	 'Lays a wall of flame five paces long across the chosen ground, standing square to the way you cast it. It burns for thirty seconds and takes 1 to 6 from anything standing in it every second.',
	 strftime('%s', 'now') * 1000),

	('spell.fire_field.name', 'enUS', 'Fire Field', strftime('%s', 'now') * 1000),
	('spell.fire_field.description', 'enUS',
	 'Sets the chosen ground alight a pace in every direction. The fire holds for thirty seconds and takes 1 to 6 from anything standing in it every second.',
	 strftime('%s', 'now') * 1000),

	('spell.poison_cloud.name', 'enUS', 'Poison Cloud', strftime('%s', 'now') * 1000),
	('spell.poison_cloud.description', 'enUS',
	 'A green fog settles over the chosen ground, a pace in every direction, and hangs there for thirty seconds. It takes 1 to 6 every second from anything inside it and leaves the poisoner''s own venom in the lungs, biting once a second for eight seconds after they get clear, though it stops short of killing.',
	 strftime('%s', 'now') * 1000),

	('spell.spike_field.name', 'enUS', 'Spike Field', strftime('%s', 'now') * 1000),
	('spell.spike_field.description', 'enUS',
	 'Drives spikes up through the chosen ground, two paces in every direction. They stand for thirty seconds and take 2 to 8 every second from anything on them - standing still is no escape, and beasts bleed on them as readily as men.',
	 strftime('%s', 'now') * 1000),

	('spell.ice_storm.name', 'enUS', 'Ice Storm', strftime('%s', 'now') * 1000),
	('spell.ice_storm.description', 'enUS',
	 'A single column of ice touches down on the chosen ground and tears at everything within two paces of it for 8 to 14 every second, for thirty seconds, chilling what it catches. Its reach is far wider than the storm looks.',
	 strftime('%s', 'now') * 1000),

	('spell.cloud_kill.name', 'enUS', 'Cloud Kill', strftime('%s', 'now') * 1000),
	('spell.cloud_kill.description', 'enUS',
	 'The deadliest of the fogs, covering the chosen ground two paces in every direction for thirty seconds. It takes 1 to 8 every second and leaves a venom that bites half again as hard as the lesser cloud''s, once a second for eight seconds after they get clear. It too stops short of killing.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
