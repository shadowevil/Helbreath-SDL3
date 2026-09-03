-- release: 0.0.1-alpha
-- world.db schema v31: normalize the creatures name column to the project convention - a lowercase
-- snake_case INTERNAL name (like items.item_name / maps.internal_name), with the human-readable name moved
-- into the unified localization table (key 'creature.<internal_name>.name'). The old display_name held a
-- human, Title-Case, hyphenated string ('Giant-Ant', 'AGT-Aresden') that doubled as an internal join key AND
-- the streamed wire label - the last content table not following the origin-based localization split.
--
-- The internal names are also made DESCRIPTIVE: the original Crusade/Heldenian war NPCs were terse acronyms
-- ('AGT-Aresden', 'HBT-Elvine', ...); their real identity was recovered from the entity_registry art (the
-- .pak filename each display_id points at) and the Helbreath Nemesis monster list, e.g. AGT -> arrow guard
-- tower, HBT (art heavybattletank) -> heavy battle tank, Bar (art babarian) -> barbarian, ATK (art tpknight)
-- -> ancient temple knight, Elf (art elfmaster) -> elf master. Display names come from the same sources.
--
-- Safe to rename post-hoc: the creature FKs (creature_spawns.creature_id, creature_spawn_members.creature_id)
-- are by id, and every earlier migration that joined on the old name (0010 spawns, 0015/0018 dummy tweaks)
-- already ran and resolved to ids BEFORE this migration. (A future migration must join on id, not the name.)
INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.slime.name', 'enUS', 'Slime', strftime('%s', 'now') * 1000),
	('creature.rabbit.name', 'enUS', 'Rabbit', strftime('%s', 'now') * 1000),
	('creature.cat.name', 'enUS', 'Cat', strftime('%s', 'now') * 1000),
	('creature.giant_ant.name', 'enUS', 'Giant Ant', strftime('%s', 'now') * 1000),
	('creature.amphis.name', 'enUS', 'Amphis', strftime('%s', 'now') * 1000),
	('creature.orc.name', 'enUS', 'Orc', strftime('%s', 'now') * 1000),
	('creature.dummy.name', 'enUS', 'Dummy', strftime('%s', 'now') * 1000),
	('creature.attack_dummy.name', 'enUS', 'Attack Dummy', strftime('%s', 'now') * 1000),
	('creature.zombie.name', 'enUS', 'Zombie', strftime('%s', 'now') * 1000),
	('creature.scorpion.name', 'enUS', 'Giant Scorpion', strftime('%s', 'now') * 1000),
	('creature.skeleton.name', 'enUS', 'Skeleton', strftime('%s', 'now') * 1000),
	('creature.orc_mage.name', 'enUS', 'Orc Mage', strftime('%s', 'now') * 1000),
	('creature.clay_golem.name', 'enUS', 'Clay Golem', strftime('%s', 'now') * 1000),
	('creature.stone_golem.name', 'enUS', 'Stone Golem', strftime('%s', 'now') * 1000),
	('creature.hellhound.name', 'enUS', 'Hellhound', strftime('%s', 'now') * 1000),
	('creature.giant_frog.name', 'enUS', 'Giant Frog', strftime('%s', 'now') * 1000),
	('creature.rudolph.name', 'enUS', 'Vice Rudolph', strftime('%s', 'now') * 1000),
	('creature.troll.name', 'enUS', 'Troll', strftime('%s', 'now') * 1000),
	('creature.cyclops.name', 'enUS', 'Cyclops', strftime('%s', 'now') * 1000),
	('creature.ice_golem.name', 'enUS', 'Ice-Golem', strftime('%s', 'now') * 1000),
	('creature.beholder.name', 'enUS', 'Beholder', strftime('%s', 'now') * 1000),
	('creature.cannibal_plant.name', 'enUS', 'Cannibal Plant', strftime('%s', 'now') * 1000),
	('creature.ogre.name', 'enUS', 'Ogre', strftime('%s', 'now') * 1000),
	('creature.mountain_giant.name', 'enUS', 'Mountain Giant', strftime('%s', 'now') * 1000),
	('creature.dire_boar.name', 'enUS', 'Dire-Boar', strftime('%s', 'now') * 1000),
	('creature.tentocle.name', 'enUS', 'Tentocle', strftime('%s', 'now') * 1000),
	('creature.giant_crayfish.name', 'enUS', 'Giant Cray-Fish', strftime('%s', 'now') * 1000),
	('creature.giant_plant.name', 'enUS', 'Giant Plant', strftime('%s', 'now') * 1000),
	('creature.liche.name', 'enUS', 'Liche', strftime('%s', 'now') * 1000),
	('creature.stalker.name', 'enUS', 'Stalker', strftime('%s', 'now') * 1000),
	('creature.werewolf.name', 'enUS', 'Werewolf', strftime('%s', 'now') * 1000),
	('creature.dark_elf.name', 'enUS', 'Dark-Elf', strftime('%s', 'now') * 1000),
	('creature.frost.name', 'enUS', 'Frost', strftime('%s', 'now') * 1000),
	('creature.claw_turtle.name', 'enUS', 'Claw-Turtle', strftime('%s', 'now') * 1000),
	('creature.barlog.name', 'enUS', 'Barlog', strftime('%s', 'now') * 1000),
	('creature.ettin.name', 'enUS', 'Ettin', strftime('%s', 'now') * 1000),
	('creature.demon.name', 'enUS', 'Demon', strftime('%s', 'now') * 1000),
	('creature.unicorn.name', 'enUS', 'Unicorn', strftime('%s', 'now') * 1000),
	('creature.gargoyle.name', 'enUS', 'Gargoyle', strftime('%s', 'now') * 1000),
	('creature.centaurus.name', 'enUS', 'Centaurus', strftime('%s', 'now') * 1000),
	('creature.giant_lizard.name', 'enUS', 'Giant Lizard', strftime('%s', 'now') * 1000),
	('creature.master_mage_orc.name', 'enUS', 'Master Mage-Orc', strftime('%s', 'now') * 1000),
	('creature.minotaur.name', 'enUS', 'Minotaurus', strftime('%s', 'now') * 1000),
	('creature.nizie.name', 'enUS', 'Nizie', strftime('%s', 'now') * 1000),
	('creature.hellclaw.name', 'enUS', 'Hellclaw', strftime('%s', 'now') * 1000),
	('creature.tigerworm.name', 'enUS', 'Tigerworm', strftime('%s', 'now') * 1000),
	('creature.wyvern.name', 'enUS', 'Wyvern', strftime('%s', 'now') * 1000),
	('creature.abaddon.name', 'enUS', 'Abaddon', strftime('%s', 'now') * 1000),
	('creature.crops.name', 'enUS', 'Crops', strftime('%s', 'now') * 1000),
	('creature.mcgaffin.name', 'enUS', 'Mc-Gaffin', strftime('%s', 'now') * 1000),
	('creature.perry.name', 'enUS', 'Perry', strftime('%s', 'now') * 1000),
	('creature.devlin.name', 'enUS', 'Devlin', strftime('%s', 'now') * 1000),
	('creature.shopkeeper_weapon.name', 'enUS', 'Shopkeeper', strftime('%s', 'now') * 1000),
	('creature.gandalf.name', 'enUS', 'Gandalf', strftime('%s', 'now') * 1000),
	('creature.howard.name', 'enUS', 'Howard', strftime('%s', 'now') * 1000),
	('creature.guard_aresden.name', 'enUS', 'Aresden Guard', strftime('%s', 'now') * 1000),
	('creature.guard_elvine.name', 'enUS', 'Elvine Guard', strftime('%s', 'now') * 1000),
	('creature.guard_neutral.name', 'enUS', 'Neutral Guard', strftime('%s', 'now') * 1000),
	('creature.tom.name', 'enUS', 'Tom', strftime('%s', 'now') * 1000),
	('creature.william.name', 'enUS', 'William', strftime('%s', 'now') * 1000),
	('creature.kennedy.name', 'enUS', 'Kennedy', strftime('%s', 'now') * 1000),
	('creature.gail.name', 'enUS', 'Gail', strftime('%s', 'now') * 1000),
	('creature.arrow_guard_tower_aresden.name', 'enUS', 'Arrow Guard Tower', strftime('%s', 'now') * 1000),
	('creature.arrow_guard_tower_elvine.name', 'enUS', 'Arrow Guard Tower', strftime('%s', 'now') * 1000),
	('creature.cannon_guard_tower_aresden.name', 'enUS', 'Cannon Guard Tower', strftime('%s', 'now') * 1000),
	('creature.cannon_guard_tower_elvine.name', 'enUS', 'Cannon Guard Tower', strftime('%s', 'now') * 1000),
	('creature.mana_stone_aresden.name', 'enUS', 'Mana Stone', strftime('%s', 'now') * 1000),
	('creature.mana_stone_elvine.name', 'enUS', 'Mana Stone', strftime('%s', 'now') * 1000),
	('creature.detector_aresden.name', 'enUS', 'Detector', strftime('%s', 'now') * 1000),
	('creature.detector_elvine.name', 'enUS', 'Detector', strftime('%s', 'now') * 1000),
	('creature.energy_sphere_aresden.name', 'enUS', 'Energy Sphere', strftime('%s', 'now') * 1000),
	('creature.energy_sphere_elvine.name', 'enUS', 'Energy Sphere', strftime('%s', 'now') * 1000),
	('creature.grand_magic_generator_aresden.name', 'enUS', 'Grand Magic Generator', strftime('%s', 'now') * 1000),
	('creature.grand_magic_generator_elvine.name', 'enUS', 'Grand Magic Generator', strftime('%s', 'now') * 1000),
	('creature.mana_stone.name', 'enUS', 'Mana Stone', strftime('%s', 'now') * 1000),
	('creature.light_war_beetle_aresden.name', 'enUS', 'Light War-Beetle', strftime('%s', 'now') * 1000),
	('creature.light_war_beetle_elvine.name', 'enUS', 'Light War-Beetle', strftime('%s', 'now') * 1000),
	('creature.gods_hand_knight.name', 'enUS', 'God''s Hand Knight', strftime('%s', 'now') * 1000),
	('creature.gods_hand_knight_mounted.name', 'enUS', 'God''s Hand Knight', strftime('%s', 'now') * 1000),
	('creature.temple_knight.name', 'enUS', 'Temple Knight', strftime('%s', 'now') * 1000),
	('creature.battle_golem.name', 'enUS', 'Battle Golem', strftime('%s', 'now') * 1000),
	('creature.catapult_aresden.name', 'enUS', 'Catapult', strftime('%s', 'now') * 1000),
	('creature.catapult_elvine.name', 'enUS', 'Catapult', strftime('%s', 'now') * 1000),
	('creature.sorceress_aresden.name', 'enUS', 'Sorceress', strftime('%s', 'now') * 1000),
	('creature.sorceress_elvine.name', 'enUS', 'Sorceress', strftime('%s', 'now') * 1000),
	('creature.ancient_temple_knight_aresden.name', 'enUS', 'Ancient Temple Knight', strftime('%s', 'now') * 1000),
	('creature.ancient_temple_knight_elvine.name', 'enUS', 'Ancient Temple Knight', strftime('%s', 'now') * 1000),
	('creature.elf_master_aresden.name', 'enUS', 'Elf Master', strftime('%s', 'now') * 1000),
	('creature.elf_master_elvine.name', 'enUS', 'Elf Master', strftime('%s', 'now') * 1000),
	('creature.dark_knight_aresden.name', 'enUS', 'Dark Knight', strftime('%s', 'now') * 1000),
	('creature.dark_knight_elvine.name', 'enUS', 'Dark Knight', strftime('%s', 'now') * 1000),
	('creature.heavy_battle_tank_aresden.name', 'enUS', 'Heavy Battle Tank', strftime('%s', 'now') * 1000),
	('creature.heavy_battle_tank_elvine.name', 'enUS', 'Heavy Battle Tank', strftime('%s', 'now') * 1000),
	('creature.crossbow_turret_aresden.name', 'enUS', 'Crossbow Turret', strftime('%s', 'now') * 1000),
	('creature.crossbow_turret_elvine.name', 'enUS', 'Crossbow Turret', strftime('%s', 'now') * 1000),
	('creature.barbarian_aresden.name', 'enUS', 'Barbarian', strftime('%s', 'now') * 1000),
	('creature.barbarian_elvine.name', 'enUS', 'Barbarian', strftime('%s', 'now') * 1000),
	('creature.ancient_cannon_aresden.name', 'enUS', 'Ancient Cannon', strftime('%s', 'now') * 1000),
	('creature.ancient_cannon_elvine.name', 'enUS', 'Ancient Cannon', strftime('%s', 'now') * 1000),
	('creature.fire_wyvern.name', 'enUS', 'Fire Wyvern', strftime('%s', 'now') * 1000);

