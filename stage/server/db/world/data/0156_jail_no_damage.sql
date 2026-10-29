-- release: 0.4.5-alpha
-- HB-0767: the jails are no-damage zones (user ruling, 2026-10-28: "Jail should be a no damage zone."). maps.damage_allowed
--   already gates damage per map and both jails were seeded with 1; this sets it to 0 for ajail and ejail.
-- Joined by the internal name (final names from 0155), never by id. Re-running converges: the rows are already 0.

UPDATE `maps` SET `damage_allowed` = 0 WHERE `internal_name` IN ('ajail', 'ejail');
