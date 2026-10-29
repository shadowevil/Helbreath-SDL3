-- release: 0.4.5-alpha
-- HB-0770 (combat stats): status_effects.defense_bonus (a flat cut) is renamed physical_absorb_pct, the percent of a landed
--   physical blow the status absorbs. The values carried over (15 and 30) were flat points; as percents Defense Shield becomes
--   10 and Greater Defense Shield 20 (user answer, 2026-10-28). Ids 2 and 3 are stated, as the status migrations do.
-- Re-running converges (fixed values).

UPDATE `status_effects` SET `physical_absorb_pct` = 10 WHERE `id` = 2;
UPDATE `status_effects` SET `physical_absorb_pct` = 20 WHERE `id` = 3;

-- The two descriptions filled the old {defense_bonus} token with the flat points; the status icon bar now fills
-- {physical_absorb_pct} (HB-0770), a percent, so the wording follows.
UPDATE `localization` SET `text` = 'Hardened air turns blows aside: {physical_absorb_pct}% of physical damage absorbed. No other ward may be worn while it holds.'
WHERE `key` = 'status_effect.defense_shield.description' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'The deeper ward: {physical_absorb_pct}% of physical damage absorbed from every blow. No other ward may be worn while it holds.'
WHERE `key` = 'status_effect.greater_defense_shield.description' AND `locale` = 'enUS';
