-- release: 0.4.0-alpha
-- content sha256: aa2b6c8a2cf07e862d5c0a4362858b11cb39d033bada53fb9dd0d8398afb8c49
-- content sha256 (name form): 5ded214aec86eb79a0b458b84690f5ba3a2ec2d0aecda6172184018ec8783f62
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0638 follow-up (user, 2026-10-18): Kestra IS the beginner path guide. The placeholder path_guide (creature 109,
-- 0102) takes the fara art (display 87, NPC1's) and her name; its HB-0629 path offering (kind 8), greeting and
-- spawn on 'default' at (108,77) are kept. It stays a keeper: neutral faction 1, invulnerable 1, interactable 1.
-- Creatures carry a title line, 'creature.<internal>.role' (loc_creature), drawn under the name in the NPC
-- dialogue bar, so the user's "Kestra, The Guide" is name "Kestra" + role "The Guide". Full name Kestra Emberlyn
-- is lore, not data.
-- internal_name path_guide -> kestra: nothing keys on the creature's internal name but its creature.*.name/.role
-- rows (the offering, greeting and spawn hold creature_id 109), so both rows move. The greeting's own internal
-- name and the dialogue.path_guide_* keys are dialogue content, not the creature's, and stay.
-- NPC1 (creature 110, 0103's smoke test) is retired the way 0090 retired dire_wolf: its spawn, then the creature,
-- then its name row. It holds no outcome, greeting, offering or random-spawn row. 0103 is applied and append-only.
-- Re-running converges.

UPDATE `creatures` SET `display_id` = 87, `internal_name` = 'kestra', `faction` = 1, `invulnerable` = 1, `interactable` = 1
	WHERE `id` = 109;

DELETE FROM `localization` WHERE `key` IN ('creature.path_guide.name', 'creature.path_guide.role', 'creature.npc1.name');

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.kestra.name', 'enUS', 'Kestra'),
	('creature.kestra.role', 'enUS', 'The Guide')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;

DELETE s FROM `creature_spawns` s
	JOIN `creatures` c ON c.`id` = s.`creature_id`
	WHERE c.`internal_name` = 'npc1';

DELETE FROM `creatures` WHERE `internal_name` = 'npc1';
