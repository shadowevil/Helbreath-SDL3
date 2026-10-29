# world runtime self-tests - what each pure check pins and the incident behind it

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Sibling of `world-self-test.md` (the
`app.cpp` checks); this file covers `world_runtime_self_test.cpp` and the matching declarations in
`world_runtime.h`. Moved (condensed) from source comments by the 2026-09-28 short-comments sweep (server batch
G4); the code keeps a one-line summary. Checks whose rationale is already in a mechanism doc are not repeated:
the aim tolerance, line/splash footprint and ground-field rule tests are in `spell-resolution-mechanics.md` and
`ground-field-mechanics.md`; the death lock, safe-mode self-skip, stat-gate notice, summon placement, summon
follow and pre-entry checks are in `world-self-test.md`._

_KEPT WHOLE at ~27 KB (documentation_standards.md sect. 1). It is read only when a check fails, to answer "what
does this one pin and what broke to make it exist" - a rare, one-bullet lookup in a list of independent entries,
so a sidecar directory would add a hop to a file nobody browses. Contents of "the checks", in order: movement
budget; weighted pick-one; regen weights; multi-strike and splash; speed composition; action-gate composition;
damage output and damage-type model; protection and immunity; status ticks; ticking-status wire; re-cast policy;
death sheds statuses; harmful status is an attack; self-harm rule; landing tile; pre-entry numbers; summon heel,
leash and inheritance; why a chase ends; resurrection eligibility; magic shop learn gate; roll and tooltip;
no-damage-zone table; ground windows and presence; chat jumble._

## how the file is organised, and what a green run does not prove

Every function is a static member of `world_runtime`, declared in `world_runtime.h`'s `DEF_CLAUDE_TESTING`
block, called only from `app.cpp`'s `run_self_test`, and none is called from `world_runtime.cpp` - which made
this the one seam in a 16,000-line file that could be cut with no header change (`plans/partial/cleanup_backlog.md` 3a,
2026-09-08). **All four former stay-behind tests now live here too:** `self_test_aim_tolerance`,
`self_test_line_splash_footprint`, `self_test_ground_field_rules` and `self_test_move_rate_budget` used to stay
in `world_runtime.cpp` because each reached an anonymous-namespace symbol (`spell_target_tolerance_tiles`;
`pack_tile_key`; `same_field_slot` + `pack_field_hit_key`; `min_move_interval_seconds` + `move_burst_steps`) and
promoting six file-private symbols was the cost the other seams were rejected for. In G4 the constexpr key
helpers were defined in `world_runtime.h` and the four tests moved. `spell-resolution-mechanics.md`'s "exactly
three" and `ground-field-mechanics.md`'s "the third self-test" describe the earlier state (a correction line
sits under each heading).

**A split is compile-checked, not behaviour-checked.** The old file header quoted an exact check count that
`world_self_test_verify.ps1` was meant to reproduce; it never did (the script only asserts that nothing logged
"self-test FAIL" and that the run reported PASSED), so the count drifted out of truth the first time a check was
added and nothing noticed. **A test that stops being registered fails silently, in the direction of a pass** -
catching it means reading this file and `app.cpp`'s `run_self_test`, not trusting a number in a comment. Coverage
is therefore stated by area, never as a total.

