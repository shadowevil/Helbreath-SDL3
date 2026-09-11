-- release: 0.1.1-alpha
-- world.db schema v85: THE NINE OUTCOMES 0084 COLLAPSED GO BACK TO DRAWING ONE IMPACT. No column is
-- added, dropped or renamed and no row is created or deleted. This file reaches exactly 9 rows of
-- `spell_outcomes` (one column, `emits_beats`) and 2 rows of `localization`, and section 7 names every
-- one of them.
--
-- 0084 AND 0085 ARE A PAIR, and the second exists because the first lost something the first did not
-- know it was carrying. This is stated plainly rather than left for a later reader to reconstruct: the
-- collapse was specified without asking what happened to `emits_beats` when two rows became one, and
-- this is the correction. Read 0084 first; nothing here makes sense without it.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. WHAT THE USER SAW.
--
-- User, 2026-09-07, on a spell cast in play after 0084 was deployed:
--
--     "The splash appears to show 9 strikes instead of 1"
--
-- ---------------------------------------------------------------------------------------------------
-- 2. WHAT 0084 ACTUALLY DID TO THE PICTURE, WHICH IS NOT WHAT IT SET OUT TO DO.
--
-- Before 0084 each of these nine spells was TWO damage outcomes:
--
--     a DIRECT outcome  - target_entity or target_tile, radius 0, `emits_beats 1`. One tile, so
--                         "one beat per damaged tile" drew exactly ONE beat. This was the picture.
--     a SPLASH outcome  - area_around_target, radius 1, `emits_beats 0`. Nine tiles of damage and
--                         DELIBERATELY UNDRAWN, which is the whole reason mode 0 exists.
--
-- The pair said, between them: damage nine tiles, draw one impact.
--
-- 0084 merged them into one row to carry the new `splash_damage_pct`, and kept the DIRECT row - so the
-- surviving row inherited the direct row's `emits_beats 1` while taking on the splash row's
-- `target = 3, radius = 1`. `emits_beats 1` means ONE BEAT PER DAMAGED TILE. It was harmless on a
-- one-tile row and it is not harmless on a nine-tile one. The merged row now says: damage nine tiles,
-- draw NINE impacts.
--
-- The `emits_beats 0` that made the pair work was carried by the row 0084 deleted, and nothing in that
-- migration moved it onto the survivor. That is the entire fault. The damage is correct; only the
-- picture is wrong.
--
-- WHAT THE PLAYER THEREFORE SEES, and it is worse than nine impacts. A beat is a whole cast of the
-- spell's art, not just its final sprite: `data/spells.json` gives each of these a projectile AND an
-- impact, so nine beats is nine projectiles as well as nine bursts. This is not a new observation -
-- spells.md 4.33a already recorded it in the same words, from the last time this happened:
-- "Energy Bolt drew nine projectiles - one per splash tile." The user is looking at that again.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE FIX, AND WHY IT IS MODE 2 AND NOT MODE 0.
--
-- `emits_beats` has been a three-value presentation mode since 0069:
--
--     0  draw nothing at all          (the outcome still applies IN FULL)
--     1  one beat per damaged tile    - a FIELD of impacts
--     2  exactly ONE beat, at the resolved aim tile - a SINGLE effect
--
-- Mode 2 is what the pre-collapse pair achieved with two rows: the damage covers the whole footprint,
-- the picture is one event at the aim. It is exactly what 0069 introduced the mode FOR, and moving the
-- nine onto it restores the old behaviour without resurrecting the second row.
--
-- MODE 0 WAS CHECKED FOR EACH OF THE NINE AND IS WRONG FOR ALL NINE, for one reason that holds without
-- exception: after the collapse, every one of these nine outcomes is THE ONLY DRAWN OUTCOME ITS SPELL
-- HAS, so mode 0 leaves the spell with no picture whatsoever. Eight of the nine are now their spell's
-- ONLY outcome of any kind. The ninth is Bloody Shock Wave, whose other damage outcome is its corridor
-- (`target 5`) and is ALREADY `emits_beats 0` - so mode 0 on this row would silently make an entire
-- spell invisible while still killing people. That was the specific risk worth checking and the answer
-- is unambiguous.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. MODE 2 IS STILL LIVE FOR THESE ROWS AFTER 4.48, VERIFIED IN THE CODE RATHER THAN ASSUMED.
--
-- 4.48 gave a MULTI-STRIKE outcome "one beat per strike" and made mode 2 meaningless there - the
-- resolver takes the strike beats and records that the mode was ignored ("a volley is not one beat at
-- the aim"). If these nine were multi-strike, this migration would author a value the server discards.
--
-- They are not. `spell_service.h::is_multi_strike` is `strike_count > 1 || scatter_radius > 0`, and all
-- nine rows carry `strike_count 1` and `scatter_radius 0` - read from the live database, not inferred.
-- In `world_runtime::build_spell_schedule` the mode-2 branch is the `else if` immediately after the
-- multi-strike branch, so a single-strike row reaches it. Mode 2 governs all nine.
--
-- The predicate below pins `strike_count = 1` and `scatter_radius = 0` for that reason: it is not
-- padding, it is the condition under which the value being written means anything.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. NO SCHEMA CHANGE IS NEEDED, WHICH IS 0069'S FLOOR PAYING OFF.
--
-- 0069 deliberately landed `CHECK (emits_beats >= 0)` - a floor, not `IN (0, 1, 2)` - and argued that a
-- ceiling "would pay the whole cost of this rewrite and buy a constraint that demands the same rewrite
-- again the day a fourth mode is wanted". The value 2 is already permitted, so this file is nine UPDATEs
-- and no table surgery. Recorded because it is the first time that choice has actually saved anything.
--
-- ---------------------------------------------------------------------------------------------------
-- 6. THE TWO DESCRIPTIONS THE COLLAPSE INVALIDATED AND 0084 DID NOT REWRITE.
--
-- 0084 rewrote five descriptions for the nine spells whose damage footprint it changed (Lightning Bolt,
-- Energy Bolt, Fire Ball, Tremor, Meteor Strike). Two more of the nine gained the same 3x3 splash in
-- that migration and still tell the player they hit one target:
--
--     spell.lightning.description         "Calls the storm down on a single foe for ... damage."
--     spell.lightning_arrow.description   "A shaft of lightning flies straight to one foe, striking ..."
--
-- Both rows now carry `radius 1` and `splash_damage_pct 50`, so both spells damage a 3x3 and neither
-- says so. This is collapse fallout in the same change set, in seed data this file already owns, so it
-- is corrected here rather than left for the next reader to find. The replacements use the voice and
-- the shape 0084 established for the other five - "a pace around them for half as much" - and keep the
-- `{damage_min}` / `{damage_max}` placeholders the tooltip projection fills from the damage outcomes,
-- so no number is written into prose.
--
-- Fire Strike and Bloody Shock Wave are the other two of the nine 0084 did not rewrite, and both were
-- left alone deliberately: "washes out across everything standing near them" and "breaking hardest at
-- the far end" already describe an area correctly.
--
-- ---------------------------------------------------------------------------------------------------
-- 7. EVERY ROW THIS FILE MOVES.
--
-- `spell_outcomes.emits_beats`, 1 -> 2, nine rows, each the spell's only `area_around_target` damage
-- outcome at radius 1:
--
--     energy_bolt o1        fire_ball o1          fire_strike o1
--     lightning o1          lightning_arrow o1    lightning_bolt o1
--     meteor_strike o1      tremor o1             bloody_shock_wave o2
--
-- `localization.text`, two rows: `spell.lightning.description`, `spell.lightning_arrow.description`.
--
-- NOTHING ELSE IN world.db DIFFERS, and that is the acceptance test rather than a claim: apply to a
-- copy, diff every row of every table, and account for each one that moved.
--
-- ---------------------------------------------------------------------------------------------------
-- 8. RE-RUNNABLE BY CONSTRUCTION, AND DELIBERATELY NOT KEYED ON THE OLD VALUE.
--
-- `emits_beats` is absent from the WHERE clause. Keying on `emits_beats = 1` would also make the file a
-- no-op on a second pass, but it would do so by accident of the value it just wrote; omitting it makes
-- the statement plainly idempotent - it sets 2 where 2 already is - and keeps the predicate a
-- description of WHICH ROWS these are rather than of what they happened to hold. The row identity is
-- carried by two independent keys, the same belt-and-braces 0084 used: the explicit nine-name list, and
-- the shape (`kind = 1 AND target = 3 AND radius = 1 AND strike_count = 1 AND scatter_radius = 0`).
--
-- Run against the live world.db at schema 84, that predicate returns EXACTLY the nine rows above and
-- nothing else - not Bloody Shock Wave's corridor (`target 5`), not Blizzard o3 (a different set), not
-- any multi-strike row. Measured, not assumed.
--
-- ---------------------------------------------------------------------------------------------------
-- 9. WHAT THIS FILE DOES NOT TOUCH, NAMED SO THE OMISSIONS READ AS DECISIONS.
--
-- BLIZZARD o3 draws nine beats from the same shape (`area_around_target`, radius 1, `emits_beats 1`)
-- and is NOT changed here. 0084 excluded it from the collapse by name and it has been at mode 1 since
-- long before, so it is not fallout - and unlike the nine, Blizzard already has a picture from its
-- corridor outcome, whose radius-1 union normally covers the aim, so the per-tile beat de-duplication
-- absorbs o3 entirely in the common case. Changing it would change how Blizzard looks, which is the
-- user's call and not a correction. Reported, not fixed.
--
-- CHILL WIND and MASS CHILL WIND are already at mode 2 (0069) and keep `splash_damage_pct 100`: they
-- are a uniform FIELD, not an impact with falloff, and 0084 set that deliberately.
--
-- THE ART GAP IS NOT A DATABASE PROBLEM. With mode 2 these nine draw one impact over a nine-tile
-- damage box, and for six of them (`energy_bolt`, `fire_ball`, `lightning`, `lightning_arrow`,
-- `lightning_bolt`, `meteor_strike`) the authored impact has no positional spread at all, so eight
-- damaged tiles are never drawn on. Three already cover their footprint in the art - Fire Strike's
-- five-tile `position.tiles` cross, Tremor's fourteen scattered footprints, Bloody Shock Wave's seven
-- `along_path` ripples. Under spells.md 4.33a the ART is the specification for the LOOK, so closing
-- that gap is an edit to `data/spells.json`, not to this table. Reported to the PM; no row here.

-- ---------------------------------------------------------------------------------------------------
-- THE NINE OUTCOMES. Sections 3, 4 and 8.

UPDATE spell_outcomes
SET emits_beats = 2
WHERE set_id IN (SELECT outcome_set_id FROM spells WHERE spell_name IN (
		'energy_bolt', 'fire_ball', 'fire_strike', 'lightning', 'lightning_arrow',
		'lightning_bolt', 'meteor_strike', 'tremor', 'bloody_shock_wave'))
  AND kind = 1
  AND target = 3
  AND radius = 1
  AND strike_count = 1
  AND scatter_radius = 0;

-- ---------------------------------------------------------------------------------------------------
-- THE TWO DESCRIPTIONS. Section 6.

UPDATE localization
SET text = 'Calls the storm down on a single foe for {damage_min} to {damage_max} damage, and the discharge earths itself a pace around them for half as much.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.lightning.description';

UPDATE localization
SET text = 'A shaft of lightning flies straight to one foe for {damage_min} to {damage_max} damage, and everything a pace around them takes half as much.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.lightning_arrow.description';
