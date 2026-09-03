-- release: 0.0.1-alpha
-- The Aresden town-guard spawns were mis-seeded to the 'Tom' creature (corrected in world.db migration
-- 0025). Any guards already spawned into the live population from those five spawns (creature_spawns
-- 53-57) are stale Toms held in this cache; drop them so the world server re-rolls them from the corrected
-- definition on the next boot - the population top-up refills each spawn to its limit (world_runtime resume
-- path). A fresh database has no such rows, so this is a no-op there.
DELETE FROM spawned_creatures WHERE spawn_id IN (53, 54, 55, 56, 57);
