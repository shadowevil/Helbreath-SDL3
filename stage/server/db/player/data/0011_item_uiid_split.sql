-- release: 0.4.5-alpha
-- phase: after_columns
-- baseline
-- Why this file is the player baseline: 0001-0010 only carry rows a schema already holds into a newer shape, and 0006, 0008 and 0010 name the
--   columns this change renames, so a fresh schema built from this model must not run them. A fresh player schema
--   holds no content but the watermark row this file writes; a schema that ran 0001-0010 runs this file next.
-- HB-0898 (item uiid split): an item's identity stops being its bag row's key. The model renames player_items.guid to id
--   and item_provenance.item_uid to id, values kept (renamed_from, so every link holds: item_quarantine and hb_gamedata's
--   ground_items and buyback_history rename their item_uid to item_provenance_id the same way). It adds
--   item_provenance.uiid (INT UNSIGNED NOT NULL, zero on every existing row), player_items.item_provenance_id (NULL),
--   chat_command_log_items.uiid (NULL) and item_uiid_watermark (new and empty). This pass runs after the new columns
--   exist and before their held-back CHECK (uiid >= 1), key and ck_player_items_affixed_has_provenance, so it sets the
--   rows first:
--   - a legacy item keeps its old item_uid as its uiid: it is already in logs, flags and GM output;
--   - a bag row links to its provenance row: until now a whole item's row key WAS its identity (the world minted the
--     row with it), so the row whose id is a provenance id of the same item is that item, whatever holder provenance
--     records. A row whose provenance says it is elsewhere (2, 3, 4) is a live second copy: it links too, so the affix
--     CHECK can stand, and the world's entry verdict quarantines it as it would any dupe;
--   - a chat-command audit row of a whole item takes its uiid the same way (player_item_id was the row key at creation);
--   - the watermark starts at the highest uiid issued, provenance or flag, so the world never re-issues one.
-- Re-running converges: each statement touches only rows still unset, and the watermark row is written once.

UPDATE `item_provenance` SET `uiid` = `id` WHERE `uiid` = 0;

UPDATE `player_items` pi
JOIN `item_provenance` p ON p.`id` = pi.`id` AND p.`item_id` = pi.`item_id`
SET pi.`item_provenance_id` = p.`id`
WHERE pi.`item_provenance_id` IS NULL;

UPDATE `chat_command_log_items` c
JOIN `item_provenance` p ON p.`id` = c.`player_item_id` AND p.`item_id` = c.`item_id`
SET c.`uiid` = p.`uiid`
WHERE c.`uiid` IS NULL;

INSERT INTO `item_uiid_watermark` (`id`, `reserved_through`)
SELECT 1, GREATEST(COALESCE((SELECT MAX(`uiid`) FROM `item_provenance`), 0),
	COALESCE((SELECT MAX(`uiid`) FROM `flag_events`), 0))
FROM DUAL
WHERE NOT EXISTS (SELECT 1 FROM `item_uiid_watermark` w WHERE w.`id` = 1);
