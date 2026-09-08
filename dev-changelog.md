## Magic arrives - thirty-four spells, wards you can stand in, and storms that hit whoever is actually standing in them

### SQL

**Added**
- `spell_outcomes.strike_step_ms` and `spells.max_hits_per_target_per_strike` (0073): a volley's stagger is authored rather than derived, and a hit cap can be scoped to one projectile.
- `status_effect_damage_modifiers` (0078), a sparse child table keyed by `(status_effect_id, damage_type)` carrying incoming protection and outgoing damage factors, so a new damage type costs a row rather than a column.
- `status_effects.speed_modifier_factor` (0078) as a REAL speed factor, and the first six `status_effect.*.description` rows the tooltip has ever had.
- `spells.castable_in_no_damage_zone` (0081), making a spell's permission in a safe zone explicit rather than derived - the derived form would have declared Poison harmless, since it carries no damage outcome at all.
- `spell_outcomes.strike_count` and `spell_outcomes.scatter_radius` (world.db 0072): an outcome can now resolve N strikes scattered in a square, each splashing `radius` around itself and clipped into that square - the table previously gave an outcome one radius around one point.
- Energy Strike seeded as 5 strikes in a 3x3, Lightning Strike as 6 in a 5x5, Mass Fire Strike as 3 in a 9x9 and Triple Energy Bolt as 3 in a 3x3; 53 of the 57 outcome rows are untouched at the `1 / 0` default, which is the identity the change is built on.
- `world.db` 0071: Meteor Strike's splash outcome, so a spell that drew one impact stops damaging a flat 5x5.
- `world.db` migration 0055: `spells`, `spell_outcome_sets`, `spell_outcomes` and `status_effects` - the spell system's static content, split so `spells` carries what a cast COSTS and `spell_outcomes` carries what it DOES.
- Seeded Blizzard (id 91) alone, with its four-outcome set, the freeze status it applies, and `spell.blizzard.name` / `.description` in the unified `localization` table.
- `player.db` migration 0012: `character_spells`, keyed by internal spell name, unique per `(character_id, internal_spell_name)` with `account_id` as a checked convenience rather than identity.
- Magnitudes authored as a plain `min`/`max`/`bonus` range with no dice notation anywhere; MAG scaling is data (`scale_stat`/`scale_floor`/`scale_percent_per`) rather than a constant read at runtime.
- `spell_outcomes.emits_beats` (0063, `NOT NULL DEFAULT 1`): whether an outcome's tiles produce a drawn beat, separating what an outcome DOES from what an observer SEES it do. Energy Bolt's splash is set to 0, so it draws one bolt instead of nine while still damaging all nine tiles - the amendment 4.33 needed for any spell whose animation is narrower than its damage.
- `world.db` 0066: `spells.beat_step_ms`, defaulting to 40 - the beat cadence moves from a compile-time constant into per-spell data, and every spell's ramp halves from 80 ms to 40 ms per tile of reach. At 40 the arrival deadline implies 25 tiles/sec against the 24 that Magic Missile and Energy Bolt actually author, so a bolt now travels at its authored speed AND lands with its damage.
- `world.db` 0067: the `poison` status - a 12 s tick, `damage_floor_hp 1`, overwrite reapply - the first PERIODIC status, which makes the server's damage-over-time loop reachable for the first time since it was written.
- `world.db` 0068: 22 more spells from `Magic.cfg`, taking the catalogue from 12 to 34 - the fire, lightning and ice families, Tremor, the linears, Poison, Mass Poison, Cure and Cancellation. Cancellation strips freeze and the four protections in five `remove_status` outcomes and deliberately not poison, which Cure alone clears, matching the original handler.
- `world.db` 0061: `status_effects.defense_bonus`, `.magic_damage_pct` and `.display_id` - the first columns that let a status MODIFY a number rather than gate an action.
- Four defensive spells seeded - Defense Shield, Greater Defense Shield, Magic Protection and Arrow Protection - each a 60-second self-cast `apply_status` sharing one exclusive group.
- The first `status_effect.*` localization rows ever authored, including a back-filled name for `freeze`, which has had none the client could show since it shipped.
- `world.db` 0058: `spell_outcomes.pool`, naming which stat pool a `restore_pool` / `drain_pool` outcome moves (0 none, 1 hp, 2 mp, 3 sp) - the schema previously could not distinguish restoring stamina from restoring mana.
- `world.db` 0059: seven spells - Magic Missile, Energy Bolt, Create Food, Heal, Great Heal, Stamina Recovery and Great Stamina Recovery - with their outcome sets, outcomes and localized names and descriptions, converted from `Magic.cfg` and verified against the 1999 HANDLERS rather than the config alone.
- Create Food seeded as a weighted pick-one over meat and bread at equal weight, using the `roll_group` mechanism the schema was built for, reproducing the original's 50/50.
- Spell ids >= 1000 reserved for spells whose 1999 magic number cannot be used; Magic Missile sits at 1000 because the client reserves `spell_id` 0 to mean "no server spell" and silently drops both the arm and the release for it.
- `world.db` 0056: the Training Dummy creature (id 101, display 24) - 999999 HP with a 2s full-heal cycle, no damage, no experience, no gold, pinned in place, and deliberately NOT flagged `invulnerable` so it can still be struck - plus its `creature.training_dummy.name` localization row.
- `world.db` 0057: Dummy and Attack Dummy no longer carry a gold drop; all three dummies are named in the statement, Training Dummy included, so the file asserts the rule for the whole set rather than leaving one to inference. Written as a re-runnable UPDATE that converges rather than merely tolerating a repeat.
- `CHECK` constraints reject incoherent rows at authoring time: a non-lowercase internal name, a circle outside 0-9, `learnable 0` with `buyable 1`, an inverted magnitude range, a periodic outcome with no duration.
- `spell_outcomes` gains `field_shape`, `field_width`, `field_height`, `field_group` and `field_outcome_set_id` (world.db 0093) - the mechanism for persistent ground fields, seeded with no content so the dormant loop can be switched on and reverted on its own.
- `field_width` / `field_height` are full tile counts rather than half-extents, scoped to `field_shape != 0` so no existing row's meaning changes - a half-extent can only ever make an odd square, and a wall wants a literal width.
- world.db 0094 seeds the six field spells - Fire Wall, Fire Field, Poison Cloud, Spike Field, Ice Storm and Cloud Kill - as 6 spells, 12 outcome sets, 15 outcomes and 12 localization rows, each with its own placement set and its own payload set applied at every cell on every tick.
- world.db 0097 seeds Hold Person, Paralyze, Berserk and Inhibition Casting, with four status rows and Cancellation extended to nine removals.
- world.db 0095/0098 seed Earth Shock Wave (the strongest spell in the game at 208.6 per target), Earthworm Strike, Absolute Magic Protection (total magic immunity) and Celebrating Light - the catalogue's first spell that does nothing mechanical.
- world.db 0096 adds `spells.required_spirit`, `status_effects.breaks_on_damage` and `spell_outcomes.required_skill_level` as dormant forward slots.
- Migrations 0100-0103 complete the catalogue at **64 spells**: Confusion, Mass Confusion, Confuse Language, Invisibility, Detect Invisibility, Possession, Armor Break, Stamina Drain, Recall, Summon Creature, Resurrection, Scan, and the four Illusions.
- `status_effects` gains `cast_success_modifier_pct`, `jumbles_chat`, `hides_from_enemies`, `inverts_movement` and `disguises_factions`.
- Summon Creature carries 1999's ten-creature ladder as one weighted `roll_group` (slime 30% down to cyclops 0.5%), with `required_skill_level` authored into the dormant forward slot.
- world.db 0104: `status_effects.breaks_on_cast` and `.breaks_on_attack`, same shape and default as 0096's `breaks_on_damage`; Invisibility set indefinite (`spell_outcomes` 204 `duration_ms` 60000 -> 0, where 0 now means unbounded) and breaking on all three causes.

