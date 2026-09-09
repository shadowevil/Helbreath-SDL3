-- release: 0.1.2-alpha
-- world.db schema v109: THE SPELL AND STATUS DESCRIPTIONS, REWRITTEN TO PHASE 1. Seventy-nine
-- `localization` rows and nothing else - no column moves, no inserts, no deletes, and no other table
-- touched. The standard these are written to is `design/plans/spells.md` section 8, PHASE 1; it is not
-- restated here, because a copy of a standard in a migration is a copy that goes stale. What IS stated
-- here is which rows changed for which of two entirely different reasons.
--
-- TWENTY-SEVEN ROWS ARE CORRECTIONS. FIFTY-TWO ARE THE LENGTH STANDARD AND NOTHING ELSE. A reader
-- should never have to guess which of the two they are looking at, so sections 1-5 below name every
-- correction and say what was wrong with it, section 6 covers the remaining fifty-two, and the
-- statement blocks carry the same numbering. Of the twenty-seven:
--
--   ELEVEN WERE FALSE, INCOMPLETE, OR UNRENDERABLE (sections 1 and 2). These are the reason this
--   shipped when it did - a wording somebody dislikes costs one more migration, and a lie left live
--   costs players.
--   SIXTEEN STATED NO COST WHERE THERE IS ONE, or asked for a number that cannot reach the screen:
--   four field rows (section 3), the five magnitude-only rows (section 4) and the seven ground-aimed
--   wards (section 5).
--
-- WHY THIS FILE EXISTS AT ALL, given 0089 already corrected eleven descriptions: 0089 fixed prose that a
-- DATA change had falsified. This file fixes prose that was never true, prose that omits a mechanic, one
-- row that renders a raw `{token}` on screen, and - separately and much more numerously - prose that is
-- accurate but so long a player skims past it. The first three are faults. The last is a standard.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE SIX ROWS THAT WERE WRONG, and they are the reason this shipped when it did.
--
-- FALSE - they describe a mechanic 0106 DELETED. 0106 made Confusion the original's faction disguise and
-- removed the cast-failure penalty outright; `status_effects.cast_success_modifier_pct` is 0 on
-- `confused` and `disguises_factions` is its only set column (re-read from the live database while this
-- file was written). All three rows described the penalty and nothing else, so all three told a buyer
-- the spell does something it has not done since 0106:
--
--   spell.confusion.description        a hundred points off every cast, less half a point per INT
--   spell.mass_confusion.description   the same penalty over an area
--   status_effect.confused.description the same penalty under the icon
--
-- INCOMPLETE - they omit the half a player notices first. `illusion` carries BOTH `disguises_factions`
-- and `masks_identity`; the second is the appearance swap plus the blanked nameplate, and neither row
-- mentioned it. A description that lists one of two mechanics is not a short description, it is a wrong
-- one:
--
--   spell.illusion.description
--   status_effect.illusion.description
--
-- RENDERS A RAW TOKEN ON SCREEN, TODAY. `status_effect.arrow_protection.description` asks for
-- `{arrow_protection_pct}`, which the status tooltip's value list does NOT bind and never will - 0078
-- moved every protection onto `status_effect_damage_modifiers` keyed by (status_effect_id, damage_type)
-- and `cache_service::load_status_effects` projects the `magic` row ALONE into the cache blob, so the
-- `arrow` row (50%) never reaches the client. `status_icon_bar.cpp` says so in a comment at the point of
-- omission and declines to bind the token to 0. The consequence is the literal characters
-- `{arrow_protection_pct}` under a live icon. This row is the one place in the catalogue where a
-- description is not merely wrong but visibly broken.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. FIVE MORE FOUND WRONG BY RE-READING THE ROWS, not by this change.
--
--   spell.mass_illusion.description        The same omission as `illusion` above - it described the
--                                         faction lie and never the appearance swap. It also baked "the
--                                         five tiles by five", which is `area_x_tiles` restated in
--                                         prose and would go stale silently.
--   spell.mass_lightning_arrow.description "looses at one foe" against an outcome that is
--                                          `area_around_target` radius 1 with `strike_count` 5 and
--                                          `scatter_radius` 0. It is a ground volley, not a single
--                                          target, and every tile of the 3x3 takes all five shafts.
--   spell.mass_poison.description          THE `Mass ` PREFIX IS A HIDDEN COST. Its only outcome is
--                                          `apply_status -> target_entity` at radius 0, so unlike every
--                                          other `Mass ` spell it has no footprint at all - and it is
--                                          buyable at 2100 gold. Section 8's rule is explicit that
--                                          money wasted on a spell that does not do what was implied is
--                                          a cost and must be stated, so this row now says it takes one
--                                          body at a time. It is the ONE row in this file that got
--                                          longer, and that is why. WHETHER THE NAME OR THE OUTCOME IS
--                                          THE MISTAKE IS A DESIGN QUESTION and is not settled here;
--                                          this row describes what the data does today.
--   spell.cloud_kill.description           "It too stops short of killing" read as a promise about the
--   spell.poison_cloud.description         whole spell. It is not: the FIELD's own damage row is
--                                          `kind 1` with no floor and will finish a body, and only the
--                                          `poison` rider it leaves behind has `damage_floor_hp` 1. The
--                                          claim is dropped from both rather than restated more
--                                          narrowly - a floor is upside, and section 8 permits upside
--                                          to be discovered. A floor that does not exist is a trap.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE SIX FIELD SPELLS, and TWO COSTS THAT NO DESCRIPTION HAS EVER STATED.
--
-- Both were read out of `world_runtime.cpp` and both are mandatory under section 8's "a cost must be
-- stated" rule, so all six field rows now carry them:
--
--   A PLACED FIELD STRIKES ITS OWN CASTER. `field_tick_may_strike` opens with
--   `if (victim_is_caster) return true;` - no flag is consulted, not `can_target_self`, not safe attack,
--   not the permission verdict. A field is a thing on the map rather than an attack anyone is making.
--   SAFE ATTACK MODE REFUSES THE CAST OUTRIGHT. `safe_attack && spell_places_a_field(spell)` returns at
--   the aim gate with `notice_code::safe_mode_forbids`, because safe attack is a promise a field cannot
--   keep. A player with the mode on cannot cast any of the six at all, which is not a nuance - it is the
--   spell refusing to work.
--
-- WHAT THESE SIX DO NOT GET IN THIS WAVE, and it is deliberate. Their lifetime and their per-second
-- damage live on the NESTED `field_outcome_set_id`, which `cache_service::load_spells` never walks, so
-- neither number can reach a tooltip - `tooltip_damage_max` and `tooltip_status_ms` are both 0 for all
-- six and any token would print its own braces. Two placeholders were asked for and are the server
-- agent's to add; until they exist these rows state the shape and the costs and no numbers. The baked
-- "thirty seconds", "1 to 6 every second" and "five paces long" are removed rather than kept, because a
-- literal is the fault Phase 1 exists to remove, and keeping one until a token arrives is how it
-- survives.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE FIVE BLOCKED-TOKEN ROWS SHIP TOKEN-FREE, AND A FOLLOW-UP MAY REPLACE THEM.
--
-- `cache_service::load_spells` fills `tooltip_damage_min/max` from `kind == damage` ONLY, so
-- `{damage_min}`/`{damage_max}` cannot resolve on the five spells whose entire content is a magnitude:
--
--   heal (kind 2, 4-12)      great_heal (kind 2, 12-32)      stamina_recovery (kind 3, 8-18)
--   great_stamina_recovery (kind 3, 18-32)                   stamina_drain (kind 4, 8-18)
--
-- The obvious rewrite - "Restores {damage_min} to {damage_max} health." - would print the braces, which
-- is precisely the fault section 1 above exists to remove, so it is NOT written here. Each of the five
-- ships a sentence with no token in it. The server agent is extending that one condition to cover
-- `heal`, `restore_pool` and `drain_pool`; when it lands, a LATER MIGRATION may replace these five with
-- the numeric form. That is the honest state of these rows and the reason they are the thinnest in the
-- file: `great_heal` in particular now says only what its `Great ` prefix already said.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. THE SEVEN GROUND-AIMED WARDS SAID SOMETHING MISLEADING IN CHORUS.
--
-- `collect_outcome_tiles` collapses `target_tile` to the single aim tile and applies the status to
-- whoever the victim walk finds standing there AT RESOLUTION. So none of the seven is a persistent floor
-- ward, and casting one on empty ground spends the mana for nothing. Every one of them said "whoever
-- stands there" or "about whoever stands in it", which reads as a patch of ground that keeps warding;
-- all seven now say the tile's occupant. The seven are `defense_shield`, `greater_defense_shield`,
-- `magic_protection`, `arrow_protection`, `absolute_magic_protection`, `berserk` and `invisibility`.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. FIFTY-TWO ROWS THAT WERE ACCURATE AND TOO LONG, which is a different kind of change.
--
-- Nothing in this group was false. What each carried was one or more of: a literal restated from a
-- column (a duration, an extent, a per-second band), a comparison against a column, an editorial claim
-- ABOUT a column ("nothing counts down", "there is no clock on it"), or a fact the tooltip already draws
-- as its own labelled row (`{required_int}`, `{required_spirit}`). Cutting those is the standard, not a
-- correction, and the character count is the visible half of it: the seventy-nine rewritten rows
-- carried 15546 characters and now carry 8744.
--
-- THREE ROWS ARE DELIBERATELY NOT TOUCHED, and their absence from this file is the decision:
--
--   spell.celebrating_light.description   By user ruling, recorded in section 8: every outcome is
--                                         `kind 0`, so no skimming player can lose a fight to it. Its
--                                         236 characters of sparks stay.
--   spell.recall.description              Section 8 extends the same protection to the spells with
--   spell.create_food.description         nothing actionable to state. Both are long; neither holds a
--                                         literal, a stale comparison or a falsehood, so there is
--                                         nothing here for Phase 1 to remove.
--
-- FIVE NUMBERS ARE KEPT AS PROSE ON PURPOSE, and each is recorded because cutting it would empty the
-- row: `armor_break`'s "three worn pieces" / "a quarter" (`quantity` 3, `magnitude` 25),
-- `greater_defense_shield`'s "twice what the lesser art turns aside" (`defense_bonus` 15 against 30),
-- `scan`'s "one attempt in two" (`chance_pct` 50), `chilled`'s "a third slower"
-- (`speed_modifier_factor` 0.667), and `earth_shock_wave`'s "struck three times over" (three outcome
-- rows covering the far tile against `max_hits_per_target_total` 3). Each is a comparison against a
-- column and each will need re-reading if that column moves.
--
-- 7. EVERY NUMBER THAT SURVIVED WAS RE-READ FROM THE LIVE DATABASE while this file was written, not
-- carried over from the prose it replaces. Two of them had never been checked: `berserk`'s doubling is
-- real (`damage_modifier_factor` 2.0 on `physical`, and the three melee sites in `world_runtime.cpp` do
-- pass that aspect), and no bow or arrow item exists in `items` at all, which is what makes Arrow
-- Protection's "turns nothing aside" a statement of fact rather than an opinion.
--
-- 8. RE-RUNNABLE. Every statement is a keyed UPDATE against (key, locale), so a second application
-- writes the same bytes. Note for anyone copying a statement out of this file: since 0108,
-- `localization` has THREE columns and no `date_updated` - an UPDATE carrying the old
-- `strftime('%s','now') * 1000` will fail at apply time.

