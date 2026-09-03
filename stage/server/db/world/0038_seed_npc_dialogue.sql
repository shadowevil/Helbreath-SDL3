-- release: 0.0.1-alpha
-- world.db schema v38: seed the NPC dialogue content for the 7 named town keepers (gail, gandalf,
-- howard, kennedy, shopkeeper_weapon [Marta], tom, william). Each keeper becomes interactable and gets:
-- a role line (localization 'creature.<name>.role', riding the existing loc_creature cache slice), 3
-- rollable greetings, one 'talk' offering pointing at its talk-tree root, and a root node whose 3 topic
-- choices branch to a short in-character response node with a "(back)" choice returning to the root.
-- Leave is NOT authored - the client always injects it. Wording sourced from the retired lang.json
-- npc.* entries (role + greeting + topics) with the missing pieces written in each keeper's voice.
-- Ids are explicit (choices reference next_node_id); each NPC owns a disjoint id block.

------------------------------------------------------------------------------
-- Gail - Scholar of the Archive (ids 3701-3735)
------------------------------------------------------------------------------
UPDATE creatures SET interactable = 1 WHERE internal_name = 'gail';

INSERT INTO npc_greetings (id, creature_id, internal_name) VALUES
	(3701, (SELECT id FROM creatures WHERE internal_name='gail'), 'gail_greet_1'),
	(3702, (SELECT id FROM creatures WHERE internal_name='gail'), 'gail_greet_2'),
	(3703, (SELECT id FROM creatures WHERE internal_name='gail'), 'gail_greet_3');

INSERT INTO npc_talk_nodes (id, internal_name) VALUES
	(3710, 'gail_talk_root'),
	(3711, 'gail_ans_studying'),
	(3712, 'gail_ans_courier'),
	(3713, 'gail_ans_old_war');

INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(3720, (SELECT id FROM creatures WHERE internal_name='gail'), 1, 3710, 0);

INSERT INTO npc_talk_choices (id, node_id, internal_name, action, next_node_id, sort_order) VALUES
	(3730, 3710, 'gail_topic_studying', 0, 3711, 0),
	(3731, 3710, 'gail_topic_courier',  0, 3712, 1),
	(3732, 3710, 'gail_topic_old_war',  0, 3713, 2),
	(3733, 3711, 'gail_back_studying',  0, 3710, 0),
	(3734, 3712, 'gail_back_courier',   0, 3710, 0),
	(3735, 3713, 'gail_back_old_war',   0, 3710, 0);

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.gail.role',               'enUS', 'Scholar of the Archive',                            strftime('%s','now')*1000),
	('dialogue.gail_greet_1.body',       'enUS', 'Ah, a reader''s eye! The archive keeps more secrets than it lends.', strftime('%s','now')*1000),
	('dialogue.gail_greet_2.body',       'enUS', 'Mind the dust, friend - some of these tomes predate the wall.',      strftime('%s','now')*1000),
	('dialogue.gail_greet_3.body',       'enUS', 'You have the look of someone chasing an answer.',   strftime('%s','now')*1000),
	('dialogue.gail_talk_root.body',     'enUS', 'Ask, and I may point you to the right shelf.',      strftime('%s','now')*1000),
	('dialogue.gail_topic_studying.label','enUS','What are you studying?',                            strftime('%s','now')*1000),
	('dialogue.gail_topic_courier.label', 'enUS','Any work for a courier?',                           strftime('%s','now')*1000),
	('dialogue.gail_topic_old_war.label', 'enUS','Tell me of the old war',                            strftime('%s','now')*1000),
	('dialogue.gail_ans_studying.body',  'enUS', 'The migration of the frost-wyrms, mostly. Dull to some; the whole map to others.', strftime('%s','now')*1000),
	('dialogue.gail_ans_courier.body',   'enUS', 'Perhaps. Bring me a clean copy of the east ledgers and we will talk pay.',         strftime('%s','now')*1000),
	('dialogue.gail_ans_old_war.body',   'enUS', 'It ended in a treaty no one reads and a wall no one trusts. Ask the guards.',      strftime('%s','now')*1000),
	('dialogue.gail_back_studying.label','enUS', '(back)',                                            strftime('%s','now')*1000),
	('dialogue.gail_back_courier.label', 'enUS', '(back)',                                            strftime('%s','now')*1000),
	('dialogue.gail_back_old_war.label', 'enUS', '(back)',                                            strftime('%s','now')*1000);