**Changed**
- Ice Strike, Mass Ice Strike and Mass Magic Missile became real multi-strike volleys (0073): every projectile the player sees is now a hit that happened, where before a shower of art applied a single roll.
- Flight speeds cut twice: Fire Strike, Energy Bolt, Magic Missile and Mass Magic Missile in 0073, then Mass Magic Missile, Mass Fire Strike and Energy Strike again in 0076.
- `beat_step_ms` set to 0 on the 23 spells whose art does not travel from the caster (0075), removing up to 520 ms of dead delay; Blizzard is held at 40 because its ramp IS its corridor sweep.
- Blizzard's corridor gains a per-step splash (0076) and its aim tile now takes exactly 3 damage rolls at every aim, restoring the 1999 triple-roll that only held for some aims.
- Status `freeze` renamed to `chilled` (0077) - it only slows and never immobilised - along with two spell descriptions that still promised to hold a body still.
- Protection inverted to percent PROTECTED with 0 as the default (0078), and Magic Protection retuned from a 30% cut to 50%.
- Cancellation can be cast on yourself and on allies (0079) and no longer strips chilled: it clears deliberate statuses, never elemental effects.
- All 34 spells set to 1/1/1 on their targeting columns (0082), moving ally protection out of spell data and into the player's safe attack mode.
- `spell_outcomes.radius` means each strike's own splash on a multi-strike row; the scatter square is the outcome's whole damaged area.
- Multi-strike magnitudes are divided by the EXPECTED number of strikes reaching the centre tile, computed in exact rational arithmetic against the server's committed scatter and clip, so expected damage on the clicked tile is conserved - Triple Energy Bolt exactly, Energy Strike +2.4%, Lightning Strike -1.0%. Triple Energy Bolt's exact three-way split restores 1999's real `3 8 3` dice curve as a side effect.
- Mass Fire Strike's splash now draws (`emits_beats` 0 -> 1), and Energy Strike's and Lightning Strike's `emits_beats` 2 -> 1 as a dead-value correction: `single_at_aim` is ignored on a multi-strike row, so the table no longer states something the reader discards.
- `spells.area_x_tiles`/`area_y_tiles` moved onto the scatter box for Mass Fire Strike (2 -> 4) and Triple Energy Bolt (2 -> 1), keeping the client's ground preview on the area actually damaged.
- Meteor Strike (0071) is an aimed tile plus a radius-1 splash rather than a flat 5x5, its `7 12 18` triple split by dice count - 4d12+18 on the tile, 3d12 on the splash - conserving the aim tile's 25..102 band and 63.5 mean exactly; its splash is undrawn and grants no experience, restoring the "the aimed roll pays, the splash never does" rule.
- Energy Strike's damage area narrows from radius 2 to radius 1 (0071), and both spells' ground preview follows it down from 5x5 to 3x3.
- `world.db` 0056 retargets migration 0011's dev practice spawn on the `default` map (id 259, tile 138,37) from the passive Dummy to the Training Dummy, so the unkillable target replaces the old one rather than joining it. Written as an upsert plus a guarded insert, so it converges on a fresh database and on the live one the rows were hand-authored in.
- The four protection spells retargeted from self-cast to tile-aimed (0064): `target_kind` self -> ground and the outcome's target caster -> tile, so the ward lands on whoever stands on the clicked tile rather than casting itself at your feet. `can_target_friendly` / `can_target_enemy` opened to 1 now that the ward can reach someone else, and their descriptions rewritten - three of the four said the ward settles "about you", which the retarget makes false.
- Each aura wears its own art again (0065): `defense_shield` -> `fire_ring_blue`, `greater_defense_shield` -> `fire_ring`, `magic_protection` -> `spin_slash`, `arrow_protection` -> `summon_swirl`. This REVERSES 0062, which routed around unauthored pivots by swapping the art instead of authoring them - an unauthored pivot is a missing asset, not a wrong sheet, and the swap is what put all four auras on one look.
- Repointed the three aura art keys (0062) from the unauthored `fire_ring` / `spin_slash` sheets to the authored `shield_defense`, `shield_defense_great` and `magic_protect`, whose per-frame `pivotX = -w/2` centres an entity-anchored aura instead of hanging it down-and-right of the character; and repointed Greater Defense Shield's cast visual to its own `great_defense_shield` entry, which 0061 wrongly reported as absent.
- `spells` reseeded onto auto-increment ids (0060) as an ORDER-PRESERVING compaction to a dense 1..N: `spells.id` turned out to be the spell book's within-circle sort tie-break, so a naive renumber would have silently reshuffled every page. The seed migrations no longer write `id` at all, keying their upserts on `spell_name`. The reserved id block above 1000 that 0059 introduced to dodge the client's `spell_id 0` sentinel is retired - auto-increment makes id 0 unreachable by construction.
- Splash outcomes across the whole projectile family carry `emits_beats 0`, so a fireball draws one impact rather than one per splash tile.
- Area-only spells grant experience, deviating from 1999's `bExp false`: their box is their ONLY outcome, so a faithful transcription would leave four high-circle spells killing things and paying nothing.
- Energy Bolt's splash is seeded at radius 1 (3x3) rather than the 1999 file's 5x5, and both stamina spells are seeded single-target, dropping the area splash their second effect triple encoded - both at the user's explicit framing.
- The new spells' circles are assigned by quantile banding over all 65 authored spells' required INT rather than by hand.
- `sql_release` 0.0.2-alpha -> 0.1.1-alpha across the branch (user-approved). Migrations 0055-0057 shipped under 0.1.0-alpha and KEEP that header: an applied migration is checksummed (`schema_migrations.checksum`), so editing one after the fact would fail the runner's integrity check. 0.1.1-alpha is the release the next migration declares - releases repeat freely and one usually ships several migrations.
- Energy Strike's flight sped up a further 75% (0083); the 50% cut in 0076 had left it still reading as slow.
- Damage split into DIRECT and SPLASH with an authored percentage (0084): `spell_outcomes.splash_damage_pct`, default 50, so a splash tile is a stated fraction of the band rather than a second full roll. Every splash spell reduces to one direct tile plus a radius-1 splash - except the corridor spells, whose direct damage IS the line. Lightning Bolt's corridor outcome is deleted outright: it damages only at impact.
- A collapsed direct-plus-splash outcome draws exactly one beat (0085): the merge in 0084 kept `emits_beats 1` on a nine-tile row, so nine spells drew nine projectiles each.
- The INT ladder re-authored end to end (0086-0089) - required INT, circle and mana across the whole catalogue, as a remake rather than a transcription - with burn unified against poison and every description the re-author made untrue rewritten.
- A hard cap of 3 hits per target per spell (0090), plus six hand-tuned band cuts; Ice Strike and Mass Ice Strike lose their splash entirely, Bloody Shock Wave drops 25% and Cancellation gains a cap (0091).
- **Every damage band re-derived from a curve on required INT and mana cost** (0092): `damage = 1.333 x (required_int x mana_cost)^0.481`, fitted through the two anchors the user set - Magic Missile 12 and Blizzard 200. It moved 26 rows and took the catalogue from sixteen INT-and-mana ordering violations to zero, replacing eight passes of hand tuning with one statement of intent. The guarantee is narrower than it looks: the curve is monotone in `int x mana`, which agrees with circle order only because no current spell's product crosses a circle boundary.

**Fixed**

- `field_shape` is written in OUR numbering (1 = rect, 2 = wall) rather than transcribed from `Magic.cfg`'s inverted `Value11` (1 = wall, 2 = field). Both values are legal in both schemes, so a straight transcription would have made Fire Wall a rect and Fire Field a wall, and both would still have resolved and drawn.
- Poison Cloud's and Cloud Kill's poison riders converted from 1999's twelve-second-tick levels (15, 40) to the one-second-tick magnitudes 0088 already established (12, 18). Untouched, Cloud Kill would have dealt ~1517 to a 1067 HP warrior; it now deals ~814. Same fault class as the `damage_type` renumber that silently made Magic Protection mitigate nothing - a number that stayed still while the thing underneath it moved.
- Both poison descriptions moved with the magnitudes, which is the rule 0089 exists to enforce.
- `earthworm_strike.beat_step_ms` 28 -> 0: the art authors neither a projectile nor a spawn point, so nothing crosses the ground (0098).
- Berserk's damage factor 1.5 -> 2.0 (0099), matching 1999's `iAP_SM *= 2`. The 1.5 was authored only because the real read was believed absent - it lifts the status flag into a local bool 350 lines before spending it, so a search for the status array missed it. Both descriptions moved with the number.
- Confusion's modifier is seeded at -100 rather than a value the roll's own clamp would silently discard: the INT term gives up to 75 points of headroom, so anything weaker than -76 is a no-op against a maxed caster.
- Earth Shock Wave draws one line instead of three: its corridor moved to the new `direct_only` beat mode, taking a measured cast from 24 drawn tiles to 6.
- Both Illusion Movement spells take an authored 20 s duration; `Magic.cfg` gives them 0, which the boot validator drops outright rather than applying - they would have been silent no-ops, not short spells.
- `status_effect.chilled`, `.poison` and `.burn` no longer print raw `{slow_pct}` and `{tick_interval}` tokens at players.

### Server (login/world)

