-- release: 0.3.0-alpha
-- HB-0514: Boots (37) moves from item_sub_type 4 feet to its own sub-type, 31 boots (src/shared/game/item.h), as
-- Shoes did to 22 in 0059.
UPDATE `items` SET `item_sub_type` = 31 WHERE `id` = 37;