------------------------------------------------------------------------------
-- Gandalf - Archmage of the Tower (ids 3741-3775)
------------------------------------------------------------------------------
UPDATE creatures SET interactable = 1 WHERE internal_name = 'gandalf';

INSERT INTO npc_greetings (id, creature_id, internal_name) VALUES
	(3741, (SELECT id FROM creatures WHERE internal_name='gandalf'), 'gandalf_greet_1'),
	(3742, (SELECT id FROM creatures WHERE internal_name='gandalf'), 'gandalf_greet_2'),
	(3743, (SELECT id FROM creatures WHERE internal_name='gandalf'), 'gandalf_greet_3');

INSERT INTO npc_talk_nodes (id, internal_name) VALUES
	(3750, 'gandalf_talk_root'),
	(3751, 'gandalf_ans_frays'),
	(3752, 'gandalf_ans_teach'),
	(3753, 'gandalf_ans_wares');

INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(3760, (SELECT id FROM creatures WHERE internal_name='gandalf'), 1, 3750, 0);

INSERT INTO npc_talk_choices (id, node_id, internal_name, action, next_node_id, sort_order) VALUES
	(3770, 3750, 'gandalf_topic_frays', 0, 3751, 0),
	(3771, 3750, 'gandalf_topic_teach', 0, 3752, 1),
	(3772, 3750, 'gandalf_topic_wares', 0, 3753, 2),
	(3773, 3751, 'gandalf_back_frays',  0, 3750, 0),
	(3774, 3752, 'gandalf_back_teach',  0, 3750, 0),
	(3775, 3753, 'gandalf_back_wares',  0, 3750, 0);

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.gandalf.role',             'enUS', 'Archmage of the Tower',                             strftime('%s','now')*1000),
	('dialogue.gandalf_greet_1.body',     'enUS', 'The threads of magic fray at the kingdom''s edge, and few still notice.', strftime('%s','now')*1000),
	('dialogue.gandalf_greet_2.body',     'enUS', 'I have watched you approach for longer than you know, traveler.',         strftime('%s','now')*1000),
	('dialogue.gandalf_greet_3.body',     'enUS', 'Few climb the tower stairs for good news. Speak, then.',                  strftime('%s','now')*1000),
	('dialogue.gandalf_talk_root.body',   'enUS', 'Ask your question. The tower keeps its own counsel; I do not.',           strftime('%s','now')*1000),
	('dialogue.gandalf_topic_frays.label','enUS', 'What frays the magic?',                             strftime('%s','now')*1000),
	('dialogue.gandalf_topic_teach.label','enUS', 'Teach me what you know',                            strftime('%s','now')*1000),
	('dialogue.gandalf_topic_wares.label','enUS', 'Show me your wares',                                strftime('%s','now')*1000),
	('dialogue.gandalf_ans_frays.body',   'enUS', 'Something east of the wall pulls at the weave. Old wards failing - or something waking beneath them. I have not decided which answer frightens me more.', strftime('%s','now')*1000),
	('dialogue.gandalf_ans_teach.body',   'enUS', 'Magic is not taught, it is survived. Master your footing first; then we will speak of the higher arts.', strftime('%s','now')*1000),
	('dialogue.gandalf_ans_wares.body',   'enUS', 'My scrolls and reagents are not yet laid out for trade. Return when the tower''s ledgers are in order.', strftime('%s','now')*1000),
	('dialogue.gandalf_back_frays.label', 'enUS', '(back)',                                            strftime('%s','now')*1000),
	('dialogue.gandalf_back_teach.label', 'enUS', '(back)',                                            strftime('%s','now')*1000),
	('dialogue.gandalf_back_wares.label', 'enUS', '(back)',                                            strftime('%s','now')*1000);

------------------------------------------------------------------------------
-- Howard - Town Guard (ids 3781-3815)
------------------------------------------------------------------------------
UPDATE creatures SET interactable = 1 WHERE internal_name = 'howard';

INSERT INTO npc_greetings (id, creature_id, internal_name) VALUES
	(3781, (SELECT id FROM creatures WHERE internal_name='howard'), 'howard_greet_1'),
	(3782, (SELECT id FROM creatures WHERE internal_name='howard'), 'howard_greet_2'),
	(3783, (SELECT id FROM creatures WHERE internal_name='howard'), 'howard_greet_3');