**Added**
- Per-aspect protection and damage modifiers read from a child table, composing by multiplied remainders so two protections can never reach immunity by accident.
- `hb::shared::game::damage_type`, numbered as a strict superset of `damage_element` so `spells.element` needs no migration.
- A one-tile aim tolerance matched by entity id, with 12 self-test cases covering the diagonal, the range re-check and the tolerance-over-range precedence.
- `spell_release_request.safe_attack`, completing a wire half that decision 4.36 designed and never built.
- Multi-strike outcome resolution: `spell_outcomes.strike_count` sub-strikes scattered in the `scatter_radius` square around the outcome's anchor, each splashing `radius` around itself - the schema previously gave an outcome one radius around one point, so "three strikes, each splashing" was unsayable.
- Each strike's splash is CLIPPED to the scatter square, so `scatter_radius` is the outcome's whole damaged area and a spell asked for "a 3x3 with splash per strike" damages exactly 3x3.
- One beat per STRIKE rather than per damaged tile, staggered for free by the existing per-tile distance ramp - a strike further out already lands later, so no per-strike delay column was needed.
- Boot warning naming world.db migration 0072 when `strike_count` / `scatter_radius` are absent; outcomes then resolve as a single unscattered strike, so the server runs unchanged against an un-migrated database.
- Self-test `spell multi-strike footprint and clip`: the `is_multi_strike` truth table, the clip, and the non-de-duplication of overlapping splashes (9 new cases).
- `cache_resource::status_effects` (6) and `loc_status` (17): the status catalogue and its strings now reach the client, so a status id resolves to a name, an aura key and its numbers - the client previously had no way to turn the integer `entity_status_effects` carries into anything at all.
- `status_defense_bonus()` sums `status_effects.defense_bonus` across an entity's live statuses, folded into `player_defense()` and both NPC defence reads - the first time anything on the server reads a status to change a computed number.
- **Spell damage mitigation, which did not exist**: rolled damage is multiplied by the product of the victim's live `magic_damage_pct` fractions, reporting `immune` at zero. Worn armour still does NOT reduce spell damage - only a status does - and there is deliberately no floor of 1, because a floor would leak damage through total immunity.
- A second protection no longer replaces a live one: casting Defense Shield over Greater Defense Shield silently downgraded the target from +30 to +15 while the aura kept saying they were warded. It is refused at the cast gate BEFORE any mana is spent - the original refused too, but only after deducting the mana, so a player paid, watched the animation, and got nothing with no message.
- `apply_status` no longer erases the live member of an exclusive group to admit a newcomer, so the rule holds on every route into a status list rather than only the cast path - a second occupant of a tile-aimed ward, or someone warded during the wind-up, reaches it without passing the gate.
- The gate DEFERS to `status_effects.reapply_policy` for re-casting the same ward, rather than overriding a seeded column and leaving it dead on the rows that authored it. Both behaviours are reachable from data: `refresh` tops a ward up, and a row seeded `refuse` is now refused at the gate instead of costing mana for a silent no-op.
- The beat ramp is per-spell, read from the new `spells.beat_step_ms`, replacing the compile-time constant. The wire beat and the damage deadline still derive from ONE expression, including the u16 clamp, so they cannot drift apart even at the ceiling; the resolution record now prints the ramp a cast actually ran at and flags `OFFSET CEILING` when a beat is clamped.
- `spell_outcomes.emits_beats` is read into the outcome definition: an outcome declaring 0 emits no wire beat while its damage, hit caps, chance roll, occupancy graze and `spell_hit` all apply unchanged. The guard sits ABOVE the beat de-duplication, so an undrawn outcome never claims a tile a later visible one would then find taken and skip.
- The resolve record marks an undrawn outcome ` UNDRAWN`, and its anchored set is built from the whole damage footprint rather than from the emitted beats - otherwise every victim of an invisible outcome logged as `WALKED-IN`, a lie in the one record 4.4a exists to make readable.
- `restore_pool` and `create_item` outcome resolvers - the two kinds that were declared, seeded against and had no implementation at all. A restore applies to the pool named by the new `pool` column, clamped to its maximum; an entity-targeted grant goes into a bag, a tile-targeted one is placed on the ground, matching the original.
- `stat_pool` (none/hp/mp/sp) and `spell_behaviour::direct` in the shared game headers, plus `apply_pool_delta` as the single entry point for MP and SP changes, signed so a future `drain_pool` reuses it.
- A weighted `roll_group` pick-one, resolved ONCE per cast before scheduling so the loser is never given a beat, with a boundary self-test - a 50/50 that is off by one still looks plausible over a handful of casts.
- A bag-room gate at spell release, refusing a caster-targeted item grant BEFORE the mana is spent.
- `client_session::step_from_x/y` and `npc::step_from_x/y` + `step_started_seconds` record the tile being vacated and when, because `entity::move_progress()` is render-only and unmaintained server-side.
- `worldserver --self-test` covers the beat occupancy rule with 11 checks, including origin + destination summing to 1 sampled at 101 points across a step.
- `src/shared/game/spell.h`: the eleven shared spell enums, mirroring migration 0055's assigned codes.
- Six wire messages at `0x00BA`-`0x00BF` plus nine `notice_code` values (10-18). The ids the plan originally froze (`0x00B6`-`0x00BB`) were already live shipping messages - `entity_status_changed`, `stance_change_request`, `facing_change_request`, `entity_facing_changed` - so the block moved to the first free contiguous run with every field layout unchanged.
- `spell_service`: loads the four tables with a boot validator that drops and logs an outcome whose kind lacks its required reference.
- The cast pipeline: nine gates in order, the cast-success roll (mastery defaults to 100 pending skills), a wind-up broadcasting `spell_cast_begin`, and resolution on the network poll.
- The `ice_linear` resolver: the 1999 Bresenham corridor with a per-step plus footprint, then the outcome's area, then the aim tile; damage routed through `apply_health_delta`; per-outcome `grants_experience`; the `max_hits_per_target_*` caps.
- The status system: `active_status` vectors on `client_session` and `npc` (never on the shared entity, which compiles into the client), one `tick_status_effects` sweep, apply/refresh/stack/expire per `reapply_policy`, exclusive groups, and all six gate columns enforced.
- Cache resources `spells = 5` and `loc_spell = 16`, carrying three tooltip numbers resolved server-side from the outcome set, so the client never sees an outcome row.
- The character's spell book delivered at world entry as a `spell_learned` burst - the frozen contract had no way to tell a client which spells it knows, and the book could not gate a row without it.
- `spell_cancel_request` (0x00C5, no payload - the session identifies the caster) and `spell_cast_cancelled` (0x00C6, `caster_id`), sent to the same audience as the matching `spell_cast_begin`.
- One DEBUG record per spell resolution: spell, caster, resolved aim, per-outcome kind/target/tile counts, total and off-map tiles, beats emitted against `max_spell_beats`, and a per-victim line naming either the damage applied or the single gate that dropped them. The tile sweep is summarised to counts, so a 60-tile corridor is a number rather than 60 lines.
- Every previously silent skip in the outcome loop states its reason - self-target, attack permission (with the permission value and `can_target_friendly`), the two hit caps, a status on a corpse, an outcome kind with no resolver - and damage records rolled magnitude, hp before and after, and the delta actually applied, so a clamp at zero is no longer indistinguishable from an overkill.
- Beat-list truncation by `max_spell_beats` is reported; it was previously undetectable. Every aim-gate refusal and the cast-success fizzle now log a reason, where before they answered the player with a notice and left the log with nothing but an unanswered arm.
- `world_runtime::self_test_regen_stat_weighting` (23 checks) pins the seeded shares, the level ramp's own endpoints, HP/SP equivalence to the pre-map formula, and clamping of mis-authored weight maps.
- Boot warning when a pool authors an `interval_cut_max` below what the build seeds - catching a config written before the weight maps, whose value now buys half what it used to - and when a weight map's shares do not sum to 1.0.
- `notice_code::safe_mode_forbids` (20): a cast refused because the player's safe attack mode is on.
- Self-test coverage for who a field tick may strike, for the outcome-kind safe-mode gate, and for the shape of a periodic status tick's damage readout.
- Five spell resolvers: Stamina Drain (`drain_pool`), Recall (`teleport`), Summon Creature (`summon`, capped and expiring, never persisted), Resurrection (`resurrect`, with a consent offer) and Scan (new `scan_vitals`).
- `resurrect_offer` / `resurrect_answer` / `spell_scan_result` packets, each sent to exactly one player and never broadcast.
- `notice_code::status_forbids` (21), covering the cast, attack and pickup gates, which had all been refusing silently.
- A `combat.spells` config block: the summon cap, the summon lifetime fallback, the revive fraction and the offer window all moved out of C++ constants.
- `outcome_kind::steal_ground_item` and `damage_durability`; `emits_beats` mode 3 `direct_only`, drawing an outcome's impact tiles and not the tiles splashed around them.
- Invisibility is enforced in the entity streamer - a concealed subject is never streamed to an enemy, so a modified client cannot render it.
- `cache_service::self_test_status_effect_projection`: ten assertions walking a synthetic record through projection, serialization and parse, pinning that a seeded column reaches the bytes a client reads.
- Summoned creatures are pets: owned by the summoner's CHARACTER id (durable across a relog), heeling in a new `ai_state::follow`, and inheriting their summoner's target off both `apply_health_delta` overloads - the funnel every one of the five ways to engage passes through, where a hook in the attack handler would have caught the swing and silently missed every spell.
- A summon YIELDS its tile when its summoner's step is blocked by it, rather than the one-body-per-tile invariant being bent - so a follower cannot trap its owner in a doorway.
- `combat.spells.summon_follow_distance_tiles` (2), `summon_leash_tiles` (12), `summon_retarget_delay_ms` (1500) and `summon_defends_summoner` (true), each range-checked and keeping its seed with a warning on bad data.

