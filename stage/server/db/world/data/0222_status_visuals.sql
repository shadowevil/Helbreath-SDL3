-- release: 0.4.5-alpha
-- content sha256: 7c2079b19a348a78769c9c3145ac1ba85dcfe1c598fbd7aa413d8411c552c368
-- HB-0542: status visuals move into status_effects. icon_frame_name is the frame in the client's status_icons sheet
--   (data/frames/status_icons_00.json), hp_bar_fill_frame_name the health-bar fill art a status swaps in, hp_bar_tint
--   the RGBA 0xRRGGBBAA overlay on the bar (burn = 0xFFFFFFB4 = 4294967220). NULL = none. Every other status stays NULL.
UPDATE `status_effects` SET `icon_frame_name` = 'chilled' WHERE `id` = 1 AND `internal_name` = 'chilled';
UPDATE `status_effects` SET `icon_frame_name` = 'defense_shield' WHERE `id` = 2 AND `internal_name` = 'defense_shield';
UPDATE `status_effects` SET `icon_frame_name` = 'greater_defense_shield' WHERE `id` = 3 AND `internal_name` = 'greater_defense_shield';
UPDATE `status_effects` SET `icon_frame_name` = 'protection_from_magic' WHERE `id` = 4 AND `internal_name` = 'magic_protection';
UPDATE `status_effects` SET `icon_frame_name` = 'protection_from_arrow' WHERE `id` = 5 AND `internal_name` = 'arrow_protection';
UPDATE `status_effects` SET `icon_frame_name` = 'poisoned', `hp_bar_fill_frame_name` = 'health_poisoned' WHERE `id` = 6 AND `internal_name` = 'poison';
UPDATE `status_effects` SET `icon_frame_name` = 'burning', `hp_bar_tint` = 4294967220 WHERE `id` = 7 AND `internal_name` = 'burn';
UPDATE `status_effects` SET `icon_frame_name` = 'absolute_protection_from_magic' WHERE `id` = 8 AND `internal_name` = 'absolute_magic_protection';
UPDATE `status_effects` SET `icon_frame_name` = 'immobile' WHERE `id` = 9 AND `internal_name` = 'immobile';
UPDATE `status_effects` SET `icon_frame_name` = 'immobile' WHERE `id` = 10 AND `internal_name` = 'paralyzed';
UPDATE `status_effects` SET `icon_frame_name` = 'berserk' WHERE `id` = 11 AND `internal_name` = 'berserk';
UPDATE `status_effects` SET `icon_frame_name` = 'inhibition_casting' WHERE `id` = 12 AND `internal_name` = 'inhibited';
UPDATE `status_effects` SET `icon_frame_name` = 'invisibility' WHERE `id` = 13 AND `internal_name` = 'invisible';
UPDATE `status_effects` SET `icon_frame_name` = 'confuse_language' WHERE `id` = 14 AND `internal_name` = 'babbling';
UPDATE `status_effects` SET `icon_frame_name` = 'confusion' WHERE `id` = 15 AND `internal_name` = 'confused';
UPDATE `status_effects` SET `icon_frame_name` = 'illusion' WHERE `id` = 16 AND `internal_name` = 'illusion';
UPDATE `status_effects` SET `icon_frame_name` = 'illusion_movement' WHERE `id` = 17 AND `internal_name` = 'illusion_movement';
UPDATE `status_effects` SET `icon_frame_name` = 'electrocuted' WHERE `id` = 18 AND `internal_name` = 'electrocuted';
