-- release: 0.4.5-alpha
-- HB-0791: Howard (creature 55) keeps the warehouses (maps 13, 39, 74-77) but his role and lines were a gate guard's. The text
--   is rewritten as a warehouse keeper's: goods, the ledger, the caravans. Keys are unchanged (the raids / passing topic keys
--   keep their names; only the labels and answers change), and the talk tree is untouched.
-- Each UPDATE is keyed by key and locale. Re-running converges (fixed values).

UPDATE `localization` SET `text` = 'Warehouse Keeper'
WHERE `key` = 'creature.howard.role' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'Mind the crates. Everything in here is counted, and I count it twice.'
WHERE `key` = 'dialogue.howard_greet_1.body' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'The caravans came in heavy this week. The shelves are still sulking.'
WHERE `key` = 'dialogue.howard_greet_2.body' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'Dust, rope and ledgers - that is the warehouse. State your business.'
WHERE `key` = 'dialogue.howard_greet_3.body' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'Keep your voice down and your hands off the stacks. What is it?'
WHERE `key` = 'dialogue.howard_talk_root.body' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'Ask about the ledger'
WHERE `key` = 'dialogue.howard_topic_raids.label' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'Ask about the caravans'
WHERE `key` = 'dialogue.howard_topic_passing.label' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'Every crate in and out is written down. Short a sack and I will know by the next count, so I do not lose sleep over thieves.'
WHERE `key` = 'dialogue.howard_ans_raids.body' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'They roll in at dawn with grain, cloth and ore, and leave lighter. Traders, smiths and travelers all use this hall - I just keep the stacks straight.'
WHERE `key` = 'dialogue.howard_ans_passing.body' AND `locale` = 'enUS';