**Changed**
- A corridor outcome honours `radius` as a per-step splash, unioned with the 1999 plus rather than added to it, since a corridor's duplicate tiles are applied rather than de-duplicated.
- Status speed is a cumulative product of every live factor, floored at 0.25 so stacked slows cannot compound into a stop; immobility stays the exclusive job of `blocks_move`.
- A ground-aimed spell aimed at an entity resolves to that entity's own tile, and no longer refuses the whole cast on the caster's relationship with it.
- Ally protection moved from spell data to a persistent per-player safe attack mode, scoped to offensive spells so a self-ward still lands at the default setting.
- `emits_beats 2` is ignored on a multi-strike outcome - the strike beats are drawn instead, and the resolution record says so; `emits_beats 0` still draws nothing.
- The resolution record names a multi-strike outcome's strike count, its scatter and splash radii, the tiles the strikes landed on, and how many fell off the map, so "why did that hit three times" is answerable from one line.
- The exclusive-ward gate no longer judges a multi-strike outcome: `collect_outcome_tiles` knows nothing about strikes, so a multi-strike tile-aimed row would have handed the gate one tile and let it judge whoever stood on a point the volley scatters away from.
- `strike_count` is clamped at load to `[1, 256]` (256 being the wire's beat cap, one strike being one beat) with a warning naming the authored value; a scatter is floored at 0 and left unbounded above, since a wide scatter only loses strikes off-map.
- Multi-strike authored on a `line_caster_to_target` outcome is repaired to a single unscattered strike at load - a corridor has no anchor to scatter around, and the strikes would replace its footprint with a blob.
- Off-map strikes are DROPPED rather than clamped or re-rolled: clamping stacks a volley against the map edge and re-rolling biases it inward, and the per-cast record names the count that fell out.
- A pending beat schedule can no longer resolve through a stale caster: the schedule carries its own map name and snapshots of the caster's stats, identity and spell definition, the caster is re-fetched by id for every beat, and a disconnect abandons the remainder - letting beats land on a null session would have made pulling the plug mid-storm an unbranded player kill.
- `perform_warp` collapses `settled_at_seconds` onto `last_move_seconds`, so a warped player is no longer briefly un-strikeable by creatures.
- `creature_experience_award` returns 0 for a template authored `experience_max = 0` instead of paying the floor of 1: a floor is for a computed value that came out too small, not a licence to overrule an author who wrote zero on purpose (bug 0018).
- `active_status_entry::remaining_ms` widened from 16-bit to 64-bit on the wire (per-entry 5 -> 11 bytes), so a status over ~65 seconds no longer reports a saturated countdown - a bug that failed silently.
- `stream_to` queues an `entity_status_effects` after `entity_appeared` for players and creatures, so an observer entering range mid-buff sees the aura instead of waiting for it to expire. No wire change - it reuses the pattern `entity_status_changed` already established.
- `world_runtime::apply_health_delta` extracted as the single entry point for every HP change; `handle_attack` (both victim kinds), `creature_attack`, `creature_attack_creature` and `handle_debug_kill` now route through it, and item healing shares it as a positive delta.
- Clamping, stagger, creature retaliation, PvP aggression recording, the `attack_event` broadcast, the `entity_hp` push, kill credit and the death call now live in one place instead of four.
- `attack_event.damage` and `.killed` are stamped from the swing's own delta rather than being recomputed by the caller, so an announced number cannot disagree with the blow that produced it. Note the deliberate exception: a killing blow reports its damage IN FULL rather than trimmed to the health that remained - overkill is announced, not clipped (`world_runtime.cpp:3277`).
- Spell resolution is a per-beat schedule: each `(outcome, tile)` pair applies at its own `offset_ms` against whoever occupies that tile then, instead of the whole footprint resolving at t=0. A creature that walks into the corridor after the cast is now struck by the beat that reaches it; one that walks out is not.
- A moving entity occupies its origin and destination tiles in proportion to step progress, and a beat pays `magnitude x occupancy` - the two shares sum to exactly 1 at any instant, so straddling a tile boundary is neither an exploit nor a double punishment. Occupancy scales magnitudes only: durations, chance rolls and whether a status applies stay binary, because "30% frozen" is not a state.
- `retarget_each_tick = 0` locks the beats as well as the tick, scheduling every application at offset 0 and draining inside the resolve, so the column reproduces the previous single instant resolution exactly rather than needing a second code path.
- `max_hits_per_target_*` accounting moved onto the pending cast, so one tick's cap spans all its beats instead of silently becoming per beat or per tile.
- `server_release` 0.0.3-alpha -> 0.1.0-alpha (user-approved): the spell wire contract is a breaking change, and the Minor covers the whole of it rather than any single message.
- `handle_move` rejects under `blocks_move`; move and swing floors and NPC cadences scale by `speed_scale_pct`.
- A warp or a death breaks off a wind-up and clears the caster's statuses.
- What ends an armed cast is now exhaustive and carries no timer: it is cast, or the player cancels, moves, is hit, dies, or logs out. The three world-caused routes (hit, death, warp) answer `cast_interrupted`; the three player-initiated ones are silent.
- `spawn_ground_item` extracted from the item-drop path, so the drop handler and the new spell placement share one ground-item code path rather than growing a second.
- The boot validator drops and logs a `restore_pool` row with no pool or magnitude, a `create_item` row with no quantity, and warns on a `roll_group` whose members all carry weight 0.
- A restore or an item grant is not scaled by tile occupancy - it applies in full on the recipient's logical tile only. The graze exists so a damage corridor cannot be dodged by timing a step; nobody dodges a restore.
- `cancel_cast` is the single cancel helper for all routes and takes an optional notice: player-initiated cancels (move, cancel request, re-arm) send none, death and warp keep `cast_interrupted`, which now means strictly a world-caused break-off.
- Passive regen is driven by per-pool `{stat: share}` weight maps (`combat.regen.<pool>.amount` / `.interval`) instead of a hardcoded primary/secondary stat pair, in the same vocabulary the `max_mp` pool formula already used. Shares multiply each stat's 0..1 ramp and sum to 1.0, so each share is literally a percentage of that axis's cap.
- MP regen amount is MAG 0.65 / Spirit 0.25 / INT 0.06 / level 0.04, down from MAG alone taking the whole cap; MP regen FREQUENCY is that map with MAG and Spirit swapped, so Spirit leads the interval in exactly the proportion MAG leads the amount. A 200 MAG / 10 Spirit mage regenerates 30.9% less MP per minute; a 10 MAG / 200 Spirit one gains 80.2%.
- `interval_cut_max` is the TOTAL cut across a pool's stats rather than a per-stat one; the HP and MP seeds doubled to 0.40 so both pools behave exactly as before, and SP keeps 0.20 as a single-stat pool.
- `regen_pool` takes the whole `stat_block` rather than two hand-picked stats, since a pool may be driven by one stat or four.
- `outcome_kind::place_field` (12) and a persistent ground-field store: one field per placement, one cell per tile, outliving its caster.
- `tick_ground_fields`, a second 20 Hz sweep running immediately after `tick_status_effects` so expiry beats damage and the status sweep never walks a vector a field kill is about to clear.
- Per-cell placement gates - out of bounds, not walkable, no-damage zone, same-`field_group` replacement, and a 64-cell wire clamp. An all-refused placement logs and sends no notice, because the gates already passed and a late notice reads as a bug.
- `ground_field_appeared` (0x00C7) and `ground_field_vanished` (0x00C8), streamed per cell with `age_ms`/`remaining_ms` as u32 and a vanish reason of expired / removed / left-area.
- Boot validation for `place_field` rows, including a refusal of `create_item` and nested `place_field` payloads - a 5x5 Cloud Kill is 25 cells over 30 ticks, so a `create_item` payload would drop 750 items from one cast and a nested field would never terminate.
- A placed field damages everyone standing in it, its own caster included; safe attack no longer exempts the caster, and the rule lives on the FIELD TICK so every future field spell inherits it. Once placed, a field is not the caster's action any more - it is a thing on the map, and safe attack is a property of an attack you are making.
- A field recognises its caster by CHARACTER id rather than object id: object ids are minted per world enter, so keying on the object id meant relogging exempted you from your own wall.
- A spell that places a field is refused at release while safe attack is on, keyed on the `place_field` outcome kind rather than a spell list. The no-damage-zone half needed nothing: every field spell is offensive, and the existing zone gate already refuses it.

**Removed**
- `spell_arm_aim_window_ms` (2000 ms) and `cast_expire_seconds`: an armed cast lasts until it is cast or cancelled rather than decaying, with a comment at the constant's old site recording that a channeled spell would bound itself by its own channel duration and that nothing is channeled today.
- `npc::summoner_id`, the object-id copy of the ownership link, which no rule read and which went stale the moment its owner relogged.

**Fixed**
- `spell_outcomes.radius` was silently ignored on corridor outcomes - `collect_line_tiles` never received the outcome, so an authored splash was unreachable.
- A resolution-time retarget could drag a cast past `cast_range_tiles` with no bound at all; the moved tile is now range-checked against the caster.
- A named target's tile is resolved server-side for the caster's own id too, so the exclusive-ward gate judges the tile the ward will actually land on.
- Energy Bolt drew nine projectiles for its 3x3 splash; the aimed bolt draws and the splash now lands unseen.
- `spell_hit.amount` for a heal is the health ACTUALLY restored rather than the rolled magnitude, so a heal at full health announces 0 - and the client's existing "no number for 0" rule makes it silent with no client change. `restore_pool`'s hp branch already did this correctly; heal was the one restorative path still reporting its roll.
- `spell_outcomes.roll_group` / `roll_weight` were loaded and never read, so every member of a pick-one group applied - Create Food would have granted both its items every cast and looked correct.
- An item drop whose definition is missing is refused and logged instead of creating a ground item with no display id or name.
- A move request during an armed or winding cast cancels the cast and proceeds as a normal move, instead of being rejected with `move_reject` reason 5 and rooting the caster with no exit at all.
- Taking damage cancels an armed or winding cast: any negative HP delta reaching `apply_health_delta` ends it, which is the whole of the rule in one place rather than a hook at each damage site. The cancel runs before the health is written, so a lethal blow cancels once rather than twice through `kill_player`.
- A second `spell_arm_request` while a cast is armed replaces the arm instead of being dropped silently at gate 1, which left the player clicking a spell with no wind-up, no refusal and no reply.
- Every cancel route broadcasts `spell_cast_cancelled`, so an observer's rune circle is retracted rather than burning for the full `cast_ms`.
- Beat offsets ramp by distance from the caster instead of restarting per outcome, which had turned the 7x7 area into a 3.8-second raster scan.
- The status sweep no longer walks a vector that a lethal periodic tick clears underneath it - unreachable today, and it would have crashed the server the day poison shipped.
- The debug kill (`DEF_CLAUDE_TESTING`) now ends an open NPC conversation like every other death.
- The 3-hit-per-target cap counted status applications as hits, so Mass Ice Strike's Chill and Mass Fire Strike's Burn silently stopped firing once a target had taken three strikes. No authored column value could have fixed it; the cap is now gated on `outcome_kind::damage`.
- Spirit contributed nothing to any regen amount and shortened the interval by exactly as much as the primary stat did, making it strictly the weaker half of every regen pair.
- Field ticks use binary occupancy at full magnitude rather than the beat resolver's proportional graze; splash falloff and magic mitigation still apply.
- A field's damage, aggression mark and kill judgement all route through `apply_health_delta`, so criminal branding stays on the KILL with no field-specific code at all.
- Periodic status damage (poison, and any future periodic effect) now broadcasts `spell_hit`, so it draws a number instead of taking HP silently. Poison was the first periodic status ever shipped, so nothing had exposed this.
- Self-inflicted damage no longer enters the PvP aggression record and never reaches `judge_player_kill`. It had avoided branding only by accident - the self-mark made the retaliation check true - so with a zero mutual-combat window, dying in your own field would have branded you a murderer.
- Ground-field placement gates on `is_passable` rather than `is_walkable`, so a field can no longer be laid on water where nothing can stand.
- A standing resurrection offer survived the Revive button, so a player who died again inside the window could be raised off an offer cast on an earlier death - possibly on a different map. Its re-validation could not catch it, because every term it checks is true again by then.
- `spells.castable_in_no_damage_zone` was migrated in 0081 with eleven rows seeded and NEVER LOADED - the whole source tree held one mention of it, a comment. Cancellation had been refused in no-damage zones exactly as if the migration had never applied.
- The berserk self-test asserted a 1.5 factor after 0099 shipped 2.0 and could not fail, because it read no row; it now reads the shipped row.
- Safe attack mode's self-skip tested the spell's category rather than whether an outcome could HARM its subject, so every self-cast Cancellation was dropped silently for every player.
- A zero-durability item still contributed defence and weapon damage while sitting in an equipped slot; broken gear is now unequipped at world entry and contributes nothing anywhere.
- `cache_service::load_status_effects` never projected `disguises_factions` or `inverts_movement`, so both shipped as 0 and all four Illusion spells landed inert - the fourth instance of a migrated, seeded column that nothing read.
- Eleven comments and log messages named "world.db 0100" as the source of four columns that arrive in 0101.
- A resisted NON-DAMAGE outcome failed in complete silence across **twelve** call sites on the cast and field-tick paths - Scan, heal, apply/remove status, restore, drain, teleport, durability and create item, three of which did not even log. All now send `spell_hit` with `spell_hit_result::resisted`, which the client already renders.
- `remove_status` never read `spell_outcomes.chance_pct` on either path, so an authored 50% Cancellation would have dispelled every time. Inert on current data (all 16 rows carry 100) - the FIFTH instance of a seeded column that nothing read.
- A summon would have hunted its own summoner if that summoner was a criminal: `compute_relationship` reads a criminal player as an enemy to a same-faction creature, so matching factions never covered it.
- A summon caught in its owner's own splash would have turned the whole pack on them - the damage funnel reports a player standing in their own field as both source and victim.
- An indefinite status failed silently in THREE places: `apply_status` dropped it on `duration_ms <= 0`, the expiry sweep would have erased it within one 2 ms poll (0.0 is the sentinel), and the boot validator rejected the seed as "apply_status without a duration" - blaming the author for correct data. All three now agree 0 means indefinite and only a negative is an error.
- A timed reapply could put a clock back on an indefinite status: `0.0` sorts BELOW every real deadline while meaning later than all of them, so the comparison goes through `expiry_outlasts` rather than a bare `>`.
- Summons are placed on the nearest free tile around the summoner rather than the aim tile, tested with `is_passable` - a summon could previously be conjured standing on water, or on top of its own caster.

### Client

**Added**
- A status icon row above the action bar: one plate per active status, positives left and negatives right, each side half the bar, wrapping upward and scaling with the bar.
- A radial countdown pie over every status icon with a duration, its denominator taken at first sight of the instance and raised but never lowered.
- `fill_pie_sweep` in the UI kit, a clockwise radial sweep clipped to a rounded rect.
- `cast_volley_beat` takes the server's `block_width_tiles` / `block_height_tiles`, the same pair `cast_end_burst` already took; 0 keeps the authored shape, so a local dev-page cast is unchanged.
- Journal event `spell_shot` on `visual.effect` (per volley shot: `id`, `shot`, `dx_tiles`, `dy_tiles`), plus `area_w` / `area_h` on `spell_start` - the only way to measure a drawn footprint, since `spawn_point: target` art spawns about 220 px above its impact and a screenshot cannot catch it.
- The player spell book, paging by circle with a 0-9 text strip (normal / hover / pressed / current inks) that never wraps and a wheel that changes circle without wrapping.
- Spell rows drawing the name in `black_chancery`, its element beneath in the element's colour, and the mana cost in `avqest`.
- The element palette (earth / air / fire / water) in `ui_colors.h`, keyed on the shared `damage_element` and shared with the future damage-number tint.
- A spell tooltip on a 1 s row hover reusing the item tooltip's primitives through a new shared `tooltip_style.h`, with mana / element / required INT listed and effect values woven into the description with the numbers emphasised.
- `spell_text` for element names, lock reasons, tooltip stat lines and named-placeholder weaving that keeps a woven value's emphasis across a line break.
- `effect_player::spawn_once` returns a handle and `effect_player::stop(handle)` retires it; `sound_manager::play_at_rate` returns a voice handle (IS-0011).
- `dialog::page_wheel_first`, so a page whose wheel means something other than scrolling gets it before the scroll view.
- Hand-written spell-book fixture rows under `DEF_CLAUDE_TESTING` spanning circles, elements, the longest id and the disabled state - Blizzard alone cannot fill a page, and no database carries test rows.
- Agent-bridge widget discovery for the book, and `journal_drain` gained `types` / `exclude_types` (exact match, filtered inside the drain so `max` and the cursor still count what the caller receives).
- The client sends `spell_cast_request` on the release click; a cast reaches the server instead of only playing a local visual.
- `spell_cast_begin` drives the charge pose and rune circle on the NAMED caster, remote casters included, paced to the message's authoritative `cast_ms`.
- `spell_cast_resolved` renders the server's beat schedule through `spell_player::cast_beat`; a beat's `target_id` is an anchor only and never a hit list.
- `spell_hit` drives the target's flinch and a floating readout tinted by the payload's element; a resist or immunity reads as a word and does not stagger the target.
- `entity_status_effects` is held per entity, replaced whole on every message; deliberately not drawn - renderer gaps 2/3/4 stay shut.
- `spell_learned` accumulates the character's book, handled AHEAD of the world-entry phase gate so the entry burst cannot be discarded.
- The content cache fetches and parses `spells` + `loc_spell`; new `content_cache::spell_of`.
- `spell_cancel_request` (0x00C5) sender and a `spell_cast_cancelled` (0x00C6) handler clearing arm state, released flag, charge pose, rune circle, cast voice, overhead name and the book row highlight; `say_bubbles::clear_cast` retracts an announcement with the wind-up that raised it.
- Settings > Graphics > Quality gained an "Ornate damage numbers" toggle bound to the existing `damage_numbers_decorative` graphics setting, applying and persisting on click, on both the front-end and in-game settings surfaces.
- Status auras no longer float above their owner: each sheet's ink extent is measured once and floored so its lowest pixel reaches the near edge of the tile the entity stands on. A FLOOR rather than an alignment - a sheet already reaching the ground keeps its authored height, and only one hovering entirely above it moves. Validated against the three offsets the original hand-authored for these very sheets: derived +103/+137/+34 against 1999's +107/+135/+35, so a derived rule reproduces the authored numbers and also handles the next sheet anyone adds.
- A heal no longer plays the target's flinch: only a payload that dealt damage staggers. Deliberately `> 0` rather than `>= 0`, so a landed payload of zero - which is what a protection cast on an ally is - does not stagger the person you just shielded.
- A spell heal's readout read `-17pts`, the damage wording, over the head of the player it had just healed: `spawn_spell_number` never set the heal flag, so only the melee-shaped path ever reached the heal wording.
- `fire_ring` (17 frames) and `spin_slash` (15) carry their 1999 pak pivots verbatim in place of all-zero tables; all 32 baked rects were verified against the pak before anything was transferred.
- `magic_protect`'s baked pivots corrected to its 1999 source (`Effect7.pak` sprite 8) on 7 of 14 frames, whose pivotX had been re-derived as `-(w/2)` rather than copied - so Magic Protection's cast impact and its status aura no longer wobble a pixel sideways across frames 1-3, 6-8 and 12. Zero pixels touched; the archive did not change length, which is why a size comparison reports these files identical and only a hash tells the truth.
- `fire_ring_blue`, a tinted alias of `fire_ring` (sprite tint 60/120/255) for the lesser Defense Shield, so the two shields share one sheet distinguished only by colour - the original's own economy, since 1999 held both on the same status bit. A tinted alias needs no schema, wire or server change; `poison` is already an alias of `confusion_stars` in the same file. Measured cost: the alias loads the sheet a second time, moving the client's lightmap bake from 118 to 119.
- `effect_player::frame_extent_y`, reporting an effect's union ink extent in anchor space across its own frame window.
- `summon_swirl` had all-zero pivots across its 30 frames and would have drawn top-left-on-anchor - down and right of the character, jittering as the frames widened. Its pivot track is authored from its 1999 source (`effect9.pak` sprite 6, all 30 rects verified matching 1:1), so Arrow Protection - whose aura IS the whole spell, since archery does not exist - has one that sits on the entity. 30 frames touched, pivots only; the archive did not grow a byte.
- The `status_effects` and `loc_status` cache resources are consumed at world entry, with `content_cache::status_effect_of()` resolving the bare id `entity_status_effects` carries into a name, an aura art key and its display numbers - the client has never been able to do that.
- A per-entity status AURA, drawn as a stateless tie-0 renderable read off the entity's held status set each frame at its live interpolated position, paced by one global clock so co-located auras pulse in unison. Deliberately NOT an `effect_player` instance: there is nothing registered, nothing with a lifetime, and warp, death and vanish are handled by construction rather than by cleanup.
- A `spell_target::self` cast releases automatically on `spell_cast_begin`, so a self-cast spell no longer demands a meaningless world click. It hangs off the server's confirmation rather than the arm, so a refused arm never puts a release on the wire.
- A heal on the local player drew TWO identical readouts - the spell path and the `entity_hp` pool push both firing. The spell path now stands down for the local player, and a heal on anyone else anchors at the entity's render centre (the pool position) rather than above the head, which is the damage position. The pool push is never sent for creatures, so suppressing the spell path outright would have blanked every ally and creature heal.
- A ward refused for an existing protection printed nothing at all and left the client stuck mid-cast: `already_protected` now shows a reason and is treated as an aim refusal, so the arm returns and the player can re-aim without paying a second wind-up.
- A server beat's `offset_ms` is honoured as the ARRIVAL: a travelling projectile launches immediately and its flight fills the offset, instead of waiting the offset out and then flying on top of it. Distance was being billed twice, and the impact landed a full flight AFTER the damage the server applied at the same moment.
- `beat_delays` no longer rescales or dithers the server's schedule for spells whose shots travel from the caster, so those beats land exactly when the server said - `mass_magic_volley` was up to 700 ms late, `mass_lightning_arrow` 130 ms, `energy_strike` 80 ms.
- `spell_player::travels_from_caster` distinguishes a shot that crosses the ground from one that appears over its own tile, which is what keeps Blizzard's falling ice spawning at its offset rather than being back-dated.
- Say bubbles draw on a real bubble: the shared tooltip's dark plate and warm border, sized from the measured wrapped text, with a triangular tail that tracks the SPEAKER rather than the plate's centre.
- `stroke_rounded_rect_open_bottom` in the UI kit - a rounded outline with a gap in its bottom edge, so a callout's border runs AROUND its tail instead of across it. `stroke_rounded_rect` forwards to it and every existing caller is byte-identical.
- `dialog_manager::set_drag_floor` lifts any settled window whose drawn title band crosses the action bar, so a window can never be parked with its only grip unreachable; windows that draw their own art are exempt.
- `hb_probe` reports `on_self_sprite` and `self_hides_pick` beside `attackable`, so "attackable, twenty clicks, zero swings" is readable from one probe.
- `say_bubble_cast_foot_offset` - the cast announcement's own lift, 30 world px above the say bubble's, so the spell name clears the caster's head and the rune circle instead of sitting on them. The chat bubble's own offset is untouched.
- `world_text_scale(camera_zoom)` and `min_world_text_scale` in `graphics_settings.h` - one statement of the world-text rule, next to the zoom it derives from.
- `font::draw_text_scaled_shadowed`, `draw_icon_scaled`, `draw_emoji_scaled` and `emoji_text::draw_shadowed_scaled` - the three-offset shadow and colour-emoji glyphs at an arbitrary text scale and float position.
- Localized `notice_code::safe_mode_forbids`, telling the player safe attack mode refused the cast and that Ctrl+A clears it.
- Five status body draw models (`alpha`, `additive`, `replace`, `composite`, `translucent`), three of them reproducing 1999's own mechanisms, authored per record.
- `composite`: the entity's own art re-drawn additively over itself per layer - body, hair and every worn piece - which is what produces the sheen a flat colour cannot.
- `translucent` plus a `casts_shadow` flag, so an invisible body casts no shadow as in the original.
- `renderer::draw_tinted_subtractive`, a run-time-composed SDL blend that warns once and draws nothing if a backend refuses it.
- Illusion and Mass Illusion: while the local player carries the status, every entity's nameplate reads as their own faction - colour, faction line and criminal name line from one identity rather than three independent reads.
- Illusion Movement and Mass Illusion Movement: the walk goal is reflected through the player, applied at the two player-intent sites only, so a re-path after a server correction is never inverted.
- `spell_player`'s four cast entry points log a one-shot warning per unknown display id instead of returning silently.
- `cast_beat` journal events carry `instances`, the sprites a beat actually laid. That number is what hid the multiplication: the server log said ten beats, the screen showed two hundred sprites, and no row on either side reported the two hundred.
- `audit_status_key_bindings()` warns by name on any authored body treatment or icon binding matching no cached status, once per content-cache rebuild. Proven non-vacuous by pushing a bogus key, capturing the warning, and restoring the archive byte-for-byte.
- A shimmer on Invisibility: an alpha modulation on the translucent model, two waves at 1500 ms and a 1.37 beat, **centred** on `body_alpha` so the mean visibility is exactly the value that survived tuning - a ceiling-clamped shimmer would only ever dim below a number that was already the floor.

**Fixed**
- Spell aim now runs the entity pick for every spell, not just entity-targeted ones, and sends that entity's own tile: the cursor's tile sat 1-2 tiles north of a humanoid's silhouette on 63% of its pickable rows, which made a radius-0 ward a total miss.
- Status countdowns and the status tint fade aged by subtracting the frame delta, which the capped fixed-step loop discards on a stall; both now run off an absolute deadline, so a five-second hang costs nothing.
- A spell with no projectile group billed its impact the cast distance, holding its burst back by ~117 ms at seven tiles after the damage had already landed.
- Poisoned entities show the green body tint, and the poison cloud hangs over the head instead of at the feet - its 21 pivots were recovered verbatim from the 1999 pak.
- A one-beat resolve's authored volley is now scattered across the server's damage footprint instead of its authored spread, so the drawn burst covers the tiles the cast harms - `ice_strike` drew 21 shards over 3.5 x 1.75 tiles inside a 5x5 it damaged, and `mass_magic_volley` 5.0 x 2.5 inside a 7x7.
- The volley and the end burst now derive their footprint through one shared substitution (`spell_player::with_stated_footprint`), so the two cannot drift on what a stated size means.
- A cancelled spell wind-up stops its rune effect and its cast voice instead of playing both out over an abandoned cast (IS-0011).
- A right-click that abandoned an armed cast tore down only locally; it now sends `spell_cancel_request`, so the server stops holding a caster the player has already let go of.
- An armed cast whose aim was sent but never resolved wedged the client, swallowing every later click as `cast_click_ignored {reason: aim_sent}` until Escape - it stranded the character until logout once the server learned to cancel on damage.
- A cast cancelled by the server (damage, death, warp, a move) left the rune circle, charge pose, cast voice and overhead spell name burning on the caster forever; `spell_cast_cancelled` is now handled for the local player and for remote casters alike.
- Selecting a second spell while one was armed was refused client-side, so the book's highlight and the server's armed cast disagreed.
- `hb_probe` reported the raw Ctrl+A toggle as `force_attack` while the attack gate reads `force_attack_armed()`, so a held-Ctrl latch showed `false` and contradicted `attackable` in the same reply.
- `hb_probe` reported a player's id under `creature_id`; `creature_id` is now emitted only for creatures, `entity_id` always.
- `hb_wheel` injected a wheel event with no preceding motion, so it reached whichever window the cursor was last over rather than the one it named.
- A footer-band mouse release was swallowed before reaching the band's own controls.
- The character sheet folds active-status `defense_bonus` into Defense BEFORE the mitigation curve, so Damage Reduction no longer under-reports for a buff's whole duration; the buffed term shows beside the total as `65 (+15)`, signed so an affliction reads `(-5)` rather than the display assuming a status is a boon.
- `content_cache`'s resource label table was missing `spells` and `loc_spell`, so every log line naming either printed `unknown` - since the day the spell cache shipped.
- Click targeting runs the pixel-perfect entity pick BEFORE the self-pickup test, so an attackable entity whose art overlaps the player's generous self box is struck instead of starting a pickup; the self-pickup wins only where the player's own silhouette is the topmost thing at that pixel. Applied to the left click, the right-click stationary attack and the held-action resolve, each of which carried its own copy of the early return.
- The attack cursor and the click read one cached verdict, so a sword cursor can no longer appear over an entity a click will not strike.
- The bottom action bar is offered a mouse press before the dialog stack, matching its draw order, so a window dragged under the bar no longer swallows clicks on the bar's buttons; modals, capturing windows and live item drags still take precedence, and only the press is pre-empted.
- Damage numbers landing on one target in the same instant spill upward as a column instead of overlapping, spaced at spawn by each readout's measured height plus a named gap, capped at four rows.
- Damage numbers no longer march up the screen under sustained attack: a new readout takes the lowest row not occupied ON SCREEN rather than clearing every number still alive, so a risen readout frees its row and consecutive blows keep landing at the head.
- The rise curve is one shared function read by both the draw pass and the column's slot search, so the two cannot disagree about where a readout actually is.
- A spell hit is placed onto the beat that anchored its target even though the server sends `spell_hit` BEFORE `spell_cast_resolved`; the number moved from +18 ms after the hit to +563 ms, landing with the ice instead of ahead of it.
- The agent journal names an unrecognised packet by its hex id rather than a constant "unknown"; the six spell ids are named outright.
- Spell book row order is stable across sessions (sorted by circle then id, rather than hash-set iteration order).
- Berserk's added light was near-white rather than orange: 1999's literal ratios could never work here, because the original tinted a body of SKIN (red-dominant, so red clips first and it goes amber) where ours is plate armour (blue-dominant, so blue clips first and it goes cool white).
- `SDL_BLENDOPERATION_SUBTRACT` is `src - dst`, not `dst - src`; the wrong one inverted every body and blackened the blit quad, since a transparent source pixel gives `0 - dst`.
- The composite pass no longer ghosts a behind-the-body weapon or cape through the body, or pants through armour.
- A server-resolved cast no longer replays each impact layer's TILE-SPACE emitter pattern per beat. `cast_beat` already suppressed the spell-level footprint; the per-layer emitter went straight through, so `along_path` (which runs caster -> this beat's tile) repainted the whole corridor once per beat. Earth Shock Wave drew **200 sprites for a 10-beat schedule** and read as a solid smear; it now draws 2 per beat.
- Mass Fire Strike painted its authored five-tile plus pattern at every strike - the same bug, never reported. Each strike now draws one impact.
- `design/effects/schema.md` stated that every per-layer emitter key transfers to the wire path, which was the opposite of what it should say, and its `cast` / `cast_beat` line citations were stale.
- Invisibility applied no transparency at all: the body record was keyed `invisibility` while the status is named `invisible`, so the `translucent` model was correct and nothing ever looked it up.
- Two dead `freeze` keys removed from the body-treatment table and the icon bindings - a pre-0077 alias for `chilled`, each carrying its own written removal condition, both binding a status that no longer exists.

