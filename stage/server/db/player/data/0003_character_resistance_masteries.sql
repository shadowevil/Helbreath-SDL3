-- release: 0.3.0-alpha
-- HB-0489: the schema arrives from the model (player_model.cpp, character_masteries, new and empty). Every existing
-- character gets what a new one is given at creation: the six resistance masteries (world masteries 10-15, start_mastery
-- 5). The ids are stated rather than read from the world schema, whose name differs per channel and verify run. New
-- characters get theirs from the server at creation.
INSERT INTO `character_masteries` (`character_id`, `mastery_id`, `mastery`, `progress`)
SELECT c.`id`, s.`mastery_id`, 5, 0
FROM `characters` c
CROSS JOIN (VALUES ROW(10), ROW(11), ROW(12), ROW(13), ROW(14), ROW(15)) AS s (`mastery_id`);
