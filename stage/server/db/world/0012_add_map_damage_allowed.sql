-- release: 0.0.1-alpha
-- world.db schema v12: per-map combat damage permission.
-- damage_allowed = 1 means combat damage is permitted anywhere on the map (wilderness, dungeons, towns
-- by default); = 0 marks a whole map as a safe zone (buildings/shop interiors) where a swing animates but
-- does no damage. The map_service loads this and the combat resolver no-ops damage on a map where it is 0.
-- Per-tile no-damage pads (teleport/waypoint pads) are a separate, finer flag in the .map attributes.
-- Defaults to 1 so every existing map keeps its current behaviour; flip specific building maps to 0 later.
ALTER TABLE maps ADD COLUMN damage_allowed INTEGER NOT NULL DEFAULT 1;