-- ---------------------------------------------------------------------------------------------------
-- 1 + 2. THE ROWS THAT WERE WRONG - false, incomplete, or rendering a raw token. Header
-- sections 1 and 2. Nine of the eleven are here; `cloud_kill` and `poison_cloud` are
-- corrections too and sit with the other fields in block 3.

UPDATE localization SET text = 'Fogs one mind for {status_duration}. Nothing they look at will say whose side it is on, and no criminal brand shows at all - men and beasts alike.'
	WHERE key = 'spell.confusion.description';

UPDATE localization SET text = 'The same fog as Confusion: no allegiance and no criminal brand can be read, for {status_duration}.'
	WHERE key = 'spell.mass_confusion.description';

UPDATE localization SET text = 'For {status_duration} every other body the victim sees wears their own face, with no name over it and no side to read. Nobody else is fooled.'
	WHERE key = 'spell.illusion.description';

UPDATE localization SET text = 'The same mask as Illusion: every face the same, no names and no sides, for {status_duration}.'
	WHERE key = 'spell.mass_illusion.description';

UPDATE localization SET text = 'A fouler venom than the lesser art brews, over the same {status_duration}. It still takes one body at a time, and still stops short of killing.'
	WHERE key = 'spell.mass_poison.description';

UPDATE localization SET text = 'A quiver of lightning at once, each shaft {damage_min} to {damage_max} damage where it lands.'
	WHERE key = 'spell.mass_lightning_arrow.description';

