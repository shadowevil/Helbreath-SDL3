-- release: 0.4.0-alpha
-- content sha256: db8646d345df12c1473ae185824b796890405a455e9f0405eb3b0746226aa7e4
-- content sha256 (name form): 4d494076df7adfdf9a209e4c35d6bb4699aa0223182e2872167dcb073b70d75e
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0629 (user, 2026-10-18): starter_spells is no longer a per-path spell POOL filtered by requirements (0102, PM
-- decision C3); it is superseded by an explicit starting list, which is user data, every spell granted free at
-- confirm. Mage starts with every spell with required_spirit 0 and required_int <= 14: today magic_missile (int 12)
-- only. Support starts with magic_missile plus its pool spells available at INT 14 (INT only, spirit ignored): heal (6),
-- create_food (6), arrow_protection (10), stamina_recovery (11) and defense_shield (13). No other path starts with a
-- spell. Every other starter_spells row is deleted. Rows are keyed by spell_name, as 0102 does.
-- archetypes.grants_qualifying_spells is retired with this list (ignored; still in the model because 0102 writes it).
-- Re-running converges.

DELETE ss FROM `starter_spells` ss
	JOIN `archetypes` a ON a.`id` = ss.`archetype_id`
	JOIN `spells` s ON s.`id` = ss.`spell_id`
	WHERE NOT ((a.`internal_name` = 'mage' AND s.`spell_name` = 'magic_missile')
		OR (a.`internal_name` = 'support' AND s.`spell_name` IN ('magic_missile', 'heal', 'create_food', 'arrow_protection',
			'stamina_recovery', 'defense_shield')));

INSERT INTO `starter_spells` (`archetype_id`, `spell_id`)
SELECT * FROM (
	SELECT a.`id` AS `archetype_id`, s.`id` AS `spell_id`
	FROM `archetypes` a
	JOIN `spells` s ON (a.`internal_name` = 'mage' AND s.`spell_name` = 'magic_missile')
		OR (a.`internal_name` = 'support' AND s.`spell_name` IN ('magic_missile', 'heal', 'create_food', 'arrow_protection',
			'stamina_recovery', 'defense_shield'))
) AS n
ON DUPLICATE KEY UPDATE `spell_id` = n.`spell_id`;

-- The retired flag is cleared so no row claims a behaviour the server no longer has.
UPDATE `archetypes` SET `grants_qualifying_spells` = 0 WHERE `grants_qualifying_spells` <> 0;
