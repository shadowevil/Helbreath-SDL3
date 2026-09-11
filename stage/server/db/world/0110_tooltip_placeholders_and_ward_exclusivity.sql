-- release: 0.1.2-alpha
-- world.db schema v110: THE PLACEHOLDERS 0109 WAS WRITTEN FOR, AND THE ONE COST FIVE WARDS STILL HIDE.
-- Twenty `localization` rows and nothing else - no column moves, no inserts, no deletes, no other table
-- touched. Two unrelated jobs share this file because both are single-row prose edits against the same
-- table; sections 1 and 2 are the first, section 3 is the second, and they have nothing to do with each
-- other beyond that.
--
-- 0109 IS CORRECT AND IS NOT BEING PATCHED. It stripped eleven baked literals on the stated understanding
-- that placeholders would replace them, said so in its own sections 3 and 4, and named the follow-up as
-- one that "should be prompt". The tokens now exist and are bound. This is that follow-up, and until it
-- applies, 0109 alone leaves eleven tooltips carrying prose where the figures used to be.
--
-- ---------------------------------------------------------------------------------------------------
-- 0. THIS FILE IS NOT TRUE UNTIL THE CLIENT THAT BINDS THE TOKENS IS DEPLOYED, and that is an ordering
-- constraint rather than a note. Every token below resolves in `in_game_screen.cpp` from a cache number
-- the SERVER projects, and both halves are gated on the value being non-zero - `if (row->
-- tooltip_field_damage_max > 0)` and its two siblings. Applied against an older client the three field
-- tokens bind nothing and print their own braces, which is the exact fault 0109's section 1 existed to
-- remove. The project manager lands the migration and the build on one restart; this migration must not
-- ship on its own.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE SIX FIELD SPELLS GET THEIR THREE NUMBERS BACK, AS TOKENS.
--
-- `cache_service.cpp` now walks the `place_field` row's nested `field_outcome_set_id` in a second pass
-- (`project_spell_tooltips`) and projects three values that 0109 could not reach:
--
--   {field_duration}     the PLACE_FIELD ROW's own `duration_ms`, never `spells.duration_ms` - which is 0
--                        on all six and is not the lifetime. Rendered through `duration_text`.
--   {field_damage_min}   the PAYLOAD set's first magnitude-bearing row, plus its bonus. NOT the placing
--   {field_damage_max}   row's own magnitude, which is 0 on all six by construction.
--
-- READ FROM THE LIVE DATABASE AT SCHEMA 108 WHILE THIS WAS WRITTEN, because a wrong expected value in a
-- header comment is now the only way this text can still lie - the prose itself no longer carries a
-- number. Placer duration_ms / placer tick_ms / payload band:
--
--   fire_wall      30000 / 1000 / 1-6      spike_field   30000 / 1000 / 2-8
--   fire_field     30000 / 1000 / 1-6      ice_storm     30000 / 1000 / 8-14
--   poison_cloud   30000 / 1000 / 1-6      cloud_kill    30000 / 1000 / 1-8
--
-- All six magnitude bonuses are 0, so the projected pair is the authored pair unchanged.
--
-- THE BAND IS PER TICK AND THE CADENCE IS PROSE, WHICH IS A DELIBERATE ASYMMETRY. Every field ticks at
-- 1000 ms today, so per tick and per second coincide - but 0078 refused a `{tick_interval}` token as "a
-- transform, not a column" and no cadence token exists, so "a second" below is a MEASURED LITERAL of the
-- same kind 0102 wrote and 0109 section 6 kept five of. It is correct against `tick_ms` 1000 on all six
-- placer rows and it is the FIRST thing to re-read if any field's cadence moves; a data change alone
-- cannot correct it. The client says the same thing at the point of binding and declines to name a
-- cadence in the token itself, for this reason.
--
-- ONE MORE LITERAL IS CARRIED FORWARD RATHER THAN INTRODUCED, and it belongs on 0109's kept-numbers list
-- rather than this one: Ice Storm's "two paces" is `radius` 2 on its payload's damage row, and its field
-- footprint is a single tile (`field_width` 1, `field_height` 1). The two disagree ON PURPOSE - that gap
-- is what the sentence "far wider than the storm looks" exists to say - so the literal cannot be cut
-- without losing the warning. It moves if that payload radius moves.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. THE FIVE MAGNITUDE-ONLY SPELLS GET {damage_min} / {damage_max}.
--
-- 0109 shipped these five token-free and said why: `cache_service` filled `tooltip_damage_min/max` from
-- `kind == damage` alone, so a token would have printed its braces. `quotable_magnitude` now answers true
-- for `damage`, `heal`, `restore_pool` and `drain_pool` together, first-wins by ordinal, so all five
-- resolve. Every band re-read from the live database:
--
--   heal 4-12 (kind 2)                     great_heal 12-32 (kind 2)
--   stamina_recovery 8-18 (kind 3)         great_stamina_recovery 18-32 (kind 3)
--   stamina_drain 8-18 (kind 4)
--
-- THIS IS THE ROW 0109 SINGLED OUT AS ITS OWN WORST: `great_heal` shipped as "A far deeper mending than
-- Heal allows", which said only what its `Great ` prefix already said. It now carries 12 against Heal's
-- 4 and 32 against Heal's 12, which is the comparison the sentence was making without evidence.
--
-- THE BAND IS PRE-SCALING, on these five as on every damage row 0109 shipped. All five scale on SPIRIT
-- (`scale_stat` 6 at 0.33333% per point, floor 0) and the cache cannot know the caster's, so the quoted
-- pair is the floor a character with no spirit at all would see. That is a deliberate understatement and
-- the same one every other magnitude row in the catalogue makes; it is upside, and section 8 lets upside
-- be discovered.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. FIVE WARDS SHARE ONE SLOT AND ONLY ONE OF THEM EVER SAID SO.
--
-- `defense_shield`, `greater_defense_shield`, `magic_protection`, `arrow_protection` and
-- `absolute_magic_protection` all carry `exclusive_group` 1, and no other status in the table carries a
-- non-zero group at all (checked across all eighteen). Only Absolute Magic Protection's two rows
-- mentioned it. Under section 8's rule - withhold upside, never withhold a cost - four spell rows and
-- four status rows were withholding one.
--
-- WHAT THE COST ACTUALLY IS, AND IT IS NOT WHAT IT LOOKS LIKE. The obvious reading is that a cheap ward
-- overwrites an expensive one. THAT WAS TRUE ONCE AND IS NOT TRUE NOW, and authoring the obvious reading
-- would have put a fresh falsehood into the catalogue this same week 0109 removed six. Two live gates,
-- both read out of `world_runtime.cpp` while this was written:
--
--   THE CAST IS REFUSED AT THE AIM GATE. `exclusive_ward_blocked` runs before the mana is spent and sends
--   `notice_code::already_protected`; its own comment says it sits there because the 1999 original
--   deducted the mana first and then reached its no-effect branch, so "refusing here costs nothing, says
--   why, and leaves the arm held".
--   AND THE ARRIVAL LOSES ANYWAY. `apply_status` refuses a status whose group is already held, as the
--   backstop for every route that never passes the cast gate - a second occupant of the aimed tile, or a
--   target warded during the wind-up. Its comment records that this used to REPLACE the incumbent, and
--   that replacing it is what "silently took a player from +30 defence to +15".
--
-- So nothing is stripped, nothing is spent, and there is no silent downgrade. THE COST IS THE LOCKOUT: a
-- ward runs its full duration, nothing shortens it, and while it holds the other four simply will not go
-- on. All five outcome rows carry `duration_ms` 60000 - a flat minute, identical on every one - so a
-- reflexive Defense Shield at the opening of a fight denies its caster Absolute Magic Protection for that
-- entire minute. The actionable half is therefore WHICH ONE WINS, and every clause below says it.
--
-- ARROW PROTECTION IS THE SHARPEST CASE and is why "one row would be inconsistent" was the wrong reason
-- to do none. It is 300 gold at circle 2, it turns nothing aside because no bow or arrow item exists in
-- `items`, and until now nothing anywhere said that casting it locks out the ward that does work.
--
-- THE ESCAPE IS NOT STATED, DELIBERATELY. Cancellation strips all five (set 34, ordinals 1-5, `chance_pct`
-- 100). An escape is upside and section 8 permits upside to be discovered; the pre-0109 text of
-- `spell.absolute_magic_protection.description` did name it and 0109 dropped it, correctly. This file
-- does not restore it.
--
-- WHAT THE CLAUSE DOES NOT SAY, and it is the one thing it withholds: WHICH five wards share the slot. A
-- reader learns that two of them collide only by colliding them. Naming four other spells inside each of
-- five rows is five times the length Phase 1 exists to remove, and the tooltip has no room for it; the
-- honest fix is a book UI that groups them, not prose. Recorded here so the gap is a decision rather than
-- an oversight.
--
-- THE FOUR STATUS ROWS ARE IN SCOPE FOR THE SAME REASON THE SPELL ROWS ARE.
-- `status_effect.absolute_magic_protection.description` already ends "and no other ward may be worn while
-- it holds"; the other four said nothing, which left a reader of the icon bar to infer that only that one
-- is exclusive. That sentence is appended to the four VERBATIM rather than reworded, so all five status
-- rows now say it identically. THE AMP STATUS ROW IS NOT TOUCHED AT ALL - it is the row the other four are
-- being brought into line with, and re-writing it to say the same thing differently would be the only way
-- to make this change worse.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. WHAT WAS CONSIDERED AND LEFT OUT: THE INVISIBILITY COUNTER.
--
-- 0109 dropped "Detect Invisibility and Cancellation strip it" from `spell.invisibility.description` and
-- `status_effect.invisible.description`. BOTH HALVES WERE TRUE - `detect_invisibility` is a `remove_status`
-- on `invisible` over a radius-2 area at `chance_pct` 100, and Cancellation's set 34 lists `invisible` at
-- ordinal 10 - so this was a live question and not a dead one. It stays out, for three reasons:
--
--   THE CATALOGUE ALREADY STATES IT, WHERE THE MECHANIC LIVES. `spell.detect_invisibility.description`
--   says "Any concealment inside it is broken outright, for friend and foe alike", and
--   `spell.cancellation.description` says it unpicks a spell still standing on a body. Nothing is hidden
--   from a reader of the book; it is stated once, at the cause, rather than twice.
--   THE PRECEDENT HAS NO EDGE. Cancellation removes FOURTEEN statuses and Cure removes poison. If a
--   counter must be named on the thing it counters, fifteen more rows grow a clause and there is no
--   principled place to stop - which is the length Phase 1 exists to remove, arrived at by a different
--   road.
--   NOTHING IS LOST THAT CANNOT BE RE-CAST. The trap test in section 8 is whether learning by discovery
--   costs something unrecoverable. Here it costs 31 mana and a re-cast, and the row ALREADY warns the
--   state is fragile - "it ends the moment its bearer casts, strikes, or takes a hit". A reader is not
--   being told this is durable concealment.
--
-- This is the one judgement in this file that could reasonably have gone the other way, and it is cheap to
-- reverse: two UPDATEs in a later migration.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. RE-RUNNABLE, AND SCOPED TO A LOCALE, WHICH 0109 IS NOT. Every statement is a keyed UPDATE setting an
-- absolute string, so a second application writes the same bytes and the order against 0109 does not
-- matter. Each also carries `AND locale = 'enUS'`, and that is a DELIBERATE DIFFERENCE from 0109, whose
-- statements key on `key` alone: `localization` is PRIMARY KEY (key, locale) and holds one locale today,
-- so the two forms are byte-identical now - but the unscoped form would overwrite a translator's German
-- text with English the day a second locale is seeded, and a replay from 0001 would do it silently.
-- 0109 cannot be corrected in place; this is the form to copy.
--
-- Note for anyone copying a statement out of this file: since 0108 `localization` has THREE columns and no
-- `date_updated`, so an UPDATE carrying the old `strftime('%s','now') * 1000` fails at apply time.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE SIX FIELD SPELLS: lifetime, per-tick band, and the cadence as a measured literal. Header
-- section 1. Both costs 0109 stated - it burns its own caster, safe attack forbids the cast - are
-- carried forward unchanged.

