-- release: 0.4.0-alpha
-- content sha256: c128ba8a8769c8a0bf41a322f37d7478bded4b64fa5739fb584ce936db5d9b7d
-- content sha256 (name form): 8060e19ab0c4a4be42ce1502551d71522ac725e0f67a72d4a2401395f077c8aa
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0715: states the content hash 0131 could not. 0131 carried `PENDING` (the hash is only known once the file has
-- been proven on a copy), and an applied file is never edited, so the hash the boot check compares lives here. 0131
-- changed the data; this file changes none: the one statement restates the fishing profession's learn cost at the
-- value 0131 already gave it (250), so a run changes nothing and a second one changes nothing.
UPDATE `professions` SET `learn_cost_gold` = 250 WHERE `id` = 3 AND `internal_name` = 'fishing';
