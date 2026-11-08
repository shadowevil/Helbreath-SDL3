-- release: 0.4.5-alpha
-- HB-0897 (warehouse order): player_items.stored_at arrives from the model (player_model.cpp), NULL on every row. A row
--   already in storage (location 2) takes its last_updated as the time it was stored, so the warehouse's
--   ORDER BY stored_at, guid has a value to sort by; the guid breaks ties. Rows outside storage keep NULL (the model's
--   CHECK refuses a stored_at anywhere else).
-- Re-running converges: only a stored row still without a stored_at is touched.

UPDATE `player_items` SET `stored_at` = `last_updated` WHERE `location` = 2 AND `stored_at` IS NULL;
