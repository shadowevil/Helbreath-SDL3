-- release: 0.3.1-alpha
-- content sha256: 9798014b1bb460a1f6e82d87d8edb280f11d6e80a518f7f22925c33273df2feb
-- content sha256 (name form): f5e885d03d751e19ca0a66e049ea0fe5595799032714b45d02da7ce066599066
-- Hash correction (as 0040 did for 0039): 0088's header states 279f5671..., which is wrong. The true content
-- hash after 0088 is dd9b647dbbc9684bbf35c552682e31d596e4d92962c048b72187db99d1ecd016
-- (name form 22262612f12f4fad11a6f798c5038c388ec1bfc6783434969439222244946464).
-- HB-0592: the temporary Frostmourne (item 115, `frostmourne`, 0087) leaves the world content, with its name and
-- description rows. Players' copies were removed by player 0004 in an earlier boot: X1 (player_items -> items)
-- is NO ACTION, and the world schema is ensured before player in every boot, so the two cannot share one.
-- 0087 linked nothing else to it (no shop, effect, set or spell row); gamedata's buyback_history and
-- ground_items go by their cascade. Matched by item_name, not id. Re-running converges (deletes only).

DELETE FROM `localization` WHERE `key` IN ('item.frostmourne.name', 'item.frostmourne.description');

DELETE FROM `items` WHERE `item_name` = 'frostmourne';
