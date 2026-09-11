-- release: 0.1.1-alpha
-- world.db schema v64: the four protection spells stop being self-casts and become TILE-AIMED. Defense
-- Shield, Greater Defense Shield, Magic Protection and Arrow Protection are re-pointed at the ground, so
-- the player clicks a tile and whoever is standing on it is warded - their own tile included.
--
-- WHY. User, 2026-09-06, after playing all four: "It also auto-casts on self instead of being an explicit
-- point click cast on tile, giving, if, any entity on that tile protection from arrow. Same with all of
-- the protection spells."
--
-- THE AUTO-CAST IS 0061's `target_kind 0` AND NOTHING ELSE, traced rather than assumed. The client holds
-- an explicit branch for it - in_game_screen.cpp:3614 release_self_cast, "A SELF-CAST HAS NO AIM, so
-- demanding a world click for one is asking the player to point at nothing. Every shield and protection is
-- spell_target::self" - and it returns early for any other target_kind (line 3634). The server holds the
-- matching half at world_runtime.cpp:4615, overriding the aim to the caster's own tile whenever
-- target_kind is self. So the auto-cast is not a client bug: both sides are correctly implementing a
-- column that says self. Change the column and BOTH branches fall away on their own - the click becomes
-- the aim again and the server stops overriding it. No client or server code change is required for this
-- migration, which is why it is data-only.
--
-- ---------------------------------------------------------------------------------------------------
-- WHAT CHANGES, COLUMN BY COLUMN, AND THE ONE THAT DOES NOT.
--
--   spells.target_kind        0 (self) -> 2 (ground). The value Create Food already carries and the one
--                             this schema calls `ground` (spell_target, src/shared/game/spell.h:75). Read
--                             off Create Food's live row rather than picked, per 0059: "Aimed at GROUND,
--                             because 1999 dropped the item on a walkable tile rather than granting it."
--                             Blizzard is the same value. Two proven precedents, no new enum.
--
--   spell_outcomes.target     0 (caster) -> 2 (target_tile). This is the half that decides WHO gets the
--                             status. collect_outcome_tiles (world_runtime.cpp:4997) maps target_tile to
--                             the single aimed tile, and apply_spell_beat then calls collect_tile_occupants
--                             on it, so the ward lands on whoever is standing there - which is the user's
--                             rule stated exactly: "giving, if, any entity on that tile protection". An
--                             EMPTY tile is a legal cast that wards nobody. It costs the mana and shows the
--                             flash; the occupant loop simply does not run. That is deliberate and is what
--                             a point-click ward means - it is not a refusal and should never be made one.
--
--   spells.cast_range_tiles   0 -> 13. See the section below; this is the value with the most to say.
--
--   spells.can_target_friendly / can_target_enemy   0 -> 1, both, on all four.
--                             0061 seeded them 0 with an explicit justification - "target_kind is self, so
--                             the caster is the only possible target and these two are never consulted. 0
--                             is the truthful description of a spell that can reach nobody else." That
--                             sentence stops being true in this file: the spell can now reach somebody
--                             else. The columns remain INERT in code either way, because both permission
--                             gates that read them are guarded on category == offensive and these four are
--                             defensive (verified below) - but a column nothing reads is still read by
--                             PEOPLE, and leaving 0 there would tell the next author that a protection
--                             cannot be cast on an ally when in fact it can. Create Food is the precedent
--                             and its reasoning transfers whole (0059): "All three permission gates are
--                             open: the original checked only that the tile could be walked on and never
--                             asked who was standing there, so closing any of them would invent a refusal."
--
--   spells.can_target_self    STAYS 1, and it is the one column here that is not merely descriptive.
--                             world_runtime.cpp:5830 is `if (victim_id == caster_id && !can_target_self)
--                             continue;` and it is NOT category-gated - it runs for every spell. Set it to
--                             0 and clicking your own tile would silently ward nobody, which is the common
--                             case and the whole point of the spell. It is untouched below.
--
-- NOTHING ELSE MOVES. area_shape stays 0 (point) and area_x_tiles / area_y_tiles stay 0: the outcome's own
-- radius is 0, so exactly one tile is affected and a point preview under the cursor is the honest picture
-- of that. element stays 0, duration_ms stays 0 (the spell places no field - the 60 s lives on the outcome
-- row, which is where 0055 puts a status rider's duration), and the status rows from 0061/0062 are not
-- touched at all: what the ward DOES is unchanged, only who can receive it and how it is aimed.
--
-- ---------------------------------------------------------------------------------------------------
-- THE PERMISSION QUESTION WAS VERIFIED IN THE CODE, NOT ASSUMED, because a defensive spell silently
-- refused on an ally is exactly the failure shape this effort has already turned up twice.
--
-- All four are `category = 2` (defensive), and BOTH permission gates are guarded on offensive:
--
--   world_runtime.cpp:4685  the cast-time gate
--       if (spell->category == offensive && (target_player != nullptr || target_npc != nullptr))
--   world_runtime.cpp:5844  the per-victim gate, the one a tile-aimed spell actually reaches
--       if (spell.category == offensive && victim_id != caster_id)
--
-- So neither runs for these four, attack_permission_of is never called on them, and can_target_friendly is
-- never consulted. A protection cast on an ally's tile lands. So does one cast on an ENEMY's tile - the
-- data now says so honestly with can_target_enemy 1 rather than leaving a reader to discover it - and that
-- matches the user's wording ("any entity on that tile") and Create Food's open gates.
--
-- The third gate, the no-damage zone refusal (world_runtime.cpp:4661), is guarded on offensive as well, so
-- these four remain castable in town. That was already true and is recorded here so the next reader does
-- not have to re-derive it.
--
-- ---------------------------------------------------------------------------------------------------
-- cast_range_tiles 13, AND WHY THE 1999 COLUMN CANNOT SUPPLY IT.
--
-- The suggestion put to this migration was to take the 1999 `range23` column as a starting point. It
-- cannot be, and the reason is worth writing down once so it is not proposed again: range23 IS NOT A CAST
-- RANGE in this schema. Both earlier seeds map it onto the AREA half-extents - 0055 takes Blizzard's
-- `3 3` to area_x_tiles / area_y_tiles ("the 3/3 in Magic.cfg is a 7x7 box, not a 3x3 one"), and 0059
-- takes Energy Bolt's `2 2` the same way. All four protections author range23 as `1 1`, so reading it as a
-- range would give a one-tile reach that means nothing in the original and would be a transcription of
-- something that was never that number - the same trap 0059 caught on Create Food's triple and 0061 caught
-- on the protections' own effect456. 1999 HAS NO CAST-RANGE COLUMN AT ALL; 0055 says so plainly: "the
-- original bounded a cast only by what the client could click".
--
-- AND 0061's CLAIM THAT 0 MEANS SELF-ONLY IS FALSE, which is the other half of the answer. 0055's column
-- comment says "0 = self only" and the loader has never honoured it. BOTH readers floor the column:
--
--   server/spell_service.cpp:287   cast_range_tiles = max(column, spell_view_range_tiles)   <- the gate
--   shared/net/cache_service.cpp:346  the same max, with the same constant                  <- the book
--
-- and spell_view_range_tiles is 13 (shared/game/spell.h:40). So every value from 0 to 13 inclusive is the
-- SAME NUMBER at runtime, and 0 restricted nothing - what made these four self-only was target_kind, which
-- this file changes, and not this column. Only a value above 13 is honoured at all.
--
-- 13 is therefore chosen as the TRUTHFUL value rather than as a new limit: it is what the two readers
-- already enforce, it is what 0059 seeded on all seven of its aimed spells for exactly this reason ("each
-- is seeded at the shared spell_view_range_tiles floor rather than at a smaller number the floor would
-- silently raise anyway"), and it leaves the database and the running game agreeing about the number in
-- the spell book. Writing 3 here to make a protection a short-range touch would look like a design
-- decision and change nothing, because the floor would raise it back to 13 before any gate saw it.
--
-- A GENUINELY SHORTER RANGE IS AVAILABLE AND IS NOT TAKEN HERE. It needs the floor to become a floor on
-- ZERO only (or to be dropped) in both readers, which is server code and a change to a rule 0059 and the
-- spell_view_range_tiles comment both rest on. It is reported to the project manager as an option rather
-- than assumed to be wanted, because "a protection reaches as far as you can see" is a perfectly coherent
-- answer and is the one every other aimed spell in the catalogue already gives.
--
-- ---------------------------------------------------------------------------------------------------
-- THE DESCRIPTIONS ARE REWRITTEN, and that is not tidying. Three of the four tell the player the ward
-- settles on THEM - "about you", "over you" - which was accurate for a self-cast and becomes a false
-- statement about a tile-aimed spell the moment these UPDATEs run. Server-authored content is the one
-- thing a player reads to learn what a spell does, so it moves in the same migration as the behaviour it
-- describes rather than a file later.
--
-- {status_duration} IS KEPT AND IS THE ONLY PLACEHOLDER, for 0061's measured reason: cache_service.cpp's
-- load_spells projects tooltip numbers from `damage` and `apply_status` outcomes only, so
-- {status_duration} resolves for all four while a {defense_bonus} would render VERBATIM in the book. The
-- defence and resistance figures stay prose.
--
-- ---------------------------------------------------------------------------------------------------
-- UPDATE, NOT UPSERT, following 0062 exactly. Every row here exists - 0061 inserted them and is applied -
-- so there is nothing to insert, and a full-row upsert would silently re-assert 0061's numbers over the
-- live hand-tuning done since (0062's aura repoints among them). Each statement touches only the columns
-- it means and is keyed on `spell_name` / `internal_name`, never on an id: 0060 made spells.id
-- auto-increment and 4.40 reseeded them, so an id is no longer a name anyone chose. Every statement is
-- idempotent by construction - running it twice writes the same value. Blizzard is not touched.

-- ---------------------------------------------------------------------------------------------------
-- THE AIM. target_kind 2 = ground, and the cast range stops lying about being self-only.

UPDATE spells
SET target_kind = 2,
    cast_range_tiles = 13,
    can_target_friendly = 1,
    can_target_enemy = 1
WHERE spell_name IN ('defense_shield', 'greater_defense_shield', 'magic_protection', 'arrow_protection');

-- ---------------------------------------------------------------------------------------------------
-- WHO IT LANDS ON. outcome_target 2 = target_tile: the aimed tile, and whoever the resolver finds standing
-- on it when the beat arrives. Selected through the outcome SET's name so the statement says which spell
-- it means; each of the four sets holds exactly one outcome (0061), so `ordinal = 1` names it unambiguously
-- and no other row can be caught by this.

UPDATE spell_outcomes
SET target = 2
WHERE ordinal = 1
  AND kind = 6
  AND set_id IN (SELECT id FROM spell_outcome_sets
                 WHERE internal_name IN ('defense_shield', 'greater_defense_shield',
                                         'magic_protection', 'arrow_protection'));

-- ---------------------------------------------------------------------------------------------------
-- THE DESCRIPTIONS. Each now says the ward is laid on a place and takes whoever stands in it. Arrow
-- Protection keeps 0061's admission that its weave is lost, because archery still does not exist and the
-- honesty of that string is the whole reason the spell is shippable.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.defense_shield.description', 'enUS',
	 'Hardens the air above a chosen tile into a ward that turns blows aside, lending whoever stands there a measure of defence for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.greater_defense_shield.description', 'enUS',
	 'The greater ward, laid over a chosen tile and thickening the air until it blunts twice what the lesser art turns aside. It holds whoever stands there for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.magic_protection.description', 'enUS',
	 'Draws a veil of resistance over a chosen tile, blunting the bite of hostile magic for whoever stands in it for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.arrow_protection.description', 'enUS',
	 'A half-remembered ward that settles on a chosen tile and turns there, shimmering, about whoever stands in it, for {status_duration}. The weave that was meant to catch arrows is lost, and the light is all that remains of it.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
