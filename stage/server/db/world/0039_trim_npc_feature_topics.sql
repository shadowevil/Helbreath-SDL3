-- release: 0.0.1-alpha
-- world.db schema v39: trim the NPC talk topics that promise unbuilt systems (shop / buy / sell / repair
-- / train / quest / bounties / service). The 0038 seed carried these labels over from the old placeholder
-- text; until those systems exist the buttons read as broken features, so they are removed for now. Only
-- plain lore topics remain and the whole talk-tree WIRING (tables, offerings, cache path) is untouched -
-- restoring a topic later is a normal seed insert. Each removal drops the root topic choice, its answer
-- node (whose "(back)" choice cascades away with it), and the three localization rows they used.

-- root topic buttons (the choices shown on each NPC's talk root)
DELETE FROM npc_talk_choices WHERE internal_name IN (
	'gail_topic_courier',                              -- "Any work for a courier?" (job/quest)
	'gandalf_topic_teach', 'gandalf_topic_wares',      -- train, shop
	'howard_topic_crime',                              -- "Report a crime" (justice service)
	'kennedy_topic_service', 'kennedy_topic_bounties', -- service, bounties
	'marta_topic_stock', 'marta_topic_sell',           -- shop, sell
	'tom_topic_repair', 'tom_topic_weapons',           -- repair, shop
	'william_topic_hand'                               -- "Need a hand?" (hiring/job)
);

-- the answer nodes those topics branched to (ON DELETE CASCADE also removes each node's "(back)" choice)
DELETE FROM npc_talk_nodes WHERE internal_name IN (
	'gail_ans_courier',
	'gandalf_ans_teach', 'gandalf_ans_wares',
	'howard_ans_crime',
	'kennedy_ans_service', 'kennedy_ans_bounties',
	'marta_ans_stock', 'marta_ans_sell',
	'tom_ans_repair', 'tom_ans_weapons',
	'william_ans_hand'
);

-- the localization rows for each removed topic (label), its answer (body), and its "(back)" choice (label)
DELETE FROM localization WHERE key IN (
	'dialogue.gail_topic_courier.label',    'dialogue.gail_ans_courier.body',    'dialogue.gail_back_courier.label',
	'dialogue.gandalf_topic_teach.label',   'dialogue.gandalf_ans_teach.body',   'dialogue.gandalf_back_teach.label',
	'dialogue.gandalf_topic_wares.label',   'dialogue.gandalf_ans_wares.body',   'dialogue.gandalf_back_wares.label',
	'dialogue.howard_topic_crime.label',    'dialogue.howard_ans_crime.body',    'dialogue.howard_back_crime.label',
	'dialogue.kennedy_topic_service.label', 'dialogue.kennedy_ans_service.body', 'dialogue.kennedy_back_service.label',
	'dialogue.kennedy_topic_bounties.label','dialogue.kennedy_ans_bounties.body','dialogue.kennedy_back_bounties.label',
	'dialogue.marta_topic_stock.label',     'dialogue.marta_ans_stock.body',     'dialogue.marta_back_stock.label',
	'dialogue.marta_topic_sell.label',      'dialogue.marta_ans_sell.body',      'dialogue.marta_back_sell.label',
	'dialogue.tom_topic_repair.label',      'dialogue.tom_ans_repair.body',      'dialogue.tom_back_repair.label',
	'dialogue.tom_topic_weapons.label',     'dialogue.tom_ans_weapons.body',     'dialogue.tom_back_weapons.label',
	'dialogue.william_topic_hand.label',    'dialogue.william_ans_hand.body',    'dialogue.william_back_hand.label'
);
