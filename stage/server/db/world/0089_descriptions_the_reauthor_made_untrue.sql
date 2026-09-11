-- release: 0.1.1-alpha
-- world.db schema v89: THE PROSE THE RE-AUTHOR MADE UNTRUE, plus four descriptions that were already
-- untrue before it. Last of four (0086 the INT ladder, 0087 the bands, 0088 the statuses). No structural
-- column moves in this file; it is eleven `localization` rows and nothing else.
--
-- WHY THIS IS ITS OWN FILE. The `{damage_min}` / `{damage_max}` / `{status_duration}` tokens re-render
-- themselves from whatever the outcome rows now say, so most of the catalogue needed no attention at
-- all. What does not re-render is prose that makes a CLAIM - "fiercer still", "far harder", "hardest at
-- the far end", "longer than any other art", "within two paces". Every one of those is a comparison
-- against a number that 0087 and 0088 have just changed, and a token cannot fix a sentence. Separating
-- them from the data means the data migrations are auditable as data and this one is auditable as text.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. CLAIMS THAT 0087 FALSIFIED, BECAUSE THE BAND IS NOW PER-STRIKE.
--
-- 0087 writes one band onto EVERY payload row a spell owns, so three descriptions that told the player
-- one part of a spell hits harder than another are now describing rows that are identical:
--
--   triple_energy_bolt   "the discharge that follows them out is fiercer still than the strike itself"
--                        The aimed bolt was 2-8+2 and the three scattered ones 1-8+1. Both are now 16-26.
--   mass_fire_strike     "burning far harder across everything around them"
--                        The aimed hit was 5-30+12 and the scatter 2-23+6. Both are now 28-55.
--   bloody_shock_wave    "breaking hardest at the far end"
--                        The corridor was 5-20+9 and the aimed tile 5-40+20. Both are now 34-57.
--
-- In each case the SHAPE is still the interesting thing and it is still true - three bolts and then a
-- spray, a pillar and then a scatter, a wave that runs the whole corridor - so the rewrite keeps the
-- shape and drops the comparison rather than inventing a new one.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. CLAIMS THAT 0088 FALSIFIED.
--
--   mass_chill_wind   "- longer than any other art can hold the cold in a body."
--                     True when it was 10 seconds against Blizzard's 2. Every chill is 2 seconds now, so
--                     the one thing the sentence promised is the one thing that is no longer true. This
--                     is the second time this row has had to be corrected (0077 removed its claim to
--                     hold a body STILL); what survives both passes is that it is the deeper cold, which
--                     the band still supports.
--   poison            "The venom bites again every few moments over {status_duration}"
--                     "every few moments" was a twelve-second tick. It is one second now, and the
--                     duration token has gone from a minute to eight seconds, so the sentence reads as a
--                     slow drip for something that is now the opposite of one.
--   mass_poison       "biting several times harder over the same {status_duration}"
--                     It was 40 against 15, so "several times" was fair. It is 18 against 12 - half
--                     again as hard, not several times.
--   meteor_strike     Gains a burn (0088) and said nothing about one. `{status_duration}` now resolves
--                     for this spell, so the token can carry it.
--   cancellation      "It has no answer for a venom or a chill" - a true statement that has become an
--                     incomplete enumeration, since there is now a third mark it cannot lift.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. FOUR THAT WERE ALREADY WRONG, FOUND BY RE-READING RATHER THAN BY THIS CHANGE.
--
-- Three describe an extent that does not match the rows, and all three overstate it. An outcome's
-- damaged area is `max(scatter_radius, radius)` (world_runtime.cpp, collect_strike_footprint), and all
-- three of these are scatter 1 with radius 1, which is ONE pace in every direction - a 3x3:
--
--   energy_strike        "tearing at everything within two paces of it"      -> one pace
--   lightning_strike     "everything standing within two paces of it"       -> one pace
--   mass_magic_missile   "striking everything within three paces of it"     -> one pace
--
-- Mass Magic Missile is the worst of the three and has a paper trail: it was narrowed to a 3x3 on the
-- ninth correction of the multi-strike pass and its description was never brought down with it. Chill
-- Wind and Mass Chill Wind genuinely ARE two paces (radius 2) and are left alone.
--
-- The fourth is a survivor of 0077's freeze-to-chilled rename, which corrected two descriptions and
-- missed this one:
--
--   ice_strike           "holding those it catches fast for {status_duration}"
--
-- "Holding fast" is immobilisation, and `chilled` does not immobilise anything - it applies
-- `speed_modifier_factor` 0.6667 and `blocks_move` 0. That is precisely the false expectation 0077
-- exists to remove, stated in the same prose it removed from Mass Ice Strike and Mass Chill Wind.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. WHAT IS DELIBERATELY LEFT.
--
--   Every "half as much" splash claim. `splash_damage_pct` is untouched by this change set and all of
--   them still read correctly.
--   `spell.cure.description` ("ending a poisoning outright"). Cure removes poison and nothing else, so
--   it is accurate - but it is now accurate about a narrower world than it was, since BURN exists and
--   Cure has no answer to it. Whether Cure should also draw out a burn is a design question for the
--   tweak pass, not a prose fix.
--   The three stale extents are corrected DOWN to what the rows say (section 3) rather than the rows
--   being widened to match the prose. The rows are the authored intent; the prose drifted.
--
-- 5. RE-RUNNABLE. Every statement is a keyed UPDATE or an upsert, so a second application writes the
-- same bytes.

