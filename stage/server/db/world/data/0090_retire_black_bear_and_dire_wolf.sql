-- release: 0.3.1-alpha
-- content sha256: 9ae319cc2b6c01005d8e31f78749863f6628ba56c66c4e48457cebcbf5983b1e
-- content sha256 (name form): 25205e78e935bc97542ccb7a5aca94db281d78d9c854bb7e06c2d4f67482271d
-- HB-0598: the Black Bear (creature 106) and the Dire Wolf (creature 109), added by 0085, leave the world content,
-- with their name rows. 0085's Black Cat (107), Black Widow Spider (108) and the /spawn command stay. Matched by
-- internal_name, not by id. 0085 gave them no spawn, loot, greeting, offering or outcome row, but every key into
-- creatures is cleared first, as 0082 did: spell_outcomes is NO ACTION and would refuse the delete; creature_spawns,
-- map_random_spawn_members, npc_greetings and npc_offerings cascade; gamedata's spawned_creatures (GM /spawn
-- copies) goes by its cascade (X11). Re-running converges (deletes only).

DELETE o FROM `spell_outcomes` o
	JOIN `creatures` c ON c.`id` = o.`creature_id`
	WHERE c.`internal_name` IN ('black_bear', 'dire_wolf');

DELETE s FROM `creature_spawns` s
	JOIN `creatures` c ON c.`id` = s.`creature_id`
	WHERE c.`internal_name` IN ('black_bear', 'dire_wolf');

DELETE m FROM `map_random_spawn_members` m
	JOIN `creatures` c ON c.`id` = m.`creature_id`
	WHERE c.`internal_name` IN ('black_bear', 'dire_wolf');

DELETE g FROM `npc_greetings` g
	JOIN `creatures` c ON c.`id` = g.`creature_id`
	WHERE c.`internal_name` IN ('black_bear', 'dire_wolf');

DELETE n FROM `npc_offerings` n
	JOIN `creatures` c ON c.`id` = n.`creature_id`
	WHERE c.`internal_name` IN ('black_bear', 'dire_wolf');

DELETE FROM `creatures` WHERE `internal_name` IN ('black_bear', 'dire_wolf');

DELETE FROM `localization` WHERE `key` IN ('creature.black_bear.name', 'creature.dire_wolf.name');
