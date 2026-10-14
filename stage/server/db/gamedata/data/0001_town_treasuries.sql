-- release: 0.3.0-alpha
-- HB-0516: one city-tax treasury per town, keyed by game::faction (shared/game/entity.h: aresden 3, elvine 4), both
-- empty. The rows must exist before the first sale, which only ever adds to its town's row with an UPDATE.
INSERT INTO `town_treasuries` (`faction`, `gold`) VALUES
	(3, 0),
	(4, 0)
AS new ON DUPLICATE KEY UPDATE `faction` = new.`faction`;
