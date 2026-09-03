-- release: 0.0.1-alpha
-- world.db schema v22: trim both barracks dummies' experience by 25% (a beginner-reward dial-back).
-- 0.75x, rounded: Dummy (id 7) 10-30 -> 8-22, Attack-Dummy (id 8) 20-30 -> 15-22. Hand-authored values, so
-- unaffected by the stat-derived passes; exp is read at kill time, so no gamedata reset is needed.
UPDATE creatures SET experience_min = 8, experience_max = 22 WHERE id = 7;
UPDATE creatures SET experience_min = 15, experience_max = 22 WHERE id = 8;
