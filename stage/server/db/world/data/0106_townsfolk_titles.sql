-- release: 0.4.0-alpha
-- content sha256: 4d928a8eed8eb9d4a3a1ae24eb7a27336c2afff78ce80959a6bf1cda0479784b
-- content sha256 (name form): cabc6dc86b1392ee444bb904af4be1532f7de5e2d47c9f8816a079cd6d1a8fa9
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0638 (user, 2026-10-18): three named townsfolk had no title line, 'creature.<internal>.role' (loc_creature),
-- under their name in the NPC panel. The user OK'd giving them one: Mc-Gaffin (creature 57) a Townsman, Perry (58)
-- a Water Carrier, Devlin (59) a Wandering Pilgrim. Same key form as the titled NPCs (0017, 0104).
-- Re-running converges.

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.mcgaffin.role', 'enUS', 'Townsman'),
	('creature.perry.role', 'enUS', 'Water Carrier'),
	('creature.devlin.role', 'enUS', 'Wandering Pilgrim')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
