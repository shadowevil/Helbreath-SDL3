-- release: 0.4.5-alpha
-- HB-0855: the Battlemage and Support creation presets are re-pointed (creation points above the base 10, each 0..4,
--   a row sums to 10; model CHECKs from HB-0644). Battlemage was str 4 / vit 3 / int 3, now str 2 / vit 2 / int 3 /
--   mag 3: a caster who also fights, spending on magic. Support was vit 2 / int 4 / spi 4, now vit 2 / int 2 / mag 2 /
--   spi 4. Warrior, Mage, Archer and Traveler are untouched.
-- Numbered after the newest baseline (0201), so it runs on an existing schema and, after 0201, on a fresh one: both end
--   with the same rows. Each UPDATE is keyed on the seeded identity (id AND code) and sets absolute values, so a re-run
--   changes nothing.

UPDATE `archetype_presets` SET `strength` = 2, `vitality` = 2, `dexterity` = 0, `intelligence` = 3, `magic` = 3, `spirit` = 0, `agility` = 0 WHERE `id` = 5 AND `code` = 'battlemage';
UPDATE `archetype_presets` SET `strength` = 0, `vitality` = 2, `dexterity` = 0, `intelligence` = 2, `magic` = 2, `spirit` = 4, `agility` = 0 WHERE `id` = 4 AND `code` = 'support';
