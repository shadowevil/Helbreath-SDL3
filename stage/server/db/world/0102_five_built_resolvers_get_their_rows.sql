-- release: 0.1.1-alpha
-- world.db schema v102: FIVE SPELLS WHOSE ENGINE WAS BUILT FIRST AND HAS BEEN RUNNING WITH NOTHING TO
-- RESOLVE. No schema change at all - five spells, five outcome sets, fourteen outcome rows and ten
-- localization rows are added, and exactly THREE existing rows are changed, all three of them status
-- descriptions that print a raw brace token at players today. Section 11 names every row this file
-- touches.
--
-- WHY. spells.md 4.50 items 5-8 plus 4.60, the user's own specification. The server agent landed all
-- five resolvers in an earlier wave and they are live right now with no rows to reach them:
--
--   item 5   Stamina Drain     "literally opposite of Stamina Recovery"
--   item 6   Recall            "similar to what escape on the client does right now, except it's an
--                              explicit spell."
--   item 7   Summon Creature   "allows users to summon from a select list of creatures based on a skill
--                              value that is not yet implemented, so at this time it would be one list
--                              and a list of creatures with weights and eventually a column specifying
--                              the skill level requirement. The allowed list would be selected based on
--                              their skill list and the entries at or below their level."
--   item 8   Resurrection      "a resurrection spell which can revive players when they are dead. It is
--                              a request revive not a forced revive. They revive at their death location
--                              not their recall point."
--   4.60     Scan              "Scan is actually just something to ask the server what the entity's HP
--                              and MP values are. Simple status question with magic."
--
-- WITH THIS FILE THE CATALOGUE IS 60 OF 64. The four Illusion spells are all that remain, and both of
-- their pairs need a client contract this file does not touch.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE FIVE SPELLS AND THE BOOK PAGE THEY LAND ON.
--
-- spells.md's "THE BOOK HAS NO SLACK LEFT" is binding: the page holds 8 rows, four circles land on
-- exactly 8 in the finished 64-spell catalogue, and a misplacement does not crowd a page - it makes a
-- spell unreachable. 0101 section 3 projected where all nine remaining spells go and this file follows
-- that projection to the letter rather than re-deciding it.
--
--   spell              INT   circle   why that page
--   ----------------   ---   ------   ---------------------------------------------------------------
--   recall              20     c1     0101's projection. c1 runs 22-26 today and 20 is the lowest
--                                     entry on it; Arrow Protection (INT 20) already sits on c2, so
--                                     the circles were never strictly INT-ordered and this is the page
--                                     the projection reserved.
--   stamina_drain       22     c1     c1 closes at 6 with these two, which is its projected total
--   summon_creature     38     c3     the second of the two slots 0101 left on c3; c3 CLOSES AT 8 here
--   scan                70     c6     spells.md names c6's four completers: Scan (70), Confusion (75),
--                                     Armor Break (97), Resurrection (100). Two are already seeded.
--   resurrection       100     c6     C6, NOT C7, and this is the choice spells.md recorded in advance:
--                                     c7 finishes at 7 without it and nine with it. c6 CLOSES AT 8.
--
-- CIRCLE COUNTS AFTER THIS FILE, against the projection. 55 spells become 60; four remain.
--
--   circle  before  +this  after      projected  still to come
--   c0         3       -     3            3      -
--   c1         4      +2     6            6      -
--   c2         8       -     8 AT CAP     8      -
--   c3         7      +1     8 AT CAP     8      -
--   c4         7       -     7 DONE       7      -
--   c5         8       -     8 AT CAP     8      -
--   c6         6      +2     8 AT CAP     8      -
--   c7         7       -     7 DONE       7      -
--   c8         3       -     3            6      Illusion (150), Illusion Movement (160),
--                                                Mass Illusion (180)
--   c9         2       -     2            3      Mass Illusion Movement (200)
--
-- NO CIRCLE EXCEEDS 8, AND NONE WOULD IF THE FOUR ILLUSIONS LANDED WHERE THE TABLE PUTS THEM. Two
-- distinct states, and 0101's single "FULL" marker ran them together: FOUR pages now hold the maximum
-- eight rows (c2, c3, c5, c6) and two more are simply FINISHED at seven with nothing left to place on
-- them (c4, c7). The only headroom left anywhere in the book is c8 and c9, both spoken for by the four
-- Illusions. There is nothing to place after them.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE 1999 NUMBERS, AND EVERY OVERRIDE.
--
--   spell             Magic.cfg #  type  mana  ReqInt  Cost   Attr   seeded, where it differs
--   ---------------   -----------  ----  ----  ------  -----  -----  --------------------------------
--   stamina_drain          11        5     14     22     200    0    taken whole
--   recall                 12        8     15     20     120    0    taken whole
--   summon_creature        31        9     35     38    1000    1    taken whole
--   scan                   67       33     50     70    7500    1    category 0, not 1 (section 7)
--   resurrection           94       32    200      0      -1    2    required_int 100 and
--                                                                    required_spirit 200, the USER'S
--                                                                    OVERRIDE of Magic.cfg's INT 0;
--                                                                    category 0, not 1 (section 7)
--
-- COST -1 IS "NOT FOR SALE" and converts to buyable 0 / learn_cost 0, which is how 0022 handled it and
-- how Cancellation, Ice Storm, Bloody Shock Wave, Mass Fire Strike, Inhibition Casting and Earth Shock
-- Wave already sit in the table. Resurrection is learnable and not purchasable.
--
-- MAGIC.CFG'S "DELAY 600" ON RESURRECTION HAS NO COLUMN HERE and is deliberately dropped. In 1999 a
-- non-zero Delay routed the spell through bRegisterDelayEvent so the effect landed after the cast; our
-- schema has cast_ms (the wind-up, caster rooted) and cooldown_ms, and neither means that. All 55
-- catalogue rows carry cast_ms 1280 and these five do too - a post-resolve delay is a mechanic nobody
-- has asked for, and inventing a column for one row would be worse than losing the 600.
--
-- BEAT_STEP_MS IS 0 ON ALL FIVE, under 4.51: the caster-to-tile ramp is paid only by a spell whose
-- projectiles actually cross the ground from the caster's hand. Nothing here throws anything - a drain,
-- a recall, a conjuring, a resurrection and a question. Blizzard and Earth Shock Wave remain the only
-- two rows in the table with a non-zero ramp.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. STAMINA DRAIN'S MAGNITUDE: WHAT IT IS ANCHORED TO, AND WHY 0092'S CURVE DOES NOT GOVERN IT.
--
-- 0092 derived every DAMAGE band from an INT/mana curve. This is not damage - it is a pool drain, it
-- never reaches the mitigation path, it cannot kill, and it grants no experience - so that curve has
-- nothing to say about it. THE ANCHOR IS THE SPELL THE USER NAMED: "literally opposite of Stamina
-- Recovery".
--
-- So the row is Stamina Recovery's live outcome (id 108) with ONE value changed, the kind:
--
--   column               stamina_recovery (108)   stamina_drain (215)
--   ------------------   ----------------------   -------------------
--   kind                 3  restore_pool          4  drain_pool   <- the only difference
--   target               1  target_entity         1  target_entity
--   pool                 3  sp                    3  sp
--   magnitude_min/max    8 / 18                   8 / 18
--   magnitude_bonus      0                        0
--   scale_stat           6  spirit                6  spirit
--   scale_percent_per    0.33333                  0.33333
--
-- NOT MAGIC.CFG'S OWN NUMBERS, and this is worth stating because they are right there in the file.
-- Magic.cfg #11 carries "4 6 10" (dice 4d6+10 = 14-34) and #23 carries "4 8 8" (4d8+8 = 12-40). Neither
-- survives in the table: 0086 and 0087 re-authored the whole ladder and left Stamina Recovery at 8-18.
-- Anchoring to the 1999 triple would have made the "opposite" spell twice the size of the spell it is
-- the opposite of. The anchor is the LIVE ROW, not the config it came from.
--
-- THE POOL IS sp AND IT COULD NOT HAVE BEEN hp. The boot validator refuses a drain_pool on hp outright,
-- deliberately: draining hp is DAMAGE, and damage has a path this kind does not have - mitigation, the
-- graze readout, the criminal brand, experience, the kill, the corpse.
--
-- IT CARRIES chance_pct 100 like every other harm row in the catalogue. 1999 gated Stamina Drain behind
-- bCheckResistingMagicSuccess, and it gated every damage spell the same way; we model no magic-resistance
-- stat at all, so that roll is absent from all 55 spells rather than specially waived here. Scan is the
-- one deliberate exception and section 6 says why.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. SUMMON CREATURE: THE CANDIDATE LIST NEEDED NO NEW MECHANISM.
--
-- `roll_group` / `roll_weight` have been a weighted pick-one since 0055 and Create Food has used them
-- since - two create_item rows sharing ordinal 1 and group 1, one winner per cast. Ten summon rows in
-- one group at one ordinal is the same shape at a larger size, and the resolver already receives the
-- winner rather than the group.
--
-- THE TEN CANDIDATES ARE THE 1999 LADDER, taken whole from Game.cpp:19236-19249, where the original
-- rolled iDice(1, Magery/10) and mapped the result 1-10 onto a fixed list. The order is the original's,
-- including Orc Mage sitting above Stone Golem - that is the ladder 1999 authored and re-sorting it by
-- our own creature stats would be inventing a different spell.
--
--   rung  creature       creatures.id   roll_weight   today   required_skill_level
--   ----  ------------   ------------   -----------   -----   --------------------
--    1    slime               1             300       30.0%           10
--    2    giant_ant           4             230       23.0%           20
--    3    amphis              5             170       17.0%           30
--    4    orc                 6             120       12.0%           40
--    5    skeleton           11              80        8.0%           50
--    6    clay_golem         13              45        4.5%           60
--    7    stone_golem        14              25        2.5%           70
--    8    orc_mage           12              15        1.5%           80
--    9    hellhound          15              10        1.0%           90
--   10    cyclops            19               5        0.5%          100
--                                          ----
--                                          1000
--
-- THE WEIGHTS SUM TO EXACTLY 1000 so that weight / 10 IS the percentage, and the "today" column can be
-- read straight off the row rather than recomputed. 1999's own roll was UNIFORM over the eligible rungs;
-- we cannot copy that, because the skill filter that made it eligible does not exist and a uniform ten
-- would make a Cyclops as likely as a Slime on an INT 38 spell. The falling weight is what makes the
-- unfiltered list safe, and it is the safety until the filter lands.
--
-- EVERY RUNG IS REACHABLE. Not one weight is 0, on purpose: a weight-0 member occupies no part of the
-- range and can never win, which is the authored-but-unreachable shape (bug 0018) this project treats as
-- a defect rather than a technique. A rare rung is rare; it is not a lie.
--
-- required_skill_level IS AUTHORED AND IS READ BY NOTHING TODAY. That is what 0096 made it for - a
-- forward slot - and the PM's instruction is to fill it now so the ladder exists when skills do. The
-- numbers are 1999's own thresholds: the original could only roll result N once Magery/10 reached N, so
-- rung N wants Magery N*10. No code reads this column; spell_service does not even project it into
-- spell_outcome_def, so seeding it changes nothing that runs.
--
-- THE LIFETIME IS 300000 ms, which is 1999's DEF_SUMMONTIME (Game.h:72) exactly. The server takes it
-- from THIS row (world_runtime.cpp:4601) and falls back to combat.spells.summon_default_lifetime_ms -
-- 60000 in worldserver.json - only when the row says nothing. Authoring 60000 would have duplicated the
-- default and carried no information; authoring 300000 states the 1999 value.
--
-- SAID PLAINLY, BECAUSE IT IS A REAL EXPOSURE AND NOT A HIDDEN ONE: today a mage who reaches INT 38 gets
-- three simultaneous summons of five minutes each with NO skill gate, where 1999 allowed Magery/20 of
-- them - one, at the Magery a fresh mage of that level would hold. Ours is more generous on COUNT and
-- identical on LIFETIME. The dial for that is combat.spells.summon_max_per_caster in worldserver.json,
-- which is config and not this file; the falling weights are the only lever a migration has, and they
-- are already spent on keeping the top of the ladder rare.
--
-- IT IS GROUND-AIMED AND THE TILE MUST BE EMPTY AND WALKABLE - the resolver refuses otherwise, since a
-- creature on an unwalkable tile cannot move, be reached or be fought. So it cannot be cast on your own
-- feet, and that is a rule of the resolver rather than a column here.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. RESURRECTION: THE FIRST ROW IN THE TABLE TO USE required_spirit.
--
-- 0096 added `spells.required_spirit` for exactly this spell and nothing has used it since - every one
-- of the 55 catalogue rows carries the default 0. This is the first non-zero, and the client landed the
-- column on the spell cache row this session, so the book greys the spell and says WHY instead of
-- drawing it castable and having the cast gate refuse it.
--
--   required_int    100   USER OVERRIDE. Magic.cfg says 0, a 1999 artefact the user deliberately
--                         overrode ("INT 100 and SPIRIT 200").
--   required_spirit 200   USER. `spirit` is a real stat - a characters column and scale_stat 6.
--
-- IT AIMS AT THE GROUND, NOT AT AN ENTITY, and that is forced rather than chosen. The occupant loop
-- SKIPS THE DEAD on both sides (world_runtime.h:1334), so a corpse can never be found as an entity; the
-- resolver instead calls dead_player_at() on the aim tile above that loop. An entity-aimed spell also
-- refuses a cast whose target id resolves to nothing, which is every corpse. So target_kind 2 (ground)
-- and outcome target 2 (target_tile): the player clicks the tile the body is lying on.
--
-- NO DEATH-LOCATION COLUMN IS NEEDED, and this is the finding that removed the last blocker. A dead
-- player does not move, so the tile they are on IS the tile they died on, and "they revive at their
-- death location not their recall point" is satisfied by the corpse simply not having gone anywhere.
-- Persisting a death location would have been storing a value that is already readable.
--
-- THE CONSENT PROMPT IS THE RESOLVER'S, NOT A COLUMN. offer_resurrection() puts the question and the
-- dead player answers it; combat.spells.resurrect_offer_ms is how long they have. Nothing about the
-- request lives in the table, which is why this outcome row has no shape to get wrong.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. SCAN: THE FIRST chance_pct BELOW 100 ANYWHERE IN THE CATALOGUE.
--
-- Measured before authoring it: all 91 existing outcome rows carry chance_pct 100. This is the first
-- authored resist in the table, and it is deliberate - the user's 4.60 settles the spell as purely
-- informational, so a resist is the only counterplay it has, and 1999 gated it exactly the same way
-- (bCheckResistingMagicSuccess, Game.cpp:19379-19398).
--
-- THE NUMBER IS 50 AND HERE IS WHERE IT COMES FROM. 1999's resist is not a constant - it computes
-- (caster hit ratio / target magic resistance) * 50, clamped to [15, 99] (DEF_MINIMUMHITRATIO /
-- DEF_MAXIMUMHITRATIO, Game.h:153-157), as the chance the spell LANDS. We model no magic-resistance
-- stat at all - it is not on `characters` and not on `creatures` - so no formula is available and one
-- flat number has to stand in for the whole curve. 50 IS THE ONE POINT ON THAT CURVE A CONSTANT CAN
-- HONESTLY STAND FOR: it is what the original returns when caster and target are evenly matched. The
-- floor and ceiling say the true answer is never 0 and never 100, which a flat 50 also respects.
--
-- IT IS THE MOST RE-TUNABLE VALUE IN THIS FILE and is flagged as such: one UPDATE on one row moves it,
-- and it should move the day a magic-resistance stat exists, because then the column is standing in for
-- something that could be computed instead.
--
-- PLAYERS AND NPCS BOTH ANSWER, which is the original's behaviour and needs no column - the resolver
-- reads current_hp / max_hp / current_mp / max_mp off whichever it found. The answer goes to the CASTER
-- ALONE; observers see the cast and never the numbers.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. CATEGORY AND THE NO-DAMAGE ZONE, WITH BOTH DIVERGENCES FROM 1999 STATED.
--
-- `category` drives four things and only four (the entity-aimed attack-permission gate, the no-damage
-- zone refusal, the ground-field offensive flag, and the ward gate's mirror), so the choice is cheap -
-- but 0081 section 4 is explicit that a value here is a POSITIVE STATEMENT and not a default.
--
--   stamina_drain     1999 Category 1 -> ours 1 OFFENSIVE. It is harm: outcome_harms_subject already
--                     classifies drain_pool alongside damage, so safe attack mode protects an ally from
--                     it and the permission gate runs. Kept.
--   recall            1999 Category 0 -> ours 0 SUPPORT. Kept.
--   summon_creature   1999 Category 1 -> ours 1 OFFENSIVE. Kept. Free either way: the summon resolves
--                     above the occupant loop, so the permission gate never runs on it; the category is
--                     read here only by the zone rule below.
--   scan              1999 Category 1 -> ours 0 SUPPORT. THE FIRST DIVERGENCE, and it is not cosmetic.
--                     Scan is ENTITY-aimed, so unlike Detect Invisibility (which 0101 made offensive
--                     precisely because its ground aim made the gate free) a category of 1 puts it
--                     behind the attack-permission gate - and SAFE ATTACK MODE DEFAULTS ON, so scanning
--                     an ally would be silently skipped. That is the exact shape of the Cancellation
--                     bug 4.58 records ("Cancellation still does not allow me to remove my own
--                     statuses"). 1999 had no side check on Scan at all - GetOwner and nothing else -
--                     so support restores the original behaviour rather than departing from it.
--   resurrection      1999 Category 1 -> ours 0 SUPPORT. THE SECOND DIVERGENCE. Raising an ally's dead
--                     body is the archetype of support; the 1999 value is the same artefact as its
--                     Magic.cfg INT of 0, which the user has already overridden. Offensive would also
--                     have made it refused inside a no-damage zone unless exempted, and a town is
--                     precisely where a body gets raised.
--
-- CASTABLE IN A NO-DAMAGE ZONE. 0081's rule is that the flag describes the SPELL, and the default 0
-- means "refused", so a spell nobody thought about stays out of town:
--
--   recall 1, resurrection 1, scan 1   - none carries a damage outcome and none does harm of any kind.
--                                        For the two support rows the flag is redundant with the
--                                        category (the zone rule's first term already fails) and is
--                                        seeded anyway, as the positive statement 0081 asks for and to
--                                        match every other support spell in the table.
--   stamina_drain 0                    - it is harm. A safe zone that permits a player to be emptied of
--                                        stamina where they cannot fight back is not a safe zone.
--   summon_creature 0                  - THE ROW THAT DOES NOT FOLLOW FROM THE COLUMN'S NAME, so it is
--                                        stated. It deals no damage; it fills the tile next to you with
--                                        a hostile-capable creature on your side. Possession took the
--                                        same reading in 0101 ("a safe zone that permits theft is not a
--                                        safe zone"), and 1999 refused summoning inside its own special
--                                        zone too (m_bIsFightZone, Game.cpp:19205). 0081 measured that
--                                        no no-damage zone exists in the game today - all 79 maps allow
--                                        damage and no compiled map carries a nodamage tile - so this
--                                        changes nothing in play and is a statement about what the
--                                        spell IS. Reversible in one line.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. RECALL AIMS AT THE GROUND AND LANDS ON THE CASTER, AND THAT PAIR IS DELIBERATE.
--
-- 1999's Recall is SELF-ONLY and says so in as many words: the handler runs only when the owner at the
-- aim tile is the caster themselves, over a comment reading "cannot Recall anyone but yourself"
-- (Game.cpp:19192-19196). So the spell must never move another player.
--
-- THE EXACT VALUE FOR THAT IS target_kind 0 (self) AND IT IS NOT WHAT THIS FILE SEEDS. The server
-- honours it - release() snaps the aim to the caster's own tile for a self spell - but no row in the
-- catalogue has carried 0 since 0064, and the CLIENT deleted its self-cast auto-release for exactly
-- that reason (in_game_screen.h:1389: "There is no self-cast release here any more ... world.db 0064
-- left the catalogue with none"). Seeding the first target_kind 0 would be asking the client to
-- re-answer a question it has already closed, and this file is meant to need nothing from anyone.
--
-- SO: target_kind 2 (ground), which is the shape Berserk, Invisibility and the four wards already use,
-- with the OUTCOME targeting `caster` (0). The aim is collected from the caster's own tile regardless
-- of where the player clicked, the occupant found there is the caster, and the teleport lands on them.
-- The click chooses nothing and cannot reach anybody else. A one-line UPDATE to target_kind 0 is the
-- semantically exact form if the client ever wants to restore its self-aim path.
--
-- THE DESTINATION IS NOT AUTHORED ANYWHERE, and the boot validator says so in its teleport case: Recall
-- resolves the subject's own faction-home town and picks a random spawn point of it. The day a spell
-- teleports somewhere AUTHORED, the destination becomes columns; today there is nothing to seed.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. THREE STATUS DESCRIPTIONS STOP PRINTING BRACE TOKENS AT PLAYERS.
--
-- Reported by this agent while authoring 0101 and folded in here because the file is already touching
-- localization. AN UNBOUND TOKEN RENDERS VERBATIM rather than vanishing, so each of these three shows a
-- player a literal brace-wrapped word inside a status tooltip:
--
--   status_effect.chilled.description   {slow_pct}
--   status_effect.poison.description    {tick_interval}
--   status_effect.burn.description      {tick_interval}
--
-- A STATUS description may weave {remaining}, {defense_bonus}, {magic_protection_pct} and {stacks} and
-- nothing else (status_icon_bar.cpp:438). None of these three is on that list. They are NOT the same
-- case as `status_effect.arrow_protection.description`, whose {arrow_protection_pct} is documented in
-- the client as deliberately unbound - binding it would print a confident 0 under an icon that is in
-- fact protecting the player, so the visibly-broken token is the better of two bad answers there, and
-- it is left exactly as it is. These three have no such reason and are fixed by 0089's rule: WRITE THE
-- LITERAL NUMBER.
--
--   {slow_pct}      -> "a third slower - two thirds of the usual pace". chilled carries
--                      speed_modifier_factor 0.6667, which 4.54 states in as many words is "a 33% speed
--                      loss, not 50%". Both readings are spelled out because "33% slower" is ambiguous
--                      between a speed loss and a time increase, and the ambiguity is what made a token
--                      look attractive in the first place.
--   {tick_interval} -> "every second". Measured, not assumed: every outcome that applies poison (151,
--                      152, 183, 188) or burn (159, 160) carries tick_ms 0, so all six fall back to the
--                      status's own default_tick_ms, and that is 1000 on both rows
--                      (world_runtime.cpp:10348 is the fallback). One number covers every application
--                      of either status in the catalogue.
--
-- AFTER THIS FILE THE ONLY UNBOUND TOKEN LEFT IN THE DATABASE IS arrow_protection's, which is the one
-- that is meant to be there. Verified by walking every `spell.*` and `status_effect.*` row against both
-- bound-token lists.
--
-- ---------------------------------------------------------------------------------------------------
-- 10. THE NEW DESCRIPTIONS, AND THE TOKENS THEY MAY USE.
--
-- SPELL descriptions may weave {mana}, {required_int}, {required_spirit} and {element} always, plus
-- {damage_min} / {damage_max} when the set has a `damage` outcome and {status_duration} when it has an
-- `apply_status` outcome (in_game_screen.cpp:3795-3804, spell_book_dialog.cpp:744-749).
--
-- NONE OF THESE FIVE SPELLS HAS EITHER, so no numeric token is available to any of them and every number
-- in their prose is a literal. Checked at the source rather than assumed: src/shared/net/cache_service.cpp:309
-- populates the tooltip band from `outcome_kind::damage` alone, so Stamina Drain's drain_pool row - which
-- has a perfectly good 8-18 magnitude - contributes NOTHING to {damage_min} / {damage_max}. Writing
-- "{damage_min} to {damage_max} stamina" would have printed those braces at the player.
--
-- Resurrection uses {required_int} and {required_spirit}, which are always bound, and its claim to be
-- the only spell asking anything of the spirit is true by construction: it is the first non-zero
-- required_spirit in the table and the other 59 rows carry 0.
--
-- Scan's "roughly one attempt in two is turned aside" is its chance_pct 50. Summon Creature's "perhaps
-- once in two hundred castings" is the Cyclops rung's 5 in 1000, and its "five minutes" is the row's
-- duration_ms 300000. Stamina Drain's "8 to 18 points" is its magnitude band. Every one is true of a row
-- in this file.
--
-- ---------------------------------------------------------------------------------------------------
-- 11. EVERY ROW THIS FILE TOUCHES, AND THE PROOF THAT NOTHING ELSE MOVES.
--
--   ADDED   spell_outcome_sets    5 rows, ids 62-66
--   ADDED   spells                5 rows, ids auto-assigned from 56
--   ADDED   spell_outcomes       14 rows, ids 215-228 (10 of them one Summon Creature roll group)
--   ADDED   localization         10 rows (5 spell name + description)
--   CHANGED localization          3 rows - status_effect.chilled / poison / burn .description (section 9)
--
-- NO SCHEMA CHANGE AT ALL. No ALTER TABLE, no new column, no index. Three existing rows change in the
-- whole database and all three are prose.
--
-- NOT ONE GAMEPLAY VALUE ALREADY IN THE CATALOGUE MOVES. Named explicitly because they are the rows most
-- likely to be assumed collateral and are not: stamina_recovery's outcome 108 is READ as the anchor for
-- Stamina Drain and is not written; Create Food's roll group (103, 104) is read as the shape precedent
-- and is not written; Cancellation's twelve outcomes are untouched, and Recall's teleport is deliberately
-- NOT added to them - nothing in 4.50 says Cancellation undoes a completed warp, and it could not: a
-- teleport leaves no status behind to remove. Every band, radius, cap, chance, mana cost, INT
-- requirement, duration and circle already in the table stands exactly as it was; all 15 status_effects
-- rows and every status_effect_damage_modifiers row are untouched; the two spell names and one status
-- name in the three edited localization rows are untouched, only their `.description` text moves.
--
-- PROVED RATHER THAN ASSERTED, on 0097's and 0101's method: this file was applied to a snapshot of the
-- live bin/server/data/world.db (user_version 101, WAL and SHM copied together, opened read-only), and
-- every row of every table was diffed column by column against the same snapshot unmigrated.
--
--     RESULT: 3 rows changed (localization: status_effect.chilled/poison/burn .description text and
--     date_updated), 0 rows removed. Added: 5 spells, 14 spell_outcomes, 5 spell_outcome_sets, 10
--     localization. 55 -> 60 spells, 91 -> 105 outcomes, 61 -> 66 outcome sets, 424 -> 434 localization
--     rows. `PRAGMA foreign_key_check` and `PRAGMA integrity_check` both clean on the migrated copy. The
--     only other difference is the schema_migrations / user_version bookkeeping.
--
-- ---------------------------------------------------------------------------------------------------
-- 12. RE-RUNNABLE, WITH NO EXCEPTION AT ALL THIS TIME.
--
-- Every statement in this file is an INSERT with ON CONFLICT DO UPDATE on its natural key - id for the
-- outcome sets and the outcomes, spell_name for the spells, (key, locale) for the localization - so the
-- file converges from any starting state and there is no ALTER TABLE to be non-idempotent about. No
-- literal outcome id appears in a WHERE clause and no UPDATE is keyed on an old value.
--
-- FIVE DISPLAY IDS ARE NAMED AFTER THEIR SPELLS AND NONE IS VERIFIED TO EXIST. `display_id` is the
-- client's string-keyed display catalog (data/spells.json, inside a compressed .hba this file cannot
-- read) and the server never validates it; an unknown id is the client's problem and draws nothing. That
-- is 0095's and 0101's practice and it carries the same cost: the client agent has five entries to
-- author, or these are five silent spells. Reported to the PM.

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Ids 62-66; 61 is the highest in use.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(62, 'stamina_drain'),
	(63, 'recall'),
	(64, 'summon_creature'),
	(65, 'resurrection'),
	(66, 'scan')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS. `id` is omitted (0060 put the catalog on auto-increment) and `duration_ms` is omitted
-- (0093 retired its meaning). `required_spirit` IS listed for the first time since 0096 added it -
-- Resurrection is the only row in the catalogue that wants a non-zero, and the other four state their 0
-- explicitly rather than leaning on the default. Rows are ordered by circle so the assigned ids run in
-- book order. Sections 1, 2 and 7 for every value below.

INSERT INTO spells (spell_name, display_id, outcome_set_id,
                    behaviour, target_kind, area_shape, element, category,
                    required_int, required_spirit, required_level, mana_cost, circle,
                    learnable, buyable, learn_cost,
                    cast_ms, cooldown_ms,
                    cast_range_tiles, area_x_tiles, area_y_tiles,
                    line_start_tiles, line_length_tiles, line_width_tiles,
                    tick_count, tick_interval_ms, hits_per_tick,
                    max_hits_per_target_per_tick, max_hits_per_target_total,
                    max_hits_per_target_per_strike, retarget_each_tick,
                    can_target_self, can_target_friendly, can_target_enemy, requires_wand,
                    beat_step_ms, castable_in_no_damage_zone)
VALUES
	-- RECALL. Magic.cfg #12: mana 15, ReqInt 20, cost 120, no Attr, Category 0. GROUND-aimed with a
	-- CASTER-targeted outcome, which is section 8's whole subject: the click chooses nothing, the warp
	-- always lands on the caster, and no other player can be moved by it.
	('recall', 'recall', 63,
	 2, 2, 0, 0, 0,          -- direct, GROUND, point, no element, SUPPORT
	 20, 0, 0, 15, 1, 1, 1, 120,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- STAMINA DRAIN. Magic.cfg #11: mana 14, ReqInt 22, cost 200, no Attr, Category 1. ENTITY-aimed,
	-- mirroring Stamina Recovery, which is the spell the user defined this one against (section 3).
	('stamina_drain', 'stamina_drain', 62,
	 2, 1, 0, 0, 1,          -- direct, ENTITY, point, no element, offensive
	 22, 0, 0, 14, 1, 1, 1, 200,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 0),                  -- ndz 0: it is harm, and a pool a victim cannot defend is still a pool

	-- SUMMON CREATURE. Magic.cfg #31: mana 35, ReqInt 38, cost 1000, earth (Attr 1), Category 1.
	-- GROUND-aimed: the creature is placed on the aimed tile, which must be walkable and empty.
	-- CLOSES CIRCLE 3 AT 8.
	('summon_creature', 'summon_creature', 64,
	 2, 2, 0, 1, 1,          -- direct, GROUND, point, EARTH, offensive
	 38, 0, 0, 35, 3, 1, 1, 1000,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 0),                  -- ndz 0: a safe zone that fills with conjured creatures is not a safe zone

	-- SCAN. Magic.cfg #67: mana 50, ReqInt 70, cost 7500, earth (Attr 1). Category 1 -> 0 SUPPORT, the
	-- divergence section 7 argues: it is entity-aimed, so an offensive category would put it behind the
	-- permission gate and safe attack mode would silently eat every scan of an ally.
	('scan', 'scan', 66,
	 2, 1, 0, 1, 0,          -- direct, ENTITY, point, EARTH, SUPPORT
	 70, 0, 0, 50, 6, 1, 1, 7500,
	 1280, 0,
	 13, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 3, 0, 1,
	 1, 1, 1, 1,
	 0, 1),

	-- RESURRECTION. Magic.cfg #94: mana 200, Attr 2 (air), Cost -1 (not for sale -> buyable 0,
	-- learn_cost 0), ReqInt 0 and Category 1 both OVERRIDDEN. INT 100 and SPIRIT 200 are the user's own
	-- numbers; GROUND-aimed because a corpse is not a targetable entity (section 5). CLOSES CIRCLE 6 AT 8
	-- and is the LAST spell in the book by requirement, though not by INT.
	('resurrection', 'resurrection', 65,
	 2, 2, 0, 2, 0,          -- direct, GROUND, point, AIR, SUPPORT
	 100, 200, 0, 200, 6, 1, 0, 0,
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
	required_spirit = excluded.required_spirit,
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
-- THE OUTCOMES. Ids 215-228; 214 is the highest in use. `roll_group` / `roll_weight` are listed
-- explicitly for the first time since Create Food, because Summon Creature's ten candidates are the
-- whole of section 4; `creature_id`, `pool` and `required_skill_level` are listed for the same reason -
-- each means something on exactly one of these five spells.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            roll_group, roll_weight,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, status_effect_id, creature_id, quantity,
                            grants_experience, pool, emits_beats, splash_damage_pct,
                            required_skill_level)
VALUES
	-- STAMINA DRAIN. `drain_pool` (kind 4) on pool 3 (sp), and Stamina Recovery's outcome 108 with the
	-- kind flipped and nothing else moved (section 3). scale_stat 6 is SPIRIT, which is what the restore
	-- scales on; grants_experience 0, because 1999 granted experience for a damage roll and this is not
	-- one. splash_damage_pct carries the catalogue's 50 for uniformity and is never read here - radius 0
	-- on a target_entity row means every application is direct.
	(215, 62, 1,  4, 1, 0, 100,  0, 1,    8, 18, 0,  6, 0, 0.33333,       0, 0, NULL, NULL, 1,  0, 3, 1, 50,   0),

	-- RECALL. `teleport` (kind 10) targeting the CASTER (0), so the aim the player clicked is collected
	-- from the caster's own tile and the warp can only ever land on them (section 8). The row carries no
	-- destination because none is authored anywhere - the server derives the faction-home town from the
	-- subject and picks a random spawn point of it.
	(216, 63, 1, 10, 0, 0, 100,  0, 1,    0,  0, 0,  0, 0, 0.0,           0, 0, NULL, NULL, 1,  0, 0, 1, 50,   0),

	-- SUMMON CREATURE: TEN CANDIDATES, ONE ORDINAL, ONE ROLL GROUP, ONE WINNER PER CAST. Section 4 for
	-- the ladder, the weights and the dormant skill column. All ten share ordinal 1 and roll_group 1,
	-- which is exactly Create Food's shape at a larger size; the weights sum to 1000 so weight / 10 is
	-- the percentage. duration_ms 300000 is 1999's DEF_SUMMONTIME and overrides the server's 60000
	-- default. required_skill_level is the 1999 threshold for that rung and is read by nothing today.
	(217, 64, 1,  9, 2, 0, 100,  1, 300,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,    1, 1,  0, 0, 2, 50,  10),  -- slime
	(218, 64, 1,  9, 2, 0, 100,  1, 230,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,    4, 1,  0, 0, 2, 50,  20),  -- giant_ant
	(219, 64, 1,  9, 2, 0, 100,  1, 170,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,    5, 1,  0, 0, 2, 50,  30),  -- amphis
	(220, 64, 1,  9, 2, 0, 100,  1, 120,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,    6, 1,  0, 0, 2, 50,  40),  -- orc
	(221, 64, 1,  9, 2, 0, 100,  1,  80,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,   11, 1,  0, 0, 2, 50,  50),  -- skeleton
	(222, 64, 1,  9, 2, 0, 100,  1,  45,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,   13, 1,  0, 0, 2, 50,  60),  -- clay_golem
	(223, 64, 1,  9, 2, 0, 100,  1,  25,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,   14, 1,  0, 0, 2, 50,  70),  -- stone_golem
	(224, 64, 1,  9, 2, 0, 100,  1,  15,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,   12, 1,  0, 0, 2, 50,  80),  -- orc_mage
	(225, 64, 1,  9, 2, 0, 100,  1,  10,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,   15, 1,  0, 0, 2, 50,  90),  -- hellhound
	(226, 64, 1,  9, 2, 0, 100,  1,   5,  0,  0, 0,  0, 0, 0.0,      300000, 0, NULL,   19, 1,  0, 0, 2, 50, 100),  -- cyclops

	-- RESURRECTION. `resurrect` (kind 11) on the aimed TILE, because the occupant loop skips the dead and
	-- a corpse can never be found as an entity (section 5). There is nothing else on the row: the hp share
	-- a raised player wakes with is a server rule, the consent prompt is the resolver's, and the death
	-- location is simply the tile the body is already lying on.
	(227, 65, 1, 11, 2, 0, 100,  0, 1,    0,  0, 0,  0, 0, 0.0,           0, 0, NULL, NULL, 1,  0, 0, 2, 50,   0),

	-- SCAN. `scan_vitals` (kind 13) on one named entity, and THE ONLY ROW IN THE CATALOGUE WITH A
	-- chance_pct BELOW 100 (section 6). 50 is 1999's own resist formula at the evenly-matched point,
	-- standing in for a magic-resistance stat this project does not have; it is the most re-tunable value
	-- in the file. Everything else on the row is a default, because a question parameterizes nothing.
	(228, 66, 1, 13, 1, 0,  50,  0, 1,    0,  0, 0,  0, 0, 0.0,           0, 0, NULL, NULL, 1,  0, 0, 1, 50,   0)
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
	status_effect_id = excluded.status_effect_id,
	creature_id = excluded.creature_id,
	quantity = excluded.quantity,
	grants_experience = excluded.grants_experience,
	pool = excluded.pool,
	emits_beats = excluded.emits_beats,
	splash_damage_pct = excluded.splash_damage_pct,
	required_skill_level = excluded.required_skill_level;

-- ---------------------------------------------------------------------------------------------------
-- THE LOCALIZATION. Ten new rows for the five spells, and THREE EXISTING ROWS REWRITTEN - the only rows
-- in the database this file changes. Sections 9 and 10: every number below is true of a row in this
-- file, and no placeholder appears that the client cannot bind.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.recall.name', 'enUS', 'Recall', strftime('%s', 'now') * 1000),
	('spell.recall.description', 'enUS',
	 'Folds the road up and sets you down at home - a random spot in your own faction''s town, from wherever in the world you were standing. It reaches you and nobody else: point it where you like, the weave always comes back to the caster.',
	 strftime('%s', 'now') * 1000),

	('spell.stamina_drain.name', 'enUS', 'Stamina Drain', strftime('%s', 'now') * 1000),
	('spell.stamina_drain.description', 'enUS',
	 'Reaches into a single foe and draws the vigour straight out of them - 8 to 18 points of stamina, and more from a caster of strong spirit. It is Stamina Recovery run backwards: it takes no health and leaves no wound, only the strength to keep going.',
	 strftime('%s', 'now') * 1000),

	('spell.summon_creature.name', 'enUS', 'Summon Creature', strftime('%s', 'now') * 1000),
	('spell.summon_creature.description', 'enUS',
	 'Calls something up out of the ground on a chosen empty tile and binds it to your side for five minutes. What answers is not yours to choose - a slime most often, a cyclops perhaps once in two hundred castings - and the weave will not answer at all while you already hold as many as it allows.',
	 strftime('%s', 'now') * 1000),

	('spell.scan.name', 'enUS', 'Scan', strftime('%s', 'now') * 1000),
	('spell.scan.description', 'enUS',
	 'Puts a question to a single body, player or beast alike, and hears back what health and what mana it is carrying. It changes nothing and leaves nothing behind, and the answer comes to the caster alone - everyone else sees only that a spell was cast. Roughly one attempt in two is turned aside.',
	 strftime('%s', 'now') * 1000),

	('spell.resurrection.name', 'enUS', 'Resurrection', strftime('%s', 'now') * 1000),
	('spell.resurrection.description', 'enUS',
	 'Asks the dead to come back. Cast on the tile a body is lying on, it puts the question and no more than that - they answer for themselves, and a refusal ends it. Those who accept stand up exactly where they fell. It asks {required_int} Intelligence and {required_spirit} Spirit of the caster, and it is the only art in the book that asks anything of the spirit at all.',
	 strftime('%s', 'now') * 1000),

	-- THE THREE REWRITTEN ROWS (section 9). Each keeps its sentence and loses its unbindable token; the
	-- numbers written in are measured from the status rows themselves, not from the prose they replace.
	('status_effect.chilled.description', 'enUS',
	 'The cold has settled into the limbs. Every step and every blow comes a third slower - two thirds of the usual pace - until it lifts.',
	 strftime('%s', 'now') * 1000),

	('status_effect.poison.description', 'enUS',
	 'Venom works through the body, biting again every second. It will bring a body to the edge and never quite finish the work.',
	 strftime('%s', 'now') * 1000),

	('status_effect.burn.description', 'enUS',
	 'Fire has taken hold and is still eating. It bites again every second, and unlike a venom it will not stop short of the end.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
