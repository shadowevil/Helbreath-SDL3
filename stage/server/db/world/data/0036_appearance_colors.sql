-- release: 0.2.0-alpha
-- content sha256: 9f8e616e5eab0fa2988e9ad1b40e46f135b0f9c7d25ad4683f858eca6fbd3680
-- content sha256 (name form): 4ffb0041bc6889a001ccb11167ae413852696a867ab6891c6ab6b913d98f76f6
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0442: character colours move from client constants (src/client/appearance_colors.h) into appearance_colors, so new
-- colours ship without a client build. Values are today's exact tints, so nothing changes on screen.
--   usage (shared/game/appearance.h appearance_usage): 1 skin, 2 hair, 3 underwear, 4 armor, 5 weapon (no rows yet).
--   ids start at 1 (0 = default, never a row); player 0001 shifts every stored character index by one to match.
--   skin 1..3 and hair 1..16 are the client arrays in order (index i -> id i + 1).
--   underwear is one list for both sexes (user, 2026-10-10): ids 1..8 the male tints, then 9..16 the female tints.
INSERT INTO `appearance_colors` (`usage`, `id`, `red`, `green`, `blue`) VALUES
	(1, 1, 255, 255, 255),
	(1, 2, 219, 191, 161),
	(1, 3, 140, 104, 61),
	(2, 1, 140, 45, 38),
	(2, 2, 220, 125, 45),
	(2, 3, 190, 150, 100),
	(2, 4, 80, 160, 70),
	(2, 5, 70, 130, 230),
	(2, 6, 50, 65, 160),
	(2, 7, 175, 95, 185),
	(2, 8, 55, 50, 48),
	(2, 9, 185, 120, 185),
	(2, 10, 175, 115, 70),
	(2, 11, 110, 120, 200),
	(2, 12, 165, 120, 220),
	(2, 13, 210, 80, 70),
	(2, 14, 95, 105, 235),
	(2, 15, 95, 175, 95),
	(2, 16, 185, 165, 95),
	(3, 1, 130, 14, 14),
	(3, 2, 140, 70, 14),
	(3, 3, 168, 153, 14),
	(3, 4, 13, 87, 12),
	(3, 5, 25, 13, 130),
	(3, 6, 70, 70, 70),
	(3, 7, 101, 17, 147),
	(3, 8, 160, 160, 160),
	(3, 9, 121, 53, 97),
	(3, 10, 133, 109, 39),
	(3, 11, 171, 221, 217),
	(3, 12, 159, 140, 139),
	(3, 13, 57, 83, 79),
	(3, 14, 42, 65, 110),
	(3, 15, 224, 174, 46),
	(3, 16, 215, 188, 212);
