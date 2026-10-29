-- release: 0.4.5-alpha
-- HB-0770 (combat stats): the model gains items.block_chance (a shield's block % at Shield mastery 100, before bonuses,
--   CHECK 0..100, default 0). Each shield's value is round(1999 value1 x 20 / 35), so the tower shield (35) reaches the 20%
--   base cap: wooden 5, leather 6, targe 7, scooter 9, blonde 10, iron 13, kite 15, heater 17, tower 20 (derived; balance unverified).
-- chain_hose (103) is leggings (item_sub_type 6) but sat in the body slot (equip_position 2); the hit-location roll reads the
--   slot, so it moves to pants (4), the legs location. player 0007 moves worn copies to the bag first-run-safe.
-- Ids are stated, as the earlier item migrations do. Re-running converges (plain UPDATEs to fixed values).

UPDATE `items` SET `block_chance` = 5 WHERE `id` = 8;
UPDATE `items` SET `block_chance` = 6 WHERE `id` = 80;
UPDATE `items` SET `block_chance` = 7 WHERE `id` = 81;
UPDATE `items` SET `block_chance` = 9 WHERE `id` = 82;
UPDATE `items` SET `block_chance` = 10 WHERE `id` = 83;
UPDATE `items` SET `block_chance` = 13 WHERE `id` = 84;
UPDATE `items` SET `block_chance` = 15 WHERE `id` = 85;
UPDATE `items` SET `block_chance` = 17 WHERE `id` = 86;
UPDATE `items` SET `block_chance` = 20 WHERE `id` = 87;

UPDATE `items` SET `equip_position` = 4 WHERE `id` = 103;
