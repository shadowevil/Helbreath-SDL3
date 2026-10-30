-- release: 0.4.5-alpha
-- HB-0775 round 2 (item requirements): the model gains items.required_vit / required_int / required_mag (0 = no requirement).
--   Melee full swing: required_str = the 1999 attack speed x 13 (contract sect. 6), replacing the 0163 values; dagger 0. Hatchet
--   keeps its 0163 value; pick_axe goes to 0.
--   Magic wands (all worn in the right hand, equip_position 8): the 0163 required_spi moves to required_mag, required_spi = 0,
--   required_str = 14. primitive_battle_staff (two-handed) has no requirement at all.
-- Each UPDATE is keyed by id and guarded on item_name. Re-running converges (plain UPDATEs to fixed values).

UPDATE `items` SET `required_str` = 0 WHERE `id` = 2 AND `item_name` = 'dagger';
UPDATE `items` SET `required_str` = 26 WHERE `id` = 3 AND `item_name` = 'short_sword';
UPDATE `items` SET `required_str` = 78 WHERE `id` = 4 AND `item_name` = 'long_sword';
UPDATE `items` SET `required_str` = 156 WHERE `id` = 40 AND `item_name` = 'hammer';
UPDATE `items` SET `required_str` = 169 WHERE `id` = 60 AND `item_name` = 'battle_axe';
UPDATE `items` SET `required_str` = 39 WHERE `id` = 61 AND `item_name` = 'rapier';
UPDATE `items` SET `required_str` = 65 WHERE `id` = 71 AND `item_name` = 'saber';
UPDATE `items` SET `required_str` = 78 WHERE `id` = 72 AND `item_name` = 'scimitar';
UPDATE `items` SET `required_str` = 78 WHERE `id` = 73 AND `item_name` = 'falchion';
UPDATE `items` SET `required_str` = 78 WHERE `id` = 74 AND `item_name` = 'broadsword';
UPDATE `items` SET `required_str` = 78 WHERE `id` = 75 AND `item_name` = 'bastard_sword';
UPDATE `items` SET `required_str` = 91 WHERE `id` = 76 AND `item_name` = 'claymore';
UPDATE `items` SET `required_str` = 104 WHERE `id` = 77 AND `item_name` = 'greatsword';
UPDATE `items` SET `required_str` = 130 WHERE `id` = 78 AND `item_name` = 'flameburge';
UPDATE `items` SET `required_str` = 156 WHERE `id` = 79 AND `item_name` = 'giant_sword';
UPDATE `items` SET `required_str` = 52 WHERE `id` = 88 AND `item_name` = 'saxon_axe';
UPDATE `items` SET `required_str` = 65 WHERE `id` = 89 AND `item_name` = 'double_edged_axe';
UPDATE `items` SET `required_str` = 104 WHERE `id` = 90 AND `item_name` = 'war_axe';
UPDATE `items` SET `required_str` = 78 WHERE `id` = 91 AND `item_name` = 'golden_axe';
UPDATE `items` SET `required_str` = 130 WHERE `id` = 95 AND `item_name` = 'dark_knight_giant_sword';
UPDATE `items` SET `required_str` = 104 WHERE `id` = 96 AND `item_name` = 'dark_knight_master_sword';
-- pick_axe is a tool: its 0163 str of 10 never applies (10 is the stat base), contract sect. 6 says 0.
UPDATE `items` SET `required_str` = 0 WHERE `id` = 14 AND `item_name` = 'pick_axe';
UPDATE `items` SET `required_str` = 14, `required_mag` = 15, `required_spi` = 0 WHERE `id` = 15 AND `item_name` = 'magic_wand';
UPDATE `items` SET `required_str` = 14, `required_mag` = 20, `required_spi` = 0 WHERE `id` = 97 AND `item_name` = 'advanced_magic_wand';
UPDATE `items` SET `required_str` = 14, `required_mag` = 60, `required_spi` = 0 WHERE `id` = 98 AND `item_name` = 'dark_mage_magic_wand';
UPDATE `items` SET `required_str` = 14, `required_mag` = 10, `required_spi` = 0 WHERE `id` = 99 AND `item_name` = 'dark_mage_master_wand';
UPDATE `items` SET `required_str` = 14, `required_mag` = 25, `required_spi` = 0 WHERE `id` = 112 AND `item_name` = 'advanced_magic_wand_ms20';
UPDATE `items` SET `required_str` = 14, `required_mag` = 20, `required_spi` = 0 WHERE `id` = 113 AND `item_name` = 'advanced_magic_wand_ms30';
UPDATE `items` SET `required_str` = 14, `required_mag` = 20, `required_spi` = 0 WHERE `id` = 114 AND `item_name` = 'magic_wand_ms10';
UPDATE `items` SET `required_str` = 14, `required_mag` = 50, `required_spi` = 0 WHERE `id` = 134 AND `item_name` = 'staff_of_resurrection';
UPDATE `items` SET `required_level` = 0, `required_str` = 0, `required_vit` = 0, `required_dex` = 0, `required_int` = 0, `required_mag` = 0, `required_spi` = 0, `required_agi` = 0 WHERE `id` = 133 AND `item_name` = 'primitive_battle_staff';
