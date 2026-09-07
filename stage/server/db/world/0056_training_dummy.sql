-- release: 0.1.0-alpha
-- world.db schema v56: the Training Dummy - a practice target on the 'default' map that CANNOT DIE, and
-- the retargeting of the dev dummy spawn (0011) onto it. Authored live by hand during spell tuning and
-- captured here so a fresh database gets the same world.
--
-- WHY A THIRD DUMMY. The existing pair is a difficulty ladder, not a test rig: the passive Dummy (id 7,
-- 20-90 HP, 8-22 exp) and the Attack-Dummy (id 8, hits back, roams) both DIE, which is the point of them.
-- Testing a spell, a chain, a damage number or a status rider needs the opposite - a target that stays put
-- and stays alive for as long as the test runs, without a respawn wait in the middle of a measurement.
--
-- WHY 999999 HP IS NOT A TYPO. Immortality here is a HP pool nothing can chew through inside a session
-- (hp_min = hp_max, so every instance rolls the same), backed by a full heal on a 2s cycle
-- (regen_time 2000 / regen_percent 100.0 / regen_tick 1000). It is deliberate and must NOT be "tidied"
-- down to a sane-looking number - a dummy that dies mid-measurement is the bug this row exists to prevent.
-- Two consequences follow, both intended:
--   * invulnerable stays 0. invulnerable = 1 means "never targetable for damage" (the shop/quest keepers),
--     which would make the dummy unhittable and useless. It must take hits; it must just never run out.
--   * faction 2 (enemy creature) so the relationship rules allow attacking it, is_aggressive 0 and
--     damage 0-0 so it never fights back, wander_distance 0 so it holds its tile for repeat measurements.
-- No experience and no gold: farming the unkillable thing must not be a reward path.
--
-- WHY THIS FILE IS RE-RUNNABLE. Every row below ALREADY EXISTS in the live dev world.db, typed in by hand
-- before the migration was written, so a plain INSERT would abort the migration on the only database that
-- exists. It is written as an UPSERT rather than INSERT OR IGNORE on purpose: OR IGNORE would let a
-- hand-typed row that differs from this file survive forever, so a fresh database and the live one could
-- disagree with nothing to notice it, and it would swallow a genuine constraint mistake in this file too.
-- The upsert converges instead - after this migration both databases hold exactly the values authored here.
--
-- THE SPAWN IS A RETARGET, NOT A NEW ONE. 0011 placed a dev practice spawn on the 'default' map at
-- (138,37) in the rectangle [135-141, 34-40], facing south, one instance, ~1s respawn, and pointed it at
-- the passive Dummy. The live row is that same row with its creature_id moved to the Training Dummy -
-- identical geometry, identical id - so the Training Dummy REPLACES the old target rather than standing
-- next to it. Keyed by map + point + the old creature so it is a no-op once applied; the guarded INSERT
-- after it only fires on a database where that 0011 row is gone entirely.
--
-- Dev/testing content, like 0011 before it. Remove or relocate when the spell and combat tuning is done.

INSERT INTO creatures
	(id, display_id, internal_name, hp_min, hp_max, mp_min, mp_max, damage_min, damage_max,
	 defense_min, defense_max, base_crit_chance, base_crit_damage, experience_min, experience_max,
	 gold_min, gold_max, sight_range, attack_range, chase_distance, wander_distance, is_aggressive,
	 faction, invulnerable, move_delay_ms, attack_delay_ms, regen_time, regen_percent, regen_tick,
	 interactable)
VALUES
	(101, 24, 'training_dummy', 999999, 999999, 0, 0, 0, 0,
	 0, 0, 0.0, 1.0, 0, 0,
	 0, 0, 7, 1, 14, 0, 0,
	 2, 0, 2100, 2100, 2000, 100.0, 1000,
	 0)
ON CONFLICT(id) DO UPDATE SET
	display_id = excluded.display_id,
	internal_name = excluded.internal_name,
	hp_min = excluded.hp_min,
	hp_max = excluded.hp_max,
	mp_min = excluded.mp_min,
	mp_max = excluded.mp_max,
	damage_min = excluded.damage_min,
	damage_max = excluded.damage_max,
	defense_min = excluded.defense_min,
	defense_max = excluded.defense_max,
	base_crit_chance = excluded.base_crit_chance,
	base_crit_damage = excluded.base_crit_damage,
	experience_min = excluded.experience_min,
	experience_max = excluded.experience_max,
	gold_min = excluded.gold_min,
	gold_max = excluded.gold_max,
	sight_range = excluded.sight_range,
	attack_range = excluded.attack_range,
	chase_distance = excluded.chase_distance,
	wander_distance = excluded.wander_distance,
	is_aggressive = excluded.is_aggressive,
	faction = excluded.faction,
	invulnerable = excluded.invulnerable,
	move_delay_ms = excluded.move_delay_ms,
	attack_delay_ms = excluded.attack_delay_ms,
	regen_time = excluded.regen_time,
	regen_percent = excluded.regen_percent,
	regen_tick = excluded.regen_tick,
	interactable = excluded.interactable;

-- The display name, as a localization row like every other creature name (0031): server-authored content
-- reaches the client through the content cache, never pre-resolved onto the wire.
INSERT INTO localization (key, locale, text, date_updated) VALUES
	('creature.training_dummy.name', 'enUS', 'Training Dummy', strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;

-- Retarget 0011's dev spawn from the passive Dummy to the Training Dummy. Matched on the map, the exact
-- point 0011 wrote and the creature it pointed at, so it touches nothing else and does nothing at all on a
-- database where the move already happened by hand.
UPDATE creature_spawns
SET creature_id = (SELECT id FROM creatures WHERE internal_name = 'training_dummy')
WHERE map_id = (SELECT id FROM maps WHERE internal_name = 'default')
  AND point_x = 138 AND point_y = 37
  AND creature_id = (SELECT id FROM creatures WHERE internal_name = 'dummy');

-- Safety net for a database where 0011's row was removed rather than retargeted (the two leave the same
-- end state, so which one happened live cannot be told apart after the fact). Reproduces 0011's geometry
-- exactly. No-op whenever the spawn is already there, which after the UPDATE above it normally is.
INSERT INTO creature_spawns
	(creature_id, map_id, point_x, point_y, range_x, range_y, range_width, range_height,
	 spawn_limit, respawn_delay_ms, facing, active)
	SELECT c.id, m.id, 138, 37, 135, 34, 7, 7, 1, 1000, 4, 1
	FROM maps m, creatures c
	WHERE m.internal_name = 'default' AND c.internal_name = 'training_dummy'
	  AND NOT EXISTS (SELECT 1 FROM creature_spawns s
	                  WHERE s.map_id = m.id AND s.creature_id = c.id
	                    AND s.point_x = 138 AND s.point_y = 37);
