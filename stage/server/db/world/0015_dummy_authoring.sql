-- release: 0.0.1-alpha
-- world.db schema v15: finish authoring the two barracks practice dummies.
-- Both were translated as Neutral (faction 1) with zero defense. Corrections:
--  * faction -> 2 (Enemy): a training target should be freely attackable (a Neutral needs a Ctrl-held swing).
--  * a little defense (5): not much - just so they are not utter paper - but enough to read as a real target.
--  * exp is HAND-AUTHORED (a deliberate beginner-leveling reward), NOT stat-derived, so it survives any later
--    stat-derived pass: the passive Dummy pays 10-30, the Attack-Dummy 20-50.
-- Dummy (id 7): stays still and silent - no damage, no wander, not aggressive (unchanged) - a pure target.
UPDATE creatures SET faction = 2, defense_min = 5, defense_max = 5, experience_min = 10, experience_max = 30 WHERE id = 7;
-- Attack-Dummy (id 8): the mobile version - it now roams (wander 5) and fights back when struck (the 1-3
-- strike landed in v13). Left non-aggressive, so it wanders + retaliates rather than hunting beginners.
UPDATE creatures SET faction = 2, defense_min = 5, defense_max = 5, experience_min = 20, experience_max = 50, wander_distance = 5 WHERE id = 8;
