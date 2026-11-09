#include "item_service.h"

#include "named_columns.h"

#include "shared/game/affix.h"
#include "shared/game/item.h"
#include "shared/game/localization.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <array>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace hb::server
{

	bool item_service::load(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		m_definitions.clear();
		m_effects.clear();
		m_sets.clear();
		m_affixes.clear();
		m_affix_attributes.clear();
		m_affix_rows.clear();
		m_affix_row_attributes.clear();
		m_affix_ids_read = false; // until load_affixes' read answers
		m_affix_stores.clear();
		m_report = load_report{};

		// item + effect DEFINITIONS keyed by their own ids. Items are indexed by internal NAME after the read, since the
		// unified localization table is keyed by a namespaced name ('item.<name>' / 'effect.<name>'), not by id.
		const hb::shared::db::row_set items_rows = m_report.read(world, "items", {}, {});
		const named_columns items_columns(items_rows);
		for (const hb::shared::db::row_set::row_view row : items_rows)
		{
			item_definition def;
			def.id = static_cast<int>(items_columns.integer(row, "id"));
			def.item_name = items_columns.text(row, "item_name");
			def.display_id = static_cast<int>(items_columns.integer(row, "display_id"));
			def.color_id = static_cast<int>(items_columns.integer(row, "color_id"));
			// HB-0858 (S.6): a glow id is a u8 (0..item_glow_id_max); anything else is logged and read as none
			def.glow = static_cast<int>(items_columns.integer(row, "glow"));
			if (def.glow < 0 || def.glow > game::item_glow_id_max)
			{
				m_report.fault("item '{}' has glow {}, outside 0..{} - read as none", def.item_name, def.glow,
				               game::item_glow_id_max);
				def.glow = static_cast<int>(game::item_glow::none);
			}
			def.is_dyable = items_columns.integer(row, "is_dyable") != 0;
			def.equip_position = static_cast<int>(items_columns.integer(row, "equip_position"));
			def.material_type = static_cast<int>(items_columns.integer(row, "material_type"));
			def.item_type = static_cast<int>(items_columns.integer(row, "item_type"));
			def.item_sub_type = static_cast<int>(items_columns.integer(row, "item_sub_type"));
			def.is_equippable = items_columns.integer(row, "is_equippable") != 0;
			def.max_stack = static_cast<int>(items_columns.integer(row, "max_stack"));
			def.ammo_sub_type = static_cast<int>(items_columns.integer(row, "ammo_sub_type"));
			def.faction_restriction = static_cast<int>(items_columns.integer(row, "faction_restriction"));
			def.unique_group_id = static_cast<int>(items_columns.integer(row, "unique_group_id")); // HB-0843; NULL -> 0
			def.bind_type = static_cast<int>(items_columns.integer(row, "bind_type"));
			def.damage_min = static_cast<int>(items_columns.integer(row, "damage_min"));
			def.damage_max = static_cast<int>(items_columns.integer(row, "damage_max"));
			def.damage_dice = std::max(game::single_damage_die,
			                           static_cast<int>(items_columns.integer(row, "damage_dice"))); // G.6
			def.defense = static_cast<int>(items_columns.integer(row, "defense"));
			def.mastery_id = static_cast<int>(items_columns.integer(row, "mastery_id"));
			def.profession_id = static_cast<int>(items_columns.integer(row, "profession_id")); // NULL -> 0
			def.sex_restriction = static_cast<int>(items_columns.integer(row, "sex_restriction"));
			def.block_chance = static_cast<int>(items_columns.integer(row, "block_chance"));
			// HB-0775: the schema's CHECKs bound them; 0 = no requirement
			def.required_level = static_cast<int>(items_columns.integer(row, "required_level"));
			def.required_str = static_cast<int>(items_columns.integer(row, "required_str"));
			def.required_dex = static_cast<int>(items_columns.integer(row, "required_dex"));
			def.required_spi = static_cast<int>(items_columns.integer(row, "required_spi"));
			def.required_agi = static_cast<int>(items_columns.integer(row, "required_agi"));
			def.required_vit = static_cast<int>(items_columns.integer(row, "required_vit"));
			def.required_int = static_cast<int>(items_columns.integer(row, "required_int"));
			def.required_mag = static_cast<int>(items_columns.integer(row, "required_mag"));
			// HB-0770 RULE: defense counts only on a piece with a hit location (an armor slot or a shield); anywhere else
			// (a cape, a ring, a weapon) it is reported and ignored, so it can never leak into the resolve.
			if (def.defense != 0 && !hit_location_of_item(def).has_value())
			{
				m_report.fault("item '{}' (equip position {}) has defense {} but no hit location - ignored",
				               def.item_name, def.equip_position, def.defense);
				def.defense = 0;
			}
			// Block chance is a shield's alone (user, 2026-10-28); the column is a percent.
			if (def.block_chance != 0 && !is_shield(def))
			{
				m_report.fault("item '{}' has block_chance {} but is not a shield - ignored", def.item_name,
				               def.block_chance);
				def.block_chance = 0;
			}
			def.block_chance = std::clamp(def.block_chance, 0, game::percent_whole);
			for (std::size_t slot = 0; slot < def.effect_ids.size(); ++slot)
			{
				def.effect_ids[slot] =
					static_cast<int>(items_columns.integer(row, game::item_effect_slot_columns[slot]));
			}
			def.max_usage = static_cast<int>(items_columns.integer(row, "max_usage"));
			def.value = static_cast<int>(items_columns.integer(row, "value"));
			def.is_sellable = items_columns.integer(row, "is_sellable") != 0;
			def.base_max_durability = std::max(0, static_cast<int>(items_columns.integer(row, "max_durability")));
			def.max_durability = def.base_max_durability; // raised once the effects are read (copy_max_durability)
			def.affix_store_id = static_cast<int>(items_columns.integer(row, "affix_store_id")); // HB-0840; NULL -> 0
			m_definitions.emplace(def.id, std::move(def));
		}
		hb::shared::game::gold_item_finder gold_finder;
		for (const auto& [item_id, definition] : m_definitions)
		{
			gold_finder.add(item_id, definition.item_type, definition.item_sub_type);
		}
		if (!gold_finder.unique().has_value())
		{
			log::error("items: {} gold item(s) found; exactly one items row must be item_type currency with sub-type gold",
			           gold_finder.count());
			return false;
		}
		m_gold_item_id = *gold_finder.unique();
		const items_by_name item_ids_by_name = index_by_name(m_definitions);

		const hb::shared::db::row_set item_effects_rows = m_report.read(world, "item_effects", {}, {});
		const named_columns item_effects_columns(item_effects_rows);
		for (const hb::shared::db::row_set::row_view row : item_effects_rows)
		{
			effect_definition eff;
			eff.id = static_cast<int>(item_effects_columns.integer(row, "id"));
			eff.effect_name = item_effects_columns.text(row, "effect_name");
			eff.kind = static_cast<int>(item_effects_columns.integer(row, "kind"));
			eff.trigger = static_cast<int>(item_effects_columns.integer(row, "trigger_type"));
			eff.value_min = static_cast<int>(item_effects_columns.integer(row, "value_min"));
			eff.value_max = static_cast<int>(item_effects_columns.integer(row, "value_max"));
			// HB-0840 F.9: DECIMAL(5,4) read as a double, converted ONCE to ten-thousandths (S.2)
			eff.proc_chance = game::affix_roll_chance_ticks(item_effects_columns.real(row, "proc_chance"));
			eff.spell_id = static_cast<int>(item_effects_columns.integer(row, "spell_id"));
			eff.pet_id = static_cast<int>(item_effects_columns.integer(row, "pet_id"));
			eff.pet_tier = static_cast<int>(item_effects_columns.integer(row, "pet_tier"));
			eff.color_id = static_cast<int>(item_effects_columns.integer(row, "color_id"));
			eff.gameobject_id = static_cast<int>(item_effects_columns.integer(row, "gameobject_id"));
			eff.lifetime_seconds = static_cast<int>(item_effects_columns.integer(row, "lifetime_seconds"));
			eff.status_effect_id = static_cast<int>(item_effects_columns.integer(row, "status_effect_id")); // HB-0834
			eff.recipe_id = static_cast<int>(item_effects_columns.integer(row, "recipe_id"));               // HB-0834
			eff.creature_category_id = static_cast<int>(item_effects_columns.integer(row, "creature_category_id"));
			eff.cooldown_ms = static_cast<int>(item_effects_columns.integer(row, "cooldown_ms"));
			eff.unique_group_id = static_cast<int>(item_effects_columns.integer(row, "unique_group_id")); // HB-0843
			// A BIGINT checked >= 0; clamped into int so the mana math never overflows.
			eff.mana_cost = static_cast<int>(std::clamp<std::int64_t>(item_effects_columns.integer(row, "mana_cost"), 0,
			                                                          std::numeric_limits<int>::max()));
			if (value_band_inverted(eff))
			{
				m_report.fault("items: effect '{}' (id {}) has value_max {} below value_min {} - read as the fixed {}",
				               eff.effect_name, eff.id, eff.value_max, eff.value_min, eff.value_min);
				eff.value_max = eff.value_min;
			}
			// HB-0770: the combat stat kinds are read from worn items only; any other trigger never applies.
			if (is_combat_stat_effect(eff.kind) && eff.trigger != static_cast<int>(game::effect_trigger::on_equip))
			{
				m_report.fault("items: effect '{}' (id {}) is combat stat kind {} with trigger {}, not on_equip - it "
				               "never applies",
				               eff.effect_name, eff.id, eff.kind, eff.trigger);
			}
			m_effects.emplace(eff.id, std::move(eff));
		}

		// The item SETS (HB-0465): definitions, then the tall membership rows folded onto them.
		const hb::shared::db::row_set set_rows = m_report.read(world, "item_set_definitions", {}, {});
		const named_columns set_columns(set_rows);
		for (const hb::shared::db::row_set::row_view row : set_rows)
		{
			item_set_definition set;
			set.id = static_cast<int>(set_columns.integer(row, "id"));
			set.set_name = set_columns.text(row, "set_name");
			set.pieces_required = static_cast<int>(set_columns.integer(row, "pieces_required"));
			set.physical_damage_bonus_pct = static_cast<int>(set_columns.integer(row, "physical_damage_bonus_pct"));
			set.magic_damage_bonus_pct = static_cast<int>(set_columns.integer(row, "magic_damage_bonus_pct"));
			set.bonus_kind = static_cast<int>(set_columns.integer(row, "bonus_kind"));
			m_sets.push_back(std::move(set));
		}
		std::ranges::sort(m_sets, {}, &item_set_definition::id);
		const hb::shared::db::row_set member_rows = m_report.read(world, "item_sets", {}, {});
		const named_columns member_columns(member_rows);
		for (const hb::shared::db::row_set::row_view row : member_rows)
		{
			const int set_id = static_cast<int>(member_columns.integer(row, "set_id"));
			const auto found = std::ranges::find(m_sets, set_id, &item_set_definition::id);
			if (found != m_sets.end())
			{
				found->item_ids.push_back(static_cast<int>(member_columns.integer(row, "item_id")));
			}
		}
		for (item_set_definition& set : m_sets)
		{
			std::ranges::sort(set.item_ids);
		}

		// Routes 'item' + 'effect' rows from the unified localization table (shared/game/localization.h) to
		// their definitions by entity name; other identifiers are skipped.
		namespace loc = game::localization;
		std::size_t item_strings = 0;
		std::size_t effect_strings = 0;
		const hb::shared::db::row_set localization_rows = m_report.read(world, "localization", {}, {});
		const named_columns localization_columns(localization_rows);
		for (const hb::shared::db::row_set::row_view row : localization_rows)
		{
			const std::string key = localization_columns.text(row, "key");
			const std::size_t first = key.find('.');
			const std::size_t last = key.rfind('.');
			if (first == std::string::npos || last == first)
			{
				log::warning("localization: key '{}' is not '<identifier>.<entity>.<field>' (skipped)", key);
				continue;
			}
			const std::string_view identifier(key.c_str(), first);
			const std::string entity = key.substr(first + 1, last - first - 1);
			const std::string_view field(key.c_str() + last + 1, key.size() - last - 1);
			std::string locale = localization_columns.text(row, "locale");
			std::string text = localization_columns.text(row, "text");

			if (identifier == loc::ns_item && entity.starts_with(item_set_text_prefix))
			{
				continue; // a set name (item.set.<set_name>.name) is client-cache text only
			}
			if (identifier == loc::ns_item && entity.starts_with(unique_group_text_prefix))
			{
				continue; // HB-0843: a group name (item.unique_group.<name>.name) is client-cache text only
			}
			if (identifier == loc::ns_item)
			{
				const std::size_t bound = bind_item_text(m_definitions, item_ids_by_name, entity, field, locale, text);
				if (bound == 0 && !item_ids_by_name.contains(entity))
				{
					log::warning("localization: no item definition for '{}' (skipped)", key);
					continue;
				}
				item_strings += bound > 0 ? 1 : 0; // one string, however many items share its name
			}
			else if (identifier == loc::ns_effect)
			{
				// Effect text is keyed by KIND (HB-0388), so it binds to every configured row of that kind.
				const std::optional<game::item_effect> kind = game::item_effect_of_key(entity);
				if (!kind.has_value())
				{
					log::warning("localization: no effect kind for '{}' (skipped)", key);
					continue;
				}
				// effects carry only a description template today; a stray field is simply ignored
				if (field == loc::field_description)
				{
					for (auto& [effect_id, effect] : m_effects)
					{
						if (effect.kind == static_cast<int>(*kind))
						{
							effect.descriptions.emplace(locale, text);
						}
					}
					++effect_strings;
				}
			}
			// other identifiers (archetype, map, ...) are authoring-only for the future cache; skip them here
		}

		const std::vector<unresolved_effect> unresolved = unresolved_effects(m_definitions, m_effects);
		for (const unresolved_effect& fault : unresolved)
		{
			m_report.fault("items: item '{}' (id {}) names effect {} in a slot, which is neither 0 (empty) nor an "
			             "item_effects row - the slot does nothing",
			             m_definitions.at(fault.item_id).item_name, fault.item_id, fault.effect_id);
		}
		// HB-0840: a plain copy's maximum carries its type's own durability_percent slots
		for (auto& [item_id, definition] : m_definitions)
		{
			definition.max_durability = copy_max_durability(definition, game::no_affix);
		}
		// HB-0770: a dodge bonus on a shield, or a block bonus off one, never applies (the profile skips it).
		for (const auto& [item_id, definition] : m_definitions)
		{
			for (const int effect_id : definition.effect_ids)
			{
				const effect_definition* effect = effect_of(effect_id);
				if (effect != nullptr && combat_effect_misplaced(effect->kind, is_shield(definition)))
				{
					m_report.fault("items: item '{}' (id {}) carries effect '{}' (kind {}), which does not count on {} - "
					               "ignored",
					               definition.item_name, item_id, effect->effect_name, effect->kind,
					               is_shield(definition) ? "a shield" : "anything but a shield");
				}
			}
		}

		load_affixes(world); // HB-0840
		load_unique_groups(world); // HB-0843

		log::info("items: loaded {} definition(s), {} localized string(s); {} effect(s), {} effect string(s), {} "
		          "unresolved effect reference(s); {} set(s); {} affix(es) in {} store(s); {} unique group(s)",
		          m_definitions.size(), item_strings, m_effects.size(), effect_strings, unresolved.size(), m_sets.size(),
		          m_affixes.size(), m_affix_stores.size(), m_unique_groups.size());
		return true;
	}

	void item_service::load_unique_groups(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		m_unique_groups.clear();
		const hb::shared::db::row_set rows = m_report.read(world, "unique_groups", {}, {});
		const named_columns columns(rows);
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			unique_group_definition group;
			group.id = static_cast<int>(columns.integer(row, "id"));
			group.internal_name = columns.text(row, "internal_name");
			const auto scope = columns.integer(row, "scope");
			group.max_count = static_cast<int>(columns.integer(row, "max_count"));
			const bool scope_known = scope >= static_cast<std::int64_t>(game::unique_scope_first) &&
			                         scope <= static_cast<std::int64_t>(game::unique_scope_last);
			// the id rides a u16 (MySQL refuses a CHECK on the row id, so the bound is read here)
			const bool id_fits = group.id >= 1 && group.id <= game::unique_group_id_max;
			if (!id_fits || !scope_known || group.max_count < game::unique_group_max_count_min ||
			    group.max_count > game::unique_group_max_count_max)
			{
				// a group read anyway would limit the wrong thing (or one the client cannot name), so it is not loaded
				m_report.fault("items: unique group '{}' (id {}) has scope {} / max_count {} outside the rules - not "
				               "loaded, its items carry no limit from it",
				               group.internal_name, group.id, scope, group.max_count);
				continue;
			}
			group.scope = static_cast<game::unique_scope>(scope);
			m_unique_groups.emplace(group.id, std::move(group));
		}
		for (const int effect_id : abilities_outside_one_group(m_effects, m_unique_groups))
		{
			const effect_definition& effect = m_effects.at(effect_id);
			m_report.fault("items: ability effect '{}' (id {}, kind {}) is not in an equipped unique group of one - the "
			               "one-ability rule does not hold for it",
			               effect.effect_name, effect_id, effect.kind);
		}
		for (auto& [item_id, definition] : m_definitions)
		{
			if (!resolve_unique_groups(definition))
			{
				m_report.fault("items: item '{}' (id {}) reaches a unique group but stacks (max_stack {}, type {}) - a "
				               "group counts copies, so its links read as none",
				               definition.item_name, item_id, definition.max_stack, definition.item_type);
			}
		}
	}

	std::vector<int> item_service::abilities_outside_one_group(
		const std::unordered_map<int, effect_definition>& effects,
		const std::unordered_map<int, unique_group_definition>& groups)
	{
		namespace game = hb::shared::game;
		// E.2 (one ability item worn) is a group: worn_ability_of reads one, so every ability row must be in an
		// equipped group of one, or two worn abilities can be told as one
		constexpr int one_ability_worn = 1;
		std::vector<int> outside;
		for (const auto& [effect_id, effect] : effects)
		{
			if (!game::is_special_ability(static_cast<game::item_effect>(effect.kind)))
			{
				continue;
			}
			const auto group = groups.find(effect.unique_group_id);
			if (group == groups.end() || group->second.scope != game::unique_scope::equipped ||
			    group->second.max_count != one_ability_worn)
			{
				outside.push_back(effect_id);
			}
		}
		std::ranges::sort(outside);
		return outside;
	}

	bool item_service::resolve_unique_groups(item_definition& def) const
	{
		namespace game = hb::shared::game;
		def.unique_groups.clear();
		const auto add = [this, &def](int group_id)
		{
			if (group_id != 0 && m_unique_groups.contains(group_id))
			{
				def.unique_groups.push_back(group_id);
			}
		};
		add(def.unique_group_id);
		for (const int effect_id : def.effect_ids)
		{
			if (const effect_definition* effect = effect_of(effect_id))
			{
				add(effect->unique_group_id);
			}
		}
		std::ranges::sort(def.unique_groups);
		const auto [first, last] = std::ranges::unique(def.unique_groups);
		def.unique_groups.erase(first, last);
		const bool copies_only = def.max_stack == 1 && def.item_type != static_cast<int>(game::item_type::currency);
		if (!def.unique_groups.empty() && !copies_only)
		{
			def.unique_groups.clear();
			return false;
		}
		return true;
	}

	const unique_group_definition* item_service::unique_group_of(int group_id) const
	{
		const auto found = m_unique_groups.find(group_id);
		return found != m_unique_groups.end() ? &found->second : nullptr;
	}

	std::vector<int> item_service::unique_groups_of(const item_definition& def, int affix_id) const
	{
		std::vector<int> groups = def.unique_groups;
		const affix_definition* affix = affix_id != 0 ? affix_of(affix_id) : nullptr;
		if (affix == nullptr)
		{
			return groups;
		}
		const auto add = [this, &groups](int group_id)
		{
			if (group_id != 0 && m_unique_groups.contains(group_id))
			{
				groups.push_back(group_id);
			}
		};
		add(affix->unique_group_id);
		for (const effect_definition* effect : affix_effects(affix_id))
		{
			add(effect->unique_group_id);
		}
		std::ranges::sort(groups);
		const auto [first, last] = std::ranges::unique(groups);
		groups.erase(first, last);
		return groups;
	}

	bool item_service::value_band_inverted(const effect_definition& effect)
	{
		return effect.value_max < effect.value_min;
	}

	const effect_definition* item_service::effect_fired_on(const item_definition& item,
	                                                       hb::shared::game::effect_trigger trigger) const
	{
		for (const int effect_id : item.effect_ids)
		{
			const effect_definition* effect = effect_of(effect_id);
			if (effect != nullptr && effect->trigger == static_cast<int>(trigger) &&
			    effect->kind != static_cast<int>(hb::shared::game::item_effect::none))
			{
				return effect;
			}
		}
		return nullptr;
	}

	const effect_definition* item_service::ability_effect_of(const item_definition& item) const
	{
		namespace game = hb::shared::game;
		for (const int effect_id : item.effect_ids)
		{
			const effect_definition* effect = effect_of(effect_id);
			if (effect != nullptr && effect->trigger == static_cast<int>(game::effect_trigger::on_equipped_use) &&
			    game::is_special_ability(static_cast<game::item_effect>(effect->kind)))
			{
				return effect;
			}
		}
		return nullptr;
	}

	const effect_definition* item_service::equip_effect_of(const item_definition& item,
	                                                       hb::shared::game::item_effect kind) const
	{
		for (const int effect_id : item.effect_ids)
		{
			const effect_definition* effect = effect_of(effect_id);
			if (effect != nullptr && effect->kind == static_cast<int>(kind) &&
			    effect->trigger == static_cast<int>(hb::shared::game::effect_trigger::on_equip))
			{
				return effect;
			}
		}
		return nullptr;
	}

	item_service::items_by_name item_service::index_by_name(const std::unordered_map<int, item_definition>& definitions)
	{
		items_by_name index;
		for (const auto& [item_id, definition] : definitions)
		{
			index[definition.item_name].push_back(item_id);
		}
		return index;
	}

	std::size_t item_service::bind_item_text(std::unordered_map<int, item_definition>& definitions,
	                                         const items_by_name& index, const std::string& item_name,
	                                         std::string_view field, const std::string& locale, const std::string& text)
	{
		namespace loc = hb::shared::game::localization;
		const auto ids = index.find(item_name);
		if (ids == index.end())
		{
			return 0;
		}
		// A family of items may share one name (HB-0388: the wands differ by stats, not text), so every one is bound.
		std::size_t bound = 0;
		for (const int item_id : ids->second)
		{
			item_definition& definition = definitions.at(item_id);
			if (field == loc::field_name)
			{
				definition.names.emplace(locale, text);
				++bound;
			}
			else if (field == loc::field_description)
			{
				definition.descriptions.emplace(locale, text);
				++bound;
			}
		}
		return bound;
	}

	std::vector<unresolved_effect> item_service::unresolved_effects(
		const std::unordered_map<int, item_definition>& definitions,
		const std::unordered_map<int, effect_definition>& effects)
	{
		std::vector<unresolved_effect> faults;
		for (const auto& [item_id, definition] : definitions)
		{
			for (const int effect_id : definition.effect_ids)
			{
				if (effect_id != hb::shared::game::no_item_effect && !effects.contains(effect_id))
				{
					faults.push_back(unresolved_effect{item_id, effect_id});
				}
			}
		}
		std::ranges::stable_sort(faults, {}, &unresolved_effect::item_id);
		return faults;
	}

	hb::shared::game::item_set_bonus item_service::complete_set_bonus(const std::vector<item_set_definition>& sets,
	                                                                  const std::vector<int>& worn_item_ids)
	{
		return complete_set_bonuses(sets, worn_item_ids).visual;
	}

	worn_set_bonuses item_service::complete_set_bonuses(const std::vector<item_set_definition>& sets,
	                                                    const std::vector<int>& worn_item_ids)
	{
		namespace game = hb::shared::game;
		worn_set_bonuses bonuses;
		for (const item_set_definition& set : sets)
		{
			if (set.pieces_required <= 0)
			{
				continue; // a mis-authored set never completes
			}
			const auto worn = std::ranges::count_if(set.item_ids, [&worn_item_ids](int item_id)
			{
				return std::ranges::find(worn_item_ids, item_id) != worn_item_ids.end();
			});
			if (worn < set.pieces_required)
			{
				continue;
			}
			const auto visual = static_cast<game::item_set_bonus>(set.bonus_kind);
			if (game::is_per_attack_set_bonus(visual) && bonuses.visual == game::item_set_bonus::none)
			{
				bonuses.visual = visual;
			}
			else if (!game::is_per_attack_set_bonus(visual) && bonuses.persistent_visual == game::item_set_bonus::none)
			{
				bonuses.persistent_visual = visual;
			}
			// the same percent-to-factor rule as the item effect (10 = x1.10), for both kinds
			bonuses.physical_damage_factor *= game::magic_damage_bonus_factor(set.physical_damage_bonus_pct);
			bonuses.magic_damage_factor *= game::magic_damage_bonus_factor(set.magic_damage_bonus_pct);
		}
		return bonuses;
	}

	const item_definition* item_service::definition_of(int item_id) const
	{
		const auto found = m_definitions.find(item_id);
		return found != m_definitions.end() ? &found->second : nullptr;
	}

	const effect_definition* item_service::effect_of(int effect_id) const
	{
		const auto found = m_effects.find(effect_id);
		return found != m_effects.end() ? &found->second : nullptr;
	}

