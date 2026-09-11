-- release: 0.1.1-alpha
-- world.db schema v61: the THIRD wave - auras and timed statuses. Three columns on `status_effects` and
-- four defensive spells that use them: Defense Shield, Greater Defense Shield, Magic Protection and Arrow
-- Protection (design/plans/spells.md 4.39 for the research, 4.41 for the numbers).
--
-- WHAT MAKES THIS WAVE DIFFERENT FROM 0059's. The second wave moved a number on a stat bar and stopped.
-- This is the first wave where a status has to MODIFY a number rather than gate an action, and the first
-- where the client has to DRAW one. `status_effects` as 0055 shipped it carries four gate booleans, a
-- cadence multiplier and a damage floor, and its own header says the gates ARE the design - "a row that
-- only combines them is DATA, and only a gate that is not yet a column is CODE". None of these four is
-- expressible in it. So three columns are added, and this file is the moment the catalog stops being able
-- to describe only refusals.
--
-- ---------------------------------------------------------------------------------------------------
-- THE THREE COLUMNS. Names, types and defaults fixed by the project manager so the two agents could not
-- drift apart, and confirmed by the server agent against the code it is writing:
--
--   defense_bonus     flat, THE SAME UNIT AS items.defense, and it SUMS across every live status on the
--                     entity. It is folded into the defence read before mitigated_damage(), so it rides
--                     the existing curve rather than introducing a second one.
--   magic_damage_pct  percent of incoming SPELL damage taken, and it MULTIPLIES: 100 changes nothing, 70
--                     takes 70%. The product of every live status's fraction scales the hit. Note that
--                     spell damage had NO mitigation step at all before this - not even for armour - so
--                     the reduction this column drives is an INVENTED mechanism, not a restored one, and
--                     it will change every damage spell the day any status sets the column (4.39).
--   display_id        the aura art key. TEXT, opaque to the server, shipped to the client cache and
--                     resolved there - exactly the precedent spells.display_id set in 4.20.
--
-- NO UPPER-BOUND CHECK ON magic_damage_pct, and the server agent asked for one. Declined, on 0055's own
-- rule: SQLite cannot relax a CHECK without a full table rebuild, so a ceiling is a cost paid later. A
-- bound of 100 would forbid the obvious next status - a curse or vulnerability that makes a target take
-- MORE spell damage (150 = 150%), which is simply this column's natural opposite - and would make it a
-- table rebuild to add. The lower bound stays because ">= 0" can never need relaxing (0058's wording).
-- The server clamps to [0,100] for today's policy, which is the right place for it: code moves for free.
--
-- WHY THERE IS NO arrow_damage_pct COLUMN, and this is the load-bearing omission in the file. Archery does
-- not exist - no bow, no ammo, no ranged damage path anywhere in the server. A column reading 0 or 100
-- would LOOK wired and be silently dead, which is precisely the failure design/bugs/0018 documents three
-- times over. THE ABSENCE OF THE COLUMN IS THE DOCUMENTATION. Arrow Protection is seeded with every column
-- neutral on purpose: it exists to prove the aura pipeline end to end on a status that is honestly inert,
-- before anything touches a combat number (4.39's phasing). Add the column the day a bow does.
--
-- The three ALTERs are plain, not guarded, for the reason 0058 spells out: the runner applies each
-- migration exactly once and checksums it, and SQLite has no ADD COLUMN IF NOT EXISTS. The SEED below is
-- written as upserts, like 0056 and 0059, so a hand-tuned live row converges on this file rather than
-- disagreeing with it forever.
--
-- ---------------------------------------------------------------------------------------------------
-- READ OUT OF THE ORIGINAL FOR THIS MIGRATION, not copied from the plan. All four spells are 1999 Type 11
-- = DEF_MAGICTYPE_PROTECT (HGServer/Magic.h:24), and the handler is HGServer/Game.cpp:19319.
--
--   magic = 13  Defense-Shield         11 0 60 19  1 1  3 0 0  0 0 0  0 0 0  26  200 2 0
--   magic = 24  Protection-From-Arrow  11 0 60 22  1 1  1 0 0  0 0 0  0 0 0  20  300 2 0
--   magic = 33  Protection-From-Magic  11 0 60 35  1 1  2 0 0  0 0 0  0 0 0  32  850 2 0
--   magic = 44  Great-Defense-Shield   11 0 40 45  1 1  4 0 0  0 0 0  0 0 0  46 1500 2 0
--   Num Name Type Delay Last ManaCost range23 effect456 effect789 effect101112 ReqInt Cost Category Attr
--
-- THE effect456 TRIPLE IS NOT A MAGNITUDE, and would have been a faithful-looking transcription of
-- something that was never a number - the same trap 0059 caught on Create Food. Game.cpp:19331 stores
-- m_sValue4 straight into the single protection slot:
--
--   m_cMagicEffectStatus[DEF_MAGICTYPE_PROTECT] = (char)m_pMagicConfigList[sType]->m_sValue4;
--
-- so that leading 3 / 1 / 2 / 4 is a BRANCH SELECTOR naming which protection is up, and Value5 and Value6
-- are never read by this handler at all. Every magnitude below is 0.
--
-- 1999's ACTUAL NUMBERS DO NOT PORT, verified at the sites that read the slot rather than taken on trust:
--
--   Game.cpp:53914  case 3: iTargetDefenseRatio += 40;  case 4: iTargetDefenseRatio += 100;
--   Game.cpp:53911  if (cProtect == 1) return 0;                  <- the arrow MISSES OUTRIGHT
--   Game.cpp:29733  if ((iHitRatio < 1000) && (cProtect == 2)) return true;   <- magic AUTO-RESISTS
--
-- iTargetDefenseRatio is a TO-HIT ratio feeding a miss chance. We have no to-hit roll - a swing always
-- lands - so +40 and +100 have nothing to transcribe into. And the other two are binary immunities: total
-- arrow immunity and effectively total magic immunity for 60 s at 35 mana. Neither is shippable.
--
-- SO THE NUMBERS ARE INVENTED, WITH THE USER'S CLEARANCE (4.41(b): "Right now, we can make up numbers as
-- needed if no equal is represented in the legacy version"). Chosen against our own curve,
-- mitigated_damage = min(0.80, def / (def + 60)):
--
--   Defense Shield          defense_bonus 15   unarmoured 0 -> 20% mitigation; at 50 defence 45% -> 52%
--   Greater Defense Shield  defense_bonus 30   EXACTLY DOUBLE
--   Magic Protection        magic_damage_pct 70  takes 70% of incoming spell damage, a 30% cut
--   Arrow Protection        nothing            deliberately inert
--
-- 15 is deliberately modest because the curve is steep at the low end: a bare character gains a fifth of
-- all incoming damage from a single 19-mana buff, which is already generous for "slightly".
--
-- TWO DELIBERATE DIVERGENCES FROM 1999, both the user's call and both recorded rather than smuggled in:
--   GREATER IS EXACTLY DOUBLE, not 2.5x. The original's 100 against 40 is two and a half times; the user
--   asked for double and the user's word wins.
--   GREATER IS NOT SHORTER. 1999's Great Defense Shield ran 40 s against the lesser's 60 - stronger but
--   briefer. All four are seeded at 60 s here, because the Heal/Great Heal pair in 0059 does not trade
--   duration for power either and consistency within our own catalogue beats consistency with a formula
--   we cannot run. The 40 in the Last column above is therefore NOT carried forward.
--
-- 60000 ms also fits the wire today: entity_status_effects.remaining_ms is u16 and saturates at 65535, so
-- 60 s is inside it. 4.41(a) widens that field to 64-bit as a client/server pair; these rows do not depend
-- on it landing and do not have to change when it does.
--
-- ---------------------------------------------------------------------------------------------------
-- ONE SLOT, AND WHY reapply_policy IS refresh RATHER THAN THE ORIGINAL'S refuse.
--
-- 1999 held all five protections in a single slot and REFUSED a second outright - Game.cpp:19327:
--
--   if (m_cMagicEffectStatus[DEF_MAGICTYPE_PROTECT] != 0) goto MAGIC_NOEFFECT;
--
-- MAGIC_NOEFFECT is reached AFTER the mana is spent, so in our implementation a faithful port would mean:
-- the player pays, the cast animates, and nothing happens, with no message. That is the silent-failure
-- shape this project keeps removing, so it is not reproduced. All four share exclusive_group 1, which
-- keeps the one-slot rule that made the original's protections a real choice; but reapply_policy is 1
-- (refresh), so re-casting a protection you already have resets its 60 s instead of burning the mana for
-- nothing. `overwrite` would be indistinguishable here - these statuses carry no per-instance magnitude,
-- their numbers live on the catalog row - so `refresh` is chosen as the more precise description.
--
-- WHAT THE SCHEMA CANNOT SAY, flagged here because it is a real gap and not an oversight: reapply_policy
-- describes re-applying THE SAME status. It does not describe what happens when a DIFFERENT status in the
-- same exclusive group arrives - casting Defense Shield while Greater Defense Shield is up. That is a
-- resolver rule, not a column, and it is the server's to decide; it has been raised with the server agent
-- with a recommendation of replace (newest cast wins) and a warning that under replace a player topping up
-- with the cheap spell silently downgrades 30 defence to 15.
--
-- ---------------------------------------------------------------------------------------------------
-- THE AURA ART, and the fourth key is a FINDING rather than a pick. The client's `CheckActiveAura`
-- ancestor (reference/original/Client/Game.cpp:42095) blits a looping sheet at the entity's current
-- position from a global frame counter, and its moduli identify the sheets exactly:
--
--   Defense Shield         m_pEffectSpr[80] % 17  ->  fire_ring      (17 frames)
--   Protection From Magic  m_pEffectSpr[79] % 15  ->  spin_slash     (15 frames)
--   Protection From Arrow  m_pEffectSpr[72] % 30  ->  summon_swirl   (30 frames)
--
-- THERE IS NO FOURTH. Great Defense Shield set the SAME status bit (0x02000000) as Defense Shield, so
-- 1999 drew it with the same aura - the original's own answer to the question, not a shortage of art.
-- Greater Defense Shield therefore reuses `fire_ring`, which is also the precedent 4.20 put display_id in
-- its own column for ("two spells may share one authored look"). The three sheets are all present in
-- effects.hba and are MIS-CATALOGUED as burst/ground one-shots in design/effects/catalog-phase2-batch2.md;
-- they are looping auras. That doc fault is reported rather than fixed here - it is not SQL's to edit.
--
-- spells.display_id (the CAST flash, a different thing from the aura) points at data/spells.json, which
-- holds `defense_shield`, `protection_from_magic` and `protection_from_arrows` and NO great variant. So
-- Greater Defense Shield is seeded at `defense_shield` - the key that exists and renders - rather than at a
-- `great_defense_shield` that would resolve to nothing and give the spell no cast visual at all. The art
-- for a distinct one is already in effects.hba as `shield_defense_great`; the day the client authors a
-- spells.json entry against it, one UPDATE repoints this column.
--
-- ---------------------------------------------------------------------------------------------------
-- COLUMNS WITH NO 1999 ANALOGUE, listed so none is smuggled in:
--
--   circle            BANDED BY QUANTILE over all 65 authored spells' ReqInt, per 4.19 and by the same
--                     rule 0059 used - recomputed from Magic.cfg for this file rather than read off
--                     0059's comment, and it reproduces 0059's boundaries exactly. Ten equal-count groups
--                     over 65 spells give 0-20, 20-26, 26-30, 32-38, 42-48, 49-59, 59-85, 93-123, 130-160,
--                     169-200. A ReqInt on a boundary takes the LOWER circle, which is the tie-break 0059
--                     already applied when it put Heal (20) on circle 0. So Arrow Protection (20) lands on
--                     circle 0, Defense Shield (26) on 1, Magic Protection (32) on 3 and Greater Defense
--                     Shield (46) on 4.
--   cast_ms 1280      the 16-frame cast animation, the agreed default; 1999 has no per-spell cast time.
--   cast_range_tiles 0  0 is "self only", which is what 0055's own column comment defines it as and what
--                     these four are. 0059 seeded 13 on its seven because each of those aims at something
--                     at a distance; a self-buff has nothing to reach. The value is inert either way -
--                     both the client cache and the server's cast gate floor the column at
--                     spell_view_range_tiles - so 0 is chosen because it is the truthful one.
--   requires_wand 1   inherited from Blizzard's authoring, not from Magic.cfg, which has no such column.
--                     It means a defensive self-buff needs a wand in hand. 0059 already flagged this as a
--                     design choice worth a review pass rather than a fact about the original; it is
--                     followed here for consistency and flagged again rather than diverged from silently.
--   behaviour 2       `direct` - no bespoke geometry; the outcome set is applied at the aim point and each
--                     outcome row's own target decides its tiles. The same value 0059's seven carry, now
--                     proven loading. 1999's Type 11 is its resolver id and is numbered independently.
--   can_target_friendly / can_target_enemy 0
--                     target_kind is self, so the caster is the only possible target and these two are
--                     never consulted. 0 is the truthful description of a spell that can reach nobody else.
--
-- DELIBERATELY NOT SEEDED HERE: the live hand-tuning of Blizzard (mana_cost 1, line_length_tiles 13,
-- radius 1, area_x/y 1), which is its own settled-values migration.

ALTER TABLE status_effects ADD COLUMN defense_bonus INTEGER NOT NULL DEFAULT 0;
ALTER TABLE status_effects ADD COLUMN magic_damage_pct INTEGER NOT NULL DEFAULT 100
	CHECK (magic_damage_pct >= 0);
ALTER TABLE status_effects ADD COLUMN display_id TEXT NOT NULL DEFAULT '';

-- ---------------------------------------------------------------------------------------------------
-- THE STATUSES. `freeze` holds id 1 (0055); these take 2 through 5. status_effect ids are the enum codes
-- spell_outcomes references, so unlike spells.id they stay hand-assigned and stable - 0055's rule, and
-- 0060's move to auto-increment is deliberately confined to `spells`, the one id that leaked outward onto
-- the wire and into the client's cache.
--
-- All four are boons with no gates: they block nothing, slow nothing and tick never. Every one of them is
-- a row that only combines existing columns, which is 0055's test for "this needs no code" - except that
-- two of the columns did not exist until eight lines ago.

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            speed_scale_pct, damage_floor_hp,
                            defense_bonus, magic_damage_pct, display_id)
VALUES
	-- DEFENSE SHIELD. +15 flat defence, on the same curve armour rides.
	(2, 'defense_shield',         1, 1, 1, 1, 0, 0, 0, 0, 0, 100, 0,  15, 100, 'fire_ring'),

	-- GREATER DEFENSE SHIELD. Exactly double, per the user, against 1999's 2.5x. Shares fire_ring because
	-- 1999 shared the status bit and drew the same aura; see the header.
	(3, 'greater_defense_shield', 1, 1, 1, 1, 0, 0, 0, 0, 0, 100, 0,  30, 100, 'fire_ring'),

	-- MAGIC PROTECTION. Takes 70% of incoming spell damage. This is the row that will make the server read
	-- a status to change a number for the first time, and the mitigation step it needs did not exist.
	(4, 'magic_protection',       1, 1, 1, 1, 0, 0, 0, 0, 0, 100, 0,   0,  70, 'spin_slash'),

	-- ARROW PROTECTION. EVERY COLUMN NEUTRAL, ON PURPOSE. Archery is not built - no bow, no ammo, no ranged
	-- damage path - so there is nothing here for a number to attach to and no arrow_damage_pct column to
	-- put one in. It is the honest shape: an aura that draws, a status that ticks down, and no claim of
	-- protection anywhere in the data. Its description says so too. When a bow exists, a new migration adds
	-- the column and this row gets its value; until then nothing about it can mislead a reader into
	-- thinking it is wired (design/bugs/0018).
	(5, 'arrow_protection',       1, 1, 1, 1, 0, 0, 0, 0, 0, 100, 0,   0, 100, 'summon_swirl')
ON CONFLICT(id) DO UPDATE SET
	internal_name = excluded.internal_name,
	positive = excluded.positive,
	exclusive_group = excluded.exclusive_group,
	reapply_policy = excluded.reapply_policy,
	max_stacks = excluded.max_stacks,
	default_tick_ms = excluded.default_tick_ms,
	blocks_move = excluded.blocks_move,
	blocks_attack = excluded.blocks_attack,
	blocks_cast = excluded.blocks_cast,
	blocks_pickup = excluded.blocks_pickup,
	speed_scale_pct = excluded.speed_scale_pct,
	damage_floor_hp = excluded.damage_floor_hp,
	defense_bonus = excluded.defense_bonus,
	magic_damage_pct = excluded.magic_damage_pct,
	display_id = excluded.display_id;

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOME SETS. Blizzard holds 1 and 0059's seven hold 2-8; these take 9 through 12. Like status ids
-- and unlike spells.id these stay hand-assigned: they are internal plumbing, never on the wire and never
-- in the client's cache, and spell_outcomes below has to reference them from the same migration.

INSERT INTO spell_outcome_sets (id, internal_name) VALUES
	(9,  'defense_shield'),
	(10, 'greater_defense_shield'),
	(11, 'magic_protection'),
	(12, 'arrow_protection')
ON CONFLICT(id) DO UPDATE SET internal_name = excluded.internal_name;

-- ---------------------------------------------------------------------------------------------------
-- THE SPELLS. THE id COLUMN IS OMITTED - this is the first seed to run under 0060's rule, so SQLite
-- assigns 9, 10, 11 and 12 in the order below, and the upsert converges on `spell_name` rather than on an
-- id no one chose. spell_name is UNIQUE, is the key player.db's character_spells already stores across the
-- database boundary, and is the only name for a spell that was ever stable.

INSERT INTO spells (spell_name, display_id, outcome_set_id,
                    behaviour, target_kind, area_shape, element, category,
                    required_int, required_level, mana_cost, circle, learnable, buyable, learn_cost,
                    cast_ms, cooldown_ms, duration_ms,
                    cast_range_tiles, area_x_tiles, area_y_tiles,
                    line_start_tiles, line_length_tiles, line_width_tiles,
                    tick_count, tick_interval_ms, hits_per_tick,
                    max_hits_per_target_per_tick, max_hits_per_target_total, retarget_each_tick,
                    can_target_self, can_target_friendly, can_target_enemy, requires_wand)
VALUES
	-- DEFENSE SHIELD. Magic.cfg #13: mana 19, ReqInt 26, cost 200. Element none (Attr 0), defensive
	-- (Category 2), aimed at SELF.
	('defense_shield', 'defense_shield', 9,
	 2, 0, 0, 0, 2,          -- direct, SELF, point footprint, no element, defensive
	 26, 0, 19, 1, 1, 1, 200,
	 1280, 0, 0,             -- duration_ms 0: the spell places no field; the STATUS duration is on the
	                         -- outcome row, which is where 0055 says a rider's duration belongs
	 0, 0, 0,                -- cast_range_tiles 0 = self only
	 0, 0, 0,
	 1, 0, 1,                -- one instant resolution
	 0, 0, 1,
	 1, 0, 0, 1),            -- self only: friendly/enemy are never consulted for a self spell

	-- GREATER DEFENSE SHIELD. Magic.cfg #44: mana 45, ReqInt 46, cost 1500. Shares defense_shield's cast
	-- flash because data/spells.json holds no great variant yet (header).
	('greater_defense_shield', 'defense_shield', 10,
	 2, 0, 0, 0, 2,
	 46, 0, 45, 4, 1, 1, 1500,
	 1280, 0, 0,
	 0, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 0, 0, 1),

	-- MAGIC PROTECTION. Magic.cfg #33: mana 35, ReqInt 32, cost 850.
	('magic_protection', 'protection_from_magic', 11,
	 2, 0, 0, 0, 2,
	 32, 0, 35, 3, 1, 1, 850,
	 1280, 0, 0,
	 0, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 0, 0, 1),

	-- ARROW PROTECTION. Magic.cfg #24: mana 22, ReqInt 20, cost 300. The cheapest of the four to learn a
	-- circle earlier than any of them, which is fine - it is the one that proves the pipeline and does
	-- nothing else, and a player who buys it is told exactly that by its description.
	('arrow_protection', 'protection_from_arrows', 12,
	 2, 0, 0, 0, 2,
	 20, 0, 22, 0, 1, 1, 300,
	 1280, 0, 0,
	 0, 0, 0,
	 0, 0, 0,
	 1, 0, 1,
	 0, 0, 1,
	 1, 0, 0, 1)
ON CONFLICT(spell_name) DO UPDATE SET
	display_id = excluded.display_id,
	outcome_set_id = excluded.outcome_set_id,
	behaviour = excluded.behaviour,
	target_kind = excluded.target_kind,
	area_shape = excluded.area_shape,
	element = excluded.element,
	category = excluded.category,
	required_int = excluded.required_int,
	required_level = excluded.required_level,
	mana_cost = excluded.mana_cost,
	circle = excluded.circle,
	learnable = excluded.learnable,
	buyable = excluded.buyable,
	learn_cost = excluded.learn_cost,
	cast_ms = excluded.cast_ms,
	cooldown_ms = excluded.cooldown_ms,
	duration_ms = excluded.duration_ms,
	cast_range_tiles = excluded.cast_range_tiles,
	area_x_tiles = excluded.area_x_tiles,
	area_y_tiles = excluded.area_y_tiles,
	line_start_tiles = excluded.line_start_tiles,
	line_length_tiles = excluded.line_length_tiles,
	line_width_tiles = excluded.line_width_tiles,
	tick_count = excluded.tick_count,
	tick_interval_ms = excluded.tick_interval_ms,
	hits_per_tick = excluded.hits_per_tick,
	max_hits_per_target_per_tick = excluded.max_hits_per_target_per_tick,
	max_hits_per_target_total = excluded.max_hits_per_target_total,
	retarget_each_tick = excluded.retarget_each_tick,
	can_target_self = excluded.can_target_self,
	can_target_friendly = excluded.can_target_friendly,
	can_target_enemy = excluded.can_target_enemy,
	requires_wand = excluded.requires_wand;

-- ---------------------------------------------------------------------------------------------------
-- THE OUTCOMES. Blizzard holds 1-4 and 0059's hold 101-109; these are numbered 110-113 so the upsert has a
-- key and the blocks can never interleave.
--
-- One row each, and they are as plain as an outcome gets: apply_status on the caster for 60 s. No
-- magnitude, no scaling, no chance roll, no experience - the status row carries every number that matters,
-- which is exactly the split 0055 set up ("spells carries what it takes to CAST; spell_outcomes carries
-- what happens"), now extended one level down.

INSERT INTO spell_outcomes (id, set_id, ordinal, kind, target, radius, chance_pct,
                            roll_group, roll_weight,
                            magnitude_min, magnitude_max, magnitude_bonus,
                            scale_stat, scale_floor, scale_percent_per,
                            duration_ms, tick_ms, item_id, status_effect_id, creature_id, quantity,
                            pool, grants_experience)
VALUES
	-- kind 6 = apply_status, target 0 = caster. 60000 ms is 1999's 60 s, kept for all four including the
	-- greater shield, whose 40 s is deliberately not copied (header).
	(110,  9, 1, 6, 0, 0, 100, 0, 1,  0, 0, 0,  0, 0, 0.0,  60000, 0, NULL, 2, NULL, 1,  0, 0),
	(111, 10, 1, 6, 0, 0, 100, 0, 1,  0, 0, 0,  0, 0, 0.0,  60000, 0, NULL, 3, NULL, 1,  0, 0),
	(112, 11, 1, 6, 0, 0, 100, 0, 1,  0, 0, 0,  0, 0, 0.0,  60000, 0, NULL, 4, NULL, 1,  0, 0),
	(113, 12, 1, 6, 0, 0, 100, 0, 1,  0, 0, 0,  0, 0, 0.0,  60000, 0, NULL, 5, NULL, 1,  0, 0)
ON CONFLICT(id) DO UPDATE SET
	set_id = excluded.set_id,
	ordinal = excluded.ordinal,
	kind = excluded.kind,
	target = excluded.target,
	radius = excluded.radius,
	chance_pct = excluded.chance_pct,
	roll_group = excluded.roll_group,
	roll_weight = excluded.roll_weight,
	magnitude_min = excluded.magnitude_min,
	magnitude_max = excluded.magnitude_max,
	magnitude_bonus = excluded.magnitude_bonus,
	scale_stat = excluded.scale_stat,
	scale_floor = excluded.scale_floor,
	scale_percent_per = excluded.scale_percent_per,
	duration_ms = excluded.duration_ms,
	tick_ms = excluded.tick_ms,
	item_id = excluded.item_id,
	status_effect_id = excluded.status_effect_id,
	creature_id = excluded.creature_id,
	quantity = excluded.quantity,
	pool = excluded.pool,
	grants_experience = excluded.grants_experience;

-- ---------------------------------------------------------------------------------------------------
-- LOCALIZATION. Server-authored content, so the unified table (0029), following 0055 exactly.
--
-- THE `status_effect` NAMESPACE IS USED HERE FOR THE FIRST TIME. 0055 declared it in the status_effects
-- header - "localization 'status_effect.<internal_name>.name'" - and then authored not one row, so `freeze`
-- has had no name the client could show since it shipped. It is back-filled below, which costs one line
-- and closes a gap rather than leaving the first status in the game permanently anonymous. Only `.name` is
-- authored: 0055 declares that key and no other, and there is no client surface that shows a status
-- description yet, so inventing a `.description` namespace now would be authoring content nothing reads -
-- the same discipline that kept arrow_damage_pct out of the schema above.
--
-- `freeze` is named "Frozen" rather than "Freeze" because the string names a STATE a player is in, not the
-- act that caused it, and it is read off an entity.
--
-- THE SPELL DESCRIPTIONS CARRY {status_duration} AND NOTHING ELSE, and that is measured rather than
-- assumed. cache_service.cpp's load_spells projects tooltip numbers from only `damage` and `apply_status`
-- outcomes, so {status_duration} DOES resolve for all four of these (client/in_game_screen.cpp:3068 feeds
-- it through spell_text::duration_text) - but there is no projection for defense_bonus or
-- magic_damage_pct, so a {defense_bonus} placeholder would render VERBATIM in the spell book. The defence
-- and resistance figures are therefore PROSE, exactly as 0059 wrote its heals as prose, and the prose is
-- written to carry the pairing so the book still shows which of the two shields is stronger.
--
-- ARROW PROTECTION'S DESCRIPTION IS THE ONE THAT MATTERS. It promises an AURA and explicitly says the
-- weave that would turn arrows aside is gone. A player who buys it learns from the text itself that it
-- wards nothing, so nobody files a bug about arrows going through it - and when archery and the real
-- effect arrive, a new migration rewrites this string. Un-localized server content shows RAW on purpose;
-- content that is honestly inert should say so in the same spirit.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('status_effect.freeze.name', 'enUS', 'Frozen', strftime('%s', 'now') * 1000),
	('status_effect.defense_shield.name', 'enUS', 'Defense Shield', strftime('%s', 'now') * 1000),
	('status_effect.greater_defense_shield.name', 'enUS', 'Greater Defense Shield',
	 strftime('%s', 'now') * 1000),
	('status_effect.magic_protection.name', 'enUS', 'Magic Protection', strftime('%s', 'now') * 1000),
	('status_effect.arrow_protection.name', 'enUS', 'Arrow Protection', strftime('%s', 'now') * 1000),

	('spell.defense_shield.name', 'enUS', 'Defense Shield', strftime('%s', 'now') * 1000),
	('spell.defense_shield.description', 'enUS',
	 'Hardens the air about you into a ward that turns blows aside, lending you a measure of defence for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.greater_defense_shield.name', 'enUS', 'Greater Defense Shield', strftime('%s', 'now') * 1000),
	('spell.greater_defense_shield.description', 'enUS',
	 'The greater ward, thickening the air until it blunts twice what the lesser art turns aside. It holds for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.magic_protection.name', 'enUS', 'Magic Protection', strftime('%s', 'now') * 1000),
	('spell.magic_protection.description', 'enUS',
	 'Draws a veil of resistance over you that blunts the bite of hostile magic for {status_duration}.',
	 strftime('%s', 'now') * 1000),

	('spell.arrow_protection.name', 'enUS', 'Arrow Protection', strftime('%s', 'now') * 1000),
	('spell.arrow_protection.description', 'enUS',
	 'A half-remembered ward that settles about you and turns there, shimmering, for {status_duration}. The weave that was meant to catch arrows is lost, and the light is all that remains of it.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