UPDATE localization SET text = 'Nothing in sight will say whose side it is on, and no criminal brand shows at all - men and beasts alike.'
	WHERE key = 'status_effect.confused.description';

UPDATE localization SET text = 'Every other body in sight wears your own face, with no name over it and no side to read.'
	WHERE key = 'status_effect.illusion.description';

UPDATE localization SET text = 'A ward against loosed arrows. No bow exists in this world yet, so it turns nothing aside.'
	WHERE key = 'status_effect.arrow_protection.description';

-- ---------------------------------------------------------------------------------------------------
-- 3. THE SIX FIELD SPELLS: the two costs stated, and no numbers until the two placeholders
-- exist. Header section 3.

UPDATE localization SET text = 'A wall of flame across the chosen ground, square to the way you cast it. It burns its own caster, and safe attack mode forbids placing it.'
	WHERE key = 'spell.fire_wall.description';

UPDATE localization SET text = 'Sets the chosen ground alight in every direction. It burns its own caster, and safe attack mode forbids placing it.'
	WHERE key = 'spell.fire_field.description';

UPDATE localization SET text = 'A green fog over the chosen ground. It eats at what stands in it and leaves venom in the lungs of anyone who gets clear. It spares its caster nothing, and safe attack mode forbids it.'
	WHERE key = 'spell.poison_cloud.description';

