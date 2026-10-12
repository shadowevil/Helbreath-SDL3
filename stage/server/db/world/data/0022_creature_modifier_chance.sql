-- release: 0.2.0-alpha
-- content sha256: 3b83d985c3de51f3932da09edc97eab0c48b6eb992f7a3701b93674e2fc6d9c8
-- content sha256 (name form): 5dbdc5cdd19a45cbfd3a7f1252ad94a0af18c8622c61c0b7a0fe03eec1958b64
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0395: the chance a spawn rolls for an entity modifier. The model's new creatures.modifier_chance_percent (INTEGER NOT
-- NULL DEFAULT 0, CHECK 0..100; 0 = this creature type is never modified) is added by the schema pass, so this file only
-- sets it. The roll is the 1999 shape: a per-type chance, then a pick among the allowed abilities. Source: 1999
-- HGServer/Game.cpp, CGame::MobGenerator, iProbSA per mob type in the random mob generator's table (:26550-26611), keyed
-- by NPC name, each template matched to its NPC.cfg row by name (hellhound = Hellbound, ogre = Orge, gargoyle = Gagoyle,
-- minotaur = Minotaurs). The spot generator's own table (:26800-26852) repeats the same values except hellhound 20 (here
-- 25), ogre 20 (25), frost 20 (30) and ice_golem 20 (35); the random table is used. Kept at 0, 1999 never rolled for them:
-- the town animals rabbit and cat, training and attack dummies (the spot generator skips type 34, :26889), crops,
-- shopkeepers and other fixed NPCs (shopkeeper_weapon, gandalf, howard, tom, william, kennedy, gail, mcgaffin, perry,
-- devlin), the guards (listed at :26811 but never spawned by a generator), the crusade structures, knights, war machines and
-- the other crusade units, the neutral mana_stone and training_dummy (no table row).
UPDATE `creatures` SET `modifier_chance_percent` = 5 WHERE `id` IN (1); -- slime
UPDATE `creatures` SET `modifier_chance_percent` = 10 WHERE `id` IN (4, 16); -- giant_ant, giant_frog
UPDATE `creatures` SET `modifier_chance_percent` = 15 WHERE `id` IN (6, 9, 10); -- orc, zombie, scorpion
UPDATE `creatures` SET `modifier_chance_percent` = 20 WHERE `id` IN (5, 13, 17, 21, 22, 25, 26, 27, 28, 30, 32, 34, 35, 36, 37, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 100); -- amphis, clay_golem, rudolph, beholder, cannibal_plant, dire_boar, tentocle, giant_crayfish, giant_plant, stalker, dark_elf, claw_turtle, barlog, ettin, demon, gargoyle, centaurus, giant_lizard, master_mage_orc, minotaur, nizie, hellclaw, tigerworm, wyvern, abaddon, fire_wyvern
UPDATE `creatures` SET `modifier_chance_percent` = 25 WHERE `id` IN (14, 15, 18, 23, 24, 31); -- stone_golem, hellhound, troll, ogre, mountain_giant, werewolf
UPDATE `creatures` SET `modifier_chance_percent` = 30 WHERE `id` IN (12, 29, 33); -- orc_mage, liche, frost
UPDATE `creatures` SET `modifier_chance_percent` = 35 WHERE `id` IN (11, 19, 20, 38); -- skeleton, cyclops, ice_golem, unicorn
