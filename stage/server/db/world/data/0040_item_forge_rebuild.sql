-- release: 0.2.0-alpha
-- content sha256: 243ac9f96effee399d721d98648892cd6ccb1b1b45d0965989f8efea410a55ba
-- content sha256 (name form): 4ee6d0c1864f15efd4a9604e681f01c106fbe9b58ab2423744c5a7c262d65cf2
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- Item rebuild from the user's Item Forge export (user, 2026-10-11): the items table becomes the Forge's 48 items,
-- ids 1..48, and every world reference follows. Old -> new: gold 12->1, dagger 1->2, wooden_shield 2->8,
-- small_health_potion 3->41, shoes 4->36, longboots 5->37 (boots), shirt 6->39 (sleeved_shirt), knee_trousers 8->38,
-- meat 13->10, bread 14->9 (baguette), cape 15->20, long_bow 17->6 (short_bow), arrow 18->7 (arrows), magic_wand 19->15,
-- potions 61->43, 62->45, 63->42, 64->44, 65->46. Retired: 7, 9-11, 16, 20-60 (trousers, skirt, slime jelly, mushrooms,
-- wizard hat, the wands, the angel pendants). Player rows were wiped first on DEV (hb_player is disposable); on a
-- database that still holds a player's copy of a retired id the DELETE below fails, which is correct (plan risk R9).
-- Rulings (PM, 2026-10-11): Resurrection needs no item now (its wand is retired); Meat and Baguette keep their
-- satiate_hunger effects; the Cure Poison Potion uses the new green item tint (appearance_colors 6, 4); the Forge's
-- cooldown (100 ms) and big-potion band (35-100) replace the old ones. The unused wand and pendant item_effects rows stay.
-- Forge gaps filled (PM ruling): Sleeved Shirt and both Hauberks -> equip_position 3 (under_armor), Gold Ring -> 14
-- (finger), Santa Costume -> 15 (full_body); Short Bow ammo_type 1 (arrow), matching the Arrows.
-- The header also states the correct content hash, which 0039's header did not (HB-0467).

UPDATE `spells` SET `required_item_id` = NULL WHERE `id` = 60;
UPDATE `spell_outcomes` SET `item_id` = NULL WHERE `id` IN (103, 104);
DELETE FROM `shop_items`;
DELETE FROM `items`;
DELETE FROM `localization` WHERE `key` LIKE 'item.%';

INSERT INTO `appearance_colors` (`usage`, `id`, `red`, `green`, `blue`) VALUES
	(6, 4, 42, 129, 50);

UPDATE `item_effects` SET `cooldown_ms` = 100 WHERE `id` IN (1, 42, 43);
UPDATE `item_effects` SET `cooldown_ms` = 100, `value_min` = 35, `value_max` = 100 WHERE `id` IN (44, 45, 46);
INSERT INTO `item_effects` (`id`, `effect_name`, `cooldown_ms`, `kind`, `trigger_type`, `value_min`, `value_max`) VALUES
	(47, 'cure_poison', 100, 9, 1, 0, 0);

