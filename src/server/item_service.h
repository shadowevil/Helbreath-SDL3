#pragma once

#include "item_affix.h"
#include "service_util.h"

#include "shared/db/database.h"
#include "shared/game/affix.h"
#include "shared/game/caster_gear.h" // magic_damage_bonus_factor (the set damage percent rule)
#include "shared/game/item.h"
#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::server
{

	// A base item definition (hb_world items + localization), referenced by owned instances (player_items) via
	// item_id. display_id points at the client's display catalog and is never server-validated. Loaded once at boot.
	struct item_definition
	{
		int id = 0;
		std::string item_name; // canonical internal name (logs / at-a-glance)
		int display_id = 0;
		int color_id = 0;       // items.color_id: the fixed tint, an appearance_colors id of usage item; 0 = none
		int glow = 0;           // items.glow (HB-0858): game::item_glow, the world sprite's pulse; 0 = none
		bool is_dyable = false; // items.is_dyable (HB-0597): a Dye may set a held copy's player_items.color_id
		int equip_position = 0; // equip_position enum (0 = none)
		int material_type = 0;
		int item_type = 0;
		int item_sub_type = 0;
		bool is_equippable = false;
		int max_stack = 1; // 1 = no stacking; N = stack to N; -1 = unlimited
		// HB-0464: on a ranged weapon the item_sub_type of the ammunition it fires (0 = not ranged). A weapon naming
		// one shoots (handle_attack; shared/game/ranged_attack.h).
		int ammo_sub_type = 0;
		// HB-0463: the game::faction allowed to obtain or wear it (0 = any); equip, shop buy and pickup refuse others.
		int faction_restriction = 0;
		// HB-0502 binding: game::item_bind (bind_type).
		int bind_type = 0;
		// HB-0843: items.unique_group_id as authored (0 = none), and the groups a plain copy reaches - its own and its
		// effect slots', sorted, each once. A stacking type's links fault and read as none (unique_groups only).
		int unique_group_id = 0;
		std::vector<int> unique_groups;
		// melee damage range for a WEAPON (hb_world items.damage_min/max). When this item is the equipped weapon,
		// the attack roll uses [damage_min, damage_max] instead of the bare-hand range. 0/0 for non-weapons. A bow's
		// range is its shot's roll before falloff; an arrow's is added to the shot whole.
		int damage_min = 0;
		int damage_max = 0;
		// HB-0840 G.6: items.damage_dice, the 1999 dice count; weapon_damage_dice_sides adds value x this to the max
		int damage_dice = hb::shared::game::single_damage_die;
		// HB-0770: the flat cut of a piece with a hit location (an armor slot, or a shield: full at its own location,
		// a share at every other); forced to 0 at load for anything with no location, even if the DB column is set.
		int defense = 0;
		// HB-0770: a shield's block percent at Shield mastery 100, before bonuses; 0 at load for a non-shield.
		int block_chance = 0;
		// HB-0489: the masteries.id this item trains when used (0 = Hand to hand); boot refuses an id with no row.
		int mastery_id = 0;
		// HB-0645: the professions.id this tool serves (0 = none, items.profession_id NULL); a resource strike needs
		// it to match the node's profession.
		int profession_id = 0;
		// sex_requirement enum (0 = any); the server rejects an equip on the wrong sex and the client blocks it.
		int sex_restriction = 0;
		// HB-0775: what a wearer needs (items.required_*; 0 = none), checked against FULL stats
		// (shared/game/item_requirements.h); a melee weapon's STR is its full swing, equippable at half.
		int required_level = 0;
		int required_str = 0;
		int required_dex = 0;
		int required_spi = 0;
		int required_agi = 0;
		int required_vit = 0; // round 2
		int required_int = 0;
		int required_mag = 0;
		// The effect slots (items.effect_id1..4, HB-0388): configured item_effects rows, filled from slot 1, 0 = empty.
		// max_usage is activations survived before destruction.
		std::array<int, hb::shared::game::item_effect_slot_count> effect_ids{};
		int max_usage = 0;
		// Shop economics (HB-0521): value prices a sale (times the shop's buy_rate) and a repair; is_sellable = no
		// shop buys it; max_durability 0 = indestructible. A buy price is per listing (shop_item_costs).
		int value = 100;
		bool is_sellable = true;
		int max_durability = 0;
		// HB-0840: items.max_durability as authored; max_durability above is a plain copy's, raised by the type's
		// own durability_percent slots (item_service::copy_max_durability)
		int base_max_durability = 0;
		// HB-0840: items.affix_store_id, the store a copy rolls from at drop or creation; 0 (NULL) = never rolls
		int affix_store_id = 0;
		std::unordered_map<std::string, std::string> names;        // locale -> display name
		std::unordered_map<std::string, std::string> descriptions; // locale -> description
	};

	// One CONFIGURED item effect (hb_world item_effects, HB-0388): what it does (kind), when it fires (trigger) and
	// its value band; items name rows from their effect slots. Its text is keyed by kind ('effect.<kind>.*').
	struct effect_definition
	{
		int id = 0;
		std::string effect_name; // canonical internal name (logs / at-a-glance)
		int kind = 0;            // game::item_effect
		int trigger = 0;         // game::effect_trigger (item_effects.trigger_type)
		int value_min = 0;       // the rolled or fixed value band; a fixed value has min = max
		int value_max = 0;
		// HB-0840 F.9: the chance an on_attack effect fires per landed hit, in ten-thousandths (1.0 = always)
		int proc_chance = hb::shared::game::affix_roll_chance_scale;
		// Named per-kind values (HB-0665), 0 when the kind does not use them; value_min/max are 0 for these kinds.
		int spell_id = 0;          // cast_on_self, cast_on_attack, grants_spell_while_equipped
		int pet_id = 0;            // summon_pet
		int pet_tier = 0;          // summon_pet
		int color_id = 0;          // dye_item (0 = normal)
		int gameobject_id = 0;     // places_gameobject
		int lifetime_seconds = 0;  // places_gameobject; poison_on_hit's duration (F.9)
		int status_effect_id = 0;  // remove_status (HB-0834); poison_on_hit's status (F.9)
		int recipe_id = 0;         // learn_recipe (HB-0834)
		int creature_category_id = 0; // damage_percent_vs_category (HB-0862)
		// Minimum ms between two activations of this KIND by one player (0 = none): every item of the kind shares it.
		// On an on_equipped_use ability (HB-0857): the wait after it ends, and after the item goes on.
		int cooldown_ms = 0;
		// Mana a cast_on_attack bolt costs its wielder (HB-0630; 0 = free), before worn mana save. Non-negative.
		int mana_cost = 0;
		// HB-0843: item_effects.unique_group_id, the uniqueness group a copy carrying this row joins; 0 = none
		int unique_group_id = 0;
		std::unordered_map<std::string, std::string> descriptions; // locale -> template ({value_min} / {value_max})
	};

	// HB-0843: one uniqueness group (hb_world unique_groups). A copy reaching it counts once toward max_count, in the
	// bag and worn together (owned) or worn only (equipped).
	struct unique_group_definition
	{
		int id = 0;
		std::string internal_name;
		hb::shared::game::unique_scope scope = hb::shared::game::unique_scope::owned;
		int max_count = hb::shared::game::unique_group_max_count_min;
	};

	// One ITEM SET (hb_world item_set_definitions + item_sets, HB-0465): wearing pieces_required of its member
	// items grants bonus_kind. An item may belong to several sets.
	struct item_set_definition
	{
		int id = 0;
		std::string set_name;
		int pieces_required = 0;
		int physical_damage_bonus_pct = 0; // complete: melee + bow damage gains this percent
		int magic_damage_bonus_pct = 0;    // complete: spell damage gains this percent
		int bonus_kind = 0;        // game::item_set_bonus (the visual)
		std::vector<int> item_ids; // members, sorted
	};

	// What the worn sets grant: the lowest-id complete set's per-attack visual and persistent visual, and every
	// complete set's damage factor folded as a product (the item-effect and status fold, so order never matters).
	struct worn_set_bonuses
	{
		hb::shared::game::item_set_bonus visual = hb::shared::game::item_set_bonus::none;            // per attack
		hb::shared::game::item_set_bonus persistent_visual = hb::shared::game::item_set_bonus::none; // always on
		double physical_damage_factor = hb::shared::game::magic_damage_factor_normal;
		double magic_damage_factor = hb::shared::game::magic_damage_factor_normal;
	};

	// HB-0770: is this a shield (item_sub_type shield)?
	[[nodiscard]] inline bool is_shield(const item_definition& item)
	{
		return item.item_sub_type == static_cast<int>(hb::shared::game::item_sub_type::shield);
	}

	// HB-0770: where a blow on this piece lands (shared/game/item.h hit_location_of), nullopt for none.
	[[nodiscard]] inline std::optional<hb::shared::game::hit_location> hit_location_of_item(const item_definition& item)
	{
		return hb::shared::game::hit_location_of(static_cast<hb::shared::game::equip_position>(item.equip_position),
		                                         item.item_sub_type);
	}

	// HB-0770: one of the combat stat kinds (hit_ratio_bonus .. block_chance_percent_bonus), read only on_equip. A
	// NEW combat-stat kind moves this bound; a non-combat kind appended after them (alchemy, 23-26) does not.
	[[nodiscard]] inline bool is_combat_stat_effect(int kind)
	{
		namespace game = hb::shared::game;
		return kind >= static_cast<int>(game::item_effect::hit_ratio_bonus) &&
		       kind <= static_cast<int>(game::item_effect::block_chance_percent_bonus);
	}

	// HB-0770: a combat effect where it never counts - a dodge bonus on a shield, a block bonus off one.
	[[nodiscard]] inline bool combat_effect_misplaced(int kind, bool on_shield)
	{
		namespace game = hb::shared::game;
		const bool block_kind = kind == static_cast<int>(game::item_effect::block_chance_bonus) ||
		                        kind == static_cast<int>(game::item_effect::block_chance_percent_bonus);
		const bool dodge_kind = kind == static_cast<int>(game::item_effect::dodge_bonus);
		return on_shield ? dodge_kind : block_kind;
	}

	// An item whose effect slot names neither 0 (empty) nor an item_effects row.
	struct unresolved_effect
	{
		int item_id = 0;
		int effect_id = 0;
	};

	// Loads base item definitions and their localized text from hb_world and answers lookups by id. Read-only;
	// owned per-character instances live in hb_player, loaded by world_runtime at login.
	class item_service
	{
	public:
		// Loads hb_world items + item_effects, then attaches text from the unified localization table. Returns
		// false only on a hard failure (an empty items table is fine).
		[[nodiscard]] bool load(hb::shared::db::database& world);

		[[nodiscard]] const item_definition* definition_of(int item_id) const;
		[[nodiscard]] std::size_t definition_count() const { return m_definitions.size(); }
		// THE gold item's id (HB-0468), resolved at load from the one currency row with sub-type gold; 0 until loaded.
		[[nodiscard]] int gold_item_id() const { return m_gold_item_id; }
		[[nodiscard]] const std::unordered_map<int, item_definition>& definitions() const { return m_definitions; }

		[[nodiscard]] const effect_definition* effect_of(int effect_id) const;
		// The item's first slot whose row fires on `trigger` and does something; nullptr when none does.
		[[nodiscard]] const effect_definition* effect_fired_on(const item_definition& item,
		                                                       hb::shared::game::effect_trigger trigger) const;
		// HB-0857: the item's first slot carrying a special ability (kinds 34-37, on_equipped_use); nullptr when none.
		[[nodiscard]] const effect_definition* ability_effect_of(const item_definition& item) const;
		// HB-0856: the item's first on_equip slot of `kind`; nullptr when none (the special weapons' fixed values).
		[[nodiscard]] const effect_definition* equip_effect_of(const item_definition& item,
		                                                       hb::shared::game::item_effect kind) const;
		// A row whose value_max is below value_min (a fault, read as the fixed value_min).
		[[nodiscard]] static bool value_band_inverted(const effect_definition& effect);
		[[nodiscard]] std::size_t effect_count() const { return m_effects.size(); }

		[[nodiscard]] const std::vector<item_set_definition>& sets() const { return m_sets; }
		// The PER-ATTACK visual of the lowest-id complete set that has one; none otherwise. Pure and static
		// for the self-test.
		[[nodiscard]] static hb::shared::game::item_set_bonus complete_set_bonus(
			const std::vector<item_set_definition>& sets, const std::vector<int>& worn_item_ids);
		// Everything the complete sets among `worn_item_ids` grant (visual + damage factors); pure and static.
		[[nodiscard]] static worn_set_bonuses complete_set_bonuses(
			const std::vector<item_set_definition>& sets, const std::vector<int>& worn_item_ids);

		// HB-0840 affixes: the catalog (faulted affixes are not loaded) and the stores, by id.
		[[nodiscard]] const affix_definition* affix_of(int affix_id) const;
		// #2: an affix attribute (the name, kind, classes and tint its versions share), by id; nullptr when not loaded.
		[[nodiscard]] const affix_attribute_definition* attribute_of(int attribute_id) const;
		[[nodiscard]] const affix_store_definition* affix_store_of(int store_id) const;
		[[nodiscard]] const std::unordered_map<int, affix_definition>& affixes() const { return m_affixes; }
		// An affix by id, by its own internal name (sharp_v3), or by an attribute's name (sharp: the attribute's
		// lowest loaded version, #5); nullptr when none.
		[[nodiscard]] const affix_definition* affix_by_ref(std::string_view ref) const;
		// The item's affix class (E.2).
		[[nodiscard]] static hb::shared::game::affix_item_class affix_class_of(const item_definition& item);
		// Whether the affix may go on the item: its class, and a hit location for one that needs it (G.7).
		[[nodiscard]] static bool affix_admits_item(const affix_definition& affix, const item_definition& item);
		// F.9: the effects a copy carries - its type's slots, then its affix's own row - for the one effect reader every
		// path uses (combat, casting); `affix_id` 0 or not loaded adds nothing.
		[[nodiscard]] std::vector<const effect_definition*> copy_effects(const item_definition& def, int affix_id) const;
		// G.8: the affix's own loaded rows in slot order - the tail of copy_effects; empty for 0 or not loaded.
		[[nodiscard]] std::vector<const effect_definition*> affix_effects(int affix_id) const;
		// D12: a copy's max durability, the authored maximum raised by every durability_percent effect copy_effects
		// gives it - the one rule for a plain copy (affix_id 0) and an affixed one (an admitted affix only).
		[[nodiscard]] int copy_max_durability(const item_definition& def, int affix_id) const;
		// F.8: whether hb_world still holds the affix's row (loaded or faulted). A copy whose row is gone reverts to
		// the base item; a faulted one only reads plain.
		[[nodiscard]] bool affix_row_exists(int affix_id) const { return m_affix_rows.contains(affix_id); }
		[[nodiscard]] const std::unordered_set<int>& affix_row_ids() const { return m_affix_rows; }
		// #6: the attribute_id of every affixes row the load read, faulted ones too (a faulted copy keeps its id).
		[[nodiscard]] const std::unordered_map<int, int>& affix_row_attributes() const { return m_affix_row_attributes; }
		// F.10: affix_row_ids came from an affixes read that answered (the load's, or a trusted check's); false after
		// a failed read, when the set is no proof that any id is dead.
		[[nodiscard]] bool affix_ids_read() const { return m_affix_ids_read; }
		// F.8, every content sweep: the affix ids hb_world holds now. A gone id leaves the rows, the catalog and the
		// stores (forget_affix); returns how many went.
		std::size_t sync_affix_rows(const std::unordered_set<int>& present);
		void forget_affix(int affix_id);

		// HB-0843: a loaded uniqueness group by id; nullptr when none.
		[[nodiscard]] const unique_group_definition* unique_group_of(int group_id) const;
		// The groups a copy reaches: its type's (unique_groups), then its affix's own group and its affix effects'
		// groups; sorted, each once. `affix_id` 0 or not loaded adds nothing.
		[[nodiscard]] std::vector<int> unique_groups_of(const item_definition& def, int affix_id) const;
		// The ability rows (kinds 34-37) outside an equipped group of one, by id: a load fault each (E.2). Pure.
		[[nodiscard]] static std::vector<int> abilities_outside_one_group(
			const std::unordered_map<int, effect_definition>& effects,
			const std::unordered_map<int, unique_group_definition>& groups);

		// What the last load dropped or repaired, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const { return m_report; }

		// Every item naming an effect the catalog lacks, by item id. Pure and public for the self-test; load()
		// warns for each and keeps the item (dropping it would strand every holder).
		[[nodiscard]] static std::vector<unresolved_effect> unresolved_effects(
			const std::unordered_map<int, item_definition>& definitions,
			const std::unordered_map<int, effect_definition>& effects);

		// Item ids by internal name: a family (the wands) shares one name, so a name holds every id carrying it.
		using items_by_name = std::unordered_map<std::string, std::vector<int>>;
		[[nodiscard]] static items_by_name index_by_name(const std::unordered_map<int, item_definition>& definitions);
		// Binds one 'item.<name>.<field>' row to EVERY item named `item_name`; returns how many took it (0 for an
		// unknown name or field). Pure and public for the self-test.
		static std::size_t bind_item_text(std::unordered_map<int, item_definition>& definitions,
		                                  const items_by_name& index, const std::string& item_name,
		                                  std::string_view field, const std::string& locale, const std::string& text);

#ifdef DEF_CLAUDE_TESTING
		// The check over hand-built maps: 0 resolves, a known row resolves, an unknown or negative id is reported.
		[[nodiscard]] static bool self_test_unresolved_effects();
		// HB-0388: two items sharing a name both receive its name and description; an unknown name binds nothing.
		[[nodiscard]] static bool self_test_shared_name_text();
		// HB-0388: effect_fired_on picks the first slot of the asked trigger, skips empty, missing and inert rows.
		[[nodiscard]] static bool self_test_effect_slots();
		// HB-0465: a full set grants its bonus, an incomplete or cape-only one does not, a shared piece counts for both.
		[[nodiscard]] static bool self_test_item_sets();
		// HB-0468: gold is found by data (currency + sub-type gold), wherever its id sits; none or two is no answer.
		[[nodiscard]] static bool self_test_gold_item();
		// Test seams: a hand-built catalog for the world self-tests, which need no database.
		void self_test_define(item_definition definition);
		void self_test_define_effect(effect_definition effect);
		void self_test_define_set(item_set_definition set);
		void self_test_define_affix(affix_definition affix);
		void self_test_define_attribute(affix_attribute_definition attribute);
		// As a load fault leaves it: the row stays read (its id and attribute kept), the affix is not loaded.
		void self_test_fault_affix(int affix_id);
		// F.10: the state a failed affixes read leaves (the set no proof of anything).
		void self_test_fail_affix_read() { m_affix_ids_read = false; }
		void self_test_define_affix_store(affix_store_definition store);
		// HB-0843: a group, and a type's reached groups recomputed as the load does (after its effects are defined)
		void self_test_define_unique_group(unique_group_definition group);
		void self_test_resolve_unique_groups(int item_id);
		// HB-0843: a copy's groups from its type, its slots, its affix and the affix's slots, each once; a stacking type
		// reaches none.
		[[nodiscard]] static bool self_test_unique_groups();
		// HB-0840: the load's pure affix checks over hand-built rows (kind, trigger, classes, values, stores).
		[[nodiscard]] static bool self_test_affix_faults();
#endif

	private:
		// HB-0840: reads affixes, affix_stores and affix_store_entries, then the faults (F.6).
		void load_affixes(hb::shared::db::database& world);
		// F.9: drops (as faults) every affix whose effect row is missing, of the wrong kind, trigger, classes or bounds,
		// named by an item type, or named by another affix.
		void check_affix_effects();
		[[nodiscard]] static hb::shared::game::affix_effect_row affix_effect_row_of(const effect_definition& effect);
		// A store entry naming an affix that is not loaded is a fault: the entry is dropped (logged), never the store.
		// #2: a second affix of one attribute and version is a fault; the lowest id is kept.
		void check_affix_versions();
		// An item's store must exist and some entry admit the item; the roll filters the entries by class.
		void check_affix_stores();
		// HB-0843: reads unique_groups, then fills every type's unique_groups (a stacking type's links fault).
		void load_unique_groups(hb::shared::db::database& world);
		// One type's reached groups; false when it reaches some but stacks (the fault case: the caller logs it).
		[[nodiscard]] bool resolve_unique_groups(item_definition& def) const;
		// a group's display name rides the item namespace (item.unique_group.<name>.name) for the client cache only
		static constexpr std::string_view unique_group_text_prefix = "unique_group.";
		// a set's display name rides the item namespace (item.set.<set_name>.name) for the client cache only
		static constexpr std::string_view item_set_text_prefix = "set.";

		std::unordered_map<int, item_definition> m_definitions; // by items.id
		int m_gold_item_id = 0;                                 // the sole currency/gold row; 0 = none
		std::unordered_map<int, effect_definition> m_effects;   // by item_effects.id
		std::vector<item_set_definition> m_sets;                // sorted by id
		std::unordered_map<int, affix_definition> m_affixes;    // by affixes.id (HB-0840)
		std::unordered_map<int, affix_attribute_definition> m_affix_attributes; // by affix_attributes.id (#2)
		std::unordered_set<int> m_affix_rows; // every affixes.id read, faulted ones too (F.8: gone vs faulted)
		std::unordered_map<int, int> m_affix_row_attributes; // affixes.id -> attribute_id, every row read (#6)
		bool m_affix_ids_read = false;        // F.10: m_affix_rows came from a read that answered
		std::unordered_map<int, affix_store_definition> m_affix_stores; // by affix_stores.id
		std::unordered_map<int, unique_group_definition> m_unique_groups; // by unique_groups.id (HB-0843)
		load_report m_report;
	};

} // namespace hb::server
