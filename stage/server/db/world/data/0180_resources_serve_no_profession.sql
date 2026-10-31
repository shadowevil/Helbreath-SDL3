-- release: 0.4.5-alpha
-- HB-0811 (user, 2026-10-31: "The gems are supposed to be in their own type/subtype as they will be used for crafting and
--   socketing"): the gems already ARE their own type (item_type 6 resource, item_sub_type 34 gem), but items.profession_id
--   was filled on resources as well, and the client tooltip names any non-NULL profession_id as a "Tool | <profession>" row. So an
--   Amethyst read "Tool | Mining", and raw meat, fish, logs and planks read "Tool | Cooking" / "Tool | Wood Gathering".
--   items.profession_id is for what SERVES a profession (a pick axe, a hatchet, a fishing pole, a cooking kit), never for what a
--   profession yields or consumes. Nothing reads it for these rows: mining and logging match on the gameobject resource rule,
--   fishing and placement check only the rod and the kit, and recipes name their own profession and inputs by item id.
-- Sets profession_id to NULL (none) on: gems 157-186 (resource / gem, profession 1), raw and cooked food 135-155 (resource or
--   consumable / food, profession 2), tree_log 194 and wood_plank 195 (resource / log or plank, profession 4). Each UPDATE
--   is guarded on the id AND the current type, sub-type and profession, so a re-run changes nothing.
-- Untouched: pick_axe 14, hatchet 5, fishing_pole 13, cooking_kit 156 - the tools and the station keep their profession.

UPDATE `items` SET `profession_id` = NULL
WHERE `id` BETWEEN 157 AND 186 AND `item_type` = 6 AND `item_sub_type` = 34 AND `profession_id` = 1;

UPDATE `items` SET `profession_id` = NULL
WHERE `id` BETWEEN 135 AND 155 AND `item_type` IN (3, 6) AND `item_sub_type` = 7 AND `profession_id` = 2;

UPDATE `items` SET `profession_id` = NULL
WHERE `id` = 194 AND `item_type` = 6 AND `item_sub_type` = 36 AND `profession_id` = 4;

UPDATE `items` SET `profession_id` = NULL
WHERE `id` = 195 AND `item_type` = 6 AND `item_sub_type` = 37 AND `profession_id` = 4;