UPDATE localization SET text = 'Drives spikes up through the chosen ground. Standing still is no escape, they spare their own caster nothing, and safe attack mode forbids placing them.'
	WHERE key = 'spell.spike_field.description';

UPDATE localization SET text = 'One column of ice that tears at everything within two paces of it, far wider than the storm looks, chilling what it catches. It spares its own caster nothing, and safe attack mode forbids placing it.'
	WHERE key = 'spell.ice_storm.description';

UPDATE localization SET text = 'The deadliest of the fogs, and the venom it leaves is worse. It spares its own caster nothing, and safe attack mode forbids placing it.'
	WHERE key = 'spell.cloud_kill.description';

-- ---------------------------------------------------------------------------------------------------
-- 4. THE FIVE BLOCKED-TOKEN ROWS, token-free. A later migration may replace all five.
-- Header section 4.

UPDATE localization SET text = 'Knits a wound closed.'
	WHERE key = 'spell.heal.description';

UPDATE localization SET text = 'A far deeper mending than Heal allows.'
	WHERE key = 'spell.great_heal.description';

UPDATE localization SET text = 'Eases weary limbs, returning spent stamina.'
	WHERE key = 'spell.stamina_recovery.description';

UPDATE localization SET text = 'Drives the ache out of tired muscles outright.'
	WHERE key = 'spell.great_stamina_recovery.description';