**Changed**
- A stated footprint REPLACES the authored shape with a world-axis rectangle rather than scaling it: the disk case is elliptical (y squashed 2:1), and no such ellipse covers a square box without spilling about twice outside it - containing a 5x5 would need radius 5.59 and draw 11 tiles wide.
- Only a spell that already authors a spread is sized by the footprint - `meteor_strike`, `chill_wind` and `mass_chill_wind` depict one event at the aim and keep it, which is what `single_at_aim` exists for.
- World-anchored text is a world object: overhead names, say bubbles, cast announcements, floating damage/heal numbers and Alt ground-item labels take `world_text_scale()` (`1 / camera_zoom`) for size and for every gap, row pitch and rise, so they shrink and slide with the sprite they belong to instead of holding a constant on-screen size.
- World text resolves its glyph atlas at the density the world scale lands on rather than minifying a screen-density atlas, so world behaviour costs no sharpness; a damage number resolves at its resting density, never its live popping one.
- A say bubble's wrap column is a world measurement - rows are measured once at the authored size and the whole block scales, so a zoom change shrinks a live bubble instead of re-flowing it.
- `font::draw_text_shadowed`, `draw_icon` and `draw_emoji` are scale-1.0 wrappers over one scaled implementation each, so the chat path and the world path share one glyph walk.
- A local cast abandon tears the client state down BEFORE it tells the server, so a dropped or unanswered packet can never leave a player unable to move, attack or re-arm; the server's reply is confirmation, never permission.
- A move intent cancels an armed cast instead of being refused while the caster is rooted.
- `client_release` 0.1.1-alpha -> 0.1.2-alpha (user-approved).
- The old two-tab dev spell book is `DEF_CLAUDE_TESTING`-only, behind the player book; the raw effect browser no longer ships.
- A cast announcement draws at the say bubble's own lift rather than carrying a separate constant, and the two now CO-EXIST over one head: a bubble rises above the spell name by the two blocks' measured depths plus a named gap. `announce_cast` used to clear the speaker's say queue - a port of the 1999 behaviour - so speech and a spell name could never be on screen together and the layering rule was literally unexpressible.
- Cast text draws at three-quarter size, rasterised natively at that density rather than minified.
- A resolve carrying exactly ONE beat draws the spell's authored volley rather than a single shot, so a wire cast reproduces what the dev Magic tab plays; multi-beat resolves are unchanged. `cast` and the new `cast_volley_beat` share one implementation, so a wire volley cannot drift from the local oracle.
- Say bubble text draws 25% larger, carrying its row pitch, row widths, plate padding, radius and tail with it; the wrap column is applied at MEASURE time, so a message gains width rather than rows and never grows down toward the speaker's head.
- Say bubbles sit 25% higher above the speaker (65 -> 81 world px). The cast announcement's lift is measured off its own base constant, so it stays where it was and takes neither the larger text nor the chrome.
- Low (sub-threshold) damage numbers are 25% larger (`damage_number_low_scale` 0.7 -> 0.875).
- `agent_widgets` reports HUD controls before window controls, matching the new hit-test order (windows first only while a modal is up).
- Spell names resolve through the content cache (`spell.<id>.name`, raw-id fallback) instead of `spells.json`.
- Spell book rows are built from the spells cache filtered to what is learned, showing the server's mana, INT and tooltip figures; the debug fixtures remain only as a fallback for an empty book.
- `spell_charge_seconds` is no longer the source of truth for a wind-up - the cache's `cast_ms` seeds the prediction and the wire's `cast_ms` is authoritative.
- `spell_player::cast` and `cast_beat` share one `spawn_shot`, so a wire-driven cast cannot drift from a locally composed one on timing or layering.
- `layer_total_seconds` and `layer_frame_at` take an explicit hold override with NO default value, so all four playback consumers must substitute a wire-supplied hold identically; one silently taking the authored duration while its neighbours took the wire's is the retire-mid-draw failure that trio exists to prevent.
- Ground-field messages join `is_streamed_aoi`, so cells for a warp destination are buffered past the midpoint `spell_player::clear()` instead of being wiped by it.
- `spike_field` and `cloud_kill` authored footprints widened from 3x3 to 5x5 to match their real half-extent, ordered centre-first then outward by ring. No re-bake was needed: the footprint is a `position.tiles` list, which is authoring data rather than art geometry.
- The spell book page shows 8 rows instead of 7 (+38 px of panel). Eight is the deepest any circle reaches across the full 64-spell catalogue, so in practice no circle scrolls. Nothing was condensed because nothing was recoverable: the two text lines already sit flush and a row's only slack is 8 px of padding.
- The spell book wheel is region-aware - over an overflowing list it scrolls that list, over the circle strip or a list that fits it changes circle, neither wrapping.
- `apply_cast_notice` treats `safe_mode_forbids` as an aim refusal, holding the spell armed so recovery costs a toggle and a click rather than a second wind-up.
- Berserk's composite multiplier is sampled from `circle_berserk`, the spell's own cast art, putting the added light's hue at 29.4 deg against the art's 29.3 - matched by construction rather than by judgement.
- Earthworm Strike holds its closed-mouth final frame for an authored 400 ms; Inhibition Casting's two sheets pivot down 15px (a deliberate change - the pivots matched 1999 exactly beforehand).
- Escape no longer teleports; Recall is the spell that does.

