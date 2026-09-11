-- release: 0.1.1-alpha
-- world.db schema v67: `poison` - the first PERIODIC status in the game. One row on `status_effects` and
-- one localization key, and nothing else. It is split out of the fourth spell wave (0068) deliberately:
-- every other status this catalog holds is a state that sits there until it expires, and this one makes
-- the server's damage-over-time loop reachable for the first time since it was written.
--
-- WHAT IT SWITCHES ON. tick_status_effects (server/world_runtime.cpp:6615) implements the poison model in
-- full and says so in its own comment: "Nothing seeded today is periodic - Blizzard's freeze has no tick -
-- so this is written to the documented model and is unreachable until a poison ships." The loop rolls
-- [1, magnitude] per tick and floors the victim at `damage_floor_hp`, which is EXACTLY the 1999 model, so
-- reaching it needs no code at all - a damage-over-time status is DATA on this schema. This row is that
-- data. It is the only change in this file precisely because switching on a dormant loop is worth being
-- able to point at, and worth being able to revert on its own.
--
-- ---------------------------------------------------------------------------------------------------
-- THE 1999 MODEL, READ OUT OF THE ORIGINAL SERVER RATHER THAN INFERRED FROM Magic.cfg.
--
-- The apply site is HGServer/Game.cpp:19845 (DEF_MAGICTYPE_POISON, the m_sValue4 == 1 branch):
--
--     m_pClientList[sOwnerH]->m_bIsPoisoned  = true;
--     m_pClientList[sOwnerH]->m_iPoisonLevel = m_pMagicConfigList[sType]->m_sValue5;
--     m_pClientList[sOwnerH]->m_dwPoisonTime = dwTime;
--
-- and the tick site is Game.cpp:3882 plus CGame::PoisonEffect (Game.cpp:33111):
--
--     if (bIsPoisoned && ((dwTime - dwPoisonTime) > DEF_POISONTIME)) PoisonEffect(i, 0);   // Game.h:67
--     #define DEF_POISONTIME  12000                                                       // twelve seconds
--
--     iDamage = iDice(1, iPoisonLevel);
--     m_iHP -= iDamage;
--     if (m_iHP <= 0) m_iHP = 1;                       // its own ticks NEVER kill
--
-- So, column by column, and every one of these is a transcription rather than a choice:
--
--   default_tick_ms 12000   DEF_POISONTIME exactly. Held on the STATUS rather than on each outcome row
--                           because it is a property of being poisoned, not of the spell that poisoned
--                           you - and apply_status already prefers the outcome's tick_ms when one is set
--                           (world_runtime.cpp: `outcome.tick_ms > 0 ? outcome.tick_ms : default_tick_ms`),
--                           so a future source that ticks faster can still say so without a schema change.
--   damage_floor_hp 1       `if (m_iHP <= 0) m_iHP = 1`. Poison brings you to one hit point and holds you
--                           there; something else has to finish you. The column exists for this rule and
--                           0055's header names it as poison's, so this is the row it was written for.
--   reapply_policy 2        overwrite. src/shared/game/spell.h says so in as many words - "overwrite
--                           (poison)" - and the magic handler above matches: it assigns the level and the
--                           timestamp unconditionally, with no "already poisoned" guard of the kind the
--                           trap and monster-hit paths do carry (Game.cpp:10126, 30478, 54255). A second
--                           casting REPLACES the level. Note the consequence, since it is a real one: a
--                           weak Poison landed on a target already carrying Mass Poison downgrades them.
--                           That is the original's behaviour and it is transcribed, not smoothed.
--   max_stacks 1            overwrite and stacking are alternatives; the original had one poison slot.
--   exclusive_group 0       poison shares no slot with anything. The protections' group 1 is theirs.
--   positive 0              an affliction. Drives display and any later dispel rule.
--   blocks_* / speed_scale  all neutral. 1999's poison gates NOTHING - it does not slow, root, silence or
--                           stop a pickup. The only thing it does is tick.
--
-- ---------------------------------------------------------------------------------------------------
-- THE ONE NUMBER THAT IS NOT IN THE ORIGINAL: HOW LONG IT LASTS. It is not on this row - a status rider's
-- duration lives on the outcome that applies it (0055) - but the reasoning belongs here with the rest of
-- the model, and 0068 points back at this paragraph.
--
-- 1999 POISON HAS NO DURATION AT ALL. It ends by a roll at the END of each tick (Game.cpp:33129):
--
--     iProb = m_cSkillMastery[23] - 10 + m_iAddPR;   if (iProb <= 10) iProb = 10;
--     if (iDice(1,100) <= iProb) m_bIsPoisoned = false;
--
-- - a per-tick cure chance off the Poison Resistance skill. WE HAVE NO SKILLS, so there is nothing to read
-- and the escape hatch cannot be ported. At the floor the original itself enforces (iProb 10, which is what
-- an unskilled character gets), the expected life of a poisoning is ten ticks - TWO MINUTES.
--
-- 0068 SEEDS 60 SECONDS, NOT 120, and the reason is the wire rather than the design:
-- `entity_status_effects.remaining_ms` is a std::uint16_t today and saturates at 65535 ms, so a 120 s
-- status would report a wrong countdown from the moment it lands. 0061 hit the same ceiling and chose 60 s
-- for the four protections for the same reason. spells.md 4.41(a) widens that field to 64-bit as a
-- client/server pair; when it lands, doubling this to the derived 120 s is one UPDATE and no other change.
-- Recorded here so the number is traceable to a limit rather than to taste.
--
-- ---------------------------------------------------------------------------------------------------
-- THE NAME. `poison` internally, "Poisoned" on screen - 0055's own convention for `freeze` / "Frozen":
-- the internal name is the thing, the string is the STATE an entity is in, because it is read off an
-- entity and not off the spell that caused it. A status and a spell may share an internal name (0061 has
-- `defense_shield` in both tables) - they are different catalogs and nothing joins them.
--
-- THE AURA. `poison_cloud_small`, and the identification is the same method 0061 and 0065 settled on:
-- the 1999 client draws the poison aura in CheckActiveAura2 (reference/original/Client/Game.cpp:42152) as
-- `m_pEffectSpr[81] % 21`, and effect sprite 81 is `poison_cloud_small` at 21 frames in our own catalog
-- (design/effects/catalog-phase2-batch2.md, and its 2026-09-06 correction lists this sheet by name as the
-- Poison aura). THE PIVOTS ARE NOT VERIFIED. 0062 is the standing warning here - three aura sheets were
-- identified correctly by frame count and turned out to carry all-zero pivots, which draw a frame's
-- top-left corner on the foot anchor and jitter as the frames resize. `poison_cloud_small` has NOT been
-- measured in the Workbench, and measuring it is a client task, not a data one. If it is unauthored the
-- fix is to author it (0065's conclusion), not to repoint this column at a sheet that is not poison's.
-- An unknown or unauthored key costs nothing at the server: display_id is opaque TEXT it merely carries.
--
-- ---------------------------------------------------------------------------------------------------
-- WRITTEN AS AN UPSERT, like 0056 / 0059 / 0061, so the live dev world.db converges on this file rather
-- than being allowed to disagree with it forever. status_effect ids stay HAND-ASSIGNED (0055's rule, and
-- 0060's move to auto-increment is confined to `spells`, the one id that leaks onto the wire): `freeze`
-- holds 1 and 0061's four protections hold 2-5, so poison takes 6.

INSERT INTO status_effects (id, internal_name, positive, exclusive_group, reapply_policy, max_stacks,
                            default_tick_ms, blocks_move, blocks_attack, blocks_cast, blocks_pickup,
                            speed_scale_pct, damage_floor_hp,
                            defense_bonus, magic_damage_pct, display_id)
VALUES
	-- ticks every 12 s for [1, magnitude], and never past 1 hp. The MAGNITUDE is the 1999 poison LEVEL and
	-- is carried by the outcome that applies it (0068), not by this row - two spells poison at two
	-- strengths and they are one status.
	(6, 'poison', 0, 0, 2, 1, 12000, 0, 0, 0, 0, 100, 1,  0, 100, 'poison_cloud_small')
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

-- Only `.name` is authored, following 0061: 0055 declares that key and no other for a status, and there is
-- no client surface that shows a status description yet, so a `.description` would be content nothing
-- reads. Server-authored, so the unified localization table (0029).
INSERT INTO localization (key, locale, text, date_updated) VALUES
	('status_effect.poison.name', 'enUS', 'Poisoned', strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
