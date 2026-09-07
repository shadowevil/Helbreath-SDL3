-- release: 0.1.1-alpha
-- world.db schema v79: CANCELLATION CAN BE CAST ON YOURSELF AND ON AN ALLY, AND IT STOPS STRIPPING THE
-- CHILL. Two columns open on one spell, one remove_status row is deleted, the four that remain are
-- renumbered, and the description is rewritten to match. No column is added and no column changes
-- meaning - 0079 only writes values.
--
-- WHY. The user played it and returned two faults in one sentence, then a third message narrowing the
-- second. Verbatim:
--
--     "Cancellation does not remove the shields that we can apply to ourselves. It needs to be able to
--      remove all potential statuses that affect us, besides the effect statuses as 'poison, chilled,
--      electrocuted, etc...' But it does remove from other entities."
--
--     "It also strips shields on enemies, which is the right version. However it should not strip any
--      effect statuses, only deliberate statuses."
--
-- So the enemy behaviour is CORRECT and is not touched: `can_target_enemy` stays 1. The two things that
-- are wrong are who the spell may reach, and what it takes off them.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. FAULT ONE: IT COULD ONLY EVER REACH AN ENEMY, AND THE COLUMN THAT DID IT IS NOT THE OBVIOUS ONE.
--
-- 0068 seeded Cancellation `can_target_self 0, can_target_friendly 0, can_target_enemy 1`, with a stated
-- reason - "1999 aimed it at a player at the target tile and skipped admins, and a dispel pointed at an
-- ally is a different spell nobody asked for". That reason is superseded by the user above. Both columns
-- open to 1 below.
--
-- WHICH OF THE TWO ACTUALLY CAUSED THE SYMPTOM WAS TRACED, NOT ASSUMED, because they are read in
-- different places and only one of them is category-gated:
--
--   can_target_self       world_runtime.cpp:6961   `if (victim_id == caster_id && !spell.can_target_self)
--                         continue;` - NOT category-gated, so it runs for every spell in the catalogue.
--                         This is the whole of fault one. With it at 0 the resolver found the caster
--                         standing on the aim tile, recognised them as the caster, and skipped them. The
--                         cast was never refused - it paid its 120 mana, played its wind-up and its
--                         flash, and removed nothing. That is exactly what the user described.
--
--   can_target_friendly   read at TWO gates, both guarded on `category == offensive`
--                         (world_runtime.cpp:4864 at cast time, 6975 per victim). Cancellation IS
--                         offensive (category 1), so unlike the four protections of 0064 these gates DO
--                         run for it, and a same-nation ally answers `needs_force` - which
--                         `can_target_friendly 0` then refuses. So this column was a real second block on
--                         an ally, not merely descriptive as it was for the wards.
--
-- THE SELF CASE NEEDS NO CLIENT CHANGE, and this was checked rather than hoped for, because a data fix
-- that still needs a click nobody can make is not a fix. Cancellation is `target_kind 1` (entity), so
-- in_game_screen.cpp:3595 fills `target_id` from the pick under the cursor - but the release ALSO always
-- carries the clicked tile, and handle_spell_release deliberately refuses to resolve the caster's own id
-- as an entity target (world_runtime.cpp:4768, `request.target_id != session.entity.id()`). So clicking
-- your own tile arrives as target_id 0 with your tile as the aim, `outcome_target::target_entity` pushes
-- that one tile (world_runtime.cpp:5234), and the occupant loop finds you. Whether the cursor can pick a
-- player or not, the self-cast reaches the resolver; only 6961 was stopping it.
--
-- THE ALLY CASE IS OPEN ON BOTH PATHS TOO. Picked (target_id set) it clears the cast-time gate at 4864;
-- unpicked it clears the per-victim gate at 6975. Both answer `needs_force` for a same-nation player and
-- both accept it once this column is 1.
--
-- ONE ALLY CASE STAYS REFUSED AND IT IS NOT A BUG WORTH INVENTING A COLUMN FOR: `attack_permission_of`
-- returns `forbidden`, which no spell column opens, when either side is a traveler under
-- `traveler_immunity` (relationship.cpp:135). So a beginner cannot have a ward stripped off them by an
-- ally while that immunity holds. They can always strip it themselves - the self path skips the
-- permission gate entirely, since 6975 is `victim_id != caster_id` - so nobody is ever stuck wearing a
-- ward. It is written down here because it is a deliberate consequence of the shared PvP rule, not an
-- oversight in this file.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. FAULT TWO: IT STRIPPED THE CHILL. THIS SUPERSEDES 0068, WHICH IS APPLIED AND IS NOT EDITED.
--
-- 0068 gave Cancellation five `remove_status` outcomes - chilled (status 1) and the four wards (2-5) -
-- and its header states the reasoning being overturned here, so the next reader finds it named rather
-- than contradicted in silence:
--
--     "CANCELLATION: ONE remove_status ROW PER STATUS IT STRIPS... The list is the 1999 handler's
--      (Game.cpp:17901), which clears invisibility, illusion, the two defense shields, magic protection,
--      arrow protection, illusion movement, berserk and ice."
--
--     "POISON IS DELIBERATELY NOT IN THE LIST. 1999's Cancellation does not clear it - the poison flag is
--      untouched by that handler and Cure is the spell for it."
--
-- Both sentences were right about 1999 and 1999 is no longer the authority on this spell. THE USER'S RULE
-- SUPERSEDES THE ORIGINAL HANDLER: the axis is not "what did Game.cpp clear", it is DELIBERATE versus
-- EFFECT - whether the status was the POINT of what applied it, or a rider a damaging spell left behind.
-- Cancellation takes the deliberate ones and none of the effects. Poison staying out was the right answer
-- for a reason that has now changed: it is out because it is an EFFECT, not because Cure owns it.
--
-- So chilled's row goes. It is the only one of the five that is an effect status - the four wards are the
-- definition of deliberate - and after this file Cancellation strips exactly the four wards, which is
-- every deliberate status that EXISTS. status_effects holds six rows and no more: chilled (1), the four
-- wards (2-5), poison (6). Both remaining effect statuses are now untouched by it.
--
-- THE ROW IS DELETED RATHER THAN REPOINTED. `remove_status` names exactly one status and there is no
-- "nothing" to point it at - status_effect_id 0 is reserved for none and spell_service.cpp:71 rejects it
-- at boot as "remove_status without a status_effect_id" - so a disabled row cannot be expressed and a
-- deleted one is the honest form. Nothing else references a spell_outcomes row: the tooltip projection
-- reads `damage` and `apply_status` outcomes only, so no description number moves, and
-- entity_status_effects keys on the status, never on the outcome that removed it.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE FOUR SURVIVORS ARE RENUMBERED 1-4, and that is not tidying either. `ordinal` is how a migration
-- NAMES an outcome without depending on an id - 0064 selected the wards' rows with a bare `ordinal = 1` -
-- and a set whose ordinals start at 2 makes that idiom silently select nothing. The loader itself does not
-- care: spell_service.cpp:487 sorts by (ordinal, id) and tolerates any gap. This is for the next author.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. WHAT IS DELIBERATELY NOT IN THIS FILE: THE DELIBERATE/EFFECT COLUMN AND THE CLASS SWEEP.
--
-- The user's rule is a CLASS ("only deliberate statuses"), not a list of four, and a row per status does
-- not survive the six deliberate statuses still to come (absolute magic protection, hold person, paralyze,
-- berserk, haste, inhibition of casting - spells.md 4.50). The mechanism for that is proposed to the PM in
-- this migration's report: a `status_effects.status_class` column plus a class-sweep outcome kind.
--
-- IT IS NOT HERE FOR TWO SEPARATE REASONS, AND THE FIRST IS THE DECISIVE ONE:
--
--   (a) THE SWEEP NEEDS SERVER CODE, WHICH IS NOT THIS AGENT'S TO WRITE. The `remove_status` resolver is
--       `std::erase_if(list, live.status_effect_id == outcome.status_effect_id)` (world_runtime.cpp:7239)
--       - an exact-id match and nothing else. A class sweep is a new `outcome_kind` and a new arm of that
--       switch. Seeding a column the resolver cannot read would be authored nothing, which is the failure
--       0068's own header calls "the single most repeated failure of this effort".
--
--   (b) THERE IS NOTHING FOR IT TO DO YET. The six statuses it protects against DO NOT EXIST as rows, and
--       could not: `spell_outcomes.status_effect_id REFERENCES status_effects(id)` (0055:216), so a row
--       naming one of them would be rejected by the foreign key at seed time - the same wall 0068 hit and
--       recorded. So the class mechanism is needed BEFORE the next wave of statuses lands, and not before
--       that. Blocking the user's reported bug behind it would trade a fix they are waiting on for
--       future-proofing that changes no behaviour today.
--
-- The split follows 0077 section 4 exactly, which pulled the protection inversion out of a harmless rename
-- for the same reason: this file ships alone and safely, and the mechanism arrives with the code that
-- reads it.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. ONE LATENT COLLISION FOUND WHILE CHECKING THE GATES, REPORTED RATHER THAN FIXED HERE.
--
-- Cancellation is `category 1` (offensive), so the ZONE gate at world_runtime.cpp:4840 applies to it: an
-- offensive spell is refused where the map forbids damage or either tile carries the nodamage flag. Once a
-- town is flagged, a player will be unable to strip their own wards in town - a cleanse refused as though
-- it were an attack.
--
-- IT CHANGES NOTHING TODAY AND THE NUMBERS SAY SO. 0068's measurement was re-read rather than repeated:
-- all 79 rows in world.db `maps` carry damage_allowed = 1, and a byte scan of all 79 compiled maps found
-- zero tiles carrying the nodamage (0x08) bit. The gate is unreachable content.
--
-- AND THE FIX IS NOT A DATA CHANGE, WHICH IS WHY IT IS NOT ATTEMPTED HERE. Moving Cancellation to
-- `category 0` (support) would clear the zone gate and ALSO delete both permission gates, since each is
-- guarded on offensive - so a player could strip an enemy's wards with no permission check and no criminal
-- brand, which is precisely the behaviour the user just called "the right version". The spell is genuinely
-- both things at once and `category` is a single value; splitting it is a design decision above this
-- migration.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. RE-RUNNABLE. Every statement below is keyed on a name, a key or a (set, status) pair, and each one
-- writes a value that makes its own predicate stop matching or writes the same value again. A second
-- application is a no-op rather than an error, and the file converges from any starting state.