**Removed**
- `"name"` from all 66 `data/spells.json` entries and from `spell_player::spell_entry` / `spell_def`.
- The spell book's Clear button; a right-click in the world clears the arm.
- `release_self_cast` and its call site: no spell carries `target_kind 0` since the protections became tile-aimed, so every spell's aim now comes from the player's click and the branch was unreachable.
- `cast_click_ignored` reason `cancel_too_early` (a right click is never too early now), the one-arm-at-a-time early return in `arm_spell`, and `issue_move_to`'s movement block while charging.
- The undocumented `u` hotkey that flipped and persisted the damage-number face with no on-screen feedback - the hidden key that had silently switched the decorative face off in the user's own config.
- `dialog::page_wheel_first` and the spell book's override of it: the base scroll view's own viewport-and-overflow test already gives the wheel its region routing, so the fix was deleting code.

### Project

**Added**
- `src/tools/scripts/mailbox.py`: a pull-based agent mailbox, with every agent definition telling its agent to poll its own inbox between tool calls. `SendMessage` is blocked in the desktop app by both a spawn flag and a `PreToolUse` hook, so a running agent was previously unreachable. It caught three things in one session, including a frozen contract whose message ids collided with live shipping messages.
- **One agent per role, enforced rather than documented.** An agent's first tool call is `mailbox.py claim --as <role>`, which mints a guid naming it and refuses (exit 3) if the role is already held; `release` gives it back and `claims` shows who holds what. A role is an ownership boundary, so two agents of one role are two authors of the same files - which cost real work the day it was built: two client agents were mid-edit on `in_game_screen.cpp` at once and one built the other's half-finished header change as a compile error.
- Mailbox messages are addressed to that guid (`send --to client --for <guid>`, matched on any unambiguous prefix), so a role's inbox can no longer be eaten by the wrong agent - which had already happened, sending the server's cancel-contract message to the world-text agent. Untagged stays a role broadcast, `check` lists another agent's mail as `~` without blocking on it, `read` will not take it, and a tagged send that names nobody warns instead of rotting silently. Polling doubles as the claim's heartbeat.
- `src/tools/scripts/dev_grant_spell.ps1`: grants a spell to a dev character and raises the INT and mana needed to actually cast it, because castability is derived and a grant alone is not enough.
- `design/plans/spells.md` sect. 4.12-4.32: twenty further decisions and the frozen wire contract, making that file canonical for the effort.
- `spell_player` gained persistent field cells: a keyed live-instance registry, entry into a repeating stage at a wire-supplied offset, and retirement of one instance with or without its closing stage.
- `age_ms` selects the stage - 0 plays the opening, non-zero joins the repeating stage mid-cycle - so streaming into view of a burning field does not replay its ignition.

