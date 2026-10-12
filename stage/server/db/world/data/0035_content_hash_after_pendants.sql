-- release: 0.2.0-alpha
-- content sha256: 5207239d44736c9df91409c9cac3b976bc3d8d48d790127238752de70fc36e25
-- content sha256 (name form): c06e37bfc5a7e4f60e40bb54e2203166efdc3a347e18213660c5ae09696d9eca
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0421: 0033 and 0034 shipped without the content hash header HB-0331 asks for, and both are already applied, so
-- adding the line to either would change its bytes and Schemata would refuse it at boot. This file carries the hash
-- after 0034 instead and changes no row: item_effects ids start at 1, so the update below matches nothing.
UPDATE `item_effects` SET `cooldown_ms` = `cooldown_ms` WHERE `id` = 0;