-- ---------------------------------------------------------------------------------------------------
-- 1. THE THREE "THIS PART HITS HARDER" CLAIMS. Section 1.

UPDATE localization
SET text = 'Three bolts leap together at one foe for {damage_min} to {damage_max} damage, and the discharge sprays out around them for as much again wherever it lands.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.triple_energy_bolt.description';

UPDATE localization
SET text = 'A pillar of fire answers the call, striking one foe for {damage_min} to {damage_max} damage and scattering the same fire across the ground around them. What it touches goes on burning for {status_duration}. It cannot be bought, only found.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.mass_fire_strike.description';

UPDATE localization
SET text = 'A wave of ruin rolls out from you to the chosen ground, tearing everything in its path for {damage_min} to {damage_max} damage from the first pace to the last. It cannot be bought, only found.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.bloody_shock_wave.description';

-- ---------------------------------------------------------------------------------------------------
-- 2. THE STATUS CLAIMS. Section 2.

UPDATE localization
SET text = 'The deeper cold, dealing {damage_min} to {damage_max} damage across the chosen ground and chilling what it touches for {status_duration}.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.mass_chill_wind.description';

UPDATE localization
SET text = 'Sickens a single foe. The venom bites once a second for {status_duration}, and though it will bring a body to the edge it never quite finishes the work.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.poison.description';

UPDATE localization
SET text = 'A fouler venom than the lesser art brews, biting half again as hard over the same {status_duration}. It too stops short of killing.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.mass_poison.description';

UPDATE localization
SET text = 'Pulls a burning stone out of the heavens onto the chosen ground for {damage_min} to {damage_max} damage, the impact throwing fire a pace in every direction for half as much. What it catches keeps burning for {status_duration}, and that fire does not stop short.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.meteor_strike.description';

UPDATE localization
SET text = 'Unpicks a weave that was laid on purpose - on yourself, on an ally or on a foe - and strips away the wards it finds. It has no answer for a venom, a chill or a fire already burning: those are the marks a spell left behind rather than a spell still standing, and they must run their course or be drawn out.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.cancellation.description';

-- ---------------------------------------------------------------------------------------------------
-- 3. THE THREE OVERSTATED EXTENTS AND THE LAST "FROZEN". Section 3.

UPDATE localization
SET text = 'Raw force erupts from the chosen ground, tearing at everything within a pace of it for {damage_min} to {damage_max} damage. It has no single target - only a place.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.energy_strike.description';

UPDATE localization
SET text = 'The sky opens over the chosen ground and everything standing within a pace of it takes {damage_min} to {damage_max} damage.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.lightning_strike.description';

UPDATE localization
SET text = 'A volley of darts falls across the chosen ground, striking everything within a pace of it for {damage_min} to {damage_max} damage.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.mass_magic_missile.description';

UPDATE localization
SET text = 'Ice drives up out of the chosen ground for {damage_min} to {damage_max} damage, leaving what it catches chilled for {status_duration}.',
	date_updated = strftime('%s', 'now') * 1000
WHERE key = 'spell.ice_strike.description';