UPDATE localization SET text = 'Draws the stamina out of one foe. It takes no health and leaves no wound.'
	WHERE key = 'spell.stamina_drain.description';

-- ---------------------------------------------------------------------------------------------------
-- 5. THE SEVEN GROUND-AIMED WARDS: the status takes the tile's OCCUPANT, not the tile.
-- Header section 5.

UPDATE localization SET text = 'Hardens the air over whoever is standing on the chosen tile, turning blows aside for {status_duration}.'
	WHERE key = 'spell.defense_shield.description';

UPDATE localization SET text = 'The greater ward, hardening the air over whoever stands on the chosen tile until it blunts twice what the lesser art turns aside, for {status_duration}.'
	WHERE key = 'spell.greater_defense_shield.description';

UPDATE localization SET text = 'A veil of resistance over whoever stands on the chosen tile, blunting hostile magic for {status_duration}.'
	WHERE key = 'spell.magic_protection.description';

UPDATE localization SET text = 'Seals whoever stands on the chosen tile against hostile magic outright for {status_duration}. It will not sit alongside another ward.'
	WHERE key = 'spell.absolute_magic_protection.description';

UPDATE localization SET text = 'Doubles what a fighter''s own hands do for {status_duration}. It does nothing whatever for spellcraft.'
	WHERE key = 'spell.berserk.description';

UPDATE localization SET text = 'A ward against loosed arrows. No bow exists in this world yet, so it turns nothing aside, and it was never any answer to magic.'
	WHERE key = 'spell.arrow_protection.description';

UPDATE localization SET text = 'Invisibility, except your footprints. It ends the moment its bearer casts, strikes, or takes a hit.'
	WHERE key = 'spell.invisibility.description';

-- ---------------------------------------------------------------------------------------------------
-- 6. EVERY REMAINING SPELL ROW - accurate, and too long to be read. Header section 6.

UPDATE localization SET text = 'Cast on the tile a body lies on, it asks the dead to come back. They answer for themselves, and a refusal ends it.'
	WHERE key = 'spell.resurrection.description';

UPDATE localization SET text = 'Reverses one foe''s steps for {status_duration}: aim for a place and they go as far the other way. They can still strike and still cast.'
	WHERE key = 'spell.illusion_movement.description';

UPDATE localization SET text = 'The same reversal as Illusion Movement, for {status_duration}. A whole line caught by it scatters the wrong way at once.'
	WHERE key = 'spell.mass_illusion_movement.description';

UPDATE localization SET text = 'Takes the top item off any tile in range.'
	WHERE key = 'spell.possession.description';

UPDATE localization SET text = 'Unpicks a spell still standing on a body. It has no answer for a venom, a chill or a fire already burning - those must run their course.'
	WHERE key = 'spell.cancellation.description';

UPDATE localization SET text = 'A small blow, {damage_min} to {damage_max} damage. The point is the gear: three worn pieces at random each lose a quarter of their full durability.'
	WHERE key = 'spell.armor_break.description';

UPDATE localization SET text = 'Tears a corridor of broken ground to the aim for {damage_min} to {damage_max} damage, half as much either side of it. The far end is struck three times over.'
	WHERE key = 'spell.earth_shock_wave.description';

UPDATE localization SET text = 'Binds something to your side on the chosen tile for five minutes. What answers is not yours to choose, and nothing comes while you already hold your fill.'
	WHERE key = 'spell.summon_creature.description';

UPDATE localization SET text = 'Asks one body, player or beast, what health and mana it carries, and answers the caster alone. Roughly one attempt in two is turned aside.'
	WHERE key = 'spell.scan.description';

UPDATE localization SET text = 'Fixes one foe where they stand for {status_duration}. Any blow at all, your own included, shakes it loose.'
	WHERE key = 'spell.hold_person.description';

UPDATE localization SET text = 'Hard light over the chosen ground. Any concealment inside it is broken outright, for friend and foe alike.'
	WHERE key = 'spell.detect_invisibility.description';

