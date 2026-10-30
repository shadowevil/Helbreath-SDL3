-- release: 0.4.5-alpha
-- Creature 53 is Marta, the general-goods shopkeeper (shop `marta_shop`), not a weapon seller, but her internal name
--   was `shopkeeper_weapon`. Renamed to `marta` (user, 2026-10-29), matching tom, howard and gandalf. The id is
--   unchanged, so every reference (spawn, shop, dialogue rows) holds. Her two enUS localization keys follow the name.
-- Each UPDATE is keyed by its current value. Re-running converges (fixed values).

UPDATE creatures SET internal_name = 'marta' WHERE id = 53 AND internal_name = 'shopkeeper_weapon';
UPDATE `localization` SET `key` = 'creature.marta.name' WHERE `key` = 'creature.shopkeeper_weapon.name' AND `locale` = 'enUS';
UPDATE `localization` SET `key` = 'creature.marta.role' WHERE `key` = 'creature.shopkeeper_weapon.role' AND `locale` = 'enUS';