UPDATE localization SET text = 'A wall of flame across the chosen ground, square to the way you cast it. It burns for {field_duration}, taking {field_damage_min} to {field_damage_max} a second from whatever stands in it - its own caster included - and safe attack mode forbids placing it.'
	WHERE key = 'spell.fire_wall.description' AND locale = 'enUS';

UPDATE localization SET text = 'Sets the chosen ground alight in every direction for {field_duration}, taking {field_damage_min} to {field_damage_max} a second from whatever stands in it. It burns its own caster, and safe attack mode forbids placing it.'
	WHERE key = 'spell.fire_field.description' AND locale = 'enUS';

UPDATE localization SET text = 'A green fog over the chosen ground for {field_duration}, eating {field_damage_min} to {field_damage_max} a second at what stands in it and leaving venom in the lungs of anyone who gets clear. It spares its caster nothing, and safe attack mode forbids it.'
	WHERE key = 'spell.poison_cloud.description' AND locale = 'enUS';

UPDATE localization SET text = 'Drives spikes up through the chosen ground for {field_duration}, taking {field_damage_min} to {field_damage_max} a second from whatever stands on them. Standing still is no escape, they spare their own caster nothing, and safe attack mode forbids placing them.'
	WHERE key = 'spell.spike_field.description' AND locale = 'enUS';