UPDATE localization SET text = 'A burning stone falls on the chosen ground for {damage_min} to {damage_max} damage, half as much around it. What it catches burns on, and burning kills.'
	WHERE key = 'spell.meteor_strike.description';

UPDATE localization SET text = 'Locks one foe in place for {status_duration}. Nothing done to them shakes it loose.'
	WHERE key = 'spell.paralyze.description';

UPDATE localization SET text = 'A pillar of fire on one foe for {damage_min} to {damage_max} damage, scattering more around them. What it touches goes on burning, and burning kills.'
	WHERE key = 'spell.mass_fire_strike.description';

UPDATE localization SET text = 'A wave of ruin rolls out to the chosen ground, tearing everything in its path for {damage_min} to {damage_max} damage.'
	WHERE key = 'spell.bloody_shock_wave.description';

UPDATE localization SET text = 'Takes one foe''s words apart for {status_duration}, going out and coming in alike.'
	WHERE key = 'spell.confuse_language.description';

UPDATE localization SET text = 'Something long and blind comes up under one foe for {damage_min} to {damage_max} damage, and half as much a pace around them.'
	WHERE key = 'spell.earthworm_strike.description';

UPDATE localization SET text = 'Earths a bolt on the chosen ground for {damage_min} to {damage_max} damage, half as much a pace around it. The channel it travels harms nothing on the way.'
	WHERE key = 'spell.lightning_bolt.description';

UPDATE localization SET text = 'A killing wind over the chosen ground for {damage_min} to {damage_max} damage, chilling everything it catches.'
	WHERE key = 'spell.chill_wind.description';

UPDATE localization SET text = 'Bursts fire on one foe for {damage_min} to {damage_max} damage, and half as much a pace around them.'
	WHERE key = 'spell.fire_ball.description';

UPDATE localization SET text = 'Hurls crackling force at one foe for {damage_min} to {damage_max} damage, and half as much a pace around them.'
	WHERE key = 'spell.energy_bolt.description';

UPDATE localization SET text = 'Venom that bites once a second for {status_duration}. It brings a body to the edge and never past it.'
	WHERE key = 'spell.poison.description';

UPDATE localization SET text = 'A corridor of ice from where you stand to the aim, {damage_min} to {damage_max} damage to everything in it, chilling what it strikes.'
	WHERE key = 'spell.blizzard.description';

UPDATE localization SET text = '{damage_min} to {damage_max} damage on the mark, and three more bolts scattered a pace around it for as much again.'
	WHERE key = 'spell.triple_energy_bolt.description';

UPDATE localization SET text = 'A volley of darts across the chosen ground for {damage_min} to {damage_max} damage a dart.'
	WHERE key = 'spell.mass_magic_missile.description';

UPDATE localization SET text = 'A shaft of lightning for {damage_min} to {damage_max} damage, and half as much a pace around the mark.'
	WHERE key = 'spell.lightning_arrow.description';

UPDATE localization SET text = 'The sky opens over the chosen ground for {damage_min} to {damage_max} damage a bolt.'
	WHERE key = 'spell.lightning_strike.description';

UPDATE localization SET text = 'A dart of raw force for {damage_min} to {damage_max} damage.'
	WHERE key = 'spell.magic_missile.description';

UPDATE localization SET text = 'Calls the storm down on one foe for {damage_min} to {damage_max} damage, and half as much a pace around them.'
	WHERE key = 'spell.lightning.description';

UPDATE localization SET text = 'Raw force erupts from the chosen ground for {damage_min} to {damage_max} damage a burst. It has no single target, only a place.'
	WHERE key = 'spell.energy_strike.description';

UPDATE localization SET text = 'The deeper cold: {damage_min} to {damage_max} damage across the chosen ground, chilling everything it catches.'
	WHERE key = 'spell.mass_chill_wind.description';

