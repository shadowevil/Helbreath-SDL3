-- release: 0.1.2-alpha
-- content sha256: e4fd68ec8d2bd50676510d15e6f1effd885cfdf8804ce068ad714aa769b43dbd
-- content sha256 (name form): f9175298c3ad090f8c1aaa49638e6309cc9b7ee55cd30cf2d751421049e84c3d
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0394: creatures walk at their 1999 speed. The model's new creatures.walk_ms (one walk step, one tile, in ms; 0 = the
-- shared default walk, 320 ms) is added by the schema pass as NOT NULL DEFAULT 0, so this file only sets it.
-- Source: the 1999 client's move animation, Client/MapData.cpp: walk_ms = m_stFrame[type][DEF_OBJECTMOVE].m_sFrameTime x
-- (m_sMaxFrame + 1) frames, with that file's `restar` = 20 (:46) and C truncation to short (slime :50, 120 - 20 - 20 -
-- 20 / 1.2 = 63 -> 504). Every move m_sMaxFrame is 7 (:20) except perry's type 68, 3 (:561) -> 4 frames. Each template
-- maps to its 1999 NPC.cfg row by name, the same row its move_delay_ms (NPC.cfg ATime) came from; the type is that
-- row's second column. Kept at 0 (no 1999 walk): tom, william, kennedy (types 24-26) and gail (90) have no move frame
-- time; the crusade structures (types 36-42: guard towers, mana stones, detectors, energy shields, grand magic
-- generators) have move m_sMaxFrame 0 (:265-325) and never walk; training_dummy has no NPC.cfg row.
UPDATE `creatures` SET `walk_ms` = 240 WHERE `id` IN (2); -- rabbit
UPDATE `creatures` SET `walk_ms` = 280 WHERE `id` IN (51); -- perry
UPDATE `creatures` SET `walk_ms` = 320 WHERE `id` IN (10); -- scorpion
UPDATE `creatures` SET `walk_ms` = 400 WHERE `id` IN (15); -- hellhound
UPDATE `creatures` SET `walk_ms` = 440 WHERE `id` IN (4, 25, 33, 78, 79, 80, 81); -- giant_ant, dire_boar, frost, gods_hand_knight, gods_hand_knight_mounted, temple_knight, battle_golem
UPDATE `creatures` SET `walk_ms` = 480 WHERE `id` IN (3, 5, 6, 12, 13, 14, 16, 18, 19, 21, 23, 29, 30, 32, 37, 38, 39, 45, 46, 53, 54, 55, 56, 57, 58, 76, 77, 82, 83); -- cat, amphis, orc, orc_mage, clay_golem, stone_golem, giant_frog, troll, cyclops, beholder, ogre, liche, stalker, dark_elf, demon, unicorn, gargoyle, hellclaw, tigerworm, shopkeeper_weapon, gandalf, howard, guard_aresden, guard_elvine, guard_neutral, light_war_beetle_aresden, light_war_beetle_elvine, catapult_aresden, catapult_elvine
UPDATE `creatures` SET `walk_ms` = 504 WHERE `id` IN (1); -- slime
UPDATE `creatures` SET `walk_ms` = 560 WHERE `id` IN (11, 17, 24, 26, 27, 28, 34, 35, 36, 40, 41, 42, 43, 44, 48, 52, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100); -- skeleton, rudolph, mountain_giant, tentocle, giant_crayfish, giant_plant, claw_turtle, barlog, ettin, centaurus, giant_lizard, master_mage_orc, minotaur, nizie, abaddon, devlin, sorceress_aresden, sorceress_elvine, ancient_temple_knight_aresden, ancient_temple_knight_elvine, elf_master_aresden, elf_master_elvine, dark_knight_aresden, dark_knight_elvine, heavy_battle_tank_aresden, heavy_battle_tank_elvine, crossbow_turret_aresden, crossbow_turret_elvine, barbarian_aresden, barbarian_elvine, ancient_cannon_aresden, ancient_cannon_elvine, fire_wyvern
UPDATE `creatures` SET `walk_ms` = 640 WHERE `id` IN (7, 8, 22, 31, 50); -- dummy, attack_dummy, cannibal_plant, werewolf, mcgaffin
UPDATE `creatures` SET `walk_ms` = 720 WHERE `id` IN (9, 47); -- zombie, wyvern
UPDATE `creatures` SET `walk_ms` = 800 WHERE `id` IN (20); -- ice_golem
UPDATE `creatures` SET `walk_ms` = 1280 WHERE `id` IN (49); -- crops
