-- release: 0.4.0-alpha
-- content sha256: 9aa71c8eacb053d4578ac6e22a2054f2eafc7fc29ad07fa89a25ebf0117b936c
-- content sha256 (name form): f8ae667a8970e088ae8717c3814b39ed429e37fd35975a91ca007d27ec4af2aa
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0715: states the content hash 0133 could not. 0133 carried only the id-form hash, and an applied file is never
-- edited, so the name-form hash the boot check and the round-trip proof compare lives here. 0133 changed the data;
-- this file changes none: the one statement restates the fishing pole's shop listing at the values 0133 already gave
-- it (sort_order 30), so a run changes nothing and a second one changes nothing.
UPDATE `shop_items` SET `sort_order` = 30 WHERE `id` = 372 AND `shop_id` = 1 AND `item_id` = 13;
