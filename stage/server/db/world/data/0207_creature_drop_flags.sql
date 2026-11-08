-- release: 0.4.5-alpha
-- HB-0875: creature drops, wave 1 (plans/creature_drops.md sect. 4-5). The model adds drop_lists, drop_list_entries and the
--   creatures drop columns (primary_drop_list_id, secondary_drop_list_id, drop_passes_min / max, gold_drop_chance,
--   gold_drop_min / max, drops_nothing). The old creatures.gold_min / gold_max stay in the model, unread: the append-only
--   baselines still write them.
-- drops_nothing = 1 for what 1999 never dropped from (types dummy 34, guard 21, crop 64): dummy 7, attack_dummy 8,
--   training_dummy 101, guard_aresden 56, guard_elvine 57, guard_neutral 58, crops 49, and (user ruling 2026-11-05) the
--   city hall knights aresden_knight 102 and elvine_knight 103.
-- gold_drop_chance = 0.21 for every other creature (1999's roughly one kill in five); the gold amounts and the drop lists
--   come later, so gold_drop_min / max stay 0 and no list exists yet.

UPDATE `creatures` SET `drops_nothing` = 1 WHERE (`id`, `internal_name`) IN ((7, 'dummy'), (8, 'attack_dummy'), (49, 'crops'),
	(56, 'guard_aresden'), (57, 'guard_elvine'), (58, 'guard_neutral'), (101, 'training_dummy'), (102, 'aresden_knight'),
	(103, 'elvine_knight'));

UPDATE `creatures` SET `gold_drop_chance` = 0.2100 WHERE `drops_nothing` = 0;
