-- release: 0.4.5-alpha
-- HB-0850: Agile becomes one affix. The 1999 curve gave thirteen versions of the same +12 agility; the user ruled
--   (2026-11-04) it is one affix at one price. Affix 5 agile_v1 (effect 103, kind 30, 12) stays, its price multiplier goes
--   320 -> 371. Affixes 52-63 (agile_v2..v13) go, with their store-1 entries (CASCADE), then their effect rows 163-174.
--   Their ids are not reused: carried copies may still hold them until the null sweep clears them to the base item.
-- No store rebalance (ruling of 2026-11-04): store 1 keeps agile_v1 at its odds.
-- Order: affixes, then the effect rows nothing now names.

DELETE FROM `affixes` WHERE `id` BETWEEN 52 AND 63;

DELETE FROM `item_effects` WHERE `id` BETWEEN 163 AND 174;

UPDATE `affixes` SET `price_multiplier_pct` = 371 WHERE `id` = 5;
