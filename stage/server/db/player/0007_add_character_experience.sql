-- release: 0.0.1-alpha
-- player.db schema v7: persisted experience progress.
-- Per-level storage: `experience` is the experience earned INTO the current level (it resets to the
-- overflow on each level-up), NOT a cumulative total. The level itself lives in the existing `level`
-- column (authoritative), so changing the exp-curve config never retroactively re-levels a character.
-- A fresh character starts at 0; ALTER (not a fresh table) so existing characters keep their data and
-- pick up 0. Written on logout + the periodic world-save, like the vital pools.
ALTER TABLE characters ADD COLUMN experience INTEGER NOT NULL DEFAULT 0;