INSERT INTO `items` (`id`, `item_name`, `display_id`, `recolor`, `color_id`, `equip_position`, `material_type`, `item_type`, `item_sub_type`, `is_equippable`, `max_stack`, `effect_id1`, `max_usage`, `damage_min`, `damage_max`, `defense`, `sex_restriction`, `sell_price`, `buy_price`, `max_durability`, `ammo_type`) VALUES
	(1, 'gold', 32, 0, 0, 0, 0, 4, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0),
	(2, 'dagger', 1, 0, 0, 8, 1, 1, 1, 1, 1, 0, 0, 1, 5, 0, 0, 100, 100, 200, 0),
	(3, 'short_sword', 2, 0, 0, 8, 1, 1, 0, 1, 1, 0, 0, 3, 10, 0, 0, 150, 150, 250, 0),
	(4, 'long_sword', 3, 0, 0, 8, 1, 1, 0, 1, 1, 0, 0, 5, 15, 0, 0, 200, 200, 350, 0),
	(5, 'hatchet', 14, 0, 0, 8, 1, 1, 0, 1, 1, 0, 0, 4, 9, 0, 0, 200, 200, 300, 0),
	(6, 'short_bow', 19, 0, 0, 13, 2, 1, 10, 1, 1, 0, 0, 4, 12, 0, 0, 200, 200, 300, 1),
	(7, 'arrows', 21, 0, 0, 0, 2, 7, 11, 0, 1000, 0, 0, 1, 4, 0, 0, 1, 1, 0, 1),
	(8, 'wooden_shield', 22, 0, 0, 7, 2, 2, 2, 1, 1, 0, 0, 0, 0, 10, 0, 300, 300, 500, 0),
	(9, 'baguette', 39, 0, 0, 0, 7, 3, 7, 0, 100, 3, 1, 0, 0, 0, 0, 20, 20, 0, 0),
	(10, 'meat', 40, 0, 0, 0, 6, 3, 7, 0, 100, 2, 1, 0, 0, 0, 0, 25, 25, 0, 0),
	(11, 'walleye', 41, 0, 0, 0, 0, 6, 7, 0, 100, 0, 0, 0, 0, 0, 0, 20, -1, 0, 0),
	(12, 'red_carp', 42, 0, 0, 0, 0, 6, 7, 0, 100, 0, 0, 0, 0, 0, 0, 25, -1, 0, 0),
	(13, 'fishing_pole', 45, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 100, 100, 300, 0),
	(14, 'pick_axe', 86, 0, 0, 8, 1, 1, 0, 1, 1, 0, 0, 6, 14, 0, 0, 350, 350, 500, 0),
	(15, 'magic_wand', 91, 0, 0, 8, 2, 1, 12, 1, 1, 0, 0, 6, 16, 0, 0, 1000, 1000, 350, 0),
	(16, 'magic_necklace', 93, 0, 0, 6, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 100, -1, 0, 0),
	(17, 'gold_ring', 99, 0, 0, 14, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 100, -1, 0, 0),
	(18, 'aresden_cape', 124, 0, 0, 12, 4, 5, 8, 1, 1, 0, 0, 0, 0, 0, 0, 1000, -1, 500, 0),
	(19, 'elvine_cape', 125, 0, 0, 12, 4, 5, 8, 1, 1, 0, 0, 0, 0, 0, 0, 1000, -1, 500, 0),
	(20, 'cape', 126, 0, 0, 12, 4, 5, 8, 1, 1, 0, 0, 0, 0, 0, 0, 500, 500, 350, 0),
	(21, 'aresdens_hero_helm', 127, 0, 0, 1, 1, 2, 0, 1, 1, 0, 0, 0, 0, 25, 0, 1000, -1, 500, 0),
	(22, 'elvines_hero_helm', 128, 0, 0, 1, 1, 2, 0, 1, 1, 0, 0, 0, 0, 25, 0, 1000, -1, 500, 0),
	(23, 'aresdens_hero_cap', 129, 0, 0, 1, 4, 2, 9, 1, 1, 0, 0, 0, 0, 15, 0, 1000, -1, 500, 0),
	(24, 'elvines_hero_cap', 130, 0, 0, 1, 4, 2, 9, 1, 1, 0, 0, 0, 0, 15, 0, 1000, -1, 500, 0),
	(25, 'aresdens_hero_chestplate', 131, 0, 0, 2, 1, 2, 0, 1, 1, 0, 0, 0, 0, 35, 0, 1000, -1, 1000, 0),
	(26, 'elvines_hero_chestplate', 132, 0, 0, 2, 1, 2, 0, 1, 1, 0, 0, 0, 0, 35, 0, 1000, -1, 1000, 0),
	(27, 'aresdens_hero_robe', 133, 0, 0, 2, 4, 2, 0, 1, 1, 0, 0, 0, 0, 25, 0, 1000, -1, 1000, 0),
	(28, 'elvines_hero_robe', 134, 0, 0, 2, 4, 2, 0, 1, 1, 0, 0, 0, 0, 25, 0, 1000, -1, 1000, 0),
	(29, 'aresdens_hero_hauberk', 135, 0, 0, 3, 1, 2, 0, 1, 1, 0, 0, 0, 0, 20, 0, 1000, -1, 1000, 0),
	(30, 'elvines_hero_hauberk', 136, 0, 0, 3, 1, 2, 0, 1, 1, 0, 0, 0, 0, 20, 0, 1000, -1, 1000, 0),
	(31, 'aresdens_hero_leggings', 137, 0, 0, 4, 1, 2, 6, 1, 1, 0, 0, 0, 0, 30, 0, 1000, -1, 1000, 0),
	(32, 'elvines_hero_leggings', 138, 0, 0, 4, 1, 2, 6, 1, 1, 0, 0, 0, 0, 30, 0, 1000, -1, 1000, 0),
	(33, 'aresdens_hero_combat_cape', 139, 0, 0, 12, 4, 5, 8, 1, 1, 0, 0, 0, 0, 5, 0, 1000, -1, 1000, 0),
	(34, 'elvines_hero_combat_cape', 140, 0, 0, 12, 4, 5, 8, 1, 1, 0, 0, 0, 0, 5, 0, 1000, -1, 1000, 0),
	(35, 'combatant_cape', 141, 0, 0, 12, 4, 5, 8, 1, 1, 0, 0, 0, 0, 5, 0, 1000, 1000, 500, 0),
	(36, 'shoes', 142, 0, 0, 5, 5, 5, 4, 1, 1, 0, 0, 0, 0, 1, 0, 100, 100, 200, 0),
	(37, 'boots', 143, 0, 0, 5, 5, 5, 4, 1, 1, 0, 0, 0, 0, 3, 0, 250, 250, 250, 0),
	(38, 'knee_trousers', 151, 0, 0, 4, 4, 5, 6, 1, 1, 0, 0, 0, 0, 0, 0, 15, 15, 100, 0),
	(39, 'sleeved_shirt', 144, 0, 0, 3, 4, 5, 5, 1, 1, 0, 0, 0, 0, 0, 0, 15, 15, 100, 0),
	(40, 'hammer', 249, 0, 0, 9, 1, 1, 0, 1, 1, 0, 0, 15, 35, 0, 0, 1000, 1000, 500, 0),
	(41, 'small_health_potion', 371, 0, 3, 0, 3, 3, 3, 0, 50, 1, 0, 0, 0, 0, 0, 25, 25, 0, 0),
	(42, 'big_health_potion', 372, 0, 3, 0, 3, 3, 3, 0, 50, 44, 0, 0, 0, 0, 0, 100, 100, 0, 0),
	(43, 'small_mana_potion', 371, 0, 1, 0, 3, 3, 3, 0, 50, 42, 0, 0, 0, 0, 0, 25, 25, 0, 0),
	(44, 'big_mana_potion', 372, 0, 1, 0, 3, 3, 3, 0, 50, 45, 0, 0, 0, 0, 0, 100, 100, 0, 0),
	(45, 'small_stamina_potion', 371, 0, 2, 0, 3, 3, 3, 0, 50, 43, 0, 0, 0, 0, 0, 25, 25, 0, 0),
	(46, 'big_stamina_potion', 372, 0, 2, 0, 3, 3, 3, 0, 50, 46, 0, 0, 0, 0, 0, 100, 100, 0, 0),
	(47, 'cure_poison_potion', 371, 0, 4, 0, 3, 3, 3, 0, 50, 47, 0, 0, 0, 0, 0, 25, 25, 0, 0),
	(48, 'santa_costume', 251, 0, 0, 15, 4, 5, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, -1, 0, 0);

