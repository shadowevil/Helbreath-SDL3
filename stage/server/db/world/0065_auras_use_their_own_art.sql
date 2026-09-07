-- release: 0.1.1-alpha
-- world.db schema v65: the four auras stop sharing one look and go back to the sheets the original drew
-- for them. Defense Shield and Greater Defense Shield take `fire_ring` - the lesser as a BLUE TINT of it -
-- Magic Protection takes `spin_slash`, and Arrow Protection is re-asserted on `summon_swirl`.
--
-- WHY. User, 2026-09-06, after playing all four: "all aura's are using the same spells animation when
-- there are specific effects it needs to use for the representation of the specific status effect."
--
-- ---------------------------------------------------------------------------------------------------
-- THIS FILE REVERSES 0062, AND 0062 WAS MINE AND WAS WRONG. A reader who finds the two in sequence is
-- owed the reason rather than left to conclude someone changed their mind, so it is written here in full.
--
-- 0061 identified these sheets from the 1999 client's CheckActiveAura (Client/Game.cpp:42095) by matching
-- each aura's frame modulus against a sheet with that many frames: 17 -> fire_ring, 15 -> spin_slash,
-- 30 -> summon_swirl. THAT IDENTIFICATION WAS CORRECT and is what this migration restores.
--
-- 0062 repointed three of them at `shield_defense` / `shield_defense_great` / `magic_protect` because a
-- measurement of our own archive found the correct sheets carrying ALL-ZERO pivots, which draw a frame's
-- top-left corner on the foot anchor - down-and-right of the character, and jittering as each frame's
-- size changes. The measurement was true. The CONCLUSION drawn from it was not: an unauthored pivot is a
-- missing asset, not a wrong sheet, and the fix for a missing asset is to author it. 0062 swapped the art
-- to route around the gap and in doing so put every aura on a sheet that was never its own - which is
-- precisely the sameness the user then saw.
--
-- THE PIVOTS HAVE NOW BEEN AUTHORED, so the reason 0062 existed is gone. The client agent recovered
-- `fire_ring` (17 frames) and `spin_slash` (15) from their 1999 paks VERBATIM - no smoothing, no origin
-- shift - having first verified all 32 baked rects against the pak on x/y/w/h, which is the precondition
-- for a pivot to transfer at all (assets.md sect. 3). `summon_swirl` and `magic_protect` had already been
-- recovered the same way. So all four sheets this file names are authored art today, and none of them is
-- the unpivoted art 0062 measured.
--
-- ---------------------------------------------------------------------------------------------------
-- THE TWO SHIELDS SHARE ONE SHEET, DISTINGUISHED ONLY BY COLOUR, AND THAT IS THE ORIGINAL'S OWN ECONOMY.
-- 1999 held both shields on the SAME status bit and drew the same aura for them, which is why 0061 pointed
-- both at `fire_ring` in the first place. What we add is the distinction 1999 could not make: the lesser
-- shield takes `fire_ring_blue`, a NEW effects.json entry authored today that points at the same sheet
-- with a blue colour multiply. It is an alias, not a second sheet.
--
-- A tinted alias needs NO schema, wire or server change, which is why this migration is four UPDATEs and
-- not a new column. The client agent confirmed the mechanism against the file before authoring it: `sheet`
-- is per-entry so two ids may name one sheet, `tint` is a per-entry [r,g,b] multiply, and the client's art
-- map is keyed by effect ID so each alias carries its own tint. There is a production precedent in the
-- same catalogue - `poison` is an alias of confusion_stars with its own tint. The fallback contemplated by
-- the plan (4.43), a tint column on `status_effects` riding the cache row, is therefore NOT taken: it
-- would have been a coordinated schema change to express something the client catalogue already expresses.
--
-- `display_id` REMAINS OPAQUE TO THE SERVER (0061), so `fire_ring_blue` costs the server nothing to carry:
-- it is a TEXT key shipped to the client cache and resolved there. The database does not know it is blue.
--
-- ---------------------------------------------------------------------------------------------------
-- ARROW PROTECTION IS RE-ASSERTED THOUGH IT ALREADY HOLDS THIS VALUE. 0061 seeded it `summon_swirl` and
-- 0062 deliberately left it alone, so the live row is already correct. It is written anyway because this
-- file is the one place the four auras are stated TOGETHER, and a reader comparing this list against the
-- running game should not have to open two earlier migrations to learn that the fourth row was right all
-- along. The statement is a no-op against a correct row and a repair against a wrong one.
--
-- ---------------------------------------------------------------------------------------------------
-- SCOPE: FOUR UPDATES AND NOTHING ELSE.
--
--   The spells' OWN display_id is not touched. `spells.display_id` resolves against data/spells.json and
--   is the CAST FLASH, a different catalogue from the aura's effects.json id (0062 spells out the two
--   namespaces). The user said explicitly that the cast visuals are correct, so nothing in the `spells`
--   table appears below.
--
--   Nothing from 0061 is re-asserted. Every column but `display_id` on these four status rows is left as
--   the live database holds it, and the aim/target/range work from 0064 is untouched.
--
--   Blizzard's live hand-tuning is not touched. No row outside these four `internal_name`s is named.
--
-- UPDATE, NOT UPSERT, following 0062 and 0064. All four rows exist - 0061 inserted them and is applied -
-- so there is nothing to insert, and a full-row upsert would silently re-assert 0061's numbers over live
-- tuning done since. Each statement touches ONE column and is keyed on `internal_name`, never on an id.
-- Each is idempotent by construction: running it twice writes the same value.

-- DEFENSE SHIELD. The blue tint of the shared shield sheet; `fire_ring_blue` is an effects.json alias of
-- `fire_ring` with a colour multiply, not a second sheet.
UPDATE status_effects SET display_id = 'fire_ring_blue'
	WHERE internal_name = 'defense_shield';

-- GREATER DEFENSE SHIELD. The same sheet in its default colouring - 17 frames, matching the original's
-- CheckActiveAura modulus, pivots recovered verbatim from the 1999 pak.
UPDATE status_effects SET display_id = 'fire_ring'
	WHERE internal_name = 'greater_defense_shield';

-- MAGIC PROTECTION. 15 frames, the same recovery.
UPDATE status_effects SET display_id = 'spin_slash'
	WHERE internal_name = 'magic_protection';

-- ARROW PROTECTION. Already correct since 0061; asserted here so all four are stated in one place.
UPDATE status_effects SET display_id = 'summon_swirl'
	WHERE internal_name = 'arrow_protection';
