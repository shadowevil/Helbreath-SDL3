-- release: 0.0.1-alpha
-- world.db schema v13: give the Attack-Dummy its bite.
-- The roster seed (0009) translated BOTH practice dummies with 0 damage. That is correct for the passive
-- Dummy (creature id 7) - a harmless target beginners level on in the barracks - but wrong for the
-- Attack-Dummy (id 8), which is the moving, fighting version and should actually hit. Restore its strike to
-- 1-3. Done as a deviation migration (not a 0009 hand-edit) since the seed is generator-owned.
UPDATE creatures SET damage_min = 1, damage_max = 3 WHERE id = 8;
