-- release: 0.0.1-alpha
-- world.db schema v21: trim the Attack-Dummy's experience from 20-50 down to 20-30.
-- Rather than inflate the whole stat-derived roster further to lift wild Slimes (13-28 at the v20 K=6 scale)
-- up to the old 20-50 Attack-Dummy, bring the Attack-Dummy down to meet them. The reward ladder reads: the
-- passive Dummy (10-30) is the easiest thing in the game, the moving Attack-Dummy a touch better (20-30), and
-- the wild Slimes sit right around the same band - a sensible beginner zone. Hand-authored, so it is unaffected
-- by the stat-derived passes; exp is read at kill time, so no gamedata reset is needed.
UPDATE creatures SET experience_min = 20, experience_max = 30 WHERE id = 8;
