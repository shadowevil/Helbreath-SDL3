-- release: 0.2.0-alpha
-- content sha256: 46ca4b731fc133845c30991dbc3a3ec886958fc58c149f489c0371f5272a3f56
-- content sha256 (name form): ab1ab5d01677efaa6e7e9f4a549d4f7d4d89a108f654c4d6cf73e5cf7f218b60
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0418: a Berserk-modifier creature spawned without the Berserk glow, because the modifier's aura named status 11 `berserk`
-- (the spell's status, which has a gameplay effect) and `set_aura` accepts only visual-only statuses. This adds the visual-only
-- twin, as 0024 did for `poisonous_aura`: a status effect row with no gameplay effect, so it travels through the existing status
-- messages and the client draws the Berserk look from its own treatment keyed by the status (like status 11, `display_id` is
-- NULL: no display-catalog look is named). Every gameplay column is neutral - nothing blocked, speed 100%, no damage floor, no
-- defense, magic damage 100%, speed factor 1.0, nothing breaks it, no ticks (default_tick_ms 0), no exclusive group, no
-- damage-modifier rows, one stack, refresh on reapply (1), gone at death (persists_through_death 0), not positive (as
-- `poisonous_aura`; nothing reads it for a visual). Ids run 1..19 with no reserved range, so this takes the next, 20. No
-- localization rows: nothing shows this status to the player as a named icon.
INSERT INTO `status_effects` (`id`, `internal_name`, `positive`, `exclusive_group`, `max_stacks`, `default_tick_ms`, `blocks_move`, `blocks_attack`, `blocks_cast`, `blocks_pickup`, `speed_scale_pct`, `damage_floor_hp`, `defense_bonus`, `magic_damage_pct`, `display_id`, `speed_modifier_factor`, `breaks_on_damage`, `cast_success_modifier_pct`, `jumbles_chat`, `hides_from_enemies`, `inverts_movement`, `disguises_factions`, `breaks_on_cast`, `breaks_on_attack`, `masks_identity`, `persists_through_death`, `reapply_policy`) VALUES
	(20, 'berserk_aura', 0, 0, 1, 0, 0, 0, 0, 0, 100, 0, 0, 100, NULL, 1.0e0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1)
AS new ON DUPLICATE KEY UPDATE `id` = new.`id`, `internal_name` = new.`internal_name`, `positive` = new.`positive`, `exclusive_group` = new.`exclusive_group`, `max_stacks` = new.`max_stacks`, `default_tick_ms` = new.`default_tick_ms`, `blocks_move` = new.`blocks_move`, `blocks_attack` = new.`blocks_attack`, `blocks_cast` = new.`blocks_cast`, `blocks_pickup` = new.`blocks_pickup`, `speed_scale_pct` = new.`speed_scale_pct`, `damage_floor_hp` = new.`damage_floor_hp`, `defense_bonus` = new.`defense_bonus`, `magic_damage_pct` = new.`magic_damage_pct`, `display_id` = new.`display_id`, `speed_modifier_factor` = new.`speed_modifier_factor`, `breaks_on_damage` = new.`breaks_on_damage`, `cast_success_modifier_pct` = new.`cast_success_modifier_pct`, `jumbles_chat` = new.`jumbles_chat`, `hides_from_enemies` = new.`hides_from_enemies`, `inverts_movement` = new.`inverts_movement`, `disguises_factions` = new.`disguises_factions`, `breaks_on_cast` = new.`breaks_on_cast`, `breaks_on_attack` = new.`breaks_on_attack`, `masks_identity` = new.`masks_identity`, `persists_through_death` = new.`persists_through_death`, `reapply_policy` = new.`reapply_policy`;
