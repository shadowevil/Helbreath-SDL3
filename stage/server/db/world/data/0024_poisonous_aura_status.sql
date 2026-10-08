-- release: 0.2.0-alpha
-- content sha256: fbbb513a09146375e24e5a7df4aee0a4798bfd21a6bf93de27a31b33f1ab1828
-- content sha256 (name form): b580d18957a5458584ed5568b6afccc948ccb43cc3758230101c2248a1a65538
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0409: the first visual-only status effect. A visual aura is a status effect row with no gameplay effect: it travels
-- through the existing status messages and the client draws its display (here `poison_puffs`, a staggered trail of fading
-- green cloud puffs left on the tiles a poisonous creature walks). Every gameplay column is neutral - nothing blocked, speed
-- 100%, no damage floor, no defense, magic damage 100%, speed factor 1.0, nothing breaks it, no ticks (default_tick_ms 0),
-- one stack, refresh on reapply (1), gone at death (persists_through_death 0), not positive, no exclusive group. Ids run
-- 1..18 with no reserved range, so this takes the next, 19. No localization rows: nothing shows this status to the player
-- as a named icon, so it has no name or description to read.
INSERT INTO `status_effects` (`id`, `internal_name`, `positive`, `exclusive_group`, `max_stacks`, `default_tick_ms`, `blocks_move`, `blocks_attack`, `blocks_cast`, `blocks_pickup`, `speed_scale_pct`, `damage_floor_hp`, `defense_bonus`, `magic_damage_pct`, `display_id`, `speed_modifier_factor`, `breaks_on_damage`, `cast_success_modifier_pct`, `jumbles_chat`, `hides_from_enemies`, `inverts_movement`, `disguises_factions`, `breaks_on_cast`, `breaks_on_attack`, `masks_identity`, `persists_through_death`, `reapply_policy`) VALUES
	(19, 'poisonous_aura', 0, 0, 1, 0, 0, 0, 0, 0, 100, 0, 0, 100, 'poison_puffs', 1.0e0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `internal_name` = new.`internal_name`, `positive` = new.`positive`, `exclusive_group` = new.`exclusive_group`, `max_stacks` = new.`max_stacks`, `default_tick_ms` = new.`default_tick_ms`, `blocks_move` = new.`blocks_move`, `blocks_attack` = new.`blocks_attack`, `blocks_cast` = new.`blocks_cast`, `blocks_pickup` = new.`blocks_pickup`, `speed_scale_pct` = new.`speed_scale_pct`, `damage_floor_hp` = new.`damage_floor_hp`, `defense_bonus` = new.`defense_bonus`, `magic_damage_pct` = new.`magic_damage_pct`, `display_id` = new.`display_id`, `speed_modifier_factor` = new.`speed_modifier_factor`, `breaks_on_damage` = new.`breaks_on_damage`, `cast_success_modifier_pct` = new.`cast_success_modifier_pct`, `jumbles_chat` = new.`jumbles_chat`, `hides_from_enemies` = new.`hides_from_enemies`, `inverts_movement` = new.`inverts_movement`, `disguises_factions` = new.`disguises_factions`, `breaks_on_cast` = new.`breaks_on_cast`, `breaks_on_attack` = new.`breaks_on_attack`, `masks_identity` = new.`masks_identity`, `persists_through_death` = new.`persists_through_death`, `reapply_policy` = new.`reapply_policy`;
