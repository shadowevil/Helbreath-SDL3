-- release: 0.0.1-alpha
-- player.db schema v10: the seven-stat rework + the level-up point pool.
-- The lineup changed from the 1999 six (str/vit/dex/int/mag/charisma) to seven: charisma was dropped as
-- a dump stat and Spirit + Agility were added (see docs/plans/progression-and-stats.md). We ALTER rather
-- than rebuild so existing alpha characters survive: they gain spirit/agility at the base floor (10) and
-- an empty point pool. The old `charisma` column is intentionally LEFT ORPHANED - never read or written
-- again - to keep this migration a pure additive ALTER (SQLite cannot drop a column without a rebuild).
-- unspent_stat_points is the pool earned from level-ups but not yet allocated; the server reconciles
-- (base + allocated + unspent == earned) at world-enter and grants points_per_level on each level gained.
ALTER TABLE characters ADD COLUMN spirit INTEGER NOT NULL DEFAULT 10;
ALTER TABLE characters ADD COLUMN agility INTEGER NOT NULL DEFAULT 10;
ALTER TABLE characters ADD COLUMN unspent_stat_points INTEGER NOT NULL DEFAULT 0;
