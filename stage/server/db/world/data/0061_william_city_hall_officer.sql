-- release: 0.3.0-alpha
-- HB-0515: William (creature 60, spawns 70/71 unchanged) becomes the City Hall Officer and offers citizenship
-- (npc_offerings kind 6, which names no talk node, shop or spell shop). His talk tree keeps its ids: nodes 3952/3953
-- and their choices are renamed from the farmhand's harvest/gate topics to citizenship/town, and a third topic, taxes,
-- is added (node 3954, choices 3973/3976). The six harvest/gate texts are removed; no node or choice is left unused.
-- Talk offering 3960 stays. Kennedy is untouched.
INSERT INTO `npc_talk_nodes` (`id`, `internal_name`) VALUES
	(3952, 'william_ans_citizenship'),
	(3953, 'william_ans_town'),
	(3954, 'william_ans_taxes')
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`;
INSERT INTO `npc_talk_choices` (`id`, `node_id`, `internal_name`, `action`, `next_node_id`, `sort_order`) VALUES
	(3971, 3950, 'william_topic_citizenship', 0, 3952, 1),
	(3972, 3950, 'william_topic_town', 0, 3953, 2),
	(3973, 3950, 'william_topic_taxes', 0, 3954, 3),
	(3974, 3952, 'william_back_citizenship', 0, 3950, 0),
	(3975, 3953, 'william_back_town', 0, 3950, 0),
	(3976, 3954, 'william_back_taxes', 0, 3950, 0)
AS new ON DUPLICATE KEY UPDATE `node_id` = new.`node_id`, `internal_name` = new.`internal_name`, `action` = new.`action`,
`next_node_id` = new.`next_node_id`, `sort_order` = new.`sort_order`;
INSERT INTO `npc_offerings` (`id`, `creature_id`, `kind`, `talk_node_id`, `shop_id`, `spell_shop_id`, `sort_order`) VALUES
	(3961, 60, 6, NULL, NULL, NULL, 1)
AS new ON DUPLICATE KEY UPDATE `creature_id` = new.`creature_id`, `kind` = new.`kind`, `talk_node_id` = new.`talk_node_id`,
`shop_id` = new.`shop_id`, `spell_shop_id` = new.`spell_shop_id`, `sort_order` = new.`sort_order`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('creature.william.role', 'enUS', 'City Hall Officer'),
	('dialogue.william_ans_citizenship.body', 'enUS', 'A traveler who reaches level 19 may swear to this town and become its citizen. A citizen grows past that mark, wears the town''s colours, speaks on its channel, and returns here when they fall. Come to me when you are ready and request citizenship.'),
	('dialogue.william_ans_taxes.body', 'enUS', 'The levy keeps the walls standing and the guards paid. Every citizen carries a share of it.'),
	('dialogue.william_ans_town.body', 'enUS', 'This hall speaks for the town. Its smiths, its healers and its guards serve citizens first, and its gates are home to every one of them.'),
	('dialogue.william_back_citizenship.label', 'enUS', '(back)'),
	('dialogue.william_back_taxes.label', 'enUS', '(back)'),
	('dialogue.william_back_town.label', 'enUS', '(back)'),
	('dialogue.william_greet_1.body', 'enUS', 'Welcome to the City Hall. Papers, petitions and the town ledger all pass through this desk.'),
	('dialogue.william_greet_2.body', 'enUS', 'Another traveler at the hall. Mind the queue, the clerks bite.'),
	('dialogue.william_greet_3.body', 'enUS', 'The town keeps its records here, and I keep the town''s word.'),
	('dialogue.william_talk_root.body', 'enUS', 'What business brings you to the hall?'),
	('dialogue.william_topic_citizenship.label', 'enUS', 'Ask about citizenship'),
	('dialogue.william_topic_taxes.label', 'enUS', 'Ask about the taxes'),
	('dialogue.william_topic_town.label', 'enUS', 'Ask about the town')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
DELETE FROM `localization` WHERE `locale` = 'enUS' AND `key` IN ('dialogue.william_ans_gate.body',
	'dialogue.william_ans_harvest.body', 'dialogue.william_back_gate.label', 'dialogue.william_back_harvest.label',
	'dialogue.william_topic_gate.label', 'dialogue.william_topic_harvest.label');
