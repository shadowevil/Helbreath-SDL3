-- release: 0.3.0-alpha
-- HB-0512: two Item Forge proposals of the user's that never reached a migration. Walleye (11) and Red Carp (12) are
-- fish, material_type 8 (were 0); Shoes (36) is item_sub_type 22 shoes (was 4 feet).
UPDATE `items` SET `material_type` = 8 WHERE `id` IN (11, 12);
UPDATE `items` SET `item_sub_type` = 22 WHERE `id` = 36;
