-- release: 0.4.0-alpha
-- content sha256: 7184893bd0b62c01704972775acea20cafcd67e8d8a5e5dc51628d557fe87bef
-- content sha256 (name form): e5809b62a4cf3e3f1992d696c0e63852dce6d54f6003a203a5c34d2421e8ecd0
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0678: states the content hash 0126 could not. 0125 and 0126 both carried `PENDING` (the hash is only known once
-- the file has been proven on a copy), and an applied file is never edited, so the hash the boot check compares lives
-- here. 0125 and 0126 changed the data; this file changes none: the one statement restates the /teleport command's
-- role level at the value 0126 already gave it (50), so a run changes nothing and a second one changes nothing.
UPDATE `chat_commands` SET `role_level` = 50 WHERE `id` = 10 AND `invoker` = 'teleport';
