-- release: 0.4.5-alpha
-- A mailbox is used from 6 tiles, not 3 (user, 2026-11-02): the same reach as talking to an NPC (npc_interaction_range_tiles), so a
--   mailbox beside a warehouse door (0188) is reached as easily as the keeper's counter. Both mailbox types, 607 (display 1031) and
--   608 (display 1032); the range is Chebyshev tiles to the anchor, within gameobject_use_range_min..max (1..30). The client takes
--   the range from the server's interaction cache, so it needs no change.
-- Guarded: a type already at 6 is untouched, so a re-run changes 0 rows.
UPDATE `gameobject_use_rules` SET `use_range` = 6 WHERE `gameobject_id` IN (607, 608) AND `use_range` <> 6;
