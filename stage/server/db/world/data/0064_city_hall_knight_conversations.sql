-- release: 0.3.0-alpha
-- HB-0520 (user addition): the city hall knights get full conversations on William's pattern. Each talk root (0063:
-- 3955 aresden_knight, 3956 elvine_knight) gains four topics (who they are, their god, the failing seal, advice), each
-- answer leading back to the menu: nodes 3957-3960 / 3961-3964, choices 3977-3984 / 3985-3992. Grounded in the
-- compiled lore (Version A): sworn knights of their town's Supreme SafeGuard, Aresien (creation, red) and Eldiniel
-- (balance, blue), Abaddon behind the gods' seal in the Land of Collapse. The roots' bodies become the menu prompt.
INSERT INTO `npc_talk_nodes` (`id`, `internal_name`) VALUES
	(3957, 'aresden_knight_ans_oath'),
	(3958, 'aresden_knight_ans_god'),
	(3959, 'aresden_knight_ans_seal'),
	(3960, 'aresden_knight_ans_advice'),
	(3961, 'elvine_knight_ans_oath'),
	(3962, 'elvine_knight_ans_god'),
	(3963, 'elvine_knight_ans_seal'),
	(3964, 'elvine_knight_ans_advice')
AS new ON DUPLICATE KEY UPDATE `internal_name` = new.`internal_name`;
INSERT INTO `npc_talk_choices` (`id`, `node_id`, `internal_name`, `action`, `next_node_id`, `sort_order`) VALUES
	(3977, 3955, 'aresden_knight_topic_oath', 0, 3957, 1),
	(3978, 3955, 'aresden_knight_topic_god', 0, 3958, 2),
	(3979, 3955, 'aresden_knight_topic_seal', 0, 3959, 3),
	(3980, 3955, 'aresden_knight_topic_advice', 0, 3960, 4),
	(3981, 3957, 'aresden_knight_back_oath', 0, 3955, 0),
	(3982, 3958, 'aresden_knight_back_god', 0, 3955, 0),
	(3983, 3959, 'aresden_knight_back_seal', 0, 3955, 0),
	(3984, 3960, 'aresden_knight_back_advice', 0, 3955, 0),
	(3985, 3956, 'elvine_knight_topic_oath', 0, 3961, 1),
	(3986, 3956, 'elvine_knight_topic_god', 0, 3962, 2),
	(3987, 3956, 'elvine_knight_topic_seal', 0, 3963, 3),
	(3988, 3956, 'elvine_knight_topic_advice', 0, 3964, 4),
	(3989, 3961, 'elvine_knight_back_oath', 0, 3956, 0),
	(3990, 3962, 'elvine_knight_back_god', 0, 3956, 0),
	(3991, 3963, 'elvine_knight_back_seal', 0, 3956, 0),
	(3992, 3964, 'elvine_knight_back_advice', 0, 3956, 0)
AS new ON DUPLICATE KEY UPDATE `node_id` = new.`node_id`, `internal_name` = new.`internal_name`, `action` = new.`action`,
`next_node_id` = new.`next_node_id`, `sort_order` = new.`sort_order`;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('dialogue.aresden_knight_ans_advice.body', 'enUS', 'Choose your town and stand for it. The officer here enlists a citizen as a Combatant.'),
	('dialogue.aresden_knight_ans_god.body', 'enUS', 'Aresien raised the mountains and set the rivers running. Aresden keeps the faith of creation.'),
	('dialogue.aresden_knight_ans_oath.body', 'enUS', 'A sworn knight of Aresden''s Supreme SafeGuard. I hold this hall for the town, under the red banner.'),
	('dialogue.aresden_knight_ans_seal.body', 'enUS', 'The gods sealed Abaddon in the Land of Collapse. The seal weakens, and his monsters creep through.'),
	('dialogue.aresden_knight_back_advice.label', 'enUS', '(back)'),
	('dialogue.aresden_knight_back_god.label', 'enUS', '(back)'),
	('dialogue.aresden_knight_back_oath.label', 'enUS', '(back)'),
	('dialogue.aresden_knight_back_seal.label', 'enUS', '(back)'),
	('dialogue.aresden_knight_talk_root.body', 'enUS', 'Speak, traveler. A knight of Aresden is listening.'),
	('dialogue.aresden_knight_topic_advice.label', 'enUS', 'Any advice?'),
	('dialogue.aresden_knight_topic_god.label', 'enUS', 'Ask about Aresien'),
	('dialogue.aresden_knight_topic_oath.label', 'enUS', 'Who are you?'),
	('dialogue.aresden_knight_topic_seal.label', 'enUS', 'Ask about the seal'),
	('dialogue.elvine_knight_ans_advice.body', 'enUS', 'Weigh your choice, then hold to it. The officer can enlist you as a Combatant when you are ready.'),
	('dialogue.elvine_knight_ans_god.body', 'enUS', 'Eldiniel is the god of balance. Elvine holds that what is made must also be kept in measure.'),
	('dialogue.elvine_knight_ans_oath.body', 'enUS', 'A sworn knight of Elvine''s Supreme SafeGuard. I keep watch over this hall under the blue banner.'),
	('dialogue.elvine_knight_ans_seal.body', 'enUS', 'Abaddon sleeps behind the seal in the Land of Collapse. It frays, and what leaks out walks our roads.'),
	('dialogue.elvine_knight_back_advice.label', 'enUS', '(back)'),
	('dialogue.elvine_knight_back_god.label', 'enUS', '(back)'),
	('dialogue.elvine_knight_back_oath.label', 'enUS', '(back)'),
	('dialogue.elvine_knight_back_seal.label', 'enUS', '(back)'),
	('dialogue.elvine_knight_talk_root.body', 'enUS', 'Be at ease. A knight of Elvine will hear you.'),
	('dialogue.elvine_knight_topic_advice.label', 'enUS', 'Any advice?'),
	('dialogue.elvine_knight_topic_god.label', 'enUS', 'Ask about Eldiniel'),
	('dialogue.elvine_knight_topic_oath.label', 'enUS', 'Who are you?'),
	('dialogue.elvine_knight_topic_seal.label', 'enUS', 'Ask about the seal')
AS new ON DUPLICATE KEY UPDATE `text` = new.`text`;
