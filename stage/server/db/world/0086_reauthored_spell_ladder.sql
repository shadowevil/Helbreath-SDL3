-- release: 0.1.1-alpha
-- world.db schema v86: THE INT LADDER AND THE BOOK PAGES, RE-AUTHORED BY HAND. Every one of the 34
-- seeded spells gets its `required_int` and its `circle` restated from a table the user wrote. Nothing
-- else in `spells` moves - not one mana cost, cast time, range, area or permission column - so the diff
-- of this file against the live rows is exactly two columns wide.
--
-- WHY. User, 2026-09-07 (relayed by the PM):
--
--     "We would want to re-author int requirements entirely since we are doing a remake not a faithful
--      recreation."
--
-- and, on the findings of the logic check that followed:
--
--     "Lets make the changes, and we can tweak after."
--
-- So this is not a correction of the 1999 numbers, it is a REPLACEMENT of them. The old `required_int`
-- values came straight out of Magic.cfg's ReqInt column, and 0060's `circle` was a quantile banding
-- computed OVER those values. Once the INTs are re-authored the banding has no basis left to stand on -
-- it was a function of data that no longer exists - which is why both columns move together in one file
-- rather than the circles being left as a derived artefact of numbers that have been thrown away.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. SCOPE: THE 34 SPELLS THAT EXIST. The user's table covers 64. The other 30 are NOT seeded here.
--
-- A spell is only in this file if it is already a row in `spells` today. The remaining 30 in the user's
-- spec need resolvers or mechanics that are not built - `drain_pool`, `teleport`, summons, illusions,
-- persistent fields - and seeding an INT requirement for a spell that does not exist would put a row in
-- the book that can be learnt and never cast. That is the bug-0018 shape: authored content with nothing
-- behind it, indistinguishable from a bug once someone tries it.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. NO LIVE CHARACTER LOSES A SPELL IT HAS ALREADY LEARNT. Checked against the rows, not assumed.
--
-- Castability is DERIVED as `learned AND characters.intelligence >= required_int` and is never stored
-- (0055, spells.md 4.17), so raising a `required_int` can silently take a spell away from someone who
-- already owns it. Five spells go UP here:
--
--     stamina_recovery        20 -> 22        great_stamina_recovery  30 -> 32
--     great_heal              28 -> 30        magic_protection        32 -> 36
--     mass_lightning_arrow    53 -> 60
--
-- Every one of the 69 `character_spells` rows in the live player.db was joined against its owner's
-- intelligence and tested for `INT >= old AND INT < new`. ZERO characters fall in any of the five
-- windows: the live INT values are 200 (x2), 50 (x1), 12 (x8), 11 (x1) and 10 (x15), and none of them
-- sits inside 20-21, 28-29, 30-31, 32-35 or 53-59. Nobody is affected. The check is recorded here
-- because it is the one hazard this file carries and it must be re-run, not re-assumed, if the numbers
-- are tweaked later.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE CIRCLES ARE THE USER'S OWN GROUPING, NOT A RE-DERIVED BANDING.
--
-- Nine spells change page. The shape of the new book is 3/3/5/5/4/4/3/4/2/1 across circles 0-9, which
-- is flatter at the top than the quantile banding produced (it put four spells on circle 8 and three on
-- 9) and reads as a book rather than as a histogram. Blizzard moves UP to 9 and is alone there, which is
-- the one placement the old banding got visibly wrong: it is the highest-INT spell in the catalogue at
-- 195 and it sat on the same page as Cancellation at 135.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. WHAT IS DELIBERATELY NOT HERE.
--
--   mana_cost         The user's table does not mention mana. Leaving it means the costs still track the
--                     OLD ladder, so a few now sit oddly against their new INT (Mass Fire Strike costs
--                     80 at INT 75; Mass Chill Wind costs 90 at INT 77). That is a tweak to make with
--                     numbers in front of you, not a value to invent inside a migration.
--   magnitudes        0087.
--   status durations  0088.
--   descriptions      0089.
--
-- 5. RE-RUNNABLE. Every statement is a keyed UPDATE that sets an absolute value, so a second application
-- writes the same bytes and the file converges from any starting state.

-- ---------------------------------------------------------------------------------------------------
-- CIRCLE 0. required_int, circle.

