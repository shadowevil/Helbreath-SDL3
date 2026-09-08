-- release: 0.1.1-alpha
-- world.db schema v97: THE FOUR STATUS SPELLS OF DECISION 4.50 - Hold Person, Paralyze, Berserk and
-- Inhibition Casting (items 15, 16, 18 and 19). Content only: no column is added, dropped, renamed or
-- re-typed, no constraint changes, and no spell, outcome or status that already exists has a single
-- value moved. Every column these four need shipped in 0055 (the four gates) and 0078 / 0096 (the
-- damage-modifier child table and `breaks_on_damage`).
--
-- ITEM 17, HASTE, IS DELIBERATELY NOT HERE. User, 2026-09-07: "This previously was something added, I
-- chose not to add it right now. So this can be skipped." Its column - speed_modifier_factor above 1.0
-- - already exists and stays unauthored. Nothing in this file reserves an id or a name for it.
--
-- WHY. User, 2026-09-07, answering every unbuilt spell in one pass (design/plans/spells.md 4.50; the
-- item numbers are the user's own and are not renumbered):
--
--   item 15  Hold Person         "Similar to Paralyze, it immobilizes the player or entity. Hold
--                                 person released by damage and should last 30s."
--   item 16  Paralyze            "should last only 15s because this is the one that does not release
--                                 on damage. This is an indefinite hold on the person until the time
--                                 is up or the spell is cancelled with the Cancellation spell."
--   item 18  Berserk             "a power up support spell for melee players. This increases physical
--                                 damage output and is shown by an additive orange glow and tint on
--                                 the player (armor included) and should last 60s."
--   item 19  Inhibition Casting  "disables the targetted player or entity from using any spells for
--                                 15s."
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE PAIR IS ASYMMETRIC ON PURPOSE. DO NOT "ALIGN" THEM.
--
-- This is the one thing in this file most likely to be read as an inconsistency and corrected by
-- somebody trying to help, so it is stated before anything else:
--
--     HOLD PERSON  30 s, and ANY blow breaks it       (breaks_on_damage 1)
--     PARALYZE     15 s, and NOTHING breaks it        (breaks_on_damage 0)
--
-- THE LONGER ONE IS THE WEAKER ONE. That inversion is the design: Hold Person buys thirty seconds that
-- the first arrow, the first swing and the caster's own follow-up all cancel, so in a fight it is worth
-- whatever the enemy's restraint is worth. Paralyze buys fifteen seconds that nothing at all shortens.
-- Two spells, one mechanic, two entirely different uses - and a "consistency" pass that gave them the
-- same duration, or gave the longer one the stronger rule, would delete the whole point of having both.
--
-- 30 s IS ALSO MAGIC.CFG #25's OWN `Last` VALUE, so Hold Person is faithful as well as specified.
-- 15 s OVERRIDES MAGIC.CFG #35's `Last` OF 50 on the user's explicit instruction, and the reason is in
-- their sentence: fifty absolute seconds is not a hold, it is a removal from the game.
--
-- TWO STATUS ROWS AND NOT ONE, which 0096's applied header already settled and is repeated here because
-- this is the file that acts on it: `entity_status_effects` carries a status id and not the outcome
-- that produced it, so one shared `immobile` status applied at two durations could not tell the damage
-- path which of the two break rules a given application is under. The rule has to travel with the
-- STATUS, so there are two statuses.
--
-- WHAT BREAKS IT, precisely, and it is the server's rule rather than this file's: a delta below zero.
-- A heal does not break a hold, a zero blow does not break a hold, and a peace-stance swing or a swing
-- inside a no-damage zone lands a zero and therefore does not break one either
-- (world_runtime::damage_breaks_status).
--
-- ---------------------------------------------------------------------------------------------------
-- 2. PARALYZE STOPS MOVEMENT AND NOTHING ELSE. `blocks_attack` STAYS 0, AND THAT WAS A DECISION.
--
-- Flagged because the server agent's own self-test fixture assumes otherwise - it builds a paralyze
-- definition with `blocks_attack = true` and calls the pair's difference "Paralyze, being absolute,
-- also stops the swing". Those are hand-built fixtures rather than reads of these rows, so nothing
-- fails either way; what would be wrong is the sentence, not the code.
--
-- THE SEEDED ROW SETS blocks_move ONLY, for three reasons that all point the same way:
--
--   THE USER NEVER ASKED FOR A SECOND GATE. Their two sentences distinguish the pair on the break rule
--   and the duration and on nothing else; "absolute" is glossed in their own words as "does not release
--   on damage", which is `breaks_on_damage`, not a swing.
--
--   0096 IS ALREADY ON THE RECORD SAYING SO, in a migration that is applied: "They share `blocks_move`
--   and differ in exactly one behaviour." Seeding a second difference here would contradict an applied
--   file's stated reasoning without a decision behind it.
--
--   IT IS THE CHEAP DIRECTION TO CHANGE. Adding a gate later is one UPDATE in a new migration; removing
--   one after players have felt it is a balance change. If the user wants a paralyzed target unable to
--   swing, that is a one-line migration and this paragraph is the place it will be argued from.
--
-- AGREED WITH THE SERVER AGENT BEFORE THIS FILE WAS FINISHED (2026-09-08): it accepted the reading,
-- removed `blocks_attack` from its fixture, and replaced the two separate gate assertions with one that
-- asserts the pair is GATE-IDENTICAL across all four columns - so a future row that gives either hold a
-- gate the other lacks now fails at boot instead of becoming a feel-difference nobody can name.
--
-- THERE IS A THIRD READING IN THE TREE AND IT IS NOT EVIDENCE EITHER, named so it cannot come back as a
-- fourth opinion: spell_service.h:600 says "blocks_move + blocks_cast IS Paralyze". That sentence
-- predates the user's spec by a long way and is an ILLUSTRATION of building a status out of gate
-- columns, not a ruling on this spell. Paralyze does not silence.
--
-- Hold Person likewise gates movement only. Inhibition Casting gates `blocks_cast` only - a silence
-- that also rooted its victim would be a hold nobody authored, and 154 INT separates the two spells
-- precisely because they are not the same purchase.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. BERSERK, AND THE PHYSICAL/MAGIC SPLIT AS IT IS ACTUALLY STORED.
--
-- CHECKED BEFORE AUTHORING, because 4.50 item 3 was wrong about exactly this and seeding it literally
-- would have inverted Absolute Magic Protection into no protection at all. The correction note in that
-- item is this agent's own and the lesson is one file old:
--
--   `status_effects.magic_damage_pct` IS RETIRED. 0078 replaced it; every row holds 100 and nothing
--   reads it. It is NOT the column for this and it runs the other way besides.
--
--   THE LIVE MECHANISM IS THE CHILD TABLE `status_effect_damage_modifiers`, keyed
--   (status_effect_id, damage_type), carrying TWO columns that point in OPPOSITE DIRECTIONS:
--       protection_pct          INCOMING - how much of a pass arriving at this bearer is stopped.
--                               0 = full damage (the default), 100 = immunity. This is the wards' half.
--       damage_modifier_factor  OUTGOING - what a pass this bearer DEALS is multiplied by.
--                               1.0 = normal (the default), above harder, 0 deals nothing.
--   Berserk is the SECOND column and has nothing to do with the first. Its row therefore carries
--   protection_pct 0, which is the default and means "protects against nothing" - a berserker is not
--   armoured by his own fury.
--
--   THE ASPECT IS THE WHOLE OF "MELEE ONLY". damage_type 5 is `physical` and 6 is `magic`
--   (shared/game/damage.h). The three melee sites name `physical` and the spell resolver names `magic`,
--   and the walk is SPARSE - a status with no row for an aspect contributes nothing to it - so a row on
--   `physical` alone raises every swing and touches no spell. That is why the user's "a power up
--   support spell for melee players" needs no melee-only code anywhere: the seed says it.
--
-- THE FACTOR IS 1.5, AND IT IS THE ONE NUMBER IN THIS FILE THE USER DID NOT STATE. They gave the
-- duration (60 s), the direction ("increases physical damage output") and the look, and no magnitude.
-- 1.5 is authored here for two reasons and is the value to argue with if it is wrong:
--
--   THE 1999 NUMBER IS UNUSABLE, and that was measured rather than assumed. `DEF_MAGICTYPE_BERSERK` is
--   read for damage at exactly two places in the whole 1999 server (HGServer/Game.cpp:55240 and :55280)
--   and BOTH are inside the StormBringer special-weapon branch, where it turns `iDice(v1, v2)` into
--   `iDice(v1*2, v2*2)` - close to four times the mean roll, and only for one item. The ordinary melee
--   path never reads the flag at all, which matches design/plans/spell_effects.md sect. 226's finding
--   ("In this build I found no damage or defense modifier that reads it"). So 1999 offers a choice
--   between "nothing" and "4x on one sword", and neither is the spell the user described.
--
--   1.5 IS THE VALUE THE SERVER'S PINNED TEST ALREADY NAMES - `constexpr double berserk = 1.5; // what
--   a Berserk row on physical would author`, with an assertion that a 40 roll becomes 60. Seeding
--   anything else would make that comment false on the day the row landed.
--
-- COMPOSITION IS A PRODUCT AND CANNOT BE REACHED TODAY: max_stacks 1 and reapply_policy 1 (refresh)
-- mean a second Berserk resolves into the same entry, so there is never a second term to multiply.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. TWO 1999 `Category` VALUES ARE DELIBERATELY OVERRIDDEN, BECAUSE THE ENGINE'S GATES READ THEM.
--
-- `category` is not decoration in this build. `category == offensive` is the term that gates the
-- safe-attack self-skip, the friendly-permission skip, the per-victim `attack_permission_of` call and
-- the no-magic-tile refusal. So a category copied faithfully from Magic.cfg can silently make a spell
-- uncastable or make it ignore the PvP rules, and both cases are here:
--
--   BERSERK. Magic.cfg #50 says Category 1 (offensive). SEEDED 0 (support).
--   world_runtime.cpp:8606 skips the caster themselves when `(!can_target_self || (offensive &&
--   safe_attack))`, and safe attack mode is the persistent default (4.58). An offensive Berserk would
--   therefore refuse to land on its own caster and, three lines further on, on any ally - a self-buff
--   nobody could put on themselves. The server's own comment calls that "the sharpest edge in 4.58,
--   and category is what removes it", written about the wards; Berserk is in the same position. The
--   user's word for this spell is "support", which is what category 0 is called.
--
--   INHIBITION CASTING. Magic.cfg #83 says Category 0. SEEDED 1 (offensive).
--   The entire per-victim permission block is `if (offensive && victim_id != caster_id)`
--   (world_runtime.cpp:8629), so a support-category silence would never consult
--   `attack_permission_of` at all and could be dropped on a traveler under immunity, on a civilian, or
--   across a rule that forbids the attack. A hostile debuff MUST be offensive or it is outside the PvP
--   rules entirely. 1999's 0 is an artefact of a server that gated those cases elsewhere.
--
-- HOLD PERSON AND PARALYZE KEEP 1999's Category 1. They are hostile and want every one of those gates.
--
-- ALL FOUR ARE `castable_in_no_damage_zone` 1. For the three hostile ones this is 4.57's stated and
-- accepted consequence, named there in advance: "from 4.50 it will be Hold Person, Paralyze,
-- Inhibition Casting, Confusion and Mass Confusion - so a player could be immobilised, silenced or
-- confused in a supposed safe area without a blow being struck." Berserk is a boon and harms nobody,
-- which is the same ground the four wards and Cure are already flagged on - and on a SUPPORT spell the
-- flag is simply inert, since the gate only asks the question of an offensive one. Seeded 1 there for
-- uniformity rather than for effect.
--
-- THE FLAG IS NO LONGER DORMANT. 0081 migrated it and nothing read it; the server agent wired the gate
-- this session, so these three 1s take effect the moment both halves deploy. Still unreachable in PLAY
-- until a map is flagged - all 79 `maps` rows carry `damage_allowed = 1` and a byte scan of the
-- compiled maps found zero `nodamage` tiles - so nothing changes in a session today.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. CANCELLATION GAINS FOUR REMOVALS, TAKING IT FROM FIVE TO NINE.
--
-- Paralyze REQUIRES it - the user's sentence is "until the time is up or the spell is cancelled with
-- the Cancellation spell", which is the only exit that spell has. The other three are a judgement, and
-- the rule that decides them is 0079's, set by the user and superseding the 1999 handler:
--
--     "It should not strip any effect statuses, only deliberate statuses."
--
--     The axis is DELIBERATE versus EFFECT - whether the status was the POINT of what applied it, or a
--     rider a damaging spell left behind. That is why chilled and poison are NOT stripped even though
--     both are hostile and both are applied on purpose by Poison and Chill Wind: they are what a
--     damaging elemental spell leaves behind, and Cure is the answer to one of them.
--
-- ALL FOUR OF THESE ARE DELIBERATE BY THE ONLY TEST THAT MATTERS: each is the entire content of its
-- spell. Hold Person has no damage roll, Inhibition Casting has no damage roll, Berserk has no damage
-- roll. There is no "rider" reading available for any of them.
--
-- BERSERK IS STRIPPED TOO, AND THIS IS THE FIRST TIME CANCELLATION TAKES A BOON RATHER THAN A WARD, so
-- it is a stated decision and not a consequence of the loop. Its five existing removals are all
-- protections; status 11 is a damage buff. Three things put it in the list anyway: it is deliberate by
-- the only test 0079 offers (it IS its spell), stripping an enemy's buff is a real offensive use for a
-- 135 INT spell that otherwise only ever takes defence off people, and 1999 agrees for once - the
-- handler quoted in 0068's header cleared "invisibility, illusion, the two defense shields, magic
-- protection, arrow protection, illusion movement, berserk and ice". The user's rule and the original
-- land in the same place here.
--
-- NINE REMOVALS ALL FIRE UNDER A CAP OF 3, and that is checked rather than assumed: the hit budget is
-- spent only by `kind == damage` (world_runtime.cpp:8685, `const bool spends_hit_budget = ... ==
-- outcome_kind::damage`), which is the fix 0091 section 10 recorded when it took Cancellation's
-- `max_hits_per_target_total` back down from 4 to 3. Cancellation carries no damage outcome at all, so
-- its budget is never touched and the ninth removal is as safe as the first.
--
-- THE CLASS COLUMN STILL DOES NOT EXIST. 0079 section 4 proposed `status_effects.status_class` plus a
-- class-sweep outcome kind and deliberately did not build it, because the sweep needs a new arm of the
-- `remove_status` resolver and that is server code. Nothing has changed: `remove_status` is still an
-- exact-id match, so A STATUS IS NOT STRIPPED UNLESS A ROW NAMES IT. Four rows, named one at a time.
-- With this file there are nine deliberate statuses and nine rows, so the list is still complete - but
-- the twelve system spells of 4.50 will add more, and this is the point at which a per-row list stops
-- being obviously cheaper than the column.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. THE SHAPES: EXCLUSIVE GROUP, REAPPLY POLICY, AND WHY BOTH HOLDS SIT OUTSIDE ANY GROUP.
--
-- `exclusive_group` 0 ON ALL FOUR, and for the two holds that is a decision against the obvious.
-- Putting `immobile` and `paralyzed` in one group would express "you cannot be held twice", which
-- sounds right and breaks in both directions:
--
--   IT WOULD REFUSE PARALYZE ON AN ALREADY-HELD TARGET. `exclusive_ward_blocked` is a CAST GATE - it
--   refuses before the mana - so a 26 INT Hold Person landing first would make its victim immune to a
--   36 INT Paralyze for thirty seconds. A cheap spell must not be a ward against an expensive one.
--
--   AND IT WOULD LET AN ALLY DOWNGRADE A PARALYZE. Hold Person cast on a paralyzed friend would
--   displace the unbreakable hold with a breakable one, which is a cleanse dressed up as an attack.
--
-- Left ungrouped, the two simply coexist, `fold_action_gates` ORs their gates so the target is held by
-- both, and damage releases exactly the one that authored `breaks_on_damage 1`. Berserk is ungrouped
-- for a different reason: group 1 is the WARD slot (4.46) and a damage boon is not a ward.
--
-- `reapply_policy`:
--   0 REFUSE on the three afflictions, which is the 1999 default and is chain-lock protection. Refresh
--   would let a second caster re-arm a hold before the first expired and hold a player indefinitely;
--   refuse caps the hold at exactly what one cast bought.
--   1 REFRESH on Berserk, matching all five wards: re-casting a boon on yourself should extend it, and
--   refuse would make the last few seconds of your own buff a dead zone.
--
-- `max_stacks` 1 and `default_tick_ms` 0 on all four - none of them ticks and none of them stacks.
-- Both retired columns are left at their defaults: `magic_damage_pct` 100 (0078's inert value) and
-- `speed_scale_pct` 100. `speed_modifier_factor` is 1.0 on all four - NONE OF THESE IS A SLOW, which is
-- 4.54's stated inventory ("Hold Person and Paralyze IMMOBILISE, which is blocks_move") and stays true.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. THE CIRCLES, AGAINST A BOOK WITH NO SLACK LEFT.
--
-- 4.50's constraint: the page holds 8 rows, and the finished 64-spell catalogue projects to
-- c0 3 | c1 6 | c2 8 | c3 8 | c4 7 | c5 8 | c6 8 | c7 7 | c8 6 | c9 3 - four circles landing on exactly
-- 8, where one misplacement makes a spell unreachable rather than merely crowded.
--
-- THE CIRCLE IS NOT GUESSED FROM `required_int`, and it must not be - the seeded ladder is not
-- monotonic in INT (Arrow Protection sits in c2 at 26 while Defense Shield sits in c1 at 26), so an
-- INT-band reading places spells wrongly and quietly. Magic.cfg separates its 65 spells into ten
-- blank-line BLOCKS and the block is the circle: it is the spell number's own tens digit, so #25 is
-- circle 2, #35 is 3, #50 is 5 and #83 is 8.
--
-- MEASURED AGAINST THE LIVE CATALOGUE RATHER THAN ASSERTED. Mapping all 43 seeded rows back to their
-- 1999 numbers, exactly THREE deviate from their block, and all three are deliberate moves the
-- projection depends on: Staminar Recovery #23 (block 2) sits in c1, Poison Cloud #46 (block 4) in c5,
-- and Absolute Magic Protection #65 (block 6) in c7. Every other row is in its block, and all four
-- spells in this file are too. Re-run that check before placing any of the seventeen still to come.
--
--     hold_person         c2   5 -> 6    (projected final 8; 2 free after this file)
--     paralyze            c3   5 -> 6    (projected final 8; 2 free)
--     berserk             c5   7 -> 8    (projected final 8; FULL - see below)
--     inhibition_casting  c8   2 -> 3    (projected final 6; 3 free)
--
-- NO CIRCLE EXCEEDS 8 AND NONE COMES CLOSE TO IT EXCEPT c5, WHICH THIS FILE FILLS EXACTLY.
-- After Berserk, circle 5 holds eight - a full page - and the projection says it stays at eight: none
-- of the seventeen spells still to be seeded falls in its band (the next unseeded INT above Berserk's
-- 59 is Scan at 70, which is c6). So c5 is complete, not merely crowded, and the next author needs to
-- know that ANY later spell placed there overflows the page.
--
-- THE ONE FREE CHOICE 4.50 RECORDS IS NOT TOUCHED HERE: Armor Break (97) and Resurrection (100) go to
-- c6 and not c7. Neither is in this file, and c6 is left at 4 for them, Scan and Confusion to complete.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. BODY VISUALS: BERSERK HAS ONE, THE OTHER THREE DO NOT, AND NONE IS INVENTED HERE.
--
-- 4.53's rule is that every status must author a body visual, because the icon bar is self-only and the
-- body is the ONLY channel through which one player reads another's state - "a status with no body
-- visual is invisible in PvP, and that is a bug rather than an omission". Two mechanisms satisfy it:
-- an AURA (`status_effects.display_id`, this table's column) or a TINT (a record in the client's
-- data/statuses.json). Where this file leaves the four:
--
--   berserk     COVERED, and by the half this table does not own. The user specified it - "an additive
--               orange glow and tint on the player (armor included)" - and the client is building that
--               tint now. `display_id` is therefore '' deliberately: it wants no aura on top.
--   immobile    NOT COVERED. 4.53 lists it among the five still owing one and the user has never
--   paralyzed   specified what a held body looks like. There is no aura in the catalogue that means
--               "cannot move" and picking one blind - a swirl, a ring - would put a ward's sprite on a
--               hostile hold and read as protection. `display_id` '' is the honest state and leaves the
--               gap visible, which is what 4.53 asks for until it is specified.
--   inhibited   NOT COVERED, and it is not even on 4.53's list of five - that list predates this
--               spell's status being agreed. Same reasoning, same '': a silence has no authored look.
--
-- THE ICON HALF IS THE CLIENT'S AND IS PARTLY SHORT TOO, reported rather than worked around: the icon
-- sheet carries eleven symbols and exactly one of them, `immobile`, covers this whole wave's holds.
-- `berserk` is already bound. `paralyzed` and `inhibited` have no binding and will draw the backing
-- plate alone until the client binds them - `paralyzed` to the existing `immobile` symbol (the same two
-- keys, one symbol pattern the `freeze` / `chilled` rename already uses), `inhibited` to nothing that
-- exists. Naming that here so it is a known gap rather than a surprise in a play session.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. THE DESCRIPTIONS STATE THEIR OWN NUMBERS, WHICH IS 0089's RULE, AND ONE SURFACE MUST HARDCODE.
--
-- 0089 exists because a re-authored ladder left six descriptions describing spells that no longer
-- existed, so every sentence below is true of the rows above it. The two surfaces resolve DIFFERENT
-- token sets and that decides how each one says it:
--
--   spell.<name>.description   {status_duration} RESOLVES - the client weaves the spell cache row's
--                              `tooltip_status_ms`, which is projected from the first apply_status
--                              outcome's own duration_ms. So the four spell descriptions name the
--                              duration by token and CANNOT drift from the seed.
--   status_effect.<n>.desc     {status_duration} IS DELIBERATELY NOT OFFERED (status_icon_bar.cpp:405:
--                              the client holds only the REMAINING time there, and binding one word to
--                              two quantities is how two tooltips come to disagree). The four status
--                              descriptions therefore write the duration as WORDS, which is a hardcode:
--                              if a later migration retunes one of these durations it must edit the
--                              matching status description in the same file. Named so it is a known
--                              maintenance edge and not a silent one.
--
-- THE 30/15 ASYMMETRY IS SAID OUT LOUD ON ALL FOUR OF THE PAIR'S SURFACES, and each sentence names the
-- other spell. That is not padding: the pair is the design, a player who reads one description without
-- the other learns the wrong lesson about which is stronger, and section 1 exists for the same reason.
--
-- Berserk's "50% harder" is the 1.5 factor stated as the player meets it. There is no token for the
-- damage factor on either surface - the status cache blob carries `magic_protection_pct` and
-- `defense_bonus` and nothing from the outgoing column - so this one is a hardcode by the same rule.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. THE ACCEPTANCE TEST: ZERO PRE-EXISTING ROWS MOVE.
--
-- Every statement below is an INSERT of a row that does not exist, at an id that does not exist. The
-- ON CONFLICT clauses are the house idiom for re-runnability and cannot fire on a first application.
-- Nothing is UPDATEd, nothing is DELETEd, no ALTER TABLE appears in this file, and no existing row is
-- referenced except `spell_outcome_sets` 34 (Cancellation), whose own row is not touched - four
-- CHILDREN are added to it at ordinals 6-9, leaving its five existing outcomes byte-identical.
--
-- PROVED RATHER THAN ASSERTED, because "by construction" is exactly the phrasing that hides a mistake.
-- This file was applied to a snapshot of the live bin/server/data/world.db (user_version 96, WAL and
-- SHM copied together, taken read-only while the world server was up), and the whole of `spells`,
-- `spell_outcomes`, `spell_outcome_sets`, `status_effects`, `status_effect_damage_modifiers` and
-- `localization` was diffed row by row and column by column against the same snapshot unmigrated.
--
--     RESULT, in every one of the six tables: 0 rows changed, 0 rows removed. Added: 4 spells,
--     8 spell_outcomes, 4 spell_outcome_sets, 4 status_effects, 1 status_effect_damage_modifiers,
--     16 localization. 43 -> 47 spells, 71 -> 79 outcomes, 8 -> 12 statuses. The only other difference
--     anywhere in the database is the schema_migrations / user_version bookkeeping.
--
-- ---------------------------------------------------------------------------------------------------
-- 11. WHAT THIS FILE DOES NOT DO.
--
-- It writes no engine. The movement gate, the `breaks_on_damage` release, the cast lockout and the
-- outgoing damage factor are all the server's, built in parallel with this file against these exact
-- columns. A world.db carrying these rows in front of a server that lacks any of that behaves
-- harmlessly: the status is applied, stored and broadcast, its icon and its timer are correct, and the
-- gate it names is simply never consulted.
--
-- It also does not touch Haste, does not add the deliberate/effect class column, does not author a body
-- visual for the three statuses that lack one, and does not bump `sql_release` - 4.50 is explicit that
-- no release moves until the catalogue is complete, and seventeen spells remain.

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Ids 50-53; 49 is the highest in use.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(50, 'hold_person'),
	(51, 'paralyze'),
	(52, 'berserk'),
	(53, 'inhibition_casting')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE STATUSES. Ids 9-12; 8 (absolute_magic_protection) is the highest in use. Section 1 for the pair,
-- section 6 for the group and policy columns, section 8 for the empty display_id.

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            damage_floor_hp, defense_bonus, display_id, speed_modifier_factor,
                            breaks_on_damage)
VALUES
	-- HOLD PERSON's status. THE ONLY ROW IN THE TABLE WITH breaks_on_damage 1 - the column 0096 added
	-- dormant, turned live here by exactly one row.
	(9, 'immobile', 0, 0, 0, 1,
	 0, 1, 0, 0, 0,
	 0, 0, '', 1.0,
	 1),

	-- PARALYZE's status. Identical to the row above except for the ONE column that is the whole point,
	-- and its shorter duration, which lives on the outcome rather than here.
	(10, 'paralyzed', 0, 0, 0, 1,
	 0, 1, 0, 0, 0,
	 0, 0, '', 1.0,
	 0),

	-- BERSERK's status. positive 1 - the second boon in the table that is not a ward, and the first that
	-- gates nothing at all. reapply_policy 1 (refresh) matches the wards; everything it DOES is the
	-- child-table row below.
	(11, 'berserk', 1, 0, 1, 1,
	 0, 0, 0, 0, 0,
	 0, 0, '', 1.0,
	 0),

	-- INHIBITION CASTING's status. blocks_cast alone: the arm and the feet are free.
	(12, 'inhibited', 0, 0, 0, 1,
	 0, 0, 0, 1, 0,
	 0, 0, '', 1.0,
	 0)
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
	breaks_on_damage = excluded.breaks_on_damage;

-- BERSERK'S FURY, AND IT IS ONE ROW. Section 3. damage_type 5 is `physical`; there is deliberately NO
-- row on 6 (`magic`), so the boon cannot reach a spell. protection_pct 0 is the default and is spelled
-- out rather than defaulted so the two directions of this table are visible side by side on the row
-- that uses the second one - this is the FIRST row in the database to author damage_modifier_factor at
-- anything but 1.0, and the first to leave protection_pct at 0 while doing so.
INSERT INTO status_effect_damage_modifiers (status_effect_id, damage_type, protection_pct,
                                            damage_modifier_factor)
VALUES
	(11, 5, 0, 1.5)
ON CONFLICT(status_effect_id, damage_type) DO UPDATE SET
	protection_pct = excluded.protection_pct,
	damage_modifier_factor = excluded.damage_modifier_factor;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS. `id` is omitted (0060 put the catalog on auto-increment) and `duration_ms` is omitted
-- (0093 retired its meaning - a status duration lives on the OUTCOME).
--
-- `beat_step_ms` 0 on all four, per 4.51: nothing flies from the caster's hand on any of them, so there
-- is no ground to cross and no ramp to charge for. The client's own flash plays on top unchanged.
-- `cast_range_tiles` 13, `cast_ms` 1280 and `requires_wand` 1 are the catalogue's uniform values; the
-- four targeting flags are 1 across the board per 0082, with safe attack mode doing the gating (4.58).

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
	-- HOLD PERSON. Magic.cfg #25: mana 24, ReqInt 26, Cost 500 so buyable, Last 30 (which the user
	-- restated), Category 1 offensive, no Attr. Circle 2 is block 2 (section 7). Entity-aimed like every
	-- other hostile single-target spell in the catalogue.
	('hold_person', 'hold_person', 50,
	 2, 1, 0, 0, 1,          -- direct, ENTITY, point, no element, offensive
	 26, 0, 24, 2, 1, 1, 500,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),                  -- beat_step_ms 0 (4.51); castable in a no-damage zone (4.57, section 4)

	-- PARALYZE. Magic.cfg #35: mana 35, ReqInt 36, Cost 1000, Category 1, no Attr. Last 50 IS OVERRIDDEN
	-- to 15 s on the outcome below, on the user's explicit instruction - section 1.
	('paralyze', 'paralyze', 51,
	 2, 1, 0, 0, 1,
	 36, 0, 35, 3, 1, 1, 1000,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- BERSERK. Magic.cfg #50: mana 57, ReqInt 59, Cost 2200, no Attr. Last 40 IS OVERRIDDEN to 60 s and
	-- Category 1 IS OVERRIDDEN to 0 (support) - section 4, and without that override safe attack mode
	-- makes it uncastable on yourself. TILE-AIMED like the five wards (0064) because it is a boon: 1999
	-- aimed it the same way, reading the owner of the target tile (HGServer/Game.cpp:19905).
	('berserk', 'berserk', 52,
	 2, 2, 0, 0, 0,          -- direct, GROUND, point, no element, SUPPORT
	 59, 0, 57, 5, 1, 1, 2200,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- INHIBITION CASTING. Magic.cfg #83: mana 180, ReqInt 180, Cost -1 so buyable 0, Last 0, no Attr.
	-- The user's 15 s is authored on the outcome; the original's 0 would have been a status that expired
	-- the instant it landed. Category 0 IS OVERRIDDEN to 1 (offensive) - section 4.
	('inhibition_casting', 'inhibition_casting', 53,
	 2, 1, 0, 0, 1,
	 180, 0, 180, 8, 1, 0, 0,
	 1280, 0,
	 13, 0, 0,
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
-- THE OUTCOMES. Ids 195-202; 194 is the highest in use.
--
-- Every one of the eight is a pure status row: `magnitude_min/max/bonus` 0 and `scale_stat` 0, because
-- NOTHING ABOUT THESE FOUR SPELLS SCALES WITH THE CASTER. A hold is a hold, a silence is a silence, and
-- Berserk's magnitude is the child-table factor rather than a rolled number - a MAG 200 mage does not
-- hold you longer than a MAG 20 one. That is a deliberate difference from every damaging spell in the
-- catalogue, where `scale_stat` 5 at 0.33333 is 0087's uniform rate.
--
-- `grants_experience` 0 on all eight, matching Poison and the wards: 1999 paid experience for a damage
-- roll and never for a status application. `emits_beats` 1 (per_tile) over a one-tile footprint is
-- exactly one beat at the victim, which is what every existing status spell does.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id,
                            grants_experience, emits_beats, splash_damage_pct)
VALUES
	-- HOLD PERSON: 30000 ms, Magic.cfg #25's own Last and the user's restatement of it. The break rule
	-- is NOT here - it is `status_effects.breaks_on_damage` on status 9, because it must survive being
	-- stored on the body (0096).
	(195, 50, 1, 6, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  30000, 0, 9,   0, 1, 50),

	-- PARALYZE: 15000 ms. HALF Hold Person's, and it overrides Magic.cfg #35's Last of 50000 - the one
	-- number in this pair that is the user's rather than 1999's. Section 1.
	(196, 51, 1, 6, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  15000, 0, 10,  0, 1, 50),

	-- BERSERK: 60000 ms, overriding Magic.cfg #50's Last of 40000. `target_tile` (2), like the five
	-- wards, because the spell is tile-aimed.
	(197, 52, 1, 6, 2, 0, 100,   0, 0, 0,  0, 0, 0.0,  60000, 0, 11,  0, 1, 50),

	-- INHIBITION CASTING: 15000 ms. Magic.cfg #83 carries Last 0, which would have expired on arrival;
	-- 15 s is the user's number.
	(198, 53, 1, 6, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  15000, 0, 12,  0, 1, 50),

	-- --- CANCELLATION GAINS FOUR MORE REMOVALS (section 5) ---
	--
	-- Ordinals 6-9, following the five it already carries (statuses 2, 3, 4, 5, 8). Ordered by status id
	-- so the list reads as the table does. Nine `remove_status` rows spend no hit budget at all, so the
	-- uniform cap of 3 does not clip the ninth any more than it clipped the fifth.
	(199, 34, 6, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  0, 0, 9,   0, 1, 50),
	(200, 34, 7, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  0, 0, 10,  0, 1, 50),
	(201, 34, 8, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  0, 0, 11,  0, 1, 50),
	(202, 34, 9, 7, 1, 0, 100,   0, 0, 0,  0, 0, 0.0,  0, 0, 12,  0, 1, 50)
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
	splash_damage_pct = excluded.splash_damage_pct;

-- ---------------------------------------------------------------------------------------------------
-- THE LOCALIZATION. Namespace `spell` for the book, `status_effect` for the icon tooltip; both are
-- delivered by the content cache and never resolved onto the wire. Section 9 for which surface may use
-- {status_duration} and which must write the number in words.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.hold_person.name', 'enUS', 'Hold Person', strftime('%s', 'now') * 1000),
	('spell.hold_person.description', 'enUS',
	 'Fixes a single foe where they stand for {status_duration}, so that they cannot take a step. The hold is brittle: one blow from anyone at all, your own included, shakes it loose. Paralyze is the shorter and unbreakable version of the same idea.',
	 strftime('%s', 'now') * 1000),

	('spell.paralyze.name', 'enUS', 'Paralyze', strftime('%s', 'now') * 1000),
	('spell.paralyze.description', 'enUS',
	 'Locks a single foe in place for {status_duration}. Half as long as Hold Person and twice as certain: nothing that is done to them will shake it loose, and only Cancellation ends it early.',
	 strftime('%s', 'now') * 1000),

	('spell.berserk.name', 'enUS', 'Berserk', strftime('%s', 'now') * 1000),
	('spell.berserk.description', 'enUS',
	 'Works a fighter into a fury for {status_duration}, so that every blow struck by hand lands 50% harder. It does nothing whatever for spellcraft, and it may be laid on yourself or on an ally.',
	 strftime('%s', 'now') * 1000),

	('spell.inhibition_casting.name', 'enUS', 'Inhibition Casting', strftime('%s', 'now') * 1000),
	('spell.inhibition_casting.description', 'enUS',
	 'Stops the words in a single throat for {status_duration}. No spell of theirs leaves the ground in that time, though they may still walk and still swing.',
	 strftime('%s', 'now') * 1000),

	('status_effect.immobile.name', 'enUS', 'Held', strftime('%s', 'now') * 1000),
	('status_effect.immobile.description', 'enUS',
	 'The feet are fixed where they stand and will not answer. It holds for 30 seconds, but one blow from anyone at all breaks it - which is the whole difference between this and Paralyze.',
	 strftime('%s', 'now') * 1000),

	('status_effect.paralyzed.name', 'enUS', 'Paralyzed', strftime('%s', 'now') * 1000),
	('status_effect.paralyzed.description', 'enUS',
	 'Every muscle is locked. It runs its full 15 seconds whatever is done: being struck will not release it, and only Cancellation lifts it early.',
	 strftime('%s', 'now') * 1000),

	('status_effect.berserk.name', 'enUS', 'Berserk', strftime('%s', 'now') * 1000),
	('status_effect.berserk.description', 'enUS',
	 'The blood is up. Every blow struck by hand lands 50% harder for 60 seconds. Spellcraft is untouched by it - this is a fighter''s fury and not a mage''s.',
	 strftime('%s', 'now') * 1000),

	('status_effect.inhibited.name', 'enUS', 'Inhibited', strftime('%s', 'now') * 1000),
	('status_effect.inhibited.description', 'enUS',
	 'The words will not come. No spell can be cast at all for 15 seconds; the feet and the sword arm are free.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
