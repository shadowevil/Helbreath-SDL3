-- release: 0.1.2-alpha
-- content sha256: 1c8a4544cea1b74a4cb66281eccacd39f7356e3e6be3f63806833174d16b0381
-- content sha256 (name form): b6c2195aadd77361e83c0f685bf53319bcbb2f4395e2236ee75c38fba059ff7a
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0388 (user ruling, 2026-10-07): the Resurrection Wand also lowers the wearer's outgoing spell damage by 10%. A new
-- effect kind, magic_damage_penalty (5 in game::item_effect, shared/game/item.h: on_cast, the wearer's spell damage
-- loses value_min percent), so the model's item_effects.kind CHECK widens to heal..magic_damage_penalty and retires the
-- old heal..mana_save range. Widening is not destructive: every row already holds 1..4, so the new CHECK is applied
-- additively (Schemata R35) and the retired one dropped as widening, on an ordinary boot, before this file runs.
--   item_effects 11 magic_damage_penalty_10: kind 5, on_cast (2), 10..10, no cooldown. Id 11 follows 10.
--   item 30 resurrection_wand: effect_id2 = 11 (effect_id1 stays 7, mana_save_30).
--   enUS effect.magic_damage_penalty.description (text is keyed by kind) and the wand's description, which now says it.
--   The two damage effects read as a signed percent (user ruling, 2026-10-07): "Spells deal -N% damage.", and
--   effect.magic_damage_bonus.description (0017's "Spells strike N% harder.") becomes "Spells deal +N% damage.".
INSERT INTO `item_effects` (`id`, `effect_name`, `kind`, `trigger_type`, `value_min`, `value_max`, `cooldown_ms`) VALUES
	(11, 'magic_damage_penalty_10', 5, 2, 10, 10, 0);
UPDATE `items` SET `effect_id2` = 11 WHERE `id` = 30 AND `item_name` = 'resurrection_wand' AND `effect_id1` = 7;
INSERT INTO `localization` (`key`, `locale`, `text`) VALUES
	('effect.magic_damage_penalty.description', 'enUS', 'Spells deal -{value_min}% damage.');
UPDATE `localization` SET `text` = 'A pale wand that answers to life, held in the right hand. The spells it sends strike softer, and only a caster holding it may call on Resurrection.' WHERE `key` = 'item.resurrection_wand.description' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'Spells deal +{value_min}% damage.' WHERE `key` = 'effect.magic_damage_bonus.description' AND `locale` = 'enUS';
