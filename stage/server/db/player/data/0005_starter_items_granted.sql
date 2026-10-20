-- release: 0.4.0-alpha
-- HB-0629: the world server grants a new character's creation items on its first world entry, marked by
-- characters.starter_items_granted (model column, default 0). Characters that already exist were kitted at
-- creation under the old path, so they are marked granted here and never re-kitted. Re-running converges.

UPDATE `characters` SET `starter_items_granted` = 1 WHERE `starter_items_granted` = 0;
