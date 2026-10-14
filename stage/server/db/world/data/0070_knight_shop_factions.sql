-- release: 0.3.0-alpha
-- HB-0527: a knight's shop serves only his own town: shops.faction_restriction (game::faction) 3 Aresden on shop 4
-- aresden_knight_shop, 4 Elvine on shop 5 elvine_knight_shop. Every other shop keeps 0, open to anyone.
UPDATE `shops` SET `faction_restriction` = 3 WHERE `id` = 4;
UPDATE `shops` SET `faction_restriction` = 4 WHERE `id` = 5;
