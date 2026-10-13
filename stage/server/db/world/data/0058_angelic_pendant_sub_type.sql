-- release: 0.3.0-alpha
-- HB-0512: the six angel pendants (items 62..67, 0055) get their own item_sub_type, 30 angelic_pendant
-- (src/shared/game/item.h), so the server can tell them apart from every other neck item.
UPDATE `items` SET `item_sub_type` = 30 WHERE `id` BETWEEN 62 AND 67;
