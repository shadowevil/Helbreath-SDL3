-- release: 0.0.1-alpha
-- player.db schema v6: persisted current vital pools (HP / MP / SP).
-- The MAX pools are derived from stats at world-enter; these store the CURRENT values so a character that
-- logs out hurt logs back in hurt (regen continues from there) instead of always re-entering at full HP.
-- A sentinel of -1 means "not stored yet" - the server then defaults the current pool to its max (a fresh
-- character, or one created before this migration). Written on logout + the periodic world-save; a respawn
-- restores full HP, which the next save persists. ALTER (not a fresh table) so existing characters keep
-- their data and pick up the -1 sentinel (= full pools on first login).
ALTER TABLE characters ADD COLUMN cur_hp INTEGER NOT NULL DEFAULT -1;
ALTER TABLE characters ADD COLUMN cur_mp INTEGER NOT NULL DEFAULT -1;
ALTER TABLE characters ADD COLUMN cur_sp INTEGER NOT NULL DEFAULT -1;