UPDATE spells SET required_int =  12, circle = 0 WHERE spell_name = 'magic_missile';           -- was 18, 0
UPDATE spells SET required_int =  12, circle = 0 WHERE spell_name = 'create_food';             -- was 18, 0
UPDATE spells SET required_int =  12, circle = 0 WHERE spell_name = 'heal';                    -- was 20, 0

-- CIRCLE 1.
UPDATE spells SET required_int =  24, circle = 1 WHERE spell_name = 'energy_bolt';             -- was 24, 1
UPDATE spells SET required_int =  22, circle = 1 WHERE spell_name = 'stamina_recovery';        -- was 20, 0
UPDATE spells SET required_int =  26, circle = 1 WHERE spell_name = 'defense_shield';          -- was 26, 1

-- CIRCLE 2.
UPDATE spells SET required_int =  26, circle = 2 WHERE spell_name = 'fire_ball';               -- was 26, 1
UPDATE spells SET required_int =  30, circle = 2 WHERE spell_name = 'great_heal';              -- was 28, 2
UPDATE spells SET required_int =  20, circle = 2 WHERE spell_name = 'arrow_protection';        -- was 20, 0
UPDATE spells SET required_int =  29, circle = 2 WHERE spell_name = 'poison';                  -- was 29, 2
UPDATE spells SET required_int =  32, circle = 2 WHERE spell_name = 'great_stamina_recovery';  -- was 30, 2

-- CIRCLE 3.
UPDATE spells SET required_int =  34, circle = 3 WHERE spell_name = 'fire_strike';             -- was 34, 3
UPDATE spells SET required_int =  36, circle = 3 WHERE spell_name = 'magic_protection';        -- was 32, 3
UPDATE spells SET required_int =  35, circle = 3 WHERE spell_name = 'cure';                    -- was 35, 3
UPDATE spells SET required_int =  38, circle = 3 WHERE spell_name = 'lightning_arrow';         -- was 38, 3
UPDATE spells SET required_int =  33, circle = 3 WHERE spell_name = 'tremor';                  -- was 33, 3

-- CIRCLE 4.
UPDATE spells SET required_int =  46, circle = 4 WHERE spell_name = 'lightning';               -- was 47, 4
UPDATE spells SET required_int =  46, circle = 4 WHERE spell_name = 'greater_defense_shield';  -- was 46, 4
UPDATE spells SET required_int =  48, circle = 4 WHERE spell_name = 'chill_wind';              -- was 50, 5
UPDATE spells SET required_int =  45, circle = 4 WHERE spell_name = 'triple_energy_bolt';      -- was 45, 4

-- CIRCLE 5.
UPDATE spells SET required_int =  50, circle = 5 WHERE spell_name = 'lightning_bolt';          -- was 58, 5
UPDATE spells SET required_int =  52, circle = 5 WHERE spell_name = 'mass_poison';             -- was 52, 5
UPDATE spells SET required_int =  60, circle = 5 WHERE spell_name = 'mass_lightning_arrow';    -- was 53, 5
UPDATE spells SET required_int =  60, circle = 5 WHERE spell_name = 'ice_strike';              -- was 60, 6

-- CIRCLE 6.
UPDATE spells SET required_int =  67, circle = 6 WHERE spell_name = 'energy_strike';           -- was 67, 6
UPDATE spells SET required_int =  75, circle = 6 WHERE spell_name = 'mass_fire_strike';        -- was 85, 6
UPDATE spells SET required_int =  77, circle = 6 WHERE spell_name = 'mass_chill_wind';         -- was 93, 7

-- CIRCLE 7.
UPDATE spells SET required_int = 105, circle = 7 WHERE spell_name = 'bloody_shock_wave';       -- was 105, 7
UPDATE spells SET required_int = 118, circle = 7 WHERE spell_name = 'mass_ice_strike';         -- was 133, 8
UPDATE spells SET required_int = 123, circle = 7 WHERE spell_name = 'lightning_strike';        -- was 123, 7
UPDATE spells SET required_int = 135, circle = 7 WHERE spell_name = 'cancellation';            -- was 135, 8

-- CIRCLE 8.
UPDATE spells SET required_int = 160, circle = 8 WHERE spell_name = 'meteor_strike';           -- was 169, 9
UPDATE spells SET required_int = 166, circle = 8 WHERE spell_name = 'mass_magic_missile';      -- was 185, 9

-- CIRCLE 9. Alone on the page, and the only spell in the catalogue above INT 166.
UPDATE spells SET required_int = 195, circle = 9 WHERE spell_name = 'blizzard';                -- was 195, 8
