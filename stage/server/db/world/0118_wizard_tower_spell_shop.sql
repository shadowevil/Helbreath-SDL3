-- release: 0.1.2-alpha
-- world.db schema v118: the Wizard Tower magic shop's data model (design/plans/magic-shop.md sect. 6).
-- Layout 5c (the spell book, studying) needs a per-shop spell LIST, priced and gated from `spells` itself
-- (learn_cost, buyable) - no price column here, the same "price lives on the sellable thing" rule
-- `shop_items` follows for items (0040). A shop is data so a second tower could sell a different list
-- later with no code change (sect. 6, open question 7).
--
-- The offering itself uses offering_kind::spell_shop = 5, a new value the server/client contract adds
-- to `shared/game/dialogue.h` (not this migration - that enum lives outside stage/server/db and
-- src/shared/db, the SQL agent's area). This migration only inserts the npc_offerings ROW; it assumes
-- the enum value exists by the time the server reads kind = 5.

CREATE TABLE spell_shops (
	id            INTEGER PRIMARY KEY,
	internal_name TEXT NOT NULL
);

-- the buyable/learnable listing per shop; price and for-sale status come from spells.learn_cost and
-- spells.buyable - a per-shop price override would be a future column here, as shop_items left it.
CREATE TABLE spell_shop_spells (
	id            INTEGER PRIMARY KEY,
	spell_shop_id INTEGER NOT NULL REFERENCES spell_shops(id) ON DELETE CASCADE,
	spell_id      INTEGER NOT NULL REFERENCES spells(id),
	sort_order    INTEGER NOT NULL DEFAULT 0,
	UNIQUE (spell_shop_id, spell_id)
);
CREATE INDEX idx_spell_shop_spells_shop ON spell_shop_spells(spell_shop_id);

INSERT INTO spell_shops (id, internal_name) VALUES
	(1, 'wizard_tower');

-- all 64 spells, ordered by circle then required_int then id (sect. 6 seed) - the seven buyable = 0
-- reward-only spells (Ice Storm, Mass Fire Strike, Resurrection, Bloody Shock Wave, Cancellation,
-- Inhibition Casting, Earth Shock Wave) are included so study mode can show them dimmed as "Not for
-- sale" instead of omitting them, per sect. 4's decided rows. Ids resolved by spell_name, never guessed.
INSERT INTO spell_shop_spells (spell_shop_id, spell_id, sort_order) VALUES
	(1, (SELECT id FROM spells WHERE spell_name = 'heal'),                     0),
	(1, (SELECT id FROM spells WHERE spell_name = 'create_food'),              1),
	(1, (SELECT id FROM spells WHERE spell_name = 'magic_missile'),            2),
	(1, (SELECT id FROM spells WHERE spell_name = 'recall'),                   3),
	(1, (SELECT id FROM spells WHERE spell_name = 'stamina_recovery'),         4),
	(1, (SELECT id FROM spells WHERE spell_name = 'stamina_drain'),            5),
	(1, (SELECT id FROM spells WHERE spell_name = 'energy_bolt'),              6),
	(1, (SELECT id FROM spells WHERE spell_name = 'celebrating_light'),        7),
	(1, (SELECT id FROM spells WHERE spell_name = 'defense_shield'),           8),
	(1, (SELECT id FROM spells WHERE spell_name = 'arrow_protection'),         9),
	(1, (SELECT id FROM spells WHERE spell_name = 'fire_ball'),               10),
	(1, (SELECT id FROM spells WHERE spell_name = 'hold_person'),             11),
	(1, (SELECT id FROM spells WHERE spell_name = 'possession'),              12),
	(1, (SELECT id FROM spells WHERE spell_name = 'poison'),                  13),
	(1, (SELECT id FROM spells WHERE spell_name = 'great_heal'),              14),
	(1, (SELECT id FROM spells WHERE spell_name = 'invisibility'),            15),
	(1, (SELECT id FROM spells WHERE spell_name = 'great_stamina_recovery'),  16),
	(1, (SELECT id FROM spells WHERE spell_name = 'detect_invisibility'),     17),
	(1, (SELECT id FROM spells WHERE spell_name = 'tremor'),                  18),
	(1, (SELECT id FROM spells WHERE spell_name = 'fire_strike'),             19),
	(1, (SELECT id FROM spells WHERE spell_name = 'cure'),                    20),
	(1, (SELECT id FROM spells WHERE spell_name = 'magic_protection'),        21),
	(1, (SELECT id FROM spells WHERE spell_name = 'paralyze'),                22),
	(1, (SELECT id FROM spells WHERE spell_name = 'lightning_arrow'),         23),
	(1, (SELECT id FROM spells WHERE spell_name = 'summon_creature'),         24),
	(1, (SELECT id FROM spells WHERE spell_name = 'confuse_language'),        25),
	(1, (SELECT id FROM spells WHERE spell_name = 'triple_energy_bolt'),      26),
	(1, (SELECT id FROM spells WHERE spell_name = 'fire_wall'),               27),
	(1, (SELECT id FROM spells WHERE spell_name = 'greater_defense_shield'),  28),
	(1, (SELECT id FROM spells WHERE spell_name = 'lightning'),               29),
	(1, (SELECT id FROM spells WHERE spell_name = 'chill_wind'),              30),
	(1, (SELECT id FROM spells WHERE spell_name = 'fire_field'),              31),
	(1, (SELECT id FROM spells WHERE spell_name = 'poison_cloud'),            32),
	(1, (SELECT id FROM spells WHERE spell_name = 'lightning_bolt'),          33),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_poison'),             34),
	(1, (SELECT id FROM spells WHERE spell_name = 'spike_field'),             35),
	(1, (SELECT id FROM spells WHERE spell_name = 'ice_storm'),               36),
	(1, (SELECT id FROM spells WHERE spell_name = 'berserk'),                 37),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_lightning_arrow'),    38),
	(1, (SELECT id FROM spells WHERE spell_name = 'ice_strike'),              39),
	(1, (SELECT id FROM spells WHERE spell_name = 'energy_strike'),           40),
	(1, (SELECT id FROM spells WHERE spell_name = 'scan'),                    41),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_fire_strike'),        42),
	(1, (SELECT id FROM spells WHERE spell_name = 'confusion'),               43),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_chill_wind'),         44),
	(1, (SELECT id FROM spells WHERE spell_name = 'earthworm_strike'),        45),
	(1, (SELECT id FROM spells WHERE spell_name = 'armor_break'),             46),
	(1, (SELECT id FROM spells WHERE spell_name = 'resurrection'),            47),
	(1, (SELECT id FROM spells WHERE spell_name = 'bloody_shock_wave'),       48),
	(1, (SELECT id FROM spells WHERE spell_name = 'absolute_magic_protection'), 49),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_ice_strike'),         50),
	(1, (SELECT id FROM spells WHERE spell_name = 'cloud_kill'),              51),
	(1, (SELECT id FROM spells WHERE spell_name = 'lightning_strike'),        52),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_confusion'),          53),
	(1, (SELECT id FROM spells WHERE spell_name = 'cancellation'),            54),
	(1, (SELECT id FROM spells WHERE spell_name = 'illusion'),                55),
	(1, (SELECT id FROM spells WHERE spell_name = 'meteor_strike'),           56),
	(1, (SELECT id FROM spells WHERE spell_name = 'illusion_movement'),       57),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_magic_missile'),      58),
	(1, (SELECT id FROM spells WHERE spell_name = 'inhibition_casting'),      59),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_illusion'),           60),
	(1, (SELECT id FROM spells WHERE spell_name = 'blizzard'),                61),
	(1, (SELECT id FROM spells WHERE spell_name = 'earth_shock_wave'),        62),
	(1, (SELECT id FROM spells WHERE spell_name = 'mass_illusion_movement'),  63);

-- the NPC -> shop link: gandalf (54, seeded on both wzdtwr_1 and wzdtwr_2, so one row covers both
-- towers per sect. 6) gets a spell-shop offering (kind 5, ref_id = the shop id) after his existing talk
-- offering (id 3760, sort_order 0). Unlike the item shop's kind-2 offering (0041), this needs no
-- localization row: the offering CATEGORY label is client chrome from lang.json keyed by kind
-- (npc_dialogue_bar.cpp resolves "npc.action.shop" for kind 2), not database content - kind 5 follows
-- the same convention and gets its own lang key on the client side, not here.
INSERT INTO npc_offerings (id, creature_id, kind, ref_id, sort_order) VALUES
	(3980, (SELECT id FROM creatures WHERE internal_name = 'gandalf'), 5, 1, 1);