INSERT INTO `shop_items` (`id`, `shop_id`, `item_id`, `sort_order`) VALUES
	(101, 1, 41, 0),
	(102, 1, 39, 1),
	(104, 1, 38, 3),
	(106, 1, 36, 5),
	(107, 1, 37, 6),
	(108, 1, 20, 7),
	(110, 1, 10, 9),
	(111, 1, 9, 10),
	(201, 2, 2, 0),
	(202, 2, 8, 1),
	(203, 2, 6, 2),
	(204, 2, 7, 3),
	(301, 3, 15, 0);

UPDATE `spell_outcomes` SET `item_id` = 10 WHERE `id` = 103;
UPDATE `spell_outcomes` SET `item_id` = 9 WHERE `id` = 104;
UPDATE `localization` SET `text` = 'Cast on the tile a body lies on, it asks the dead to come back. They answer for themselves, and a refusal ends it.'
	WHERE `key` = 'spell.resurrection.description' AND `locale` = 'enUS';

INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('item.gold.name', 'enUS', 'Gold'),
	('item.gold.description', 'enUS', 'Shining gold coins, the coin of the realm.'),
	('item.dagger.name', 'enUS', 'Dagger'),
	('item.dagger.description', 'enUS', 'A small light double sided blade wieldable by anyone.'),
	('item.short_sword.name', 'enUS', 'Short Sword'),
	('item.long_sword.name', 'enUS', 'Long Sword'),
	('item.hatchet.name', 'enUS', 'Hatchet'),
	('item.short_bow.name', 'enUS', 'Short Bow'),
	('item.short_bow.description', 'enUS', 'A short wooden bow.'),
	('item.arrows.name', 'enUS', 'Arrows'),
	('item.arrows.description', 'enUS', 'Arrows for a bow.'),
	('item.wooden_shield.name', 'enUS', 'Wooden Shield'),
	('item.wooden_shield.description', 'enUS', 'A basic wooden shield.'),
	('item.baguette.name', 'enUS', 'Baguette'),
	('item.baguette.description', 'enUS', 'A crusty loaf of bread.'),
	('item.meat.name', 'enUS', 'Meat'),
	('item.meat.description', 'enUS', 'A hunk of raw meat.'),
	('item.walleye.name', 'enUS', 'Walleye'),
	('item.red_carp.name', 'enUS', 'Red Carp'),
	('item.fishing_pole.name', 'enUS', 'Fishing Pole'),
	('item.pick_axe.name', 'enUS', 'Pick Axe'),
	('item.magic_wand.name', 'enUS', 'Magic Wand'),
	('item.magic_wand.description', 'enUS', 'A wand cut for spellcasting, held in the right hand.'),
	('item.magic_necklace.name', 'enUS', 'Magic Necklace'),
	('item.gold_ring.name', 'enUS', 'Gold Ring'),
	('item.aresden_cape.name', 'enUS', 'Aresden Cape'),
	('item.elvine_cape.name', 'enUS', 'Elvine Cape'),
	('item.cape.name', 'enUS', 'Cape'),
	('item.cape.description', 'enUS', 'A flowing cloth cape worn across the back.'),
	('item.aresdens_hero_helm.name', 'enUS', 'Aresden''s Hero Helm'),
	('item.elvines_hero_helm.name', 'enUS', 'Elvine''s Hero Helm'),
	('item.aresdens_hero_cap.name', 'enUS', 'Aresden''s Hero Cap'),
	('item.elvines_hero_cap.name', 'enUS', 'Elvine''s Hero Cap'),
	('item.aresdens_hero_chestplate.name', 'enUS', 'Aresden''s Hero Chestplate'),
	('item.elvines_hero_chestplate.name', 'enUS', 'Elvine''s Hero Chestplate'),
	('item.aresdens_hero_robe.name', 'enUS', 'Aresden''s Hero Robe'),
	('item.elvines_hero_robe.name', 'enUS', 'Elvine''s Hero Robe'),
	('item.aresdens_hero_hauberk.name', 'enUS', 'Aresden''s Hero Hauberk'),
	('item.elvines_hero_hauberk.name', 'enUS', 'Elvine''s Hero Hauberk'),
	('item.aresdens_hero_leggings.name', 'enUS', 'Aresden''s Hero Leggings'),
	('item.elvines_hero_leggings.name', 'enUS', 'Elvine''s Hero Leggings'),
	('item.aresdens_hero_combat_cape.name', 'enUS', 'Aresden''s Hero Combat Cape'),
	('item.elvines_hero_combat_cape.name', 'enUS', 'Elvine''s Hero Combat Cape'),
	('item.combatant_cape.name', 'enUS', 'Combatant Cape'),
	('item.shoes.name', 'enUS', 'Shoes'),
	('item.shoes.description', 'enUS', 'A simple pair of leather shoes.'),
	('item.boots.name', 'enUS', 'Boots'),
	('item.boots.description', 'enUS', 'Sturdy leather boots that reach the knee.'),
	('item.knee_trousers.name', 'enUS', 'Knee Trousers'),
	('item.knee_trousers.description', 'enUS', 'Short cloth trousers cut at the knee.'),
	('item.sleeved_shirt.name', 'enUS', 'Sleeved Shirt'),
	('item.sleeved_shirt.description', 'enUS', 'A plain cloth shirt.'),
	('item.hammer.name', 'enUS', 'Hammer'),
	('item.small_health_potion.name', 'enUS', 'Small Health Potion'),
	('item.small_health_potion.description', 'enUS', 'A small vial of red liquid that restores a little health when drunk.'),
	('item.big_health_potion.name', 'enUS', 'Big Health Potion'),
	('item.big_health_potion.description', 'enUS', 'A large vial of red liquid that restores a good deal of health when drunk.'),
	('item.small_mana_potion.name', 'enUS', 'Small Mana Potion'),
	('item.small_mana_potion.description', 'enUS', 'A small vial of blue liquid that restores a little mana when drunk.'),
	('item.big_mana_potion.name', 'enUS', 'Big Mana Potion'),
	('item.big_mana_potion.description', 'enUS', 'A large vial of blue liquid that restores a good deal of mana when drunk.'),
	('item.small_stamina_potion.name', 'enUS', 'Small Stamina Potion'),
	('item.small_stamina_potion.description', 'enUS', 'A small vial of green liquid that restores a little stamina when drunk.'),
	('item.big_stamina_potion.name', 'enUS', 'Big Stamina Potion'),
	('item.big_stamina_potion.description', 'enUS', 'A large vial of green liquid that restores a good deal of stamina when drunk.'),
	('item.cure_poison_potion.name', 'enUS', 'Cure Poison Potion'),
	('item.santa_costume.name', 'enUS', 'Santa Costume'),
	('effect.cure_poison.description', 'enUS', 'Cures poison.');