**The reporter and its two prefixes are a contract** (filed 2026-09-30, from `shared/util/self_test.h`). One shared
reporter serves every `--self-test` body in the tree (the pure-rule tests, the spell outcome validator, the cache row
projection, the world server's own spawn and reservation test); each used to open with its own copy of the same
eleven-line lambda, 26 identical copies across four files, so the one thing they all agreed on had 26 places to
disagree from. The strings `self-test ok:` and `self-test FAIL:` are not a log style: `world_self_test_verify.ps1`
greps the server log for them and counts, so changing either silently changes what that script measures, and a test
that stops printing is indistinguishable from one that never ran.

## why these tests are pure

The recurring justification is that the failure is invisible in play, so a self-test is the only thing that
reaches it: the wrong answer reads as "spells feel sticky", "the AI is a bit dumb", "invisibility is flaky" or
"lag", which a session rationalises instead of reporting. Where a check reads authored data it reads the
SHIPPED row from the catalog rather than restating it - a fixture that copies authored data is a second copy
with nothing keeping the two in step.

## the checks

- **Anti-speedhack budget (`self_test_move_rate_budget`).** The rule a play session is least able to judge, and the
  one that already shipped wrong: its halves pull against each other and both failures are quiet - too strict
  rubber-bands an honest player a few times a minute (the report it came out of, `server-tuning.md` "movement
  floor is a token bucket"), too loose lets a speedhacker walk at double speed and looks like nothing at all. Pinned:
  a normal run cadence never refused over a long walk; a burst after a stall accepted up to the allowance and
  refused past it; a sustained flood held to the floor's own rate; a slowing status stretching all of it by the
  same factor.
- **Weighted pick-one (`self_test_roll_group_pick`).** Create Food's whole point is a 50/50 between two items.
  The ticket range is two values, each naming a different member, so an off-by-one on the subtraction shows as both
  tickets naming the same item - which a run of casts could easily be mistaken for.
- **Regen weights (`self_test_regen_stat_weighting`).** The claim under test is a percentage ("MAG is 65% of MP
  regen"), which a play session cannot check; every failure is a number that is merely CLOSE. Pinned: the
  ramp's three points first (so every later case tests the claim it reads as); the level term on ITS OWN ramp -
  level 10 reads 9/159 there and 0 on the stat ramp, where level's share would silently do nothing for the first ten
  levels of every character's life (`server-tuning.md`); a maxed character gets the whole cap and a floor
  character none of it, which is what makes `amount_bonus_max` read as "the most a tick can be scaled". **The
  acceptance test for the change:** a MAG-dumping mage must get LESS amount than the old rule gave (0.65 rather
  than 1.00 - the "reduce MAG's MP regen" half of the user's sentence, and the one number that would look healthy
  in play if it had stayed 1.00). The other half compares Spirit-alone against MAG-alone DIRECTLY, so the
  ordering ("spirit should control both, but more on the frequency") survives a later retune. HP and SP were not
  asked to change, so they are checked against the OLD arithmetic explicitly (amount = `amount_bonus_max` x
  primary ramp; cut = the old cap, half of today's, x primary + secondary ramps) on a lopsided stat spread - not
  just at floor and cap, where almost any weighting agrees. SP is the single-stat pool and the one most likely
  broken by a "tidy generalisation" that reserves a share for a partner, which would silently halve stamina
  recovery for every character. Mis-authored share sums cannot exceed the cap ("regen is fine, but that one
  build regenerates absurdly fast").
- **Multi-strike and splash (`self_test_multi_strike_footprint`, `self_test_splash_damage_share`).** The
  predicate `is_multi_strike` IS the acceptance test ("every existing row is unchanged by construction" holds
  only while it says no to count 1 / scatter 0). The damaged area is `max(scatter, splash)` (PM, 2026-09-07,
  amended the same day): Energy Strike's "3x3 damage area with splash damage per strike" is scatter 1 + splash 1,
  which unclipped is a 5x5 and contradicts itself, so the clip is driven from the CORNER of the square, where an
  unclipped splash escapes furthest, and the box is passed in rather than closed over (a helper assuming the scatter
  would agree with every case and prove nothing about the one case the change exists for). Mass Lightning Arrow
  is the only case the two spellings disagree on: user, "Mass Lightning Arrow should be multiple hits on a single
  tile but spread damage as well" - scatter 0 stacks every strike on the anchor and radius 1 spreads each one; under
  the scatter-only box the spread was clipped away and the request unsatisfiable. Splash 0 is the degenerate end
  (N strikes damage that one tile N times); the clip still bites at the widened box (a corner strike splashing 2 would
  reach 3 tiles unclipped, and the box is 2). Exactly ONE direct tile per strike, asserted as a COUNT (user,
  2026-09-07: "Each 'strike' i.e. each beat, should have a single tile of base damage ... with splash damage if
  specified") - more spreads full damage, fewer leaves a strike with no impact. Overlaps are NOT deduplicated and
  both overlapping strikes are direct, or a tight volley becomes worth less than a loose one. The stagger is
  authored (`strike_step_ms`, reversed 2026-09-07: the derived one was not wrong arithmetic, it was too small to
  see). For the percentage: 100 is the identity, driven over a range (a rounding change breaks it mid-band, not at
  0); 0 means no splash and the floor must not lift it; a non-zero percentage of a non-zero roll pays at least 1
  (a 1-damage roll halved), or it reads as "there is no splash damage", the report the column answers; rounding is
  half away from zero like the graze and the magic mitigation (5 at 50% pays 3, 7 at 50% pays 4). What pays
  experience follows the PAYLOAD, not the geometry (sql agent, 2026-09-07): impact tiles always pay, splashed tiles
  only where no falloff is authored - every catalogue row today, so the 0084 collapse cannot start paying for splash
  nor stop paying the chill winds.
- **Speed composition (`self_test_speed_composition`).** Cannot be checked in play at all: Chill is the only status
  authoring `speed_modifier_factor` and the same status never applies twice, so a running game reaches exactly one
  case (the single 0.667). It is also the rule most likely to be re-litigated (this is its third shape), so the
  cases are the record of what was decided. The user's own numbers: two 50% reductions are 0.25 speed - four times
  the action time, not 0.5. A degenerate row cannot invert or stop the pace: nothing clamps an individual factor
  any more (the `world.db` CHECK `> 0` keeps rows sane), so the composed floor is all that stands between a bad
  row on an older database and a meaningless divide.
- **Action-gate composition (`self_test_status_gate_composition`).** Hold Person, Paralyze and Inhibition Casting
  are DATA on gates that already existed, so what is worth pinning is that composition never loses one - an OR per
  gate, independent of the others and of the speed factor. It is the only way to reach a two-status case: none
  shares an exclusive group or stacks with itself. Fixtures use the shipped names (world.db 0097: immobile 9,
  paralyzed 10, berserk 11, inhibited 12) but read nothing, so a rename only dates the test. `blocks_attack` is
  deliberately 0 on Paralyze, and the fixture said otherwise until the SQL agent challenged it (2026-09-08): "absolute"
  means "does not release on damage" (4.50 item 16), the spec separates the pair ONLY on break rule and duration, and
  0096's header says the two "share blocks_move and differ in exactly one behaviour" - so the pair is gate-identical,
  asserted as an equality. (`spell_service.h`'s old aside that "blocks_move + blocks_cast IS Paralyze" was an
  illustration of how a status is built from columns, not a third reading.) Hold Person gates movement only ("it
  immobilizes", not "disables": a held player may still swing and cast - widening it silently turns the breakable
  hold into the absolute one). A boon gates nothing, or "sometimes you just cannot move". Each column reaches its own
  field and no other (a copy-paste in the fold is the one failure a "does it work" test cannot see).
- **Damage output and the damage-type model (`self_test_damage_output_composition`,
  `self_test_damage_type_model`).** The identity at 1.0 is the acceptance test: every status seeded today leaves
  the column at 1.0, so if it is not byte-for-byte the input EVERY swing and spell moved. It is a product (two boons
  compound - the opposite of `defense_bonus`'s sum) with NO floor at 1 (0.0 means "deals nothing"; the defender's
  floor lives in `mitigated_damage`). **The fixture drift that made it read the catalog:** it used to be
  `berserk = 1.5` "what a Berserk row on physical would author", world.db 0099 then moved the row to 2.0 (1999's
  `iAP_SM *= 2`, `Game.cpp:53947`), and the line went on saying 1.5 and PASSING, because arithmetic over a literal
  reads no row. The shipped-row block SKIPS with a warning (not a failure) on a database whose
  `status_effect_damage_modifiers` seed is not applied - a database that is behind is not broken, and a code test
  must not report a deployment step. A row that EXISTS and authors 1.0 IS a failure: the trap the SQL agent named on
  2026-09-08 - Magic.cfg's `Value4` for Berserk is 1 and is an ON FLAG, not a magnitude, so seeding 1.0 from it
  authors a Berserk that does nothing with no visible symptom. The 4.73b acceptance identity is over the shipped
  catalog and every spell (not a sample): NO player-visible damage number moved when Magic Protection was re-keyed
  to `elemental` and the swing moved to {melee, physical}; a bare `melee` reaches no Berserk row; Arrow Protection
  reaches nothing. A ward is read as exactly ONE row on the named column (Magic Protection as five element rows is
  the seed 4.73 warned would let a two-element hit keep 25%).
- **Protection and immunity (`self_test_status_immunity_gate` and the fold checks).** The real fold and the real
  predicate are driven, not a fixture's copy. Composition never reaches immunity by stacking (two 60s leave 16%,
  not the 120% an addition would make "immune"), so total immunity is a decision, never an arithmetic accident. The
  status gate is true at zero ONLY (a 99% ward still takes the full rider - a status is a state and cannot be 1%
  poisoned) and below zero (the direction the predicate fails in if upstream hands it a broken number); its truth
  table has exactly ONE true cell (total ward + affliction). A ward stops afflictions and only afflictions:
  `absolute_magic_protection` is itself a POSITIVE `apply_status` rider and the only seeded row authoring 100 on
  `magic`, so a remainder-only gate would stop the ward from ever being re-cast and eat every friendly Defense
  Shield, Berserk and Invisibility aimed at a warded player. 4.68 (user, 2026-09-08: "Absolute magic protection
  means absolute. It allows the player to ignore magic all together.") is the other half: a tick is a QUANTITY and
  scales like every quantity, with NO floor (melee's floor of 1 would leak 1 hp a second through a ward that
  promises total immunity), and it shares the splash/graze rounding because it is literally the same function. The
  checks sit beside the gate on purpose: written apart, the two rules look inconsistent; written together they are
  one rule per kind of thing. A row out of range cannot flip the sign of a hit (a negative remainder would turn a
  spell into a heal; above 1 a ward into an amplifier).
- **Status ticks (`self_test_status_tick_sweep_rules`, `self_test_status_tick_readout`).** Report, user,
  2026-09-10: "A chasing NPC's poison stopped." The live log said otherwise: the creature ticked every second through
  its whole pursuit and paid 0 each time, at poison's 1-hp floor. So the finding is a floor that looks like a stop, and
  what is pinned is the ABSENCE of a movement gate: a creature chasing and mid-step on every tick takes exactly as many
  ticks as one standing still. A tick at the damage floor pays 0 and announces nothing (a 0 draws no number, so a
  floored tick and a missing tick are the same picture); burn has no floor, pays in full and can kill. The player
  twin exists once a status can outlive its carrier's death: a corpse holding a survivor would be struck at 0 hp,
  which `apply_health_delta` reads as a second kill. The readout pins the three fields a tick has no answer for
  (`cast_id`, `spell_id`, `element`) as deliberate zeros.
- **A ticking status's strength rides the wire (`self_test_status_effects_wire`).** User, 2026-09-10 (4.78): "We
  should probably add it, if it is needed." Poison and Burn told their victim how long was left and never how hard
  they bite, and the strength belongs to the INSTANCE (one poison lands at 12, another at 18, each scaled by its
  caster). Every entry goes through the real serialize and parse at the agreed nineteen bytes, so a field that only
  compiled fails here and not as a tooltip printing its tokens raw. The interval round trip is swept over every
  authored value (372 truncation failures measured 2026-09-10; `status-effect-mechanics.md`).
- **Re-cast policy (`self_test_status_reapply_strongest`).** User, 2026-09-10 (4.81): under `overwrite` a weak or
  grazing re-cast lightened a strong poison and a short one cut a long one short - "a cure cheaper than Cure". Every
  case goes through `reapply_active_status`, so each proves the policy code ROUTES to its step as well as what the
  step does. The rows are SYNTHETIC on purpose: the policy is under test, and this run's `world.db` may or may not
  carry 0117 yet, so a check reading the seeded row would test when the seed landed. A re-cast never postpones a
  tick already due (the ruling fixes magnitude, expiry, source and interval but not when the next tick falls;
  restarting the clock lets equal-or-stronger re-casts landing faster than the tick push it back every time - a
  lighter status by another road). No unnamed policy code runs as any policy (hard rule 9): the two calls log an
  error naming `self_test_unnamed_policy`, which is expected, and why the row is so named.
- **Death sheds statuses (`self_test_death_sheds_statuses`).** User, 2026-09-10 (4.79): "Yes statuses should all
  clear on death", and the same day: "Except for statuses that may, in the future, persist through death." No row
  sets `persists_through_death` today, so the two flagged rows are synthetic - the first use the column was landed
  ahead of. What is driven is what the kills call (`shed_statuses_at_death` with the catalog handed in as a
  lookup); what is NOT driven was verified by reading, and is said so nobody takes the checks for more: the two
  kill functions are the only code that marks anything dead, every death path reaches one through
  `apply_health_delta`, neither revive touches the status list, and both resolvers refuse a status to a corpse. The
  debug kill has no creature half - only a player can ask to die.
- **Harmful status is an attack (`self_test_status_application_aggression`).** User, 2026-09-10 (4.77), asked
  whether poisoning, paralyzing or confusing a same-faction player - before any damage - opens the fight-back window
  a hit does: "Yes, a harmful status is an attack." Driven on real sessions through the helpers the resolvers call,
  then read back through `is_retaliating_against` (what `judge_player_kill` asks before it brands). Every failure is
  invisible until somebody is branded for killing the player who paralyzed them.
- **Self-harm rule details (`self_test_self_harm_rule`).** Beyond the Cancellation report (`world-self-test.md`):
  Armor Break's durability half is NOT harm on its own (the damage row beside it is what safe mode protects
  from; classifying both would put one decision in two places), and a kind nobody has classified is NOT harm - the
  direction that FAILS LOUDLY, since defaulting to harm would be silently skipped on every self-cast, the very bug
  the function ended. `apply_status` is the one kind whose answer is in the row it names: a ward on yourself must
  land with safe mode on, your own Blizzard's chill must not. A zero delta is not damage either: a peace-stance
  swing or a swing in a no-damage zone both reach `apply_health_delta` with 0, and a `!= 0` reading would let a
  player break a hold by miming a punch - "the counterplay Paralyze is priced against". The cast cancel and the
  damage break share one three-way reading of "harmful" so a blow cannot break a hold without breaking a cast.
- **Landing tile (`self_test_landing_tile_search`).** User, 2026-09-15: two players must never occupy the same
  tile. Driven with synthetic predicates - the case that matters (a spawn tile held by dozens) needs no real map.
  **The measured shape of the bug, not a hypothetical:** 1000 fresh characters landed on 26 tiles of a single row,
  ~38 to a tile, so a several-row-thick packed band must be stepped clear of - a fix checking only the destination tile
  passes every simple case and still stacks players one row over. Refusal is bounded at EXACTLY the configured
  radius (user: refuse only when nothing within 30 tiles is free): free ground one ring past the radius must still be
  refused. A cluster 20 rings wide still lands everyone, which is the direct proof that widening the ceiling from 12
  to 30 was necessary (12 covers at most ~625 tiles before terrain and NPCs thin it out; the 1000-bot burst that found
  it would still have had hundreds refused). Refusal, placement and the crowd radius: `server-tuning.md`.
- **Pre-entry deadline numbers (`self_test_pre_entry_timeout`).** The old idle-reset test's own numbers now prove its
  opposite: activity at accept+50 used to push the deadline to accept+50+timeout, so a `now` one second under that
  was not yet timed out; under the FIXED deadline that same `now` is 69 s past a deadline only 20 s wide. The
  predicate is driven with doubles, no socket and no `client_session`.
- **Summon heel, leash and inheritance (`self_test_summon_follow_rule`, `self_test_summon_target_inheritance`).**
  Beyond `world-self-test.md`: "at least 2 tiles in toe" means a summon exactly 2 behind is where it wants to be, so
  `<=`; a heel of 0 is legal ("as close as the world allows") and must still HOLD, because standing on the owner is
  impossible and a pet that never stopped closing would push its owner's tile forever. A path shorter than the heel
  keeps NOTHING - not a negative and not the whole path; an unsigned underflow would ask the mover to walk four
  billion steps. The orphan answer is asked FIRST (a gap measured against somebody not there is not a small gap). The
  leash rows moved to `judge_leash` on 2026-10-01 (HB-0265): one test from one anchor, whose verdict is checked
  against `resolve_chase_drop` so what acquisition refuses is exactly what the chase-drop lets go of; an absent owner
  is not a leash question any more - `decide_npc` anchors an orphan on its spawn point. Inheritance: somebody else's pet
  does not answer to you (keyed on CHARACTER id, so it survives a relog), an ordinary creature inherits nothing (0 is
  the "not a summon" sentinel - two zeros must not match), never turn on your own summoner (a player in their own fire
  field is reported as both source and victim), never turn on a littermate (an owner's splash catches their other
  pets), and the retarget floor. `summon_defends_summoner` is the half the user never asked for and so the one most
  likely switched off: the rule must answer differently with it off and identically for the offensive half.
- **The tile index, the kept plan and the path stores (HB-0266, 2026-10-01).** These prove "faster, same answers",
  so each compares the new thing with the old one rather than with an expected value. `tiles_match_scan` /
  `lookups_match_scan` hold the index against the full scans it replaced (`scan_tile_occupied`,
  `scan_nearest_player`, `scan_nearest_hostile_npc`, kept under `DEF_CLAUDE_TESTING` for exactly this), ties
  included, after every placement in `self_test_creature_targeting` and through the bench. `self_test_chase_replan_rule`
  is the pure truth table of when a chase searches again; the targeting test then counts real searches - none while
  the target stands still, exactly one when it steps away. `self_test_path_search_identity` runs 120 seeded pairs on
  each of `middleland`, `icebound` and `aresden` through the plain and the scratch search at a full budget, a short
  one and with no partial path, and holds `region_map` to "cut off exactly when a full search does not arrive".
  `self_test_creature_ai_bench` is the INSTRUMENT, not a pass/fail on speed: a real `world_runtime`, a map's rolled
  population, seeded players walking a fixed pattern, 300 ticks; it logs one `creature ai bench:` line with the
  per-part cost and an `ending` hash of where everything stopped. Two builds that end on the same hash moved every
  creature identically - that is how a change to the AI's cost is shown not to change its behaviour - and a timing
  from it is a Debug number, to be read while no other build is running.
- **Why a chase ends (`self_test_chase_drop_reasons`, spells.md 4.67).** The user reported Invisibility did nothing
  TWICE: the chase branch dropped a target for four reasons and being unable to SEE it was not one, so two slimes
  tracked a concealed player across three tiles with perfect live positioning. Precedence decides what the log SAYS:
  GONE outranks concealed (a player who dies or logs out while concealed would otherwise print evidence for a spell
  that had no part in it - the concealment log line is the only way to verify the change), and concealed outranks
  both leashes because it is the only one of the three the target chose.
- **Resurrection eligibility (`self_test_resurrect_eligibility`).** Every answer is invisible in play (a refusal and
  an unanswered prompt look identical from the caster's side), and it gates a state change nothing else can produce -
  raising the dead somewhere other than a town spawn. There must be one row that IS true: a rule of refusals passes a
  one-sided test while the spell does nothing. A living target is not a target (the one term 1999 also checks by name,
  `Game.cpp:19977`; without it the spell pops a consent dialog on anyone near you - a harassment tool), not yourself
  (unreachable today, refused anyway), not across maps, and DELIBERATELY no faction term, pinned as an equality: the
  answer belongs to the person asked, and a faction gate would cripple a mixed party or a traveler.
- **Magic shop learn gate and wire (`self_test_spell_learn_gate`, `self_test_spell_shop_wire`).** Stats are checked
  BEFORE gold, the reverse of 1999, so a player short on both hears about the one gold cannot fix. Walked by
  starting with every gate failing and fixing one at a time, and pinned by the plan's own character
  (`plans/completed/magic-shop.md` sect. 5: INT 90, SPI 40, 10,000 gold): Mass Chill Wind (INT 77, 9,800) is
  learnable, Armor Break (INT 97, 20,000) is short on INT AND gold and reports `int_too_low`, Resurrection (INT 100 /
  SPI 200) is not for sale. Both gates compare with `<`, so meeting a requirement exactly passes; an empty verdict
  must be distinguishable from `int_too_low`; `int_too_low` keeps 18 so the split is additive - an older client that
  never heard of 22/23 still renders 18 truthfully, because its meaning only ever narrowed. The wire check is byte for
  byte, including a -1 not-for-sale price, the row cap, and a truncated learn request refused rather than read as
  spell 0.
- **Roll and tooltip are one formula (`self_test_outcome_magnitude_scaling`, 4.74).** A tooltip that disagrees with
  the roll is invisible from inside the game - the book row is believed and a heal landing above it reads as a lucky
  roll. Every roll of a band goes through the server's post-dice arithmetic and the band a client computes from the
  cache row (through the real codec, against the seven-stat array laid out as the wire lays it out) must be exactly
  the lowest and highest. The order IS the formula: the bonus is added AFTER the scaling and never scaled (a rate of
  100% per point at one point doubles the roll, so a roll of 5 with a bonus of 3 pays 13; folded in before, as the
  tooltip used to ship, it would pay 16). Each stat code is pinned for all seven because `primary_stats_of` is now the
  one place the order is written, and a swap there would scale a Spirit row on Magic with the roll and tooltip still
  agreeing - both wrong.
- **The no-damage-zone truth table (`self_test_no_damage_zone_gate`).** Eight rows; the one that matters is the row
  that did not work - offensive + zone forbids + flagged castable must be ALLOWED (`castable_in_no_damage_zone`,
  world.db 0081, seeded 1 on eleven rows and read by nothing, so Cancellation could not be cast in a town). Nothing in
  play can tell the two answers apart - all 79 maps allow damage and no compiled map carries a `nodamage` tile - so
  the self-test is the only thing that reaches the rule. Outside a zone nothing is ever refused, whatever the
  category or flag (the state of every tile in the game today), and the exemption is the ONLY term that moves the
  answer, stated as an implication so a fourth term cannot be added without a failure.
- **Ground windows, presence and the shop wire.** The whole-second ground windows (standards wave, 2026-09-16)
  fail in the one direction a player can see - an item despawning or unlocking a moment EARLY - or in a boot that
  trusts a deadline a smaller config or a moved clock made absurd; pinned: `dropped_at` floors, both deadlines
  ceil, an exact second is not pushed a second late, an unowned item carries no protect deadline, and the load-time
  clamp pulls a far deadline back to "now plus the configured window" while leaving an honest one untouched. The
  delete guard's messages (2026-09-16): frozen ids 0x0103 / 0x0104 inside the inter-server block, the block's edges as
  `is_interserver_message` reads them, and the row that matters - an entered session wins over a reservation, because
  both can hold for the moment a claim is in flight.
- **Chat jumble (`self_test_chat_jumble`).** Everything pinned is a property of the TRANSPORT, not the gibberish
  (same length, spaces in place, lowercase ASCII only), because the line has already passed the byte cap and the
  printable-ASCII check and a jumble that broke either would put on the wire a message the receiver's own validation
  could refuse - a disconnect, not a spell. "Actually different from the input" is the assertion that says the spell
  WORKS: every other property is satisfied by returning the input unchanged. Same seed gives the same bytes (so one
  scramble serves every confused listener) and a different seed a different result; an empty or all-space line
  cannot reach the broadcast, and the loop's shape, not a guard, is what makes it safe. Design: `chat-mechanics.md`.