-- rename the column, base-normalize the values, then apply the descriptive names for the acronym NPCs.
ALTER TABLE creatures RENAME COLUMN display_name TO internal_name;
UPDATE creatures SET internal_name = LOWER(REPLACE(internal_name, '-', '_'));
UPDATE creatures SET internal_name = 'hellhound' WHERE internal_name = 'hellbound';
UPDATE creatures SET internal_name = 'ogre' WHERE internal_name = 'orge';
UPDATE creatures SET internal_name = 'dire_boar' WHERE internal_name = 'direboar';
UPDATE creatures SET internal_name = 'gargoyle' WHERE internal_name = 'gagoyle';
UPDATE creatures SET internal_name = 'master_mage_orc' WHERE internal_name = 'mastermage_orc';
UPDATE creatures SET internal_name = 'minotaur' WHERE internal_name = 'minotaurs';
UPDATE creatures SET internal_name = 'shopkeeper_weapon' WHERE internal_name = 'shopkeeper_w';
UPDATE creatures SET internal_name = 'gandalf' WHERE internal_name = 'gandlf';
UPDATE creatures SET internal_name = 'arrow_guard_tower_aresden' WHERE internal_name = 'agt_aresden';
UPDATE creatures SET internal_name = 'arrow_guard_tower_elvine' WHERE internal_name = 'agt_elvine';
UPDATE creatures SET internal_name = 'cannon_guard_tower_aresden' WHERE internal_name = 'cgt_aresden';
UPDATE creatures SET internal_name = 'cannon_guard_tower_elvine' WHERE internal_name = 'cgt_elvine';
UPDATE creatures SET internal_name = 'mana_stone_aresden' WHERE internal_name = 'ms_aresden';
UPDATE creatures SET internal_name = 'mana_stone_elvine' WHERE internal_name = 'ms_elvine';
UPDATE creatures SET internal_name = 'detector_aresden' WHERE internal_name = 'dt_aresden';
UPDATE creatures SET internal_name = 'detector_elvine' WHERE internal_name = 'dt_elvine';
UPDATE creatures SET internal_name = 'energy_sphere_aresden' WHERE internal_name = 'esg_aresden';
UPDATE creatures SET internal_name = 'energy_sphere_elvine' WHERE internal_name = 'esg_elvine';
UPDATE creatures SET internal_name = 'grand_magic_generator_aresden' WHERE internal_name = 'gmg_aresden';
UPDATE creatures SET internal_name = 'grand_magic_generator_elvine' WHERE internal_name = 'gmg_elvine';
UPDATE creatures SET internal_name = 'mana_stone' WHERE internal_name = 'manastone';
UPDATE creatures SET internal_name = 'light_war_beetle_aresden' WHERE internal_name = 'lwb_aresden';
UPDATE creatures SET internal_name = 'light_war_beetle_elvine' WHERE internal_name = 'lwb_elvine';
UPDATE creatures SET internal_name = 'gods_hand_knight' WHERE internal_name = 'ghk';
UPDATE creatures SET internal_name = 'gods_hand_knight_mounted' WHERE internal_name = 'ghkabs';
UPDATE creatures SET internal_name = 'temple_knight' WHERE internal_name = 'tk';
UPDATE creatures SET internal_name = 'battle_golem' WHERE internal_name = 'bg';
UPDATE creatures SET internal_name = 'catapult_aresden' WHERE internal_name = 'cp_aresden';
UPDATE creatures SET internal_name = 'catapult_elvine' WHERE internal_name = 'cp_elvine';
UPDATE creatures SET internal_name = 'sorceress_aresden' WHERE internal_name = 'sor_aresden';
UPDATE creatures SET internal_name = 'sorceress_elvine' WHERE internal_name = 'sor_elvine';
UPDATE creatures SET internal_name = 'ancient_temple_knight_aresden' WHERE internal_name = 'atk_aresden';
UPDATE creatures SET internal_name = 'ancient_temple_knight_elvine' WHERE internal_name = 'atk_evline';
UPDATE creatures SET internal_name = 'elf_master_aresden' WHERE internal_name = 'elf_aresden';
UPDATE creatures SET internal_name = 'elf_master_elvine' WHERE internal_name = 'elf_elvine';
UPDATE creatures SET internal_name = 'dark_knight_aresden' WHERE internal_name = 'dsk_aresden';
UPDATE creatures SET internal_name = 'dark_knight_elvine' WHERE internal_name = 'dsk_elvine';
UPDATE creatures SET internal_name = 'heavy_battle_tank_aresden' WHERE internal_name = 'hbt_aresden';
UPDATE creatures SET internal_name = 'heavy_battle_tank_elvine' WHERE internal_name = 'hbt_elvine';
UPDATE creatures SET internal_name = 'crossbow_turret_aresden' WHERE internal_name = 'ct_aresden';
UPDATE creatures SET internal_name = 'crossbow_turret_elvine' WHERE internal_name = 'ct_elvine';
UPDATE creatures SET internal_name = 'barbarian_aresden' WHERE internal_name = 'bar_aresden';
UPDATE creatures SET internal_name = 'barbarian_elvine' WHERE internal_name = 'bar_elvine';
UPDATE creatures SET internal_name = 'ancient_cannon_aresden' WHERE internal_name = 'agc_aresden';
UPDATE creatures SET internal_name = 'ancient_cannon_elvine' WHERE internal_name = 'agc_elvine';
