-- release: 0.3.1-alpha
-- content sha256: 279f5671d757c3620ee778a6b4132ae2f8c946aa1eb5d1057fae473b4678cb7b
-- content sha256 (name form): ad1df6d31b9f936efb91f0a500d57c2be802d688b1f4bc9d0d90c00df5125387
-- HB-0544: two code tables become data. action_timings holds every animation's frame period, frames per direction
-- and loop flag, one row per (actor_kind, action): actor_kind 1 is the player (shared/game/entity_action.h
-- action_timings, actions 0-11), 2 the creature default (creature.h creature_action_timings, actions 0-4). The
-- values are exactly the constexpr tables they replace. hair_styles names the 8 hair styles (appearance.h
-- appearance_hair_style_count), ids 0-7 being the stored appearance hair_style values.
-- Re-running converges: every row upserts by its key.

INSERT INTO `action_timings` (`id`, `actor_kind`, `action`, `internal_name`, `frame_period_ms`, `frames_per_direction`, `loops`) VALUES
	(1, 1, 0, 'stand_peace', 64, 8, 1),
	(2, 1, 1, 'stand_combat', 64, 8, 1),
	(3, 1, 2, 'walk_peace', 68, 8, 1),
	(4, 1, 3, 'walk_combat', 68, 8, 1),
	(5, 1, 4, 'run', 38, 8, 1),
	(6, 1, 5, 'attack_peace', 74, 8, 0),
	(7, 1, 6, 'attack_combat', 74, 8, 0),
	(8, 1, 7, 'bow_attack', 74, 8, 0),
	(9, 1, 8, 'spell_charge', 80, 16, 0),
	(10, 1, 9, 'pickup', 100, 4, 0),
	(11, 1, 10, 'hit', 64, 4, 0),
	(12, 1, 11, 'dying', 80, 8, 0),
	(13, 2, 0, 'stand', 150, 4, 1),
	(14, 2, 1, 'walk', 80, 4, 1),
	(15, 2, 2, 'attack', 90, 4, 0),
	(16, 2, 3, 'hit', 110, 4, 0),
	(17, 2, 4, 'dying', 140, 4, 0)
AS n ON DUPLICATE KEY UPDATE
	`actor_kind` = n.`actor_kind`,
	`action` = n.`action`,
	`internal_name` = n.`internal_name`,
	`frame_period_ms` = n.`frame_period_ms`,
	`frames_per_direction` = n.`frames_per_direction`,
	`loops` = n.`loops`;

INSERT INTO `hair_styles` (`id`, `internal_name`) VALUES
	(0, 'hair_0'),
	(1, 'hair_1'),
	(2, 'hair_2'),
	(3, 'hair_3'),
	(4, 'hair_4'),
	(5, 'hair_5'),
	(6, 'hair_6'),
	(7, 'hair_7')
AS n ON DUPLICATE KEY UPDATE
	`internal_name` = n.`internal_name`;