**Changed**
- Hard rule 9 added to the decisions ledger: invalid authored data is logged by name and disabled, never silently accepted - written after a seeded enum value silently disabled a ward.
- Documentation standards gain a citation rule: cite the function, never the line, because a line number rots silently while a renamed function fails loudly on a grep.
- The changelogs are cleared **when a new branch is cut, never at a commit**, so the living entry accumulates the whole branch; the fresh-vs-merge test is the file's own emptiness rather than the working tree's state.
- `design/effects/schema.md` documents `end_burst` and records that `count` and the `spread` footprint are LOCAL-ONLY: `cast_beat` lays one shot per server beat and ignores them, so a corridor width tuned by editing `path_width` looks right on a dev-page cast and changes nothing in the game.
- The agent-bridge playbook's cast section and `spells.md` sect. 6 rewritten for the two-step cast - both still said to arm, wait out the wind-up, and only then click, which is now backwards.
- `design/plans/` vocabulary corrected across all four spell documents: `conditions` -> `status_effects`, `outcome_sets`/`outcomes` -> `spell_outcome_sets`/`spell_outcomes`, `apply_condition` -> `apply_status`.
- Superseded-in-place banners on the three spell evidence documents, each naming what in it was overturned.

**Fixed**
- `spell_effects.md` sect. 8 recommended putting the no-damage-zone rule inside `apply_health_delta`; that function sees damage ARRIVING and cannot tell whose action caused it, so it would have stopped keepers fighting hostile creatures in town. The rule gates a player's action and stays at the action gate.
- Stale line citations across `spells.md` and `spell_effects.md` (six in one table), and a `spells.md` 4.16 contradiction that folded the magnitude bonus into the range while also holding it separate.
- Playbook corrections: the drain's two filter axes, the shop window being enumerable, `hb_probe`'s reported fields, the HUD hit region reaching far outside the visible panel, and the practice dummy being a ranged spawn rather than a fixed tile.

Summary: the spell system's first vertical slice - schema, wire, server resolution, status effects and a rebuilt player spell book - built around Blizzard as the only seeded spell, on top of a single extracted `apply_health_delta` verified in live combat; plus an agent mailbox that replaces the unavailable `SendMessage`, and a changelog lifecycle that now follows the branch. (2026-09-06)