INSERT INTO npc_talk_nodes (id, internal_name) VALUES
	(3790, 'howard_talk_root'),
	(3791, 'howard_ans_raids'),
	(3792, 'howard_ans_crime'),
	(3793, 'howard_ans_passing');

INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(3800, (SELECT id FROM creatures WHERE internal_name='howard'), 1, 3790, 0);

INSERT INTO npc_talk_choices (id, node_id, internal_name, action, next_node_id, sort_order) VALUES
	(3810, 3790, 'howard_topic_raids',   0, 3791, 0),
	(3811, 3790, 'howard_topic_crime',   0, 3792, 1),
	(3812, 3790, 'howard_topic_passing', 0, 3793, 2),
	(3813, 3791, 'howard_back_raids',    0, 3790, 0),
	(3814, 3792, 'howard_back_crime',    0, 3790, 0),
	(3815, 3793, 'howard_back_passing',  0, 3790, 0);

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.howard.role',              'enUS', 'Town Guard',                                        strftime('%s','now')*1000),
	('dialogue.howard_greet_1.body',      'enUS', 'Move along, or state your business.',               strftime('%s','now')*1000),
	('dialogue.howard_greet_2.body',      'enUS', 'The gate''s been jumpy since the raids picked up east of the wall.', strftime('%s','now')*1000),
	('dialogue.howard_greet_3.body',      'enUS', 'Keep your blade tied in town, stranger. We have rules here.',        strftime('%s','now')*1000),
	('dialogue.howard_talk_root.body',    'enUS', 'Make it quick - I am on watch.',                    strftime('%s','now')*1000),
	('dialogue.howard_topic_raids.label', 'enUS', 'What raids?',                                       strftime('%s','now')*1000),
	('dialogue.howard_topic_crime.label', 'enUS', 'Report a crime',                                    strftime('%s','now')*1000),
	('dialogue.howard_topic_passing.label','enUS','Just passing through',                              strftime('%s','now')*1000),
	('dialogue.howard_ans_raids.body',    'enUS', 'Bandits, mostly - and worse things wearing bandit leathers. They probe the east wall at night. Keep off the road after dark.', strftime('%s','now')*1000),
	('dialogue.howard_ans_crime.body',    'enUS', 'Give me a name and a witness and the council will hear it. Without either, keep your accusations to yourself.', strftime('%s','now')*1000),
	('dialogue.howard_ans_passing.body',  'enUS', 'Then pass. Stay off the walls, mind the guards, and we will get along fine.', strftime('%s','now')*1000),
	('dialogue.howard_back_raids.label',  'enUS', '(back)',                                            strftime('%s','now')*1000),
	('dialogue.howard_back_crime.label',  'enUS', '(back)',                                            strftime('%s','now')*1000),
	('dialogue.howard_back_passing.label','enUS', '(back)',                                            strftime('%s','now')*1000);

------------------------------------------------------------------------------
-- Kennedy - Town Councilman (ids 3821-3855)
------------------------------------------------------------------------------
UPDATE creatures SET interactable = 1 WHERE internal_name = 'kennedy';

INSERT INTO npc_greetings (id, creature_id, internal_name) VALUES
	(3821, (SELECT id FROM creatures WHERE internal_name='kennedy'), 'kennedy_greet_1'),
	(3822, (SELECT id FROM creatures WHERE internal_name='kennedy'), 'kennedy_greet_2'),
	(3823, (SELECT id FROM creatures WHERE internal_name='kennedy'), 'kennedy_greet_3');

INSERT INTO npc_talk_nodes (id, internal_name) VALUES
	(3830, 'kennedy_talk_root'),
	(3831, 'kennedy_ans_taxes'),
	(3832, 'kennedy_ans_service'),
	(3833, 'kennedy_ans_bounties');

INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(3840, (SELECT id FROM creatures WHERE internal_name='kennedy'), 1, 3830, 0);

