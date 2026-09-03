-- release: 0.0.1-alpha
-- world.db schema v18: the Attack-Dummy should actively hunt, not just wander and retaliate.
-- Flag it aggressive so it acquires and chases any player within its sight range (it already roams via the
-- wander radius set in v15 and hits for 1-3). is_aggressive is read from the template at spawn AND at resume,
-- so this takes effect on the existing instances at the next restart - no gamedata clear needed.
UPDATE creatures SET is_aggressive = 1 WHERE id = 8;
