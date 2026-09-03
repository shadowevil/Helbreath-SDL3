-- release: 0.0.1-alpha
-- player.db schema v5: per-character combat identity (team + PvP state).
-- faction is the character's team (0 = traveler/unaffiliated; 3 = Aresden, 4 = Elvine once choosable);
-- engagement is the PvP opt-in (0 = civilian, 1 = combatant); is_criminal is the criminal counter
-- (0 = innocent, > 0 = flagged/red). All default to the new-player state (traveler, civilian, innocent),
-- which is what every existing character should be until faction selection and PvP land. ALTER (not a
-- fresh table) so existing characters keep their data and pick up the defaults. The server loads these at
-- world-enter and streams them so other clients can colour the nameplate / pick the cursor.
ALTER TABLE characters ADD COLUMN faction INTEGER NOT NULL DEFAULT 0;
ALTER TABLE characters ADD COLUMN engagement INTEGER NOT NULL DEFAULT 0;
ALTER TABLE characters ADD COLUMN is_criminal INTEGER NOT NULL DEFAULT 0;