INSERT INTO npc_talk_choices (id, node_id, internal_name, action, next_node_id, sort_order) VALUES
	(3850, 3830, 'kennedy_topic_taxes',    0, 3831, 0),
	(3851, 3830, 'kennedy_topic_service',  0, 3832, 1),
	(3852, 3830, 'kennedy_topic_bounties', 0, 3833, 2),
	(3853, 3831, 'kennedy_back_taxes',     0, 3830, 0),
	(3854, 3832, 'kennedy_back_service',   0, 3830, 0),
	(3855, 3833, 'kennedy_back_bounties',  0, 3830, 0);

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.kennedy.role',               'enUS', 'Town Councilman',                                 strftime('%s','now')*1000),
	('dialogue.kennedy_greet_1.body',       'enUS', 'The council thanks you for your patience, citizen.', strftime('%s','now')*1000),
	('dialogue.kennedy_greet_2.body',       'enUS', 'Coin flows slow and tempers run hot, but order holds.', strftime('%s','now')*1000),
	('dialogue.kennedy_greet_3.body',       'enUS', 'Ah, a citizen with initiative. A rare and taxable resource.', strftime('%s','now')*1000),
	('dialogue.kennedy_talk_root.body',     'enUS', 'What is it you need?',                            strftime('%s','now')*1000),
	('dialogue.kennedy_topic_taxes.label',  'enUS', 'Ask about the taxes',                             strftime('%s','now')*1000),
	('dialogue.kennedy_topic_service.label','enUS', 'Offer your service',                              strftime('%s','now')*1000),
	('dialogue.kennedy_topic_bounties.label','enUS','Any bounties posted?',                            strftime('%s','now')*1000),
	('dialogue.kennedy_ans_taxes.body',     'enUS', 'The levy pays for walls, wells, and the guards who keep both. Grumble if you must, but pay by season''s end.', strftime('%s','now')*1000),
	('dialogue.kennedy_ans_service.body',   'enUS', 'Eager hands are welcome. Prove yourself around town and the council will find work worthy of you.', strftime('%s','now')*1000),
	('dialogue.kennedy_ans_bounties.body',  'enUS', 'Nothing sealed yet. The east-road raids may change that soon - check back once the council votes.', strftime('%s','now')*1000),
	('dialogue.kennedy_back_taxes.label',   'enUS', '(back)',                                          strftime('%s','now')*1000),
	('dialogue.kennedy_back_service.label', 'enUS', '(back)',                                          strftime('%s','now')*1000),
	('dialogue.kennedy_back_bounties.label','enUS', '(back)',                                          strftime('%s','now')*1000);

------------------------------------------------------------------------------
-- Marta - General Goods (creature internal_name 'shopkeeper_weapon'; ids 3861-3895).
-- The dialogue rows use her persona prefix 'marta_' (they join to the creature by id, not name);
-- her display name is corrected from the placeholder 'Shopkeeper' to 'Marta' to match the persona.
------------------------------------------------------------------------------
UPDATE creatures SET interactable = 1 WHERE internal_name = 'shopkeeper_weapon';

UPDATE localization SET text = 'Marta', date_updated = strftime('%s','now')*1000
	WHERE key = 'creature.shopkeeper_weapon.name' AND locale = 'enUS';

INSERT INTO npc_greetings (id, creature_id, internal_name) VALUES
	(3861, (SELECT id FROM creatures WHERE internal_name='shopkeeper_weapon'), 'marta_greet_1'),
	(3862, (SELECT id FROM creatures WHERE internal_name='shopkeeper_weapon'), 'marta_greet_2'),
	(3863, (SELECT id FROM creatures WHERE internal_name='shopkeeper_weapon'), 'marta_greet_3');

INSERT INTO npc_talk_nodes (id, internal_name) VALUES
	(3870, 'marta_talk_root'),
	(3871, 'marta_ans_stock'),
	(3872, 'marta_ans_rumors'),
	(3873, 'marta_ans_sell');

INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(3880, (SELECT id FROM creatures WHERE internal_name='shopkeeper_weapon'), 1, 3870, 0);

