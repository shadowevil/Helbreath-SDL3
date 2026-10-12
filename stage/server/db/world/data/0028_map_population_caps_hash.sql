-- release: 0.2.0-alpha
-- content sha256: 940a702ecdbc6cc15c8789cc8c2ab1978dd8cc4bf967bfad557a71f34df418ea
-- content sha256 (name form): cf35c26e08502313b6ba6458d71c3b0c38befef902ad4c624aa8d39dcda71e19
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0416: states the content hash 0027 could not. 0027 was applied to the DEV hb_world while its header still read
-- `PENDING` (the hash was only known once the file had been proven on a copy), and an applied file is never edited, so the
-- hash the boot check compares lives here. 0027 changed the data; this file changes none: the one statement restates
-- aresden's random cap at the value 0027 already gave it (396), so a run changes nothing and a second one changes nothing.
UPDATE `map_random_spawn_rules` SET `spawn_limit` = 396 WHERE `map_id` = (SELECT `id` FROM `maps` WHERE `internal_name` = 'aresden');