-- ---------------------------------------------------------------------------------------------------
-- 1. WHO IT MAY REACH. Section 1. `can_target_enemy` is untouched and stays 1 - the user confirmed the
-- enemy behaviour is correct.

UPDATE spells
SET can_target_self = 1,
	can_target_friendly = 1
WHERE spell_name = 'cancellation';

-- ---------------------------------------------------------------------------------------------------
-- 2. THE CHILL STRIP GOES. Section 2. Keyed on the spell's own outcome set, the outcome kind and the
-- status, so it says which row it means and cannot reach another spell's removal: `chilled` is status 1
-- (id, not name - 0077 renamed this status and recorded that the id is what does not move), and Cure's
-- poison removal sits in a different set entirely.

DELETE FROM spell_outcomes
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'cancellation')
  AND kind = 7
  AND status_effect_id = 1;

-- ---------------------------------------------------------------------------------------------------
-- 3. THE FOUR WARDS CLOSE THE GAP, 2-5 becoming 1-4. Section 3. Written as four explicit statements keyed
-- on the status rather than as one `ordinal = ordinal - 1`: the arithmetic form is not idempotent (a
-- second run would drive ordinal 1 to 0 and trip `CHECK (ordinal >= 1)`), and these say plainly which ward
-- ends up where. `ordinal` carries no unique constraint, so the intermediate collisions are legal.

