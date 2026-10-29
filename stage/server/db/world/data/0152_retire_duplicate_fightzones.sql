-- release: 0.4.5-alpha
-- HB-0758: retire the duplicate arenas fightzone2, fightzone3 and fightzone9 (user ruling 2026-10-28: only fightzone1 stays as the
--   arena layout). Their .map files are already retired (0151 points them at fightzone1's file). Joined by internal_name so no id is
--   hard-coded. Order: the rows that name the maps, then the maps; every other table keyed to maps(id) cascades.
-- Cross-schema: this file runs against hb_world only. hb_gamedata.sky_state follows through its ON DELETE CASCADE key. hb_player
--   character_position is NO ACTION; it held 0 rows on these maps when written. A character saved there later would make the
--   maps delete fail loudly (plan risk R9), and moving it is a hb_player job, not one this file can do.
-- Re-running does nothing: the maps are gone, so every statement matches no row.

DELETE `l` FROM `localization` AS `l` WHERE `l`.`key` IN ('map.fightzone2.name', 'map.fightzone3.name', 'map.fightzone9.name');
DELETE `t` FROM `map_creature_limits` AS `t` JOIN `maps` AS `m` ON `m`.`id` = `t`.`map_id` WHERE `m`.`internal_name` IN ('fightzone2', 'fightzone3', 'fightzone9');
DELETE `t` FROM `map_spawn_points` AS `t` JOIN `maps` AS `m` ON `m`.`id` = `t`.`map_id` WHERE `m`.`internal_name` IN ('fightzone2', 'fightzone3', 'fightzone9');
DELETE FROM `maps` WHERE `internal_name` IN ('fightzone2', 'fightzone3', 'fightzone9');
