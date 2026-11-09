-- release: 0.4.5-alpha
-- content sha256: 7d5236e187dd9e9dac12a8d11e3733d3bbafcd1b6b6fa0ba461bc595d9925633
-- HB-0839: the coloured dyes leave the shops. Marta (shop 1) stops selling items 116-130 (shop_items 354-368); their cost rows
--   follow by cascade. The colour-clearing dye (item 131, shop_items 369) stays on sale. The dyes are now brewed from flowers (0224).
-- New magic values: none.
DELETE FROM `shop_items` WHERE `shop_id` = 1 AND `item_id` BETWEEN 116 AND 130 AND `id` BETWEEN 354 AND 368;
