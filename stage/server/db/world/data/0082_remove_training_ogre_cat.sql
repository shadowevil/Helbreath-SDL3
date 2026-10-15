-- release: 0.3.1-alpha
-- content sha256: 692597fa95d5c47efbb6db4f90351694a02e3e637d4994f6b98a8c73a4a6f1d8
-- content sha256 (name form): c4c3bb247e7bb4c2265c1a9a6925d0d62577f1e616f4fcca3a6953a3fb0bd85e
-- HB-0583: the Training Ogre (creature 104, 0080) and the Training Cat (creature 105, 0081) were a test of
-- the Ogre and Cat art; both leave the world content, with their name rows. They are matched by
-- internal_name, not by id. The Training Dummy (101), the 1999 ogre (23) and cat (3), and 0081's mailbox
-- removal stay. Every key into creatures is cleared first: spell_outcomes is NO ACTION and would refuse the
-- delete; creature_spawns, map_random_spawn_members, npc_greetings and npc_offerings cascade, and are
-- deleted here too so the intent reads in one place; gamedata's spawned_creatures goes by its cascade (X11).
-- Re-running converges (deletes only).

DELETE o FROM `spell_outcomes` o
	JOIN `creatures` c ON c.`id` = o.`creature_id`
	WHERE c.`internal_name` IN ('training_ogre', 'training_cat');

DELETE s FROM `creature_spawns` s
	JOIN `creatures` c ON c.`id` = s.`creature_id`
	WHERE c.`internal_name` IN ('training_ogre', 'training_cat');

DELETE m FROM `map_random_spawn_members` m
	JOIN `creatures` c ON c.`id` = m.`creature_id`
	WHERE c.`internal_name` IN ('training_ogre', 'training_cat');

DELETE g FROM `npc_greetings` g
	JOIN `creatures` c ON c.`id` = g.`creature_id`
	WHERE c.`internal_name` IN ('training_ogre', 'training_cat');

DELETE n FROM `npc_offerings` n
	JOIN `creatures` c ON c.`id` = n.`creature_id`
	WHERE c.`internal_name` IN ('training_ogre', 'training_cat');

DELETE FROM `creatures` WHERE `internal_name` IN ('training_ogre', 'training_cat');

DELETE FROM `localization` WHERE `key` IN ('creature.training_ogre.name', 'creature.training_cat.name');
