-- release: 0.0.1-alpha
-- Item defense: a defense value on the item definition, contributed to the wearer when the piece is equipped.
-- RULE (server-enforced at load, both the gameplay loader and the client-cache loader): ONLY item_type = armor
-- (2) items carry defense. A non-zero defense on any other item type is ignored (zeroed + logged) - a
-- safeguard so a mis-authored weapon/consumable can never grant defense. Player total defense = the sum of
-- equipped armor pieces, run through the same percentage mitigation (min(cap, def/(def+k))) as creatures.
--
-- Values are gameplay tunables: edit here (a fresh world.db rebuild) to re-balance without a code change.

ALTER TABLE items ADD COLUMN defense INTEGER NOT NULL DEFAULT 0;

-- The Wooden Shield (item_type armor): a modest starter piece. At combat.defense.k = 60 this is ~8% mitigation
-- on its own (5/65); real protection comes from stacking body/helm/etc. as gear is authored.
UPDATE items SET defense = 5 WHERE item_name = 'wooden_shield';
