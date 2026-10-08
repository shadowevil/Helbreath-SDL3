-- release: 0.2.0-alpha
-- content sha256: efb3d3bc10fa15b94de50775e381309da3c53f8db64d748a258718b178148cca
-- content sha256 (name form): 5596f5e2f75b0c19f9fea1e4d818af25caada4cabfb4126011d07f08befd5790
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0413: creature 35 `barlog` becomes `dragon` (user ruling 2026-10-08: "barlog => dragon ... change from barlog to dragon
-- and the localization to Dragon"). The id stays 35, so its one creature_spawns row and every other reference (all by id)
-- hold; only the lookup name and its enUS name change. Its display_id (60) is untouched: the art and sounds are keyed by the
-- display, not by this name. The localization key follows the internal name (`creature.<internal_name>.name`), so the old
-- `creature.barlog.name` row goes and `creature.dragon.name` = 'Dragon' replaces it. There was no description row for it.
UPDATE `creatures` SET `internal_name` = 'dragon' WHERE `id` = 35;

DELETE FROM `localization` WHERE `key` = 'creature.barlog.name';

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.dragon.name', 'enUS', 'Dragon')
AS new ON DUPLICATE KEY UPDATE `key` = new.`key`, `locale` = new.`locale`, `text` = new.`text`;