#ifdef DEF_CLAUDE_TESTING
	bool item_service::self_test_unresolved_effects()
	{
		constexpr int known_effect = 1;
		constexpr int unknown_effect = 9;
		constexpr int negative_effect = -3;
		constexpr int first_item = 10;
		constexpr int second_item = 20;
		constexpr int third_item = 30;
		constexpr int fourth_item = 40;
		constexpr std::size_t second_slot = 1;
		const auto item_with = [](int id, int effect_id)
		{
			item_definition definition;
			definition.id = id;
			definition.effect_ids.front() = effect_id;
			return definition;
		};
		std::unordered_map<int, item_definition> definitions;
		definitions.emplace(fourth_item, item_with(fourth_item, negative_effect));
		definitions.emplace(third_item, item_with(third_item, unknown_effect));
		definitions.emplace(second_item, item_with(second_item, known_effect));
		definitions.emplace(first_item, item_with(first_item, 0));
		std::unordered_map<int, effect_definition> effects;
		effect_definition heal_row;
		heal_row.id = known_effect;
		heal_row.effect_name = "small_heal";
		effects.emplace(known_effect, heal_row);

		const std::vector<unresolved_effect> faults = unresolved_effects(definitions, effects);
		hb::shared::util::self_test_checks check;
		// HB-0388: every slot is checked, not only the first.
		std::unordered_map<int, item_definition> second_slot_fault = definitions;
		second_slot_fault.at(second_item).effect_ids[second_slot] = unknown_effect;
		const std::vector<unresolved_effect> slot_faults = unresolved_effects(second_slot_fault, effects);
		check(slot_faults.size() == 3 && slot_faults.front().item_id == second_item &&
		          slot_faults.front().effect_id == unknown_effect,
		      "item effect references: an unknown row in slot 2 is reported beside a known slot 1");
		check(faults.size() == 2, "item effect references: exactly the unknown and the negative id are reported");
		check(faults.size() == 2 && faults[0].item_id == third_item && faults[0].effect_id == unknown_effect &&
		          faults[1].item_id == fourth_item && faults[1].effect_id == negative_effect,
		      "item effect references: reported by ascending item id, with the id each names");
		check(unresolved_effects(definitions, {}).size() == 3,
		      "item effect references: with no effect rows every non-zero id is unresolved");
		return check.ok();
	}

	bool item_service::self_test_shared_name_text()
	{
		namespace loc = hb::shared::game::localization;
		constexpr int first_wand = 19;
		constexpr int second_wand = 20;
		constexpr int other_item = 31;
		const std::string family_name = "magic_wand";
		const std::string locale = "en";
		const std::string name_text = "Magic Wand";
		const std::string description_text = "A wand.";
		const auto item_named = [](int id, const std::string& name)
		{
			item_definition definition;
			definition.id = id;
			definition.item_name = name;
			return definition;
		};
		std::unordered_map<int, item_definition> definitions;
		definitions.emplace(first_wand, item_named(first_wand, family_name));
		definitions.emplace(second_wand, item_named(second_wand, family_name));
		definitions.emplace(other_item, item_named(other_item, "dagger"));
		const items_by_name index = index_by_name(definitions);

		hb::shared::util::self_test_checks check;
		check(bind_item_text(definitions, index, family_name, loc::field_name, locale, name_text) == 2 &&
		          bind_item_text(definitions, index, family_name, loc::field_description, locale, description_text) == 2,
		      "item text: a name shared by two items binds to both");
		const item_definition& first = definitions.at(first_wand);
		const item_definition& second = definitions.at(second_wand);
		check(first.names.contains(locale) && second.names.contains(locale) &&
		          first.names.at(locale) == name_text && second.names.at(locale) == name_text &&
		          second.descriptions.contains(locale) && second.descriptions.at(locale) == description_text,
		      "item text: both items sharing the name carry its name and description, not only the first id");
		check(definitions.at(other_item).names.empty(), "item text: an item with another name is untouched");
		check(bind_item_text(definitions, index, "no_such_item", loc::field_name, locale, name_text) == 0,
		      "item text: an unknown name binds nothing");
		return check.ok();
	}

	bool item_service::self_test_effect_slots()
	{
		namespace game = hb::shared::game;
		constexpr int wand_id = 1;
		constexpr int potion_id = 2;
		constexpr int bare_id = 3;
		constexpr int mana_save_row = 11;
		constexpr int heal_row = 12;
		constexpr int inert_row = 13;
		constexpr int missing_row = 99;
		constexpr std::size_t third_slot = 2;
		constexpr std::size_t fourth_slot = 3;
		const auto row = [](int id, game::item_effect kind, game::effect_trigger trigger)
		{
			effect_definition effect;
			effect.id = id;
			effect.kind = static_cast<int>(kind);
			effect.trigger = static_cast<int>(trigger);
			return effect;
		};
		item_service catalog;
		catalog.self_test_define_effect(row(mana_save_row, game::item_effect::mana_save, game::effect_trigger::on_cast));
		catalog.self_test_define_effect(row(heal_row, game::item_effect::heal, game::effect_trigger::on_item_use));
		catalog.self_test_define_effect(row(inert_row, game::item_effect::none, game::effect_trigger::on_item_use));
		item_definition wand;
		wand.id = wand_id;
		wand.effect_ids.front() = mana_save_row;
		item_definition potion;
		potion.id = potion_id;
		potion.effect_ids = {missing_row, inert_row, heal_row, game::no_item_effect};
		item_definition bare;
		bare.id = bare_id;

		hb::shared::util::self_test_checks check;
		const effect_definition* use = catalog.effect_fired_on(potion, game::effect_trigger::on_item_use);
		check(use != nullptr && use->id == heal_row && potion.effect_ids[third_slot] == heal_row,
		      "item effect slots: the use effect is the first slot firing on_item_use that does something - a missing "
		      "and an inert row before it are passed over");
		check(catalog.effect_fired_on(wand, game::effect_trigger::on_item_use) == nullptr &&
		          catalog.effect_fired_on(wand, game::effect_trigger::on_cast) != nullptr,
		      "item effect slots: a wand's on_cast row is no use effect, and is found as on_cast");
		check(catalog.effect_fired_on(bare, game::effect_trigger::on_item_use) == nullptr &&
		          potion.effect_ids[fourth_slot] == game::no_item_effect,
		      "item effect slots: an item with every slot empty fires nothing");
		return check.ok();
	}

	void item_service::self_test_define(item_definition definition)
	{
		const int id = definition.id;
		if (definition.item_type == static_cast<int>(hb::shared::game::item_type::currency) &&
		    definition.item_sub_type == static_cast<int>(hb::shared::game::item_sub_type::gold))
		{
			m_gold_item_id = id;
		}
		// Raised as a load raises it (define its effects first). A loaded definition passed back keeps its base, never
		// raised twice; a max_durability the test set itself is the authored one.
		const bool already_raised =
			definition.base_max_durability != 0 &&
			definition.max_durability == copy_max_durability(definition, hb::shared::game::no_affix);
		if (!already_raised)
		{
			definition.base_max_durability = definition.max_durability;
		}
		definition.max_durability = copy_max_durability(definition, hb::shared::game::no_affix);
		static_cast<void>(resolve_unique_groups(definition)); // HB-0843: as a load (define groups and effects first)
		m_definitions.insert_or_assign(id, std::move(definition));
	}

	void item_service::self_test_define_unique_group(unique_group_definition group)
	{
		const int id = group.id;
		m_unique_groups.insert_or_assign(id, std::move(group));
	}

	void item_service::self_test_resolve_unique_groups(int item_id)
	{
		const auto found = m_definitions.find(item_id);
		if (found != m_definitions.end())
		{
			static_cast<void>(resolve_unique_groups(found->second));
		}
	}

	bool item_service::self_test_unique_groups()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr int owned_group = 1;
		constexpr int equipped_group = 2;
		constexpr int affix_group = 3;
		constexpr int unknown_group = 99; // no such row: reaches nothing
		constexpr int ring_effect = 1;
		constexpr int affix_effect = 2;
		constexpr int ring_id = 10;
		constexpr int arrow_id = 11;
		constexpr int sharp_affix = 1;
		constexpr int arrow_stack = 100;
		item_service items;
		items.self_test_define_unique_group({.id = owned_group, .internal_name = "owned_one",
		                                     .scope = game::unique_scope::owned, .max_count = 1});
		items.self_test_define_unique_group({.id = equipped_group, .internal_name = "worn_two",
		                                     .scope = game::unique_scope::equipped, .max_count = 2});
		items.self_test_define_unique_group({.id = affix_group, .internal_name = "affix_one",
		                                     .scope = game::unique_scope::equipped, .max_count = 1});
		effect_definition ring_slot;
		ring_slot.id = ring_effect;
		ring_slot.unique_group_id = equipped_group;
		items.self_test_define_effect(ring_slot);
		effect_definition affix_slot;
		affix_slot.id = affix_effect;
		affix_slot.unique_group_id = equipped_group; // the same group the type reaches: still counted once
		items.self_test_define_effect(affix_slot);
		item_definition ring;
		ring.id = ring_id;
		ring.item_name = "probe_ring";
		ring.unique_group_id = owned_group;
		ring.effect_ids[0] = ring_effect;
		ring.effect_ids[1] = ring_effect; // twice: once
		items.self_test_define(ring);
		item_definition arrows;
		arrows.id = arrow_id;
		arrows.item_name = "probe_arrows";
		arrows.max_stack = arrow_stack;
		arrows.unique_group_id = owned_group;
		items.self_test_define(arrows);
		affix_definition sharp;
		sharp.id = sharp_affix;
		sharp.unique_group_id = affix_group;
		sharp.effect_ids[0] = affix_effect;
		items.self_test_define_affix(sharp);
		const item_definition* ring_def = items.definition_of(ring_id);
		check(ring_def != nullptr && ring_def->unique_groups == std::vector<int>{owned_group, equipped_group},
		      "a plain copy reaches its type's group and its slot's, the repeated slot once");
		check(ring_def != nullptr &&
		          items.unique_groups_of(*ring_def, sharp_affix) ==
		              std::vector<int>{owned_group, equipped_group, affix_group},
		      "an affixed copy adds the affix's group; its effect's group, already reached, counts once");
		check(ring_def != nullptr && items.unique_groups_of(*ring_def, unknown_group) == ring_def->unique_groups,
		      "an affix that is not loaded adds nothing");
		const item_definition* arrow_def = items.definition_of(arrow_id);
		check(arrow_def != nullptr && arrow_def->unique_groups.empty(),
		      "a stacking type's links read as none (a group counts copies)");
		item_definition stray = ring;
		stray.unique_group_id = unknown_group;
		stray.effect_ids = {};
		check(items.resolve_unique_groups(stray) && stray.unique_groups.empty(), "a group id with no row reaches nothing");

		// E.2 load fault: an ability row outside an equipped group of one
		constexpr int one_ability_group = 4;
		constexpr int in_group = 31;        // kind 34 in the equipped group of one: fine
		constexpr int in_owned = 32;        // kind 35 in an owned group: a fault
		constexpr int ungrouped = 33;       // kind 36 in no group: a fault
		constexpr int in_group_of_two = 34; // kind 37 in an equipped group of two: a fault
		constexpr int plain_ungrouped = 35; // not an ability: never a fault
		const std::unordered_map<int, unique_group_definition> ability_groups{
			{one_ability_group, {.id = one_ability_group, .scope = game::unique_scope::equipped, .max_count = 1}},
			{owned_group, {.id = owned_group, .scope = game::unique_scope::owned, .max_count = 1}},
			{equipped_group, {.id = equipped_group, .scope = game::unique_scope::equipped, .max_count = 2}}};
		const auto ability_row = [](int id, game::item_effect kind, int group_id)
		{
			effect_definition row;
			row.id = id;
			row.kind = static_cast<int>(kind);
			row.unique_group_id = group_id;
			return std::pair{id, row};
		};
		const std::unordered_map<int, effect_definition> ability_rows{
			ability_row(in_group, game::item_effect::ability_half_health_strike, one_ability_group),
			ability_row(in_owned, game::item_effect::ability_status_on_hit, owned_group),
			ability_row(ungrouped, game::item_effect::ability_break_attacker_weapon, 0),
			ability_row(in_group_of_two, game::item_effect::ability_untouchable, equipped_group),
			ability_row(plain_ungrouped, game::item_effect::max_hp_penalty_percent, 0)};
		check(abilities_outside_one_group(ability_rows, ability_groups) ==
		          std::vector<int>{in_owned, ungrouped, in_group_of_two},
		      "an ability row (kinds 34-37) outside an equipped group of one is a load fault; other kinds never are");
		return check.ok();
	}

	bool item_service::self_test_gold_item()
	{
		namespace game = hb::shared::game;
		constexpr int currency = static_cast<int>(game::item_type::currency);
		constexpr int gold = static_cast<int>(game::item_sub_type::gold);
		constexpr int token_id = 3;
		constexpr int first_gold_id = 1;
		constexpr int renumbered_gold_id = 77;
		constexpr int misplaced_id = 9;
		hb::shared::util::self_test_checks check;
		const auto find = [](std::initializer_list<std::array<int, 3>> rows)
		{
			game::gold_item_finder finder;
			for (const std::array<int, 3>& row : rows)
			{
				finder.add(row[0], row[1], row[2]);
			}
			return finder;
		};
		check(find({{first_gold_id, currency, gold}, {token_id, currency, 0}}).unique() == first_gold_id,
		      "gold item: the one gold row is found, a plain currency beside it is not");
		check(find({{token_id, currency, 0}, {renumbered_gold_id, currency, gold}}).unique() == renumbered_gold_id,
		      "gold item: a renumbered gold row is found with no code change");
		check(!find({{token_id, currency, 0}}).unique().has_value(), "gold item: no gold row is no answer");
		check(!find({{first_gold_id, currency, gold}, {renumbered_gold_id, currency, gold}}).unique().has_value(),
		      "gold item: two gold rows are no answer");
		check(!find({{misplaced_id, static_cast<int>(game::item_type::resource), gold}}).unique().has_value(),
		      "gold item: the gold sub-type on a non-currency row does not count");
		return check.ok();
	}

	bool item_service::self_test_item_sets()
	{
		namespace game = hb::shared::game;
		// the seeded Aresden hero sets (world data 0041): warrior and mage share the hauberk; the mage set has no
		// leggings since a robe is never worn with pants (user rule, 2026-10-12)
		constexpr int warrior_set = 1;
		constexpr int mage_set = 2;
		constexpr int helm = 21;
		constexpr int cap = 23;
		constexpr int chestplate = 25;
		constexpr int robe = 27;
		constexpr int hauberk = 29;
		constexpr int leggings = 31;
		constexpr int hero_cape = 18;
		constexpr int warrior_pieces = 4;
		constexpr int mage_pieces = 3;
		constexpr int dark_set = 5;
		constexpr std::array dark_pieces = {55, 56, 57, 58};
		constexpr int bonus_pct = 10;
		constexpr int dark_pct = 5;
		constexpr int no_bonus_pct = 0;
		constexpr double tolerance = 1e-9;
		const double bonus_factor = game::magic_damage_bonus_factor(bonus_pct);
		const auto set_of = [](int id, int pieces, std::vector<int> members, int physical_pct, int magic_pct,
		                       game::item_set_bonus visual)
		{
			item_set_definition set;
			set.id = id;
			set.pieces_required = pieces;
			set.physical_damage_bonus_pct = physical_pct;
			set.magic_damage_bonus_pct = magic_pct;
			set.bonus_kind = static_cast<int>(visual);
			set.item_ids = std::move(members);
			return set;
		};
		const std::vector<item_set_definition> sets = {
			set_of(warrior_set, warrior_pieces, {helm, chestplate, hauberk, leggings}, bonus_pct, no_bonus_pct,
			       game::item_set_bonus::hero_item_flameburst),
			set_of(mage_set, mage_pieces, {cap, robe, hauberk}, no_bonus_pct, bonus_pct,
			       game::item_set_bonus::hero_item_flameburst),
			set_of(dark_set, warrior_pieces, {dark_pieces.begin(), dark_pieces.end()}, dark_pct, no_bonus_pct,
			       game::item_set_bonus::dark_knight_shadow)};
		const auto close_to = [tolerance](double a, double b) { return std::abs(a - b) < tolerance; };
		hb::shared::util::self_test_checks check;
		check(complete_set_bonus(sets, {helm, chestplate, hauberk, leggings}) ==
		          game::item_set_bonus::hero_item_flameburst,
		      "item sets: all four warrior pieces worn grant the flameburst");
		check(complete_set_bonus(sets, {cap, robe, hauberk, hero_cape}) == game::item_set_bonus::hero_item_flameburst,
		      "item sets: the hauberk counts for the three-piece mage set too (a shared piece)");
		check(complete_set_bonus(sets, {cap, robe}) == game::item_set_bonus::none,
		      "item sets: two of the mage set's three pieces grant nothing");
		check(complete_set_bonus(sets, {helm, chestplate, hauberk, hero_cape}) == game::item_set_bonus::none,
		      "item sets: three pieces plus the cape is incomplete - the cape is no member");
		check(complete_set_bonus(sets, {hero_cape}) == game::item_set_bonus::none,
		      "item sets: the cape alone grants nothing");
		check(complete_set_bonus(sets, {helm, robe, hauberk, leggings}) == game::item_set_bonus::none,
		      "item sets: mixing warrior and mage pieces completes neither");
		const worn_set_bonuses warrior = complete_set_bonuses(sets, {helm, chestplate, hauberk, leggings});
		check(close_to(warrior.physical_damage_factor, bonus_factor) &&
		          close_to(warrior.magic_damage_factor, game::magic_damage_factor_normal),
		      "item sets: a full warrior set gives x1.10 physical damage and nothing to spells");
		const worn_set_bonuses mage = complete_set_bonuses(sets, {cap, robe, hauberk});
		check(close_to(mage.magic_damage_factor, bonus_factor) &&
		          close_to(mage.physical_damage_factor, game::magic_damage_factor_normal),
		      "item sets: a full mage set gives x1.10 spell damage and nothing to physical");
		const worn_set_bonuses partial = complete_set_bonuses(sets, {helm, chestplate, hauberk});
		check(close_to(partial.physical_damage_factor, game::magic_damage_factor_normal) &&
		          close_to(partial.magic_damage_factor, game::magic_damage_factor_normal),
		      "item sets: an incomplete set gives no damage bonus");
		const worn_set_bonuses dark = complete_set_bonuses(sets, {dark_pieces.begin(), dark_pieces.end()});
		check(close_to(dark.physical_damage_factor, game::magic_damage_bonus_factor(dark_pct)) && dark.visual == game::item_set_bonus::none &&
		          dark.persistent_visual == game::item_set_bonus::dark_knight_shadow,
		      "item sets: dark_knights gives x1.05 physical and the persistent shadow, never a per-attack visual");
		const worn_set_bonuses both = complete_set_bonuses(sets, {helm, chestplate, hauberk, leggings, cap, robe});
		check(close_to(both.physical_damage_factor, bonus_factor) && close_to(both.magic_damage_factor, bonus_factor) &&
		          both.visual == game::item_set_bonus::hero_item_flameburst,
		      "item sets: two complete sets each give their own bonus, one visual");
		std::vector<int> dark_and_warrior = {helm, chestplate, hauberk, leggings};
		dark_and_warrior.insert(dark_and_warrior.end(), dark_pieces.begin(), dark_pieces.end());
		check(close_to(complete_set_bonuses(sets, dark_and_warrior).physical_damage_factor,
		               bonus_factor * game::magic_damage_bonus_factor(dark_pct)),
		      "item sets: two complete physical sets compound as a product (the item-effect fold)");
		return check.ok();
	}

	void item_service::self_test_define_set(item_set_definition set)
	{
		m_sets.push_back(std::move(set));
		std::ranges::sort(m_sets, {}, &item_set_definition::id);
	}

	void item_service::self_test_define_effect(effect_definition effect)
	{
		const int id = effect.id;
		m_effects.insert_or_assign(id, std::move(effect));
	}
#endif

} // namespace hb::server
