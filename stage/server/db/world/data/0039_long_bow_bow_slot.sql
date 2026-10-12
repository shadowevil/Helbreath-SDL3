-- release: 0.2.0-alpha
-- content sha256: f444ef75a69ad3bc0723d0e9e3c460febe5a0a8e8df5c43a2f4359463a4dca24
-- content sha256 (name form): dfec135a7cf6779f824026fab3bd088a5a00401ee409218ace357d78d808dde9
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0460: equip_position gains code 13 = bow (held in the left hand, occupies both hands). The Long Bow (item 17)
-- moves off the two-handed slot 9 onto it - user, 2026-10-11.
UPDATE `items` SET `equip_position` = 13 WHERE `id` = 17;