UPDATE localization SET text = 'One column of ice for {field_duration}, tearing {field_damage_min} to {field_damage_max} a second out of everything within two paces of it - far wider than the storm looks - and chilling what it catches. It spares its own caster nothing, and safe attack mode forbids placing it.'
	WHERE key = 'spell.ice_storm.description' AND locale = 'enUS';

UPDATE localization SET text = 'The deadliest of the fogs: {field_damage_min} to {field_damage_max} a second for {field_duration}, and the venom it leaves is worse. It spares its own caster nothing, and safe attack mode forbids placing it.'
	WHERE key = 'spell.cloud_kill.description' AND locale = 'enUS';

-- ---------------------------------------------------------------------------------------------------
-- 2. THE FIVE MAGNITUDE-ONLY SPELLS, no longer token-free. Header section 2.

UPDATE localization SET text = 'Knits a wound closed, {damage_min} to {damage_max} health.'
	WHERE key = 'spell.heal.description' AND locale = 'enUS';

UPDATE localization SET text = 'A far deeper mending than Heal allows: {damage_min} to {damage_max} health.'
	WHERE key = 'spell.great_heal.description' AND locale = 'enUS';

UPDATE localization SET text = 'Eases weary limbs, returning {damage_min} to {damage_max} stamina.'
	WHERE key = 'spell.stamina_recovery.description' AND locale = 'enUS';

