-- release: 0.0.1-alpha
-- Weapon damage: a per-item min/max melee damage range on the item definition. When a weapon is equipped
-- the attack roll uses ITS range instead of the bare-hand range (worldserver.json combat.hand_damage). Kept
-- deliberately simple for now - a flat uniform roll, no stat/skill/crit scaling; those are a later slice
-- gated by the weapon sub-type (design discussion 2026-07-02). Non-weapon items keep 0/0 (unused).
--
-- Values are gameplay tunables: edit them here (a fresh world.db rebuild) to re-balance without a code change.

ALTER TABLE items ADD COLUMN damage_min INTEGER NOT NULL DEFAULT 0;
ALTER TABLE items ADD COLUMN damage_max INTEGER NOT NULL DEFAULT 0;

-- The Dagger: a modest starter weapon. Bare hand is 1-5 (worldserver.json), so 3-6 is a clear but small
-- upgrade (avg 4.5 vs 3.0) that leaves room for real weapons to scale above it.
UPDATE items SET damage_min = 3, damage_max = 6 WHERE item_name = 'dagger';
