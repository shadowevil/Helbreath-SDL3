-- release: 0.4.5-alpha
-- HB-0883: Blizzard's damage lands one shard fall after the shard appears (user choice, 2026-11-05).
--   `spells.impact_lead_ms` is the time added before every `impact_line` beat; 280 ms is one shard fall.
--   Every other spell keeps the column default of 0.
-- Guarded by id and internal name.

UPDATE `spells` SET `impact_lead_ms` = 280
	WHERE `id` = 7 AND `spell_name` = 'blizzard';