UPDATE localization SET text = 'Drives the ache out of tired muscles outright: {damage_min} to {damage_max} stamina.'
	WHERE key = 'spell.great_stamina_recovery.description' AND locale = 'enUS';

UPDATE localization SET text = 'Draws {damage_min} to {damage_max} stamina out of one foe. It takes no health and leaves no wound.'
	WHERE key = 'spell.stamina_drain.description' AND locale = 'enUS';

-- ---------------------------------------------------------------------------------------------------
-- 3a. THE FIVE WARD SPELLS: one slot, and the incumbent wins. Header section 3. The clause is
-- identical on all five by design - five wordings of one rule is how a reader concludes they are
-- five different rules.

UPDATE localization SET text = 'Hardens the air over whoever is standing on the chosen tile, turning blows aside for {status_duration}. Only one such ward holds at a time, and the one already worn wins.'
	WHERE key = 'spell.defense_shield.description' AND locale = 'enUS';

UPDATE localization SET text = 'The greater ward, hardening the air over whoever stands on the chosen tile until it blunts twice what the lesser art turns aside, for {status_duration}. Only one such ward holds at a time, and the one already worn wins.'
	WHERE key = 'spell.greater_defense_shield.description' AND locale = 'enUS';

UPDATE localization SET text = 'A veil of resistance over whoever stands on the chosen tile, blunting hostile magic for {status_duration}. Only one such ward holds at a time, and the one already worn wins.'
	WHERE key = 'spell.magic_protection.description' AND locale = 'enUS';

UPDATE localization SET text = 'A ward against loosed arrows. No bow exists in this world yet, so it turns nothing aside, and it was never any answer to magic. Only one such ward holds at a time, and the one already worn wins.'
	WHERE key = 'spell.arrow_protection.description' AND locale = 'enUS';

UPDATE localization SET text = 'Seals whoever stands on the chosen tile against hostile magic outright for {status_duration}. Only one such ward holds at a time, and the one already worn wins.'
	WHERE key = 'spell.absolute_magic_protection.description' AND locale = 'enUS';

-- ---------------------------------------------------------------------------------------------------
-- 3b. THE FOUR WARD STATUSES, brought into line with the fifth. Header section 3. The appended
-- sentence is Absolute Magic Protection's own, verbatim; its row is deliberately not in this file.

UPDATE localization SET text = 'Hardened air turns blows aside: {defense_bonus} defence. No other ward may be worn while it holds.'
	WHERE key = 'status_effect.defense_shield.description' AND locale = 'enUS';

UPDATE localization SET text = 'The deeper ward: {defense_bonus} defence against every blow. No other ward may be worn while it holds.'
	WHERE key = 'status_effect.greater_defense_shield.description' AND locale = 'enUS';

UPDATE localization SET text = 'A veil of resistance turns aside {magic_protection_pct}% of what hostile magic would do. No other ward may be worn while it holds.'
	WHERE key = 'status_effect.magic_protection.description' AND locale = 'enUS';

UPDATE localization SET text = 'A ward against loosed arrows. No bow exists in this world yet, so it turns nothing aside. No other ward may be worn while it holds.'
	WHERE key = 'status_effect.arrow_protection.description' AND locale = 'enUS';