INSERT INTO npc_talk_choices (id, node_id, internal_name, action, next_node_id, sort_order) VALUES
	(3890, 3870, 'marta_topic_stock',  0, 3871, 0),
	(3891, 3870, 'marta_topic_rumors', 0, 3872, 1),
	(3892, 3870, 'marta_topic_sell',   0, 3873, 2),
	(3893, 3871, 'marta_back_stock',   0, 3870, 0),
	(3894, 3872, 'marta_back_rumors',  0, 3870, 0),
	(3895, 3873, 'marta_back_sell',    0, 3870, 0);

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.shopkeeper_weapon.role', 'enUS', 'General Goods',                                       strftime('%s','now')*1000),
	('dialogue.marta_greet_1.body',     'enUS', 'Welcome to my little shop, dearie - fresh potions, sturdy packs, and the fairest prices this side of the wall.', strftime('%s','now')*1000),
	('dialogue.marta_greet_2.body',     'enUS', 'Mind the step, love. Everything on the shelves is for sale; everything behind the counter is not.', strftime('%s','now')*1000),
	('dialogue.marta_greet_3.body',     'enUS', 'Back again? Good - coin has been shy around here lately.', strftime('%s','now')*1000),
	('dialogue.marta_talk_root.body',   'enUS', 'What can Marta do for you today?',                    strftime('%s','now')*1000),
	('dialogue.marta_topic_stock.label','enUS', 'Show me your stock',                                  strftime('%s','now')*1000),
	('dialogue.marta_topic_rumors.label','enUS','Any rumors today?',                                   strftime('%s','now')*1000),
	('dialogue.marta_topic_sell.label', 'enUS', 'I''d like to sell',                                   strftime('%s','now')*1000),
	('dialogue.marta_ans_stock.body',   'enUS', 'The shelves are being restocked as we speak. Come back shortly and I will lay it all out for you.', strftime('%s','now')*1000),
	('dialogue.marta_ans_rumors.body',  'enUS', 'They say the blacksmith is short on ore and the guards short on sleep. Buy something and I might remember the juicier ones.', strftime('%s','now')*1000),
	('dialogue.marta_ans_sell.body',    'enUS', 'I buy honest goods at honest prices - but my coin chest is with the moneylender today. Try me again soon, dearie.', strftime('%s','now')*1000),
	('dialogue.marta_back_stock.label', 'enUS', '(back)',                                              strftime('%s','now')*1000),
	('dialogue.marta_back_rumors.label','enUS', '(back)',                                              strftime('%s','now')*1000),
	('dialogue.marta_back_sell.label',  'enUS', '(back)',                                              strftime('%s','now')*1000);

------------------------------------------------------------------------------
-- Tom - Blacksmith (ids 3901-3935)
------------------------------------------------------------------------------
UPDATE creatures SET interactable = 1 WHERE internal_name = 'tom';

INSERT INTO npc_greetings (id, creature_id, internal_name) VALUES
	(3901, (SELECT id FROM creatures WHERE internal_name='tom'), 'tom_greet_1'),
	(3902, (SELECT id FROM creatures WHERE internal_name='tom'), 'tom_greet_2'),
	(3903, (SELECT id FROM creatures WHERE internal_name='tom'), 'tom_greet_3');

INSERT INTO npc_talk_nodes (id, internal_name) VALUES
	(3910, 'tom_talk_root'),
	(3911, 'tom_ans_repair'),
	(3912, 'tom_ans_weapons'),
	(3913, 'tom_ans_ore');

INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(3920, (SELECT id FROM creatures WHERE internal_name='tom'), 1, 3910, 0);

INSERT INTO npc_talk_choices (id, node_id, internal_name, action, next_node_id, sort_order) VALUES
	(3930, 3910, 'tom_topic_repair',  0, 3911, 0),
	(3931, 3910, 'tom_topic_weapons', 0, 3912, 1),
	(3932, 3910, 'tom_topic_ore',     0, 3913, 2),
	(3933, 3911, 'tom_back_repair',   0, 3910, 0),
	(3934, 3912, 'tom_back_weapons',  0, 3910, 0),
	(3935, 3913, 'tom_back_ore',      0, 3910, 0);

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.tom.role',              'enUS', 'Blacksmith',                                           strftime('%s','now')*1000),
	('dialogue.tom_greet_1.body',      'enUS', 'Steel doesn''t sharpen itself. Tell me what you need, and make it quick - the forge won''t wait.', strftime('%s','now')*1000),
	('dialogue.tom_greet_2.body',      'enUS', 'Watch the sparks. What do you need?',                  strftime('%s','now')*1000),
	('dialogue.tom_greet_3.body',      'enUS', 'If it''s bent, I straighten it. If it''s broken, I make it better.', strftime('%s','now')*1000),
	('dialogue.tom_talk_root.body',    'enUS', 'Speak up - the forge won''t wait.',                    strftime('%s','now')*1000),
	('dialogue.tom_topic_repair.label','enUS', 'Repair my equipment',                                  strftime('%s','now')*1000),
	('dialogue.tom_topic_weapons.label','enUS','Show me your weapons',                                 strftime('%s','now')*1000),
	('dialogue.tom_topic_ore.label',   'enUS', 'Ask about the ore shortage',                           strftime('%s','now')*1000),
	('dialogue.tom_ans_repair.body',   'enUS', 'Lay it on the bench and - hm. My repair tongs are still at the smelter. Bring your gear back in a few days.', strftime('%s','now')*1000),
	('dialogue.tom_ans_weapons.body',  'enUS', 'The rack is half-empty until the next ore shipment, and what''s left is spoken for. Soon, friend.', strftime('%s','now')*1000),
	('dialogue.tom_ans_ore.body',      'enUS', 'The east mine sends half loads and full excuses. If the road were safer, you''d see steel on every rack.', strftime('%s','now')*1000),
	('dialogue.tom_back_repair.label', 'enUS', '(back)',                                               strftime('%s','now')*1000),
	('dialogue.tom_back_weapons.label','enUS', '(back)',                                               strftime('%s','now')*1000),
	('dialogue.tom_back_ore.label',    'enUS', '(back)',                                               strftime('%s','now')*1000);

