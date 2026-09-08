-- release: 0.1.1-alpha
-- world.db schema v99: BERSERK'S FACTOR, 1.5 -> 2.0, BECAUSE THE 1999 NUMBER EXISTS AFTER ALL.
-- One UPDATE against `status_effect_damage_modifiers` and two `localization` rows that quote the
-- number. No ALTER of any kind, no new row, no column added, dropped, renamed or re-typed, and no
-- other status, ward, spell, band, duration or radius moves.
--
-- APPLIES AFTER 0097 AND 0098. 0097 is the file that seeded status 11 `berserk` and its single
-- modifier row at 1.5; 0098 is content on top of it. Live is at schema 96 as this is written, so all
-- three are pending together and the runner applies them in order. THE UPDATE BELOW IS A NO-OP
-- AGAINST A DATABASE THAT HAS NOT SEEN 0097 - there is no row to update - which is the correct
-- behaviour and not a silent failure: the schema version gate is what guarantees 0097 ran first.
--
-- ---------------------------------------------------------------------------------------------------
-- 1. WHY 0097 SAID 1.5, AND WHY THAT REASONING WAS SOUND AND STILL WRONG.
--
-- 0097 section 3 authored 1.5 and said plainly it was "the one number in this file the user did not
-- state". Its case for 1.5 rested on a finding about the 1999 server that was accurate for where it
-- looked and incomplete:
--
--   "`DEF_MAGICTYPE_BERSERK` is read for damage at exactly two places in the whole 1999 server
--    (HGServer/Game.cpp:55240 and :55280) and BOTH are inside the StormBringer special-weapon
--    branch [...] The ordinary melee path never reads the flag at all"
--
-- Those two reads are real and they are the sword. They are not the mechanism. THE REAL READ LIFTS
-- THE FLAG INTO A LOCAL BOOL FIRST, which is exactly why a search for the status array missed it: the
-- site that spends the flag never names the array. Read off `reference/original/HGServer/Game.cpp`
-- before this file was written, not taken on report:
--
--   Game.cpp:53591   if (m_pClientList[sAttackerH]->m_cMagicEffectStatus[DEF_MAGICTYPE_BERSERK] != 0)
--                        bIsAttackerBerserk = true;
--                    else bIsAttackerBerserk = false;
--
--   Game.cpp:53670   the same three lines again for an NPC attacker, off m_pNpcList
--
--   Game.cpp:53947   if ((bIsAttackerBerserk ) && (iAttackMode < 20)) {
--                        iAP_SM = iAP_SM * 2;
--                        iAP_L  = iAP_L  * 2;
--                    }
--
-- `iAP_SM` and `iAP_L` are the attack power against small/medium and against large targets - the two
-- halves of the melee roll. BERSERK DOUBLES BOTH. The authored 1999 value is therefore 2.0, and 1.5
-- was a placeholder picked in good faith because nobody had a number. User, 2026-09-07: "Berserk does
-- have a value, not sure what it is though. It's deep in the code somewhere." It was, and this is it.
--
-- THE PLACE IN THE ORDER MATCHES OURS, which is the part worth checking rather than assuming, since a
-- factor applied on the wrong side of mitigation is a different spell. 1999 doubles the attack power
-- at :53947, and the defender's `iTargetDefenseRatio` has already been computed above it and is
-- applied after - so the doubling is PRE-MITIGATION and armour still takes its fraction. Ours does
-- the same thing in the same place: `world_runtime.cpp:3757` scales the raw total and hands the
-- result to `mitigated_damage`, above the flat dash/critical bonus and below the defence step, and
-- the comment there already says why ("the defender's armour still takes its fraction of a
-- berserker's blow, which is what keeps Berserk a damage boon rather than an armour-piercer nobody
-- asked for"). So 2.0 in our table means what *2 means in theirs, and no reordering is owed.
--
-- NPC ATTACKERS ARE COVERED AND ALWAYS WERE. 1999 reads the flag on both the player branch (:53591)
-- and the NPC branch (:53670); our modifier lives on the STATUS, so any bearer gets it, and
-- `world_runtime.cpp:3825` already notes the melee path is "not player-only either". Nothing seeds a
-- creature with Berserk today, so this is a correspondence rather than a change.
--
-- ---------------------------------------------------------------------------------------------------
-- 2. `Value4` IS AN ON FLAG, NOT A MAGNITUDE. RECORD THIS OR IT WILL BE REDISCOVERED AS A "1".
--
-- The obvious next move for anyone re-deriving this number is to read the magnitude out of Magic.cfg,
-- and Magic.cfg will hand them a 1. It is not a strength. `Files/GameConfigs/Magic.cfg:45`:
--
--   magic = 50  Berserk  18  0  40  57  1  1  1 0  0  0 0 0  0  0  0  59 2200  1  0
--
-- against that file's own column header (`Num Name Type Delay Last ManaCost range23 effect456
-- effect789 effect101112 ReqInt Cost Category Attr`): Type 18, Last 40, ManaCost 57, Value2/Value3
-- 1/1, VALUE4 1, Value5/Value6 0/0, ReqInt 59, Cost 2200, Category 1.
--
-- And what the server does with Value4 is store it and never look at it again as a number
-- (Game.cpp:19911):
--
--   m_pClientList[sOwnerH]->m_cMagicEffectStatus[DEF_MAGICTYPE_BERSERK]
--       = (char)m_pMagicConfigList[sType]->m_sValue4;
--
-- Every subsequent read of that slot - including both sites in section 1 - is `!= 0`. So Value4 is
-- the ON BIT for the status and the strength is the hardcoded `* 2` at the damage site. A reader who
-- finds the 1 and seeds 1.0 has authored a Berserk that does nothing at all, which is a failure with
-- no symptom: the aura draws, the duration runs, and every swing lands exactly as hard as before.
--
-- ONE MORE VALUE THAT IS NOT OURS TO COPY, noted so the row above is not mistaken for a full transfer:
-- `Last` is 40, so 1999's Berserk ran FORTY seconds. Ours runs sixty - 0097 outcome 197,
-- `duration_ms 60000` - because the user specified 60 s directly. That divergence is deliberate,
-- predates this file, and is NOT touched here.
--
-- ---------------------------------------------------------------------------------------------------
-- 3. A KNOWN DIVERGENCE, RECORDED AND DELIBERATELY NOT IMPLEMENTED: SUPER ATTACKS.
--
-- The 1999 condition is not `if (bIsAttackerBerserk)`. It is:
--
--   if ((bIsAttackerBerserk ) && (iAttackMode < 20))
--
-- `iAttackMode >= 20` is the SUPER ATTACK path - Game.cpp:53595 gates it on
-- `m_iSuperAttackLeft > 0` and pays out a level-scaled attack-power bonus plus a per-weapon-skill
-- bonus. So in 1999 BERSERK AND A SUPER ATTACK ARE MUTUALLY EXCLUSIVE: the fury doubles ordinary
-- swings only, and a super attack takes its own bonus instead.
--
-- WE HAVE NO SUPER-ATTACK CONCEPT, so there is nothing to gate on and NOTHING IS INVENTED HERE. Our
-- melee path knows `attack_type_dash` and `attack_type_critical` and neither is the 1999 super
-- attack; `world_runtime.cpp:3754-3756` deliberately scales both, and that decision stands. This
-- section exists so that the omission is a RECORDED DECISION rather than something a later reader
-- finds in the original and takes for a porting mistake.
--
-- IF SUPER ATTACKS ARE EVER BUILT, this is the term to revisit: the faithful behaviour is that a
-- super attack does NOT receive Berserk's factor. That would need a per-attack-type exclusion the
-- schema does not have today, and inventing the column now - for one consumer that does not exist -
-- would be a shape guessed rather than measured. Deferred on purpose.
--
-- ---------------------------------------------------------------------------------------------------
-- 4. THE DESCRIPTIONS MOVE WITH THE NUMBER. THAT IS 0089'S RULE AND THE REASON 0089 EXISTS.
--
-- Both Berserk descriptions state the multiplier in prose - "lands 50% harder" - and prose does not
-- re-render. `{status_duration}` re-renders itself from outcome 197 and needs no attention; a written
-- percentage is a CLAIM, and 0089 was a whole migration spent on claims that a magnitude change had
-- quietly falsified. Leaving these two would put a spell in the book whose description is off by a
-- third from the row underneath it, and the player has no way to see the row.
--
-- The rewrite drops the percentage rather than restating it as "100% harder", which is arithmetically
-- right and reads like a doubling described by someone avoiding the word. "Twice as hard" is the same
-- fact in the register the rest of the book is written in.
--
-- WHAT IS NOT TOUCHED IN EITHER STRING: the duration. `spell.berserk.description` keeps its
-- `{status_duration}` token and `status_effect.berserk.description` keeps its literal "60 seconds",
-- which is still true of outcome 197's `duration_ms 60000` (section 2). The melee-only claim -
-- "nothing whatever for spellcraft" - is likewise still exactly true: the modifier row is on
-- `damage_type 5` (`physical`) alone, there is deliberately no row on 6 (`magic`), and the walk is
-- sparse, so no spell can reach it. Neither sentence's meaning changed; only the magnitude did.
--
-- ---------------------------------------------------------------------------------------------------
-- 5. WHAT ELSE THIS FILE COULD HAVE BROKEN AND DOES NOT.
--
-- THE SCHEMA ACCEPTS 2.0 WITHOUT A CHANGE. `damage_modifier_factor` is `REAL NOT NULL DEFAULT 1.0
-- CHECK (damage_modifier_factor >= 0)` (0078) - a floor only, no ceiling, because the column is a
-- factor and a ceiling would have to be guessed. The loader agrees: `spell_service.cpp:428-439`
-- clamps UP to `damage_modifier_factor_floor` and warns, and imposes no upper bound at all. 2.0 loads
-- clean and silently.
--
-- THE OTHER TWO MODIFIER ROWS ARE WARDS AND ARE THE OTHER COLUMN. Live at schema 96 the table holds
-- exactly three rows and all three are `protection_pct` (incoming), with `damage_modifier_factor` at
-- the 1.0 default:
--
--   status 4  magic_protection           damage_type 6   protection_pct  50   factor 1.0
--   status 5  arrow_protection           damage_type 12  protection_pct  50   factor 1.0
--   status 8  absolute_magic_protection  damage_type 6   protection_pct 100   factor 1.0
--
-- The UPDATE below is keyed on `status_effect_id = 11 AND damage_type = 5`, which is the table's
-- PRIMARY KEY, so it addresses exactly one row or none - it cannot reach a ward even in principle,
-- and it writes only the outgoing column, so no `protection_pct` anywhere can move. Berserk remains
-- the ONLY row in the database with a `damage_modifier_factor` other than 1.0.
--
-- THE SERVER'S SELF-TEST STILL PASSES AND IS NOT THIS FILE'S TO FIX. `world_runtime.cpp:8597` pins
-- `constexpr double berserk = 1.5; // what a Berserk row on physical would author` with an assertion
-- that a 40 roll becomes 60. It is pure arithmetic over a literal and reads no row, so it neither
-- fails nor notices - but its COMMENT is now false, and 0097 section 3 cited that very constant as
-- half its case for 1.5. Flagged to the server agent rather than corrected here: `src/server/` is not
-- this agent's to write.

-- ---------------------------------------------------------------------------------------------------
-- THE CHANGE. One row. 1.5 -> 2.0.
--
-- Keyed on the primary key rather than joined through `status_effects.internal_name`: the id is fixed
-- by 0097, which authored `(11, 'berserk', ...)` explicitly rather than letting it auto-increment, and
-- `damage_type 5` is `physical` (shared/game/damage.h). `protection_pct` is not in the SET list, so it
-- keeps its 0 - a berserker is still not armoured by his own fury.

UPDATE status_effect_damage_modifiers
SET damage_modifier_factor = 2.0
WHERE status_effect_id = 11
  AND damage_type = 5;

-- ---------------------------------------------------------------------------------------------------
-- THE PROSE (section 4). Two rows, both quoting the old 50%.

INSERT INTO localization (key, locale, text, date_updated) VALUES
	('spell.berserk.description', 'enUS',
	 'Works a fighter into a fury for {status_duration}, so that every blow struck by hand lands twice as hard. It does nothing whatever for spellcraft, and it may be laid on yourself or on an ally.',
	 strftime('%s', 'now') * 1000),

	('status_effect.berserk.description', 'enUS',
	 'The blood is up. Every blow struck by hand lands twice as hard for 60 seconds. Spellcraft is untouched by it - this is a fighter''s fury and not a mage''s.',
	 strftime('%s', 'now') * 1000)
ON CONFLICT(key, locale) DO UPDATE SET
	text = excluded.text,
	date_updated = excluded.date_updated;
