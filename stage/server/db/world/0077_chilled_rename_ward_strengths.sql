-- release: 0.1.1-alpha
-- world.db schema v77: `freeze` BECOMES `chilled`, BECAUSE IT ONLY SLOWS. One status renamed, one
-- localization key renamed, and two spell descriptions corrected that still promised a freeze. No column
-- is added, no column changes meaning, and NO PROTECTION VALUE MOVES - see section 4 for why not.
--
-- WHY. User, 2026-09-07 (relayed by the PM):
--
--     "we need to update freeze to chilled - freeze indicates immobility instead of slowness"
--
-- ---------------------------------------------------------------------------------------------------
-- 1. THE RENAME, AND WHY IT IS SAFE.
--
-- Status id 1 is named `freeze`, its `.name` reads "Frozen", and it does not immobilise anything: its
-- only mechanical column is `speed_scale_pct` 150, which world_runtime.cpp:1238 documents in its own
-- words as "150 = acts 50% slower". `blocks_move` is 0. A player reading "Frozen" reasonably expects to
-- be unable to move, and they can move - just slowly. Hold Person and Paralyze (4.50 items 15-16) are
-- the real immobilisers, and shipping them beside a `freeze` that only slows would make the confusion
-- permanent. Every other part of the project already says "chilled" - the elemental overlay, the tint
-- record, the user's own icon asset.
--
-- THE SCOPE WAS RE-DERIVED AGAINST THE LIVE ROWS rather than taken on report, and it is small:
--
--   status_effects      id 1, internal_name 'freeze', display_id '' (empty - it is a tint, not an aura)
--   spell_outcomes      SIX rows reference it, every one BY `status_effect_id` = 1, so renaming the name
--                       column cannot reach them. THE ID DOES NOT MOVE - those six outcomes and the
--                       client's content cache depend on it.
--   src/**              not one string literal 'freeze' exists in any .cpp or .h; every occurrence is a
--                       comment. Verified by grep, not assumed.
--   localization        `status_effect.freeze.name` is the only KEY carrying the word.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. TWO SPELL DESCRIPTIONS ALSO SAID "FROZEN", AND ONE PROMISED A MECHANIC THAT DOES NOT EXIST.
-- Neither was in the scope handed to this migration; both were found by searching the localization TEXT
-- as well as the keys, and leaving them would defeat the rename entirely - the status would read
-- "Chilled" on the bar while the spell that applied it still said it froze you.
--
--   spell.mass_ice_strike.description   "...what survives it stands frozen for {status_duration}."
--
--   spell.mass_chill_wind.description   "...freezing what it touches for {status_duration} - longer than
--                                        any other art can hold a body still."
--
-- THE SECOND IS THE SERIOUS CASE. It does not merely use the wrong word; it tells the player in plain
-- prose that the effect HOLDS A BODY STILL, which is exactly the false expectation this rename exists to
-- remove, and it is the most explicit statement of it anywhere in the data. Both are rewritten below to
-- say what the status does, and both keep their `{status_duration}` and damage tokens untouched. Every
-- other chill-flavoured row already reads correctly - Blizzard and Chill Wind both say "chilling those it
-- strikes" - so these two were the outliers, not the rule.
--
-- `spell.cancellation.description` ("stripping away the wards and the chill that hold them") is
-- deliberately LEFT: it already uses the right word, and "hold" there reads as "are on them" rather than
-- as immobilisation. It is named here so the next reader knows it was considered, not missed.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. THE CLIENT HALF, AND THE ORDER IT HAS TO LAND IN.
--
-- `data/statuses.json` keys its tint record on the INTERNAL NAME, so a client change is the other half of
-- this rename. THIS MIGRATION LANDING FIRST IS THE SAFE ORDER AND THE MID-STATE IS COSMETIC: the status
-- is applied and cleared by ID (six outcomes, all by `status_effect_id`), so combat is unaffected either
-- way; only the tint lookup misses, and a missed tint draws nothing. Nobody becomes immune to anything
-- and no damage number changes. The reverse order is equally survivable for the same reason. This is
-- explicitly NOT the matched-pair hazard that section 4 describes - it is worth stating plainly, because
-- the two changes are travelling together and could easily be assumed to carry the same risk.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE PROTECTION VALUES ARE DELIBERATELY ABSENT FROM THIS FILE, AND THAT IS THE POINT OF THIS SECTION.
--
-- An earlier draft of this migration carried three more changes: `magic_damage_pct` 70 -> 50 on Magic
-- Protection, a new `arrow_damage_pct` column defaulting to 100, and a seed of 50 on Arrow Protection.
-- THEY WERE REMOVED BEFORE THIS FILE WAS EVER APPLIED, on a superseding decision (PM, 2026-09-07):
--
--     User: "Also, default for protection should be 0, not 100"
--
-- The protection columns are INVERTING. `magic_damage_pct` means percent of magic damage TAKEN (100 =
-- full, 0 = immune); the user's default of 0 only makes sense as percent REDUCED (0 = no protection,
-- 100 = immune). That is a change of MEANING, not of value, and it takes the column names with it - the
-- server agent owns those names and had not published them when this file was written.
--
-- IT IS ALSO A MATCHED PAIR WITH SERVER CODE, WHICH IS THE REAL REASON IT IS NOT HERE. If the data
-- inverts before the code does, every 0 means "no protection" to the data and "total immunity" to the
-- code, and EVERY ENTITY IN THE WORLD BECOMES IMMUNE TO MAGIC. Neither half is safe alone. Bundling that
-- into this file would have chained a hazardous change to a harmless rename and forced them to deploy
-- together for no reason.
--
-- SO THE INVERSION IS ITS OWN MIGRATION, 0078, and it is blocked on the server agent publishing the
-- column names its code will read. THIS FILE IS SAFE TO SHIP ALONE. Nothing below depends on 0078, and
-- 0078 will not depend on anything below.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. RE-RUNNABLE. Every statement is keyed on a name or key that no longer matches once it has run, so a
-- second application is a no-op rather than an error, and the file converges from any starting state.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE RENAME. The id stays 1 - six spell_outcomes rows and the client's cache reference it by id.
-- Section 1.

UPDATE status_effects SET internal_name = 'chilled' WHERE internal_name = 'freeze';

UPDATE localization
SET key = 'status_effect.chilled.name',
	text = 'Chilled',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'status_effect.freeze.name';

-- ---------------------------------------------------------------------------------------------------
-- 2. THE PROSE THAT STILL SAID "FROZEN". Section 2. Mass Chill Wind also loses the claim that it holds a
-- body still, which it never did.

UPDATE localization
SET text = 'A field of ice erupts from the chosen ground for {damage_min} to {damage_max} damage, and what survives it is left chilled for {status_duration}.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.mass_ice_strike.description';

UPDATE localization
SET text = 'The deeper cold, dealing {damage_min} to {damage_max} damage across the chosen ground and chilling what it touches for {status_duration} - longer than any other art can hold the cold in a body.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.mass_chill_wind.description';
