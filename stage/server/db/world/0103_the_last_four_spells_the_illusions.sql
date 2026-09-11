-- release: 0.1.1-alpha
-- world.db schema v103: THE LAST FOUR SPELLS. WITH THIS FILE THE CATALOGUE IS COMPLETE AT 64.
-- ONE column is added to `status_effects`, two statuses and four spells are seeded, Cancellation gains
-- two removals, and NOT ONE EXISTING ROW IS CHANGED anywhere in the database. Section 10 names every row
-- this file touches and proves the zero.
--
-- WHY. spells.md 4.50 items 25-28, the user's own specification, and they are the four the list has been
-- waiting on since 0095 - every other item in it is seeded and running:
--
--   item 25  Illusion               "targets a single entity and makes the entities they see, nameplate
--                                   wise, show as friendly. So an enemy player would appear as a friendly
--                                   player."
--   item 26  Mass Illusion          "same as Illusion just an AoE spell in a 5x5 area from the target
--                                   tile."
--   item 27  Illusion Movement      "a single target which inverts the players movements."
--   item 28  Mass Illusion Movement "an AoE spell like Illusion Movement, but in a 5x5 area."
--
-- FOUR SPELLS, TWO STATUSES, TWO FLAGS. A "mass" form is the SAME status over a wider footprint - it is
-- not a second status and it is not a second number. Illusion and Mass Illusion share status 16
-- (`disguises_factions`); Illusion Movement and Mass Illusion Movement share status 17
-- (`inverts_movement`). That is the shape 0101 already used for Confusion and Mass Confusion, which share
-- status 15, and it is what the user's "same as X, except it's an AoE spell" means once it reaches data.
--
-- THE CLIENT HALF IS ALREADY BUILT AND DEPLOYED. Both flags ride `status_effect_cache_row` as trailing
-- u8 fields, all four display entries exist and every effect id they name resolves, and the client reads
-- the flags off the LOCAL PLAYER'S own status set - so the deception costs no packet and no per-observer
-- fan-out (protocol.h:1379-1397 carries the full argument). These four spells are inert today for exactly
-- one reason: no row carries either flag. This file is that row.
--
-- AND ONE THING THIS FILE CANNOT FIX, WHICH SECTION 9 IS ENTIRELY ABOUT: the server never LOADS either
-- column onto the cache row, so both flags still ship as 0 after this migration. Read section 9 before
-- concluding the feature is done.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. ONE NEW COLUMN, AND ONE THAT ALREADY EXISTS AND MUST NOT BE ADDED AGAIN.
--
--   disguises_factions  INTEGER  DEFAULT 0  NEW HERE.  Illusion / Mass Illusion (items 25-26)
--   inverts_movement    INTEGER  DEFAULT 0  0101.      Illusion Movement / Mass Illusion Movement (27-28)
--
-- `inverts_movement` WAS ADDED BY 0101 AND IS ONLY SEEDED HERE. 0101 added it ahead of its spells because
-- the server's loader already read it, and said so in as many words: "the column exists so the status can
-- say it, the gate can carry it, and the client can be told." The client has now landed the telling, so
-- item 27 needs NO schema change at all - only a status row that sets the column to 1. Re-adding it would
-- raise "duplicate column name" and take the whole migration down.
--
-- `disguises_factions` IS THE ONLY SCHEMA CHANGE IN THIS FILE. The name is the CLIENT AGENT'S, chosen to
-- match the verb+object house style 0101 set with `jumbles_chat`, `hides_from_enemies` and
-- `inverts_movement`, and it is used verbatim on both sides - the column here, the field on
-- `status_effect_cache_row`, and the client's own reader.
--
-- ITS DEFAULT IS THE PRE-MIGRATION BEHAVIOUR, like every flag on this table: 0 is "nobody is deceived",
-- which is exactly what the world does today. It is a binary with a CHECK, it is NOT NULL with a literal
-- default and it carries no key and no foreign key, so it is legal under SQLite's ADD COLUMN rules and
-- every one of the 15 existing status rows takes the 0 without being rewritten.
--
-- NEITHER FLAG IS EVER ENFORCED BY THE SERVER, and that is a design position rather than a gap.
-- `inverts_movement` is a transform on the CLIENT'S INPUT - a server that tried to enforce it would be
-- second-guessing keystrokes it does not see (world_runtime.h:1211) - and `disguises_factions` is a
-- transform on the CLIENT'S DISPLAY, applied per viewer at the point the nameplate is drawn. The server
-- stays the sole AUTHORITY on both (it decides who carries the status and for how long) while acting on
-- neither, which is the composer/renderer split in its cleanest form: the server states the semantics,
-- the client turns them into what a player sees.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE FOUR SPELLS, THE BOOK PAGE THEY LAND ON, AND THE FINISHED BOOK.
--
-- spells.md's "THE BOOK HAS NO SLACK LEFT" has governed every seed since 0095: the page holds 8 rows,
-- four circles land on exactly 8, and a misplacement does not crowd a page - it makes a spell
-- unreachable. 0101 projected where all nine remaining spells go, 0102 seeded five of them and restated
-- the projection for these four. This file follows that projection to the letter rather than re-deciding
-- it, and it is the last file that will ever have to.
--
--   spell                    INT   circle   why that page
--   ----------------------   ---   ------   ---------------------------------------------------------
--   illusion                 150     c8     c8 runs 160-180 today and 150 is the lowest entry on it.
--                                           0101 and 0102 both reserved this slot by name.
--   illusion_movement        160     c8     ties Meteor Strike exactly at 160
--   mass_illusion            180     c8     ties Inhibition Casting exactly at 180. c8 CLOSES AT 6,
--                                           which is its projected total - the ONLY page in the
--                                           finished book that ends below 7.
--   mass_illusion_movement   200     c9     ties Earth Shock Wave exactly at 200, the INT 200 stat cap.
--                                           c9 CLOSES AT 3.
--
-- CIRCLE COUNTS AFTER THIS FILE. 60 spells become 64 and NOTHING REMAINS.
--
--   circle  before  +this  after      projected  still to come
--   c0         3       -     3            3      -
--   c1         6       -     6            6      -
--   c2         8       -     8 AT CAP     8      -
--   c3         8       -     8 AT CAP     8      -
--   c4         7       -     7 DONE       7      -
--   c5         8       -     8 AT CAP     8      -
--   c6         8       -     8 AT CAP     8      -
--   c7         7       -     7 DONE       7      -
--   c8         3      +3     6 DONE       6      -
--   c9         2      +1     3 DONE       3      -
--                   ----   ----       -----
--                     +4     64          64
--
-- NO CIRCLE EXCEEDS 8 AND EVERY PAGE MATCHES ITS PROJECTION EXACTLY. Measured against the live
-- bin/server/data/world.db at user_version 102, not taken from the projection table: c8 holds
-- meteor_strike (160), mass_magic_missile (166) and inhibition_casting (180); c9 holds blizzard (195) and
-- earth_shock_wave (200). Four pages sit at the cap of 8 (c2, c3, c5, c6) and the other six are finished
-- below it. THE BOOK IS FULL IN THE SENSE THAT MATTERS: there is nothing left to place.
--
-- WHAT THAT UNLOCKS, STATED PRECISELY BECAUSE IT IS A CONDITION SOMEBODY WILL CHECK. spells.md 4.50 sets
-- one: "No release bump until the catalogue is complete... we still need the remainder of the spells we
-- talked about before any bump of versions." That condition is now SATISFIED - all 64 rows exist. It is
-- not itself an approval: a release bump is the user's call alone and no agent may treat this paragraph
-- as one.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE 1999 NUMBERS, EVERY OVERRIDE, AND A CONFIG FAULT THAT WOULD HAVE MADE TWO OF THESE DAMAGE
--    SPELLS.
--
--   spell                    Magic.cfg #  Type  Last  mana  ReqInt  Cost   Attr  Cat  seeded, where it
--                                                                                     differs
--   ----------------------   -----------  ----  ----  ----  ------  -----  ----  ---  -----------------
--   illusion_movement             77       21     0    130    160   27000   2     1   Type and Last both
--                                                                                     unusable (below);
--                                                                                     20 s authored
--   illusion                      80       16    20    143    150   27000   0     1   taken whole
--   mass_illusion                 90       16    60    200    180   35000   0     1   20 s, NOT 60 -
--                                                                                     section 4
--   mass_illusion_movement        95       21     0    200    200   27000   2     1   as #77; 20 s
--                                                                                     authored
--
-- THE CONFIG FAULT, AND IT IS WORTH THE PARAGRAPH BECAUSE IT WOULD HAVE INVERTED TWO SPELLS. In the
-- shipped Magic.cfg, #77 and #95 carry `Type 21` - DEF_MAGICTYPE_DAMAGE_AREA_NOSPOT, which is Meteor
-- Strike's and Mass Magic Missile's type - together with the damage triple `7 7 20` and a `Last` of 0.
-- AS SHIPPED, 1999'S TWO ILLUSION MOVEMENT SPELLS WERE AREA DAMAGE SPELLS THAT APPLIED NO STATUS AT ALL.
--
--   THE SERVER'S OWN HEADER SAYS THEY ARE NOT. HGServer/Magic.h:29 annotates
--   `DEF_MAGICTYPE_CONFUSE 16` with, verbatim, "Mass-Illusion, Illusion, Illusion-Movement,
--   Mass-Illusion-Movement" - all four. The code path exists; the data never reaches it.
--
--   THE SUB-EFFECT NUMBER PROVES IT INDEPENDENTLY. Type 16 stores Value4 into
--   m_cMagicEffectStatus[CONFUSE] and the client switches on it (Client/Game.cpp:39302-39320):
--   1 = Confuse Language, 2 = Confusion, 3 = Illusion, 4 = Illusion Movement (`m_bIllusionMVT`). #80 and
--   #90 carry Value4 = 3, which IS Illusion. #77 and #95 carry Value4 = 0, which is nothing - so even if
--   the type were corrected in place, the original's own data still names no sub-effect for them.
--
--   reference/analysis/bugs-and-quirks.md:331 reached the same conclusion independently and recommended
--   preserving the shipped data as oracle behaviour while ledgering the canon decision. THE USER HAS NOW
--   MADE THAT DECISION, in items 27 and 28, and it is the opposite of the shipped data: Illusion Movement
--   "inverts the players movements". So this file follows the user and the 1999 CODE, and departs from
--   the 1999 CONFIG. Neither spell carries a damage outcome.
--
--   OUR SCHEMA HAS NO `type` COLUMN, so the fault costs us nothing structurally - `behaviour` is our own
--   enum and all 64 rows are 2 (direct). What it does cost is the FOUR NUMBERS that arrived in the same
--   drifted row, and each is decided below rather than inherited silently.
--
-- ILLUSION MOVEMENT'S MANA IS 130, AND THE TWO 1999 CONFIGS DISAGREE ABOUT IT. spells.md section 7
-- records the drift by name: "Illusion-Movement mana 130 server / 150 client". Only the SERVER copy
-- survives in the frozen tree (reference/original/Files/GameConfigs/Magic.cfg), and it is the one that
-- actually charged the mana in 1999, so 130 is seeded and the client's 150 is noted as unverifiable from
-- here rather than averaged with it.
--
-- THE ATTR IS TAKEN WHOLE ON ALL FOUR, including the 2 (air) on the two drifted rows. That is 0102's
-- practice - Scan seeded element 1 and Resurrection element 2 although neither deals damage - and it is
-- FREE HERE FOR A REASON WORTH STATING: `element` is read by the mitigation path and by the book's
-- colour, and none of these four has a damage outcome for the mitigation path to reach. So the value
-- tints a book entry and nothing else. Illusion and Mass Illusion are Attr 0 (no element), which is the
-- same reading their Confusion siblings already carry.
--
-- COST IS TAKEN WHOLE and all four are purchasable: 27000, 27000, 35000, 27000. Mass Illusion Movement
-- costing the same as the two circle-8 spells while asking 40 more Intelligence is the original's own
-- pricing and is left alone; no rule in the catalogue ties cost to circle.
--
-- BEAT_STEP_MS IS 0 ON ALL FOUR, under 4.51: the caster-to-tile ramp is paid only by a spell whose
-- projectiles actually cross the ground from the caster's hand. Nothing here throws anything - the whole
-- content of every one of them is a status. Blizzard and Earth Shock Wave remain the only two rows in the
-- table with a non-zero ramp, and after this file they always will be.
--
-- CAST_MS IS 1280 ON ALL FOUR, which is what all 60 existing rows carry. Section 2 of 0102 explains why
-- Magic.cfg's `Delay` has no column here; none of these four carries a Delay anyway.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE DURATION IS 20 SECONDS ON ALL FOUR, AND THREE OF THEM HAD NO USABLE 1999 NUMBER.
--
-- Only ONE of the four arrives with a duration this project can use: Illusion (#80), `Last 20`.
--
--   #77 AND #95 CARRY Last 0 because they carry the wrong type (section 3). A damage spell has no
--   duration, so 0 is correct FOR THE SPELL THE CONFIG DESCRIBES and meaningless for the spell the user
--   specified. It also cannot be seeded: `apply_status without a duration` is one of the boot
--   validator's outright rejections (spell_service.cpp:82, self-tested at :1235), so a 0 here would not
--   be a short spell - the outcome would be DROPPED at load and the spell would do nothing forever,
--   silently. Authoring a number is not a preference, it is the only legal option.
--
--   #90 CARRIES Last 60 AND IT IS OVERRIDDEN DOWN TO 20. The user's item 26 is "same as Illusion just an
--   AoE spell in a 5x5 area from the target tile" - the mass form differs in FOOTPRINT and in nothing
--   else. The two spells share one status, and one status cannot hold two durations without becoming two
--   statuses. 0101 made exactly this call in the same direction for the same reason: Mass Confusion's
--   1999 `Last 60` was seeded as Confusion's 30, on the user's "same as Confusion". THE 20/60 SPLIT IS
--   1999'S OWN HABIT and not a considered pairing - Confusion/Mass Confusion carry the identical 20/60,
--   which is what makes it a pattern to override rather than a number to respect.
--
-- SO THE ANCHOR IS ILLUSION'S OWN 20, AND IT IS THE ONLY ONE AVAILABLE THAT IS NOT TASTE. It is the one
-- number the original authored for a member of this family through the code path the family actually
-- uses. The three that had none take it, which keeps the four spells one family and keeps each pair's
-- shared status honest.
--
-- 20 SECONDS SITS CORRECTLY IN THE LADDER, checked against the live rows rather than asserted. The
-- catalogue's afflictions get SHORTER as they get more expensive, because a high-circle disable is
-- aimed at a player rather than at a monster:
--
--   Hold Person        INT  26   30 s  (breaks on damage)
--   Paralyze           INT  36   15 s
--   Confuse Language   INT  42   15 s
--   Confusion          INT  75   30 s
--   Mass Confusion     INT 130   30 s
--   ILLUSION           INT 150   20 s
--   ILLUSION MOVEMENT  INT 160   20 s
--   MASS ILLUSION      INT 180   20 s
--   Inhibition Casting INT 180   15 s
--   MASS ILLUSION MVT  INT 200   20 s
--
-- NEITHER STATUS IS A HARD DISABLE, which is why 20 s is not the same weight as 20 s of Paralyze. A
-- victim of either can still walk, still swing, still cast and still be healed: one of them cannot tell
-- friend from foe by the nameplate, and the other cannot walk where they meant to. Both gates columns
-- (`blocks_move`, `blocks_attack`, `blocks_cast`, `blocks_pickup`) stay 0 on both rows, and section 7
-- says so again from the other side.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. CATEGORY IS 1 (OFFENSIVE) ON ALL FOUR, AND THE SELF-SKIP CONSEQUENCE WAS CHECKED, NOT ASSUMED.
--
-- `category` drives four things and only four (the entity-aimed attack-permission gate, the no-damage
-- zone refusal, the ground-field offensive flag, and the ward gate's mirror), so the choice is cheap -
-- but 0081 section 4 is explicit that a value here is a POSITIVE STATEMENT and not a default, and 0102
-- diverged from 1999 on TWO of its five rows over precisely this. All four here keep 1999's Category 1.
--
-- THE QUESTION 0102 HAD TO ASK, AND WHY THESE FOUR ANSWER IT THE OTHER WAY. Scan and Resurrection are
-- entity- and ground-aimed spells you cast ON AN ALLY, and safe attack mode DEFAULTS ON, so an offensive
-- category would have had the permission gate silently eat every friendly cast - the exact shape of the
-- Cancellation bug 4.58 records. Both were seeded SUPPORT for that reason. THESE FOUR ARE THE OPPOSITE
-- CASE IN EVERY RESPECT: each is a hostile status applied to an unwilling target, there is no reading
-- under which you cast one on an ally, and the gate refusing that cast is the protection working rather
-- than a bug. Offensive is both 1999's value and the correct one.
--
-- WHAT THAT ACTUALLY DOES, per gate, measured in the code rather than inferred:
--
--   THE CAST GATE (world_runtime.cpp:5974). Runs only for an ENTITY-AIMED offensive spell, so it reaches
--   Illusion and Illusion Movement and not the two mass forms. Aiming one at an ally with safe attack on
--   is REFUSED OUTRIGHT with a no_valid_target notice, exactly as melee refuses the swing - the caster
--   keeps the mana and the wind-up. Correct for a hostile debuff.
--
--   THE PER-VICTIM GATE (world_runtime.cpp:9995). Runs for every victim a ground-aimed footprint finds,
--   so it is what protects an ally standing inside a 5x5 Mass Illusion. Skipped, not struck. Correct.
--
--   THE SELF-SKIP DOES NOT READ CATEGORY AT ALL ANY MORE, and this is the half worth checking rather
--   than assuming, because it USED to. world_runtime.cpp:9965 is
--   `victim_id == caster_id && (!can_target_self || (self_harm && safe_attack))`, where `self_harm` is
--   `outcome_harms_subject(kind, !status->positive)` - THE ROW'S OWN POLARITY, not the spell's category.
--   That is the Cancellation self-cast fix, pinned by a self-test at :9187 whose comment names the bug:
--   "the old self-skip tested CATEGORY - so every self-cast was dropped silently, forever, for every
--   player." Both statuses here are `positive 0`, so a self-cast is skipped with safe attack on and lands
--   with it off - which is right either way, since illusioning yourself is a pure self-inflicted
--   handicap and no player will do it twice.
--
--   SO CATEGORY COULD NOT HAVE BITTEN A THIRD TIME HERE even if it were wrong, because the gate it used
--   to bite through no longer consults it. Stated so nobody re-runs the check.
--
-- CASTABLE IN A NO-DAMAGE ZONE: 1 ON ALL FOUR. 0081's rule is that the flag describes the SPELL and the
-- default 0 means "refused", so a spell nobody thought about stays out of town. These four were thought
-- about. None carries a damage outcome, none takes property, and none places anything on the map - and
-- 4.57 is explicit that the zone GATES DAMAGE rather than the word "offensive". The precedent is uniform
-- and it is every non-damaging affliction in the table: hold_person, paralyze, confuse_language,
-- confusion, mass_confusion, inhibition_casting, cancellation and detect_invisibility all carry 1. The
-- only two non-damaging spells that carry 0 are possession (a safe zone that permits theft is not a safe
-- zone) and summon_creature (nor one that fills with conjured creatures); neither reading reaches a
-- nameplate lie. 0081 measured that no no-damage zone exists in the game today - all 79 maps allow damage
-- and no compiled map carries a nodamage tile - so this changes nothing in play and is a statement about
-- what the spells ARE. Reversible in one line.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. CANCELLATION GAINS TWO REMOVALS, TAKING IT FROM TWELVE TO FOURTEEN. THE LIST IS NOW FINAL.
--
-- 0079's rule, set by the user: "It should not strip any effect statuses, only deliberate statuses." The
-- axis is whether the status was the POINT of what applied it or a rider a damaging spell left behind.
-- BOTH NEW STATUSES PASS THE ONLY TEST 0079 OFFERS, and pass it as cleanly as any row in the table: each
-- IS its spells entirely. Neither Illusion nor Illusion Movement carries a damage roll, an item, a pool
-- delta or a second outcome of any kind - remove the status and there is nothing left of the spell. There
-- is no "rider" reading available for either.
--
-- 1999 AGREES BY NAME, WHICH IS RARE ENOUGH TO RECORD. The original's cancellation handler, quoted in
-- 0068's header, cleared "invisibility, ILLUSION, the two defense shields, magic protection, arrow
-- protection, ILLUSION MOVEMENT, berserk and ice". Both of this file's statuses are in that list
-- explicitly - the user's rule and the original land in the same place for the third time.
--
-- THIS IS THE LAST TURN OF THE PER-ROW LIST. 0097 flagged it as reaching its limit, 0101 turned it once
-- more and named these four spells as the four still to come. Fourteen deliberate statuses, fourteen
-- rows, complete - and with the catalogue closed at 64 there is no fifteenth. `remove_status` is an
-- exact-id match, so A STATUS IS NOT STRIPPED UNLESS A ROW NAMES IT; the `status_effects.status_class`
-- column 0079 proposed and did not build would replace all fourteen with one, and it still needs a new
-- arm of the `remove_status` resolver, which is server code and is not attempted here.
--
-- FOURTEEN REMOVALS ALL FIRE UNDER A CAP OF 3, for the reason 0097 section 5 recorded and 0101 restated:
-- the hit budget is spent only by `kind == damage`, and Cancellation carries no damage outcome at all.
--
-- THE THREE STATUSES NOT IN CANCELLATION'S LIST ARE STILL chilled, poison AND burn - the three effect
-- riders. Cure remains the answer to poison. That set has not changed since 0097 and now never will.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. THE TWO STATUS ROWS: SHAPE, POLICY, THE EMPTY display_id, AND THE ONE GAP LEFT OPEN ON PURPOSE.
--
-- THE NAMES ARE `illusion` AND `illusion_movement`, and they are load-bearing beyond this table - the
-- client keys a status's BODY TREATMENT off `internal_name`, so these two strings are a contract and not
-- a label. Chosen over the state-adjective form the table mostly uses (`chilled`, `confused`,
-- `invisible`) for three reasons: 1999's own cancellation handler names both statuses in exactly these
-- words, so a reader of the original finds them; each status is shared by TWO spells, so naming it after
-- either single spell would be wrong and only the family name covers both; and there is no honest English
-- participle for "sees every entity as their own faction". The `spell.` and `status_effect.`
-- localization namespaces keep them from colliding with the spell rows of the same name.
--
-- `positive` 0 ON BOTH. Both are afflictions, and this is the value the self-skip actually reads
-- (section 5) - it is not decoration.
--
-- `reapply_policy` 0 (REFUSE) ON BOTH, which is 0097's split: afflictions refuse, boons refresh. So a
-- second Illusion on an already-illusioned victim does nothing and the caster has thrown the mana away,
-- which is 1999's default and the same deal Hold Person, Paralyze, Inhibition Casting, Confuse Language
-- and Confusion all take. It also settles the mass forms cleanly: casting Mass Illusion over a square
-- containing an already-illusioned victim cannot extend them.
--
-- `exclusive_group` 0 ON BOTH. The only non-zero group in the table is group 1, the five wards, and it
-- exists so a player cannot silently downgrade one protection by casting another. Neither of these is a
-- protection and neither excludes the other: a victim can reasonably be both illusioned AND walking
-- backwards, and refusing the second because the first is running would be a cast gate nobody asked for.
-- The two statuses are independent by construction - they drive different columns and different client
-- code, and the user specified them as separate spells at separate INT costs.
--
-- `breaks_on_damage` 0 ON BOTH, and it is a decision rather than a default. Items 25-28 say nothing about
-- being struck. Hold Person is the one status in the table that breaks, and it breaks because the user
-- said so in as many words ("Hold person released by damage"). Reading a break into these would invent a
-- counterplay nobody asked for - and it would be a strange one, since the natural way out of an illusion
-- is to hit something and find out. Cancellation and the 20 s clock are the two ways out.
--
-- EVERY GATE COLUMN IS 0 ON BOTH: `blocks_move`, `blocks_attack`, `blocks_cast`, `blocks_pickup`. Neither
-- status takes an action away from its carrier - they change what the carrier SEES and where a click
-- SENDS them, which is a different thing from a lockout and is the whole reason both flags live on the
-- client. `speed_modifier_factor` 1.0 for the same reason: a victim of Illusion Movement walks at normal
-- speed, just not where they meant to.
--
-- `display_id` IS EMPTY ON BOTH, which is 0097's and 0101's practice and its reason: 0100 section 6
-- recorded that every UNUSED effect sheet the client has sampled carries all-zero pivots and draws a blob
-- growing down and to the right, so an unverified id is worse than none.
--
-- THE GAP THIS FILE DELIBERATELY DOES NOT FILL, and it is a 4.53 gap rather than a defect in these rows.
-- 4.53 requires every status to have a BODY VISUAL, and the client reports that `data/statuses.json`
-- carries no treatment for either of these. That file lives inside a compressed .hba this migration
-- cannot read or write, it is keyed on the `internal_name` above, and a GUESSED key silently draws
-- nothing at all - so the client agent deliberately authored no record rather than author a wrong one.
-- SEEDING THE NAMES IS THIS FILE'S HALF OF CLOSING IT: `illusion` and `illusion_movement`, exactly as
-- written in the INSERT below. Until the client half lands, an illusioned player is invisible as a
-- status in PvP - the icon bar shows it to its own carrier, and nobody else can see that it is running.
-- Reported to the PM with the migration.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. THE DESCRIPTIONS, AND THE TOKENS THEY MAY USE (0089'S RULE).
--
-- 0089 exists because a re-authored ladder left six descriptions describing spells that no longer
-- existed. Every number in the prose below is true of a row in this file, and every placeholder is one
-- the client actually binds:
--
--   SPELL descriptions may weave {mana}, {required_int}, {required_spirit} and {element} always, plus
--   {damage_min} / {damage_max} when the set has a `damage` outcome and {status_duration} when it has an
--   `apply_status` outcome (in_game_screen.cpp:3795-3804, spell_book_dialog.cpp:744-749). All four spells
--   here apply a status and none deals damage, so all four use {status_duration} and none may use the
--   damage pair.
--   STATUS descriptions may weave {remaining}, {defense_bonus}, {magic_protection_pct} and {stacks}, and
--   nothing else (status_icon_bar.cpp:438). {status_duration} is deliberately NOT offered there, so both
--   status descriptions write the literal "20 seconds" - which is 0089's rule and what 0102 did when it
--   removed the last three unbindable tokens from this table.
--
-- VERIFIED RATHER THAN ASSUMED: every `spell.*` and `status_effect.*` row in the live database was walked
-- against both bound-token lists before writing these twelve. The only unbound token anywhere is still
-- `status_effect.arrow_protection.description`'s {arrow_protection_pct}, which is documented in the
-- client as deliberately unbound and is left exactly as it is. This file adds no new one.
--
-- WHAT THE PROSE CLAIMS, AND WHERE EACH CLAIM COMES FROM. Illusion's "beasts as readily as men" is the
-- client reading the specification literally - viewed_identity_of overrides the faction for every remote
-- entity, players and creatures alike, and in_game_screen.cpp:6294 states why carving creatures out would
-- need a rule the user never gave. Its "the red brand goes with it" is the same function dropping
-- criminal_count, because a green plate reading "Elvine Criminal" in red is a broken disguise rather than
-- a partial one. Illusion Movement's "walk away from it by as many paces as you meant to walk toward it"
-- is the exact reflection the client applies - goal' = p + (p - goal), a mirror through the victim, not a
-- randomisation.
--
-- ONE TRUE THING IS LEFT OUT ON PURPOSE. Illusion is a complete no-op while the victim is themselves a
-- flagged criminal, because compute_relationship's rule 0 returns `enemy` from the viewer's own count
-- before it looks at the target at all. The client's own note records that suppressing that is a
-- GAMEPLAY question awaiting a ruling ("may a spell talk a criminal out of seeing the world as hostile?")
-- rather than a rendering one. A description that documented a pending ruling would go stale the moment
-- it is made, so the prose stays silent and this header carries it instead.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. THE ROWS THIS FILE SEEDS ARE NOT YET REACHABLE, AND THE MISSING PIECE IS NOT IN THIS TREE.
--
-- SAID AT FULL VOLUME BECAUSE IT IS THE bug 0018 SHAPE THIS PROJECT TREATS AS A DEFECT: after this
-- migration is applied and deployed, BOTH FLAGS STILL SHIP TO EVERY CLIENT AS 0, and all four spells will
-- land, show their icon, run their 20 s timer and deceive nobody.
--
-- THE WHOLE PATH EXISTS EXCEPT ONE STEP. Measured at the source, not inferred:
--
--   protocol.h:1396-1397     status_effect_cache_row carries both u8 fields         PRESENT
--   protocol.cpp:2033-2034   serialize_status_effects_blob writes both              PRESENT
--   protocol.cpp:2054-2055   parse_status_effects_blob reads both                   PRESENT
--   in_game_screen.h:862-873 the client reads both off the local player's statuses  PRESENT
--   this file                the world.db columns and the two rows that set them    PRESENT
--   cache_service.cpp:395    load_status_effects PROJECTS them onto the cache row   *** MISSING ***
--
-- `load_status_effects` builds every row from six fields - id, internal_name, display_id, positive,
-- defense_bonus, magic_protection_pct - and reads neither column. protocol.h's own comment on the two
-- fields says "Both mirror a world.db status_effects column of the same name"; the mirror was never
-- wired, so the struct defaults survive all the way to the client.
--
-- THE FIX IS TWO LINES beside the reads already there, and it needs no presence test - `cell_int` on an
-- absent column yields 0, which is the correct pre-migration value for both, exactly the argument
-- spell_service.cpp:395-402 already makes for these same columns:
--
--     row.disguises_factions = static_cast<std::uint8_t>(cell_int(record, "disguises_factions") != 0 ? 1 : 0);
--     row.inverts_movement   = static_cast<std::uint8_t>(cell_int(record, "inverts_movement") != 0 ? 1 : 0);
--
-- NO WIRE CHANGE AND NO BLOB VERSION BUMP. The blob already carries both bytes and both sides already
-- agree on the layout; only the values are always zero. When they stop being zero the resource hash
-- moves and every client refetches once through the existing handshake.
--
-- src/shared/net/ IS NOT THE SQL AGENT'S TO WRITE, so it is reported rather than fixed, and it must land
-- in the same change set as this file or these four spells are authored-but-unreachable. Sent to the PM
-- as a `stop` while this migration was being written.
--
-- A SECOND, SMALLER ONE IN THE SAME AREA. spell_service.cpp's boot-warning column list (:360-363) names
-- seven columns and should name `disguises_factions` as an eighth, so a world.db missing it says so out
-- loud. The server never READS that column into status_effect_definition and does not need to - it never
-- acts on the flag - but the warning is the thing that catches a missed migration. And :371 still says
-- these columns arrive in "world.db 0100"; they arrived in 0101, and `disguises_factions` arrives here in
-- 0103. 0101 already reported the wrong-migration half and the string is still wrong.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. EVERY ROW THIS FILE TOUCHES, AND THE PROOF THAT NOTHING ELSE MOVES.
--
--   ADDED   status_effects         1 column (section 1), every existing row taking the default 0
--   ADDED   status_effects         2 rows, ids 16-17
--   ADDED   spell_outcome_sets     4 rows, ids 67-70
--   ADDED   spells                 4 rows, ids auto-assigned from 61
--   ADDED   spell_outcomes         6 rows, ids 229-234 (4 for the new spells, 2 for Cancellation)
--   ADDED   localization          12 rows (4 spell name + description, 2 status name + description)
--   CHANGED nothing
--
-- NOT ONE EXISTING ROW IN THE DATABASE IS WRITTEN. This is the first migration in the 4.50 sequence with
-- a genuinely empty CHANGED column - 0101 moved one value, 0102 moved three, and this one moves none.
-- Everything here is an INSERT at a key that did not exist, plus one ADD COLUMN whose default every
-- existing row takes without being rewritten.
--
-- NAMED EXPLICITLY BECAUSE THEY ARE THE ROWS MOST LIKELY TO BE ASSUMED COLLATERAL AND ARE NOT: status
-- effects 1-15 keep every column they have and gain only a 0 in the new one; Cancellation's twelve
-- existing outcomes keep their ids and their ordinals 1-12 while two are appended at 13-14, and its spell
-- row is not touched at all; Confusion and Mass Confusion keep status 15 and their 30 s, which is NOT the
-- 20 s seeded here; meteor_strike, mass_magic_missile, inhibition_casting, blizzard and earth_shock_wave
-- keep circles 8 and 9 and are only counted, never written; every band, radius, cap, chance, mana cost,
-- INT requirement, duration and circle already in the catalogue stands exactly as it was; every
-- status_effect_damage_modifiers row is untouched; and no localization row that already exists is
-- rewritten, so 0102's three repaired status descriptions stay repaired.
--
-- PROVED RATHER THAN ASSERTED, on 0097's, 0101's and 0102's method: this file was applied to a snapshot
-- of the live bin/server/data/world.db (user_version 102, WAL and SHM copied together, opened read-only),
-- and every row of every table was diffed column by column against the same snapshot unmigrated.
--
--     RESULT: 0 rows changed, 0 rows removed. Added: 4 spells, 6 spell_outcomes, 4 spell_outcome_sets,
--     2 status_effects, 12 localization. 60 -> 64 spells, 105 -> 111 outcomes, 66 -> 70 outcome sets,
--     15 -> 17 statuses, 434 -> 446 localization rows. `PRAGMA foreign_key_check` and
--     `PRAGMA integrity_check` both clean on the migrated copy. The only other difference is the
--     schema_migrations / user_version bookkeeping and the one new column reading its default 0 on the
--     fifteen pre-existing status rows.
--
-- ---------------------------------------------------------------------------------------------------
-- 11. RE-RUNNABLE, WITH THE ONE HONEST EXCEPTION EVERY ADD COLUMN IN THIS TREE CARRIES.
--
-- The single `ALTER TABLE ... ADD COLUMN` is not idempotent - a re-run raises "duplicate column name" -
-- and does not need to be: a migration file is applied exactly once per database, guarded by
-- `schema_migrations` and `PRAGMA user_version`. It is legal under SQLite's ADD COLUMN restrictions: NOT
-- NULL with a non-null literal default, no PRIMARY KEY or UNIQUE, no foreign key, and a CHECK the default
-- satisfies.
--
-- Everything else converges from any starting state. Every INSERT carries ON CONFLICT DO UPDATE on its
-- natural key - id for the statuses, the outcome sets and the outcomes, spell_name for the spells,
-- (key, locale) for the localization. There is no UPDATE anywhere in the file, no literal outcome id in a
-- WHERE clause, and nothing keyed on an old value.
--
-- FOUR DISPLAY IDS ARE NAMED AFTER THEIR SPELLS AND, FOR THE FIRST TIME IN THIS SEQUENCE, ALL FOUR ARE
-- CONFIRMED TO EXIST. `display_id` is the client's string-keyed display catalog (data/spells.json, inside
-- a compressed .hba this file cannot read) and the server never validates it, so 0095, 0101 and 0102 each
-- had to seed on faith and flag the cost. Here the client agent has already authored `illusion`,
-- `mass_illusion`, `illusion_movement` and `mass_illusion_movement` and reports that every effect id they
-- name resolves. The names below are those four, verbatim.

-- ---------------------------------------------------------------------------------------------------
-- THE ONE NEW COLUMN. Section 1. `inverts_movement` is NOT re-added - 0101 owns it and adding it again
-- would raise "duplicate column name" and take the whole file down.

ALTER TABLE status_effects ADD COLUMN disguises_factions INTEGER NOT NULL DEFAULT 0
	CHECK (disguises_factions IN (0, 1));

-- ---------------------------------------------------------------------------------------------------
-- THE STATUSES. Ids 16-17; 15 (confused) is the highest in use. Sections 4 and 7. Both are afflictions
-- that take NO action away from their carrier - every gate column and the speed factor are the neutral
-- value - because what each one changes is what the carrier sees or where a click sends them, and both
-- of those live on the client.

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            damage_floor_hp, defense_bonus, display_id, speed_modifier_factor,
                            breaks_on_damage,
                            cast_success_modifier_pct, jumbles_chat, hides_from_enemies,
                            inverts_movement, disguises_factions)
VALUES
	-- ILLUSION's status (items 25-26), shared by Illusion and Mass Illusion. `disguises_factions` alone,
	-- and the flag is read against the CARRIER as viewer: every entity THEY see wears THEIR faction, so
	-- the deception travels with the victim's eyes and never with anybody else's. The internal_name is
	-- the key the client's data/statuses.json body treatment must match exactly (section 7).
	(16, 'illusion', 0, 0, 0, 1,
	 0, 0, 0, 0, 0,
	 0, 0, '', 1.0,
	 0,
	 0, 0, 0,
	 0, 1),

	-- ILLUSION MOVEMENT's status (items 27-28), shared by Illusion Movement and Mass Illusion Movement.
	-- `inverts_movement` alone - the column 0101 added ahead of its spells and left seeded nowhere. This
	-- is its first and only carrier. blocks_move stays 0 and that is the distinction the column exists
	-- for: the victim walks perfectly well, in the wrong direction.
	(17, 'illusion_movement', 0, 0, 0, 1,
	 0, 0, 0, 0, 0,
	 0, 0, '', 1.0,
	 0,
	 0, 0, 0,
	 1, 0)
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
	inverts_movement = excluded.inverts_movement,
	disguises_factions = excluded.disguises_factions;

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Ids 67-70; 66 (scan) is the highest in use. THE LAST FOUR THIS TABLE WILL EVER TAKE
-- for the spell catalogue.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(67, 'illusion'),
	(68, 'mass_illusion'),
	(69, 'illusion_movement'),
	(70, 'mass_illusion_movement')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS. `id` is omitted (0060 put the catalog on auto-increment), `duration_ms` is omitted (0093
-- retired its meaning) and `required_spirit` is omitted (0096's default 0 - Resurrection remains the only
-- row in the catalogue that wants a non-zero). Rows are ordered by circle then INT so the assigned ids
-- run in book order. Sections 2, 3 and 5 for every value below.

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
	-- ILLUSION. Magic.cfg #80: type 16 CONFUSE sub-effect 3, mana 143, ReqInt 150, cost 27000, Last 20,
	-- no Attr, Category 1 - the ONE row of the four whose 1999 numbers are all usable and all taken
	-- whole. ENTITY-aimed: "targets a single entity" is the user's own first clause.
	('illusion', 'illusion', 67,
	 2, 1, 0, 0, 1,          -- direct, ENTITY, point, no element, offensive
	 150, 0, 143, 8, 1, 1, 27000,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- ILLUSION MOVEMENT. Magic.cfg #77: mana 130 (the SERVER copy; the client copy says 150 and is not in
	-- the frozen tree), ReqInt 160, cost 27000, air (Attr 2), Category 1. Its type 21 and its Last 0 are
	-- the config fault of section 3 and neither is inherited: the spell applies a status for the 20 s of
	-- section 4 and deals no damage at all.
	('illusion_movement', 'illusion_movement', 69,
	 2, 1, 0, 2, 1,          -- direct, ENTITY, point, AIR, offensive
	 160, 0, 130, 8, 1, 1, 27000,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- MASS ILLUSION. Magic.cfg #90: type 16 sub-effect 3, mana 200, ReqInt 180, cost 35000, no Attr,
	-- Category 1. Last 60 OVERRIDDEN to Illusion's 20 (section 4) - "same as Illusion just an AoE spell"
	-- means one status and one duration, and only the footprint moves. A 5x5 FROM THE AIM, so area_x /
	-- area_y 2: these are the HALF-extents the client draws its ground preview from, and the resolver
	-- reads the outcome's radius 2 to match. Mass Confusion's geometry exactly. CLOSES CIRCLE 8 AT 6.
	('mass_illusion', 'mass_illusion', 68,
	 2, 2, 1, 0, 1,          -- direct, GROUND, rect preview, no element, offensive
	 180, 0, 200, 8, 1, 1, 35000,
	 1280, 0,
	 13, 2, 2,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- MASS ILLUSION MOVEMENT. Magic.cfg #95: mana 200, ReqInt 200, cost 27000, air (Attr 2), Category 1;
	-- type 21 and Last 0 not inherited, as #77. THE LAST SPELL IN THE BOOK AND THE HIGHEST REQUIREMENT IN
	-- IT: INT 200 is the per-stat hard cap (combat_config.h stat_cap_per), so this is the one spell that
	-- asks a character for everything Intelligence can be. CLOSES CIRCLE 9 AT 3 AND THE CATALOGUE AT 64.
	('mass_illusion_movement', 'mass_illusion_movement', 70,
	 2, 2, 1, 2, 1,          -- direct, GROUND, rect preview, AIR, offensive
	 200, 0, 200, 9, 1, 1, 27000,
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
-- THE OUTCOMES. Ids 229-234; 228 (scan) is the highest in use. Every one is an `apply_status` (kind 6) or
-- a `remove_status` (kind 7): no damage, no pool, no item, no creature anywhere in this file. The four
-- spell rows are the SAME shape as Confusion and Mass Confusion (207, 208) with a different status id and
-- a different duration, which is what "same as X, except it's an AoE spell" reduces to in data.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id, quantity,
                            grants_experience, emits_beats, splash_damage_pct)
VALUES
	-- ILLUSION. 20 s of status 16 on one named victim. emits_beats 1 (per_tile), which on a radius-0
	-- target_entity row is one beat on the one tile - Confusion's row exactly.
	(229, 67, 1, 6, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  20000, 0,   16, 1,  0, 1, 50),

	-- MASS ILLUSION. The same status for the same 20 s over a 5x5 centred on the AIM - radius 2 on an
	-- area_around_target. emits_beats 2 (single_at_aim): one pulse at the aim rather than twenty-five,
	-- the convention every 5x5 in the catalogue uses on its drawing row.
	(230, 68, 1, 6, 3, 2, 100,   0, 0, 0,  0, 0, 0.0,  20000, 0,   16, 1,  0, 2, 50),

	-- ILLUSION MOVEMENT. 20 s of status 17 on one named victim. The duration is AUTHORED, not inherited:
	-- Magic.cfg gives this spell Last 0, and an apply_status with no duration is dropped outright by the
	-- boot validator rather than applied briefly (section 4).
	(231, 69, 1, 6, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  20000, 0,   17, 1,  0, 1, 50),

	-- MASS ILLUSION MOVEMENT. The same status for the same 20 s over a 5x5 from the aim. THE LAST OUTCOME
	-- ROW THE 64-SPELL CATALOGUE NEEDS.
	(232, 70, 1, 6, 3, 2, 100,   0, 0, 0,  0, 0, 0.0,  20000, 0,   17, 1,  0, 2, 50),

	-- CANCELLATION GAINS TWO, at ordinals 13-14 following the twelve it already carries. Section 6: both
	-- statuses are DELIBERATE by 0079's test - each is the entire content of its own two spells - and
	-- 1999's own cancellation handler names both by name. `remove_status` spends no hit budget, so the
	-- uniform cap of 3 does not clip the fourteenth any more than it clipped the ninth or the twelfth.
	-- THIS IS THE LAST PAIR: with the catalogue closed there is no fifteenth deliberate status.
	(233, 34, 13, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,      0, 0,   16, 1,  0, 1, 50),
	(234, 34, 14, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,      0, 0,   17, 1,  0, 1, 50)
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
-- THE LOCALIZATION. Twelve new rows and NOT ONE EXISTING ROW REWRITTEN. Section 8: every number below is
-- true of a row in this file, and every placeholder is one the client binds. Namespace `spell` for the
-- book, `status_effect` for the icon tooltip; both are delivered by the content cache and neither is ever
-- resolved onto the wire.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.illusion.name', 'enUS', 'Illusion', strftime('%s', 'now') * 1000),
	('spell.illusion.description', 'enUS',
	 'Puts a kind face on the whole world for one chosen foe, for {status_duration}. Every soul they lay eyes on wears their own colours - beasts as readily as men, and the red brand of a criminal goes with it - so an enemy closing on them reads as a friend until the first blow lands. It tells no lie to anybody else: only the one who carries it is fooled.',
	 strftime('%s', 'now') * 1000),

	('spell.illusion_movement.name', 'enUS', 'Illusion Movement', strftime('%s', 'now') * 1000),
	('spell.illusion_movement.description', 'enUS',
	 'Turns one foe around inside their own head for {status_duration}. Their legs answer honestly and answer backwards: choose a place to stand and they walk away from it by as many paces as they meant to walk toward it. Nothing is taken from them - they can still strike, still cast, still run - they simply cannot arrive.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_illusion.name', 'enUS', 'Mass Illusion', strftime('%s', 'now') * 1000),
	('spell.mass_illusion.description', 'enUS',
	 'The same kind face, over the five tiles by five centred on the chosen tile, and for the same {status_duration}. Everyone caught inside sees a field of friends and no enemy anywhere in it, each of them alone in the same mistake.',
	 strftime('%s', 'now') * 1000),

	('spell.mass_illusion_movement.name', 'enUS', 'Mass Illusion Movement', strftime('%s', 'now') * 1000),
	('spell.mass_illusion_movement.description', 'enUS',
	 'The same reversal over the five tiles by five centred on the chosen tile, and for the same {status_duration}. A whole line caught by it scatters the wrong way at once. It asks {required_int} Intelligence - everything a mind can hold - and no art in the book asks more.',
	 strftime('%s', 'now') * 1000),

	('status_effect.illusion.name', 'enUS', 'Illusion', strftime('%s', 'now') * 1000),
	('status_effect.illusion.description', 'enUS',
	 'Every face in sight is wearing your own colours, and none of them has to be. For 20 seconds the nameplates cannot be trusted at all - not the side, not the criminal brand, not on a man and not on a beast. Cancellation ends it early.',
	 strftime('%s', 'now') * 1000),

	('status_effect.illusion_movement.name', 'enUS', 'Illusion Movement', strftime('%s', 'now') * 1000),
	('status_effect.illusion_movement.description', 'enUS',
	 'Every step goes the opposite way for 20 seconds. Aim for a place and you retreat from it by exactly as far as you meant to advance; hold the walk and it keeps running from you. Nothing else is taken - the arm and the tongue still work. Cancellation ends it early.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
