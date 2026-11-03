-- release: 0.4.5-alpha
-- HB-0840: the "of Mana Save" affix is removed (user ruling, 2026-11-03): 1999 never had it as an attribute; mana save stays an
--   item-type effect (item_effect kind 4 on the wands' own effect rows, untouched here).
-- Deletes what 0190 seeded for it: affixes 6 mana_save, its enUS name affix.mana_save.name (an affix has no description of its
--   own, and effect.<kind>.description for kind 4 is shared with every mana-save effect, so it stays), then its dedicated
--   item_effects row 104 affix_mana_save, which no item type uses. The affix goes first: affixes.effect_id is NO ACTION.
--   No affix_store_entries row names it (0190 never stocked it); affix_store_entries.affix_id is ON DELETE CASCADE, so one
--   added live would go with the affix.
-- Carried copies (hb_player player_items, buyback_history and hb_gamedata ground_items affix_id 6) are NOT touched here: they
--   carry no key to affixes (contract F.10), and the server's null_dead_affix_ids reverts them to the base item at boot.
-- Each DELETE is guarded on the seeded identity (id AND name), so a re-used id is never hit and a re-run changes nothing.

DELETE FROM `affixes` WHERE `id` = 6 AND `internal_name` = 'mana_save';
DELETE FROM `localization` WHERE `key` = 'affix.mana_save.name';
DELETE FROM `item_effects` WHERE `id` = 104 AND `effect_name` = 'affix_mana_save';
