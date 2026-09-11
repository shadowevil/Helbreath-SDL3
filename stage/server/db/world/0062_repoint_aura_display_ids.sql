-- release: 0.1.1-alpha
-- world.db schema v62: repoint three aura `display_id`s and one cast-flash `display_id`. 0061 named the
-- aura sheets from the ORIGINAL and never opened our own archive; the client agent has now measured every
-- candidate's frame table in the Workbench, and three of 0061's four picks are unusable art.
--
-- ---------------------------------------------------------------------------------------------------
-- WHAT 0061 DID, AND WHY IT WAS RIGHT-BUT-WRONG. Its header derives the sheets from the 1999 client's
-- CheckActiveAura (reference/original/Client/Game.cpp:42095), matching each aura's frame modulus against a
-- sheet with that many frames: 17 -> fire_ring, 15 -> spin_slash, 30 -> summon_swirl. That identification
-- is CORRECT about what 1999 drew. It is wrong about what OUR archive can draw, because a frame count is
-- not the whole of a sheet - the pivots are - and 0061 never looked at them.
--
-- WHAT THE MEASUREMENT FOUND (client agent, effects.hba, every candidate):
--
--   sheet                   frames  pivots
--   fire_ring                 17    all 0,0  - UNAUTHORED
--   spin_slash                15    all 0,0  - UNAUTHORED
--   summon_swirl              30    all 0,0  - UNAUTHORED
--   shield_defense            12    authored, pivotX = -w/2, pivotY -64..-77
--   shield_defense_great      12    authored, pivotX = -w/2, pivotY -64..-78
--   magic_protect             14    authored, pivotX = -w/2, pivotY -79..-97
--
-- A 0,0 pivot puts a frame's TOP-LEFT corner on the foot anchor, so an entity-anchored aura on an
-- unauthored sheet draws down-and-right of the character and JITTERS as the frames change size - the
-- offset moves with every frame's width and height. The authored sheets hold pivotX = -w/2 per frame,
-- which is precisely what keeps a sheet centred on the entity no matter how the frames grow.
--
-- So the fix is not to author pivots onto 1999's sheets; it is to point at the sheets our archive already
-- has authored for exactly this purpose. The names say it: `shield_defense`, `shield_defense_great` and
-- `magic_protect` were baked as the auras for these three spells.
--
-- ARROW PROTECTION IS DELIBERATELY LEFT ON `summon_swirl`. It is the one of the four whose aura IS the
-- entire spell - every other column on its status row is neutral on purpose (0061), so if it does not draw
-- it does nothing at all. There is no authored alternative for it, so the client agent is authoring
-- summon_swirl's pivots instead. That is an ASSET change, not a data one, and this file must not touch the
-- row: repointing it at a sheet that renders but is not its aura would be a worse lie than a spell that
-- looks unfinished.
--
-- SHARING A SHEET BETWEEN A CAST FLASH AND AN AURA COSTS NOTHING. The aura path is stateless - it blits a
-- looping sheet from a global frame counter at the entity's current position - so there is no instance for
-- a concurrent one-shot to collide with. `shield_defense_great` is therefore free to be both Greater
-- Defense Shield's cast flash (via data/spells.json) and its aura (via this column).
--
-- ---------------------------------------------------------------------------------------------------
-- THE FOURTH CORRECTION, AND IT IS A CORRECTION OF A FACT, NOT OF A CHOICE. 0061's header states that
-- data/spells.json holds no great variant and seeds Greater Defense Shield's spells.display_id as
-- `defense_shield` as a deliberate fallback, saying "the day the client authors a spells.json entry
-- against it, one UPDATE repoints this column". The entry was already there: the client agent found
-- `great_defense_shield` at line 443 of data/spells.json, already pointing at the `shield_defense_great`
-- sheet. 0061's claim was simply a bad read of the file. This is that one UPDATE, and Greater Defense
-- Shield stops borrowing the lesser shield's cast flash.
--
-- Note the two namespaces do NOT share a key here and are not supposed to: spells.display_id resolves
-- against data/spells.json (the CAST flash) and so takes the spells.json key `great_defense_shield`, while
-- status_effects.display_id resolves against effects.json (the AURA) and so takes the effect id
-- `shield_defense_great`. They are different catalogues that happen to describe the same art.
--
-- ---------------------------------------------------------------------------------------------------
-- WHY UPDATE AND NOT AN UPSERT. Every one of these rows exists - 0061 inserted them and is applied - so
-- there is nothing to insert, and a full-row upsert here would silently re-assert 0061's numbers over any
-- live hand-tuning done since. These four statements touch ONE column each and are keyed on
-- `internal_name` / `spell_name` rather than on ids, because 0060 made spells.id auto-increment and 4.40
-- reseeded them, so an id is no longer a name anyone chose. Each is idempotent by construction: running it
-- twice writes the same value. Nothing else is seeded, and Blizzard's live tuning is not touched.

-- THE AURAS. Three repoints; arrow_protection is absent from this block on purpose (header).
UPDATE status_effects SET display_id = 'shield_defense'
	WHERE internal_name = 'defense_shield';

UPDATE status_effects SET display_id = 'shield_defense_great'
	WHERE internal_name = 'greater_defense_shield';

UPDATE status_effects SET display_id = 'magic_protect'
	WHERE internal_name = 'magic_protection';

-- THE CAST FLASH. data/spells.json:443 has held `great_defense_shield` all along.
UPDATE spells SET display_id = 'great_defense_shield'
	WHERE spell_name = 'greater_defense_shield';
