-- release: 0.4.5-alpha
-- Herbs grow in the two capital cities too (user, 2026-11-02): aresdencity and elvinecity get herb_density 50, the value the
--   farms afarm / efarm carry (0182). Both are difficulty tier 1, so the tier 1 herbs grow there.
-- Guarded: a city already at 50 is untouched, so a re-run changes 0 rows.
UPDATE `maps` SET `herb_density` = 50 WHERE `internal_name` IN ('aresdencity', 'elvinecity') AND `herb_density` <> 50;
