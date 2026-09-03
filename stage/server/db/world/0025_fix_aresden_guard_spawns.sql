-- release: 0.0.1-alpha
-- The Aresden town-guard spawns (creature_spawns 53-57, seeded in 0010) selected their creature by
-- display_id = 14, which is the 'Tom' NPC sprite - not a guard. Three creatures share the guard sprite
-- (display_id 11: Guard-Aresden / Guard-Elvine / Guard-Neutral), so the seed should have picked by name the
-- way the Elvine and neutral guard spawns do. Re-point these five spawns at 'Guard-Aresden' so the town
-- guards render and behave as Aresden guards. (New databases seeded by 0010 still carry the old reference;
-- this corrects both them and any already-running world.)
UPDATE creature_spawns
	SET creature_id = (SELECT id FROM creatures WHERE display_name = 'Guard-Aresden')
	WHERE id IN (53, 54, 55, 56, 57);