UPDATE spell_outcomes SET ordinal = 1
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'cancellation')
  AND kind = 7 AND status_effect_id = 2;   -- defense_shield

UPDATE spell_outcomes SET ordinal = 2
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'cancellation')
  AND kind = 7 AND status_effect_id = 3;   -- greater_defense_shield

UPDATE spell_outcomes SET ordinal = 3
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'cancellation')
  AND kind = 7 AND status_effect_id = 4;   -- magic_protection

UPDATE spell_outcomes SET ordinal = 4
WHERE set_id = (SELECT outcome_set_id FROM spells WHERE spell_name = 'cancellation')
  AND kind = 7 AND status_effect_id = 5;   -- arrow_protection

-- ---------------------------------------------------------------------------------------------------
-- 4. THE DESCRIPTION, WHICH BECOMES FALSE IN TWO PLACES THE MOMENT THE STATEMENTS ABOVE RUN. It reads
-- "Unpicks the weave around a foe, stripping away the wards and the chill that hold them - though it has
-- no answer for poison" - and after this file the spell reaches more than a foe and takes no chill. Server
-- authored content is what a player reads to learn what a spell does, so it moves in the same migration as
-- the behaviour it describes (the rule 0064 and 0077 both followed).
--
-- THE NEW PROSE IS WRITTEN FOR THE RULE, NOT FOR TODAY'S FOUR ROWS. "A weave that was laid on purpose"
-- stays true when the holds and the buffs land, so the six statuses of section 4 will need no second
-- rewrite; and poison is no longer singled out, because it was never special - it is one effect status
-- among several, which is what the sentence now says. It carries no {token}: a remove_status outcome
-- contributes nothing to the tooltip projection, so any placeholder here would render verbatim in the
-- spell book (0068's measured reason for keeping Cure and Cancellation pure prose).

UPDATE localization
SET text = 'Unpicks a weave that was laid on purpose - on yourself, on an ally or on a foe - and strips away the wards it finds. It has no answer for a venom or a chill: those are the marks a spell left behind rather than a spell still standing, and they must run their course or be drawn out.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.cancellation.description';
