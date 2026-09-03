-- release: 0.0.1-alpha
-- world.db schema v16: the inner barracks rooms (*brk21 / *brk22) drill players against the MOBILE
-- Attack-Dummy, not the passive Dummy. The outer rooms (*brk11 / *brk12) keep the passive Dummy as a still
-- target. The 0010 seed spawned the Dummy (display_id 24, the first creature matching that art) on all four
-- rooms; retarget just the brk21/brk22 spawns to the Attack-Dummy. Keyed by creature name so it is
-- independent of row ids.
UPDATE creature_spawns
SET creature_id = (SELECT id FROM creatures WHERE display_name = 'Attack-Dummy')
WHERE creature_id = (SELECT id FROM creatures WHERE display_name = 'Dummy')
  AND map_id IN (SELECT id FROM maps WHERE internal_name IN ('arebrk21', 'arebrk22', 'elvbrk21', 'elvbrk22'));
