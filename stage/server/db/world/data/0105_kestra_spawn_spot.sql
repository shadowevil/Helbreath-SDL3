-- release: 0.4.0-alpha
-- content sha256: e5a8daaece096e0677667708d15522ac76c7443aa19556aed26b65567241e826
-- content sha256 (name form): e247cb12a8ad4d6925f5c875ed6260d59ad1961167fec9d93399bd7fa073d2d6
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0638 (user, 2026-10-18): Kestra (creature 109) still stood on the placeholder path_guide spot 0102 gave her,
-- (108,77) on 'default'. The spot the user chose for her is the one NPC1 held before 0104 retired it: point
-- (101,61), facing 1 (north_east), one at a time, no range. Respawn delay and active stay as they are.
-- 0104 is applied and append-only. Re-running converges.

UPDATE `creature_spawns` s
	JOIN `maps` m ON m.`id` = s.`map_id`
	SET s.`point_x` = 101, s.`point_y` = 61, s.`facing` = 1, s.`spawn_limit` = 1,
		s.`range_x` = 0, s.`range_y` = 0, s.`range_width` = 0, s.`range_height` = 0
	WHERE s.`creature_id` = 109 AND m.`internal_name` = 'default';