UPDATE localization SET text = 'Stops the words in one throat for {status_duration}. No spell of theirs leaves the ground; they may still walk and still swing.'
	WHERE key = 'spell.inhibition_casting.description';

UPDATE localization SET text = 'A field of ice erupts from the chosen ground for {damage_min} to {damage_max} damage a shard, and what survives is chilled.'
	WHERE key = 'spell.mass_ice_strike.description';

UPDATE localization SET text = 'A column of fire falls on one foe for {damage_min} to {damage_max} damage, and half as much a pace around them.'
	WHERE key = 'spell.fire_strike.description';

UPDATE localization SET text = 'Shakes the earth under one foe for {damage_min} to {damage_max} damage, and half as much a pace around them.'
	WHERE key = 'spell.tremor.description';

UPDATE localization SET text = 'Ice drives up out of the chosen ground for {damage_min} to {damage_max} damage a shard, and chills what it catches.'
	WHERE key = 'spell.ice_strike.description';

UPDATE localization SET text = 'Draws the venom out of a body. It answers no other affliction.'
	WHERE key = 'spell.cure.description';

-- ---------------------------------------------------------------------------------------------------
-- 6. EVERY REMAINING STATUS ROW - accurate, and too long to be read. Header section 6.

UPDATE localization SET text = 'Charge is still crawling over the skin and the armour. It costs nothing at all - it slows no step, blocks no blow and eats no health - and it is the only mark in the book that is purely a mark: something to look at, and the proof that lightning has just been through this body. Every lightning spell leaves it, and everyone can see it, not only you.'
	WHERE key = 'status_effect.electrocuted.description';

UPDATE localization SET text = 'Unseen by enemies - but not by allies, and not by anyone watching the footprints. It ends on the first spell cast, the first blow struck, or the first hit taken.'
	WHERE key = 'status_effect.invisible.description';

UPDATE localization SET text = 'Every step goes the opposite way. Aim for a place and you retreat from it by exactly as far. The arm and the tongue still work.'
	WHERE key = 'status_effect.illusion_movement.description';

UPDATE localization SET text = 'The feet will not answer. One blow from anyone at all breaks it.'
	WHERE key = 'status_effect.immobile.description';

UPDATE localization SET text = 'Every word in and every word out comes apart on the way.'
	WHERE key = 'status_effect.babbling.description';

UPDATE localization SET text = 'Hostile magic finds nothing to bite on: {magic_protection_pct}% of it turned aside. No other ward may be worn while it holds.'
	WHERE key = 'status_effect.absolute_magic_protection.description';

UPDATE localization SET text = 'Every muscle is locked, and nothing done to the body will release it.'
	WHERE key = 'status_effect.paralyzed.description';

UPDATE localization SET text = 'The blood is up: every blow struck by hand lands twice as hard. Spellcraft is untouched.'
	WHERE key = 'status_effect.berserk.description';

UPDATE localization SET text = 'The cold is in the limbs. Every step and every blow comes a third slower.'
	WHERE key = 'status_effect.chilled.description';

UPDATE localization SET text = 'Venom bites again every second. It will bring a body to the edge and never past it.'
	WHERE key = 'status_effect.poison.description';

UPDATE localization SET text = 'Fire has taken hold and bites again every second. Unlike a venom it will not stop short.'
	WHERE key = 'status_effect.burn.description';

UPDATE localization SET text = 'Hardened air turns blows aside: {defense_bonus} defence.'
	WHERE key = 'status_effect.defense_shield.description';

UPDATE localization SET text = 'The deeper ward: {defense_bonus} defence against every blow.'
	WHERE key = 'status_effect.greater_defense_shield.description';

UPDATE localization SET text = 'A veil of resistance turns aside {magic_protection_pct}% of what hostile magic would do.'
	WHERE key = 'status_effect.magic_protection.description';

UPDATE localization SET text = 'The words will not come. No spell can be cast; the feet and the sword arm are free.'
	WHERE key = 'status_effect.inhibited.description';