------------------------------------------------------------------------------
-- William - Farmhand (ids 3941-3975)
------------------------------------------------------------------------------
UPDATE creatures SET interactable = 1 WHERE internal_name = 'william';

INSERT INTO npc_greetings (id, creature_id, internal_name) VALUES
	(3941, (SELECT id FROM creatures WHERE internal_name='william'), 'william_greet_1'),
	(3942, (SELECT id FROM creatures WHERE internal_name='william'), 'william_greet_2'),
	(3943, (SELECT id FROM creatures WHERE internal_name='william'), 'william_greet_3');

INSERT INTO npc_talk_nodes (id, internal_name) VALUES
	(3950, 'william_talk_root'),
	(3951, 'william_ans_hand'),
	(3952, 'william_ans_harvest'),
	(3953, 'william_ans_gate');

INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(3960, (SELECT id FROM creatures WHERE internal_name='william'), 1, 3950, 0);

INSERT INTO npc_talk_choices (id, node_id, internal_name, action, next_node_id, sort_order) VALUES
	(3970, 3950, 'william_topic_hand',    0, 3951, 0),
	(3971, 3950, 'william_topic_harvest', 0, 3952, 1),
	(3972, 3950, 'william_topic_gate',    0, 3953, 2),
	(3973, 3951, 'william_back_hand',     0, 3950, 0),
	(3974, 3952, 'william_back_harvest',  0, 3950, 0),
	(3975, 3953, 'william_back_gate',     0, 3950, 0);

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.william.role',             'enUS', 'Farmhand',                                          strftime('%s','now')*1000),
	('dialogue.william_greet_1.body',     'enUS', 'Oh - didn''t see you there. Been hauling feed since dawn.', strftime('%s','now')*1000),
	('dialogue.william_greet_2.body',     'enUS', 'If you''re headed to the fields, mind the south gate; the fence is down again.', strftime('%s','now')*1000),
	('dialogue.william_greet_3.body',     'enUS', 'You look like you''ve walked a fair way. Water barrel''s by the barn - help yourself.', strftime('%s','now')*1000),
	('dialogue.william_talk_root.body',   'enUS', 'Happy to chat while I work. What''s on your mind?',  strftime('%s','now')*1000),
	('dialogue.william_topic_hand.label', 'enUS', 'Need a hand?',                                      strftime('%s','now')*1000),
	('dialogue.william_topic_harvest.label','enUS','Ask about the harvest',                            strftime('%s','now')*1000),
	('dialogue.william_topic_gate.label', 'enUS', 'Where''s the south gate?',                          strftime('%s','now')*1000),
	('dialogue.william_ans_hand.body',    'enUS', 'Always! But the foreman does the hiring, and he''s off at the mill. Swing by again after the harvest cart returns.', strftime('%s','now')*1000),
	('dialogue.william_ans_harvest.body', 'enUS', 'Wheat''s come in fair, roots better. If the rain holds off a week more, we''ll fill every cellar in town.', strftime('%s','now')*1000),
	('dialogue.william_ans_gate.body',    'enUS', 'Follow the cart ruts past the barn and keep the fence on your left. Can''t miss it - it''s the gap with no gate in it.', strftime('%s','now')*1000),
	('dialogue.william_back_hand.label',  'enUS', '(back)',                                            strftime('%s','now')*1000),
	('dialogue.william_back_harvest.label','enUS','(back)',                                            strftime('%s','now')*1000),
	('dialogue.william_back_gate.label',  'enUS', '(back)',                                            strftime('%s','now')*1000);
