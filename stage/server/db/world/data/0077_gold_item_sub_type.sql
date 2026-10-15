-- release: 0.3.0-alpha
-- content sha256: e5040c4543491d694756e63860ac2530a41015ab3944ad1b508c276f31d4bc51
-- HB-0468: the Gold item is marked in data. items.item_sub_type 33 = gold (item_sub_type::gold), valid only on an
-- item_type 4 (currency) row, and exactly one item carries it; the server refuses to boot unless exactly one does,
-- so it no longer hardcodes Gold's id. Selected by name and type, not by id. Runs after the 0076 baseline, so a fresh
-- install ends with Gold at 33 too. Re-running is harmless.
UPDATE `items` SET `item_sub_type` = 33 WHERE `item_name` = 'gold' AND `item_type` = 4;
