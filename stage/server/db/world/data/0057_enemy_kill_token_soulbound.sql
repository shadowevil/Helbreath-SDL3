-- release: 0.3.0-alpha
-- HB-0502 (user, 2026-10-13): the Enemy Kill Token (item 68, 0056) binds to the character who picks it up:
-- items.bind_type 1 soulbound_on_pickup. After the schema pass (the default phase), so the column exists.
UPDATE `items` SET `bind_type` = 1 WHERE `id` = 68;
