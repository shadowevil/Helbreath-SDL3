-- release: 0.2.0-alpha
-- phase: before_schema
-- HB-0442: skin, hair_color and underwear_color become appearance_colors ids, which start at 1, and the model adds
-- CHECK (> 0) on all three. This runs BEFORE the schema pass so the stored 0-based indices are moved first; on a new
-- schema there are no rows and it is recorded without running.
--   Every index moves up by one. Underwear also merges the two per-sex lists into one (world 0036): male index i ->
--   id i + 1, female (sex 1) index i -> id 8 + i + 1. Each column reads its old value in the single UPDATE.
UPDATE `characters` SET
	`skin` = `skin` + 1,
	`hair_color` = `hair_color` + 1,
	`underwear_color` = `underwear_color` + 1 + CASE WHEN `sex` = 1 THEN 8 ELSE 0 END;
