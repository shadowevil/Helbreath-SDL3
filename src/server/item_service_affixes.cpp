#include "item_service.h"

#include "named_columns.h"

#include "shared/game/affix.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;
	}

	void item_service::load_affixes(hb::shared::db::database& world)
	{
		// #2: the attributes first; an affix takes its kind, classes and tint from its attribute
		const hb::shared::db::row_set attribute_rows =
			m_report.read(world, "affix_attributes", game::affix_attribute_columns(), {});
		for (const hb::shared::db::row_set::row_view row : attribute_rows)
		{
			affix_attribute_definition attribute = game::read_affix_attribute_row(attribute_rows, row);
			const std::string fault = game::affix_attribute_fault(attribute);
			if (!fault.empty())
			{
				m_report.fault("affix_attributes: {} - its affixes are not loaded", fault);
				continue;
			}
			const int id = attribute.id;
			m_affix_attributes.emplace(id, std::move(attribute));
		}
		std::unordered_set<std::string> attribute_names;
		for (const auto& [attribute_id, attribute] : m_affix_attributes)
		{
			attribute_names.insert(attribute.internal_name);
		}
		// the shared reading (game::read_affix_row), so the login server reads a row exactly as the world does
		const hb::shared::db::row_set affix_rows = m_report.read(world, "affixes", game::affix_row_columns(), {});
		// F.10: an empty set from a failed read is not "no affixes"; the cleanup never runs on it
		m_affix_ids_read = world.last_failure().kind == hb::shared::db::failure_kind::none;
		for (const hb::shared::db::row_set::row_view row : affix_rows)
		{
			affix_definition affix = game::read_affix_row(affix_rows, row);
			m_affix_rows.insert(affix.id);
			m_affix_row_attributes.insert_or_assign(affix.id, affix.attribute_id); // #6: faulted rows too
			std::string fault = game::affix_fault(affix);
			const affix_attribute_definition* attribute = attribute_of(affix.attribute_id);
			if (fault.empty() && attribute == nullptr)
			{
				fault = std::format("affix '{}' (id {}) names attribute {}, which is not loaded", affix.internal_name,
				                    affix.id, affix.attribute_id);
			}
			if (fault.empty())
			{
				fault = game::affix_name_clash_fault(affix, attribute_names.contains(affix.internal_name));
			}
			if (fault.empty())
			{
				fault = game::affix_classes_fault(affix, *attribute);
			}
			if (!fault.empty())
			{
				m_report.fault("affixes: {} - the affix is not loaded; a copy naming it reads plain", fault);
				continue;
			}
			game::attach_affix_attribute(affix, *attribute);
			const int id = affix.id;
			m_affixes.emplace(id, std::move(affix));
		}
		check_affix_versions();
		check_affix_effects();

		const hb::shared::db::row_set store_rows = m_report.read(world, "affix_stores", {}, {});
		const named_columns store_columns(store_rows);
		for (const hb::shared::db::row_set::row_view row : store_rows)
		{
			affix_store_definition store;
			store.id = static_cast<int>(store_columns.integer(row, "id"));
			store.internal_name = store_columns.text(row, "internal_name");
			m_affix_stores.emplace(store.id, std::move(store));
		}
		const hb::shared::db::row_set entry_rows = m_report.read(world, "affix_store_entries", {}, {});
		const named_columns entry_columns(entry_rows);
		for (const hb::shared::db::row_set::row_view row : entry_rows)
		{
			const auto store = m_affix_stores.find(static_cast<int>(entry_columns.integer(row, "store_id")));
			if (store == m_affix_stores.end())
			{
				continue;
			}
			affix_store_entry entry;
			entry.affix_id = static_cast<int>(entry_columns.integer(row, "affix_id"));
			// DECIMAL(5,4) read as a double, converted ONCE to ten-thousandths (S.2, E.4).
			entry.chance = game::affix_roll_chance_ticks(entry_columns.real(row, "roll_chance"));
			store->second.entries.push_back(entry);
		}
		check_affix_stores();
	}

	void item_service::check_affix_versions()
	{
		// #2: one row per (attribute, version); the schema's unique key holds it, and the lowest id is kept if not
		std::map<std::pair<int, int>, int> lowest; // (attribute_id, version) -> affix id
		for (const auto& [affix_id, affix] : m_affixes)
		{
			int& kept = lowest.try_emplace({affix.attribute_id, affix.version}, affix_id).first->second;
			kept = std::min(kept, affix_id);
		}
		std::erase_if(m_affixes, [this, &lowest](const auto& held)
		{
			const affix_definition& affix = held.second;
			const int kept = lowest.at({affix.attribute_id, affix.version});
			if (kept == affix.id)
			{
				return false;
			}
			m_report.fault("affixes: '{}' (id {}) is attribute {} version {}, which affix {} already is - the affix is "
			               "not loaded; a copy naming it reads plain",
			               affix.internal_name, affix.id, affix.attribute_id, affix.version, kept);
			return true;
		});
	}

	const affix_attribute_definition* item_service::attribute_of(int attribute_id) const
	{
		const auto found = m_affix_attributes.find(attribute_id);
		return found != m_affix_attributes.end() ? &found->second : nullptr;
	}

	game::affix_effect_row item_service::affix_effect_row_of(const effect_definition& effect)
	{
		return {.id = effect.id,
		        .kind = effect.kind,
		        .trigger = effect.trigger,
		        .value_min = effect.value_min,
		        .value_max = effect.value_max,
		        .status_effect_id = effect.status_effect_id,
		        .lifetime_seconds = effect.lifetime_seconds};
	}

	void item_service::check_affix_effects()
	{
		// F.9, G.8: an affix acts through its own item_effects rows - each present, of an affix kind, on that kind's
		// trigger and classes, within the kind's bounds, named by no item type and by no other affix; no two of one
		// kind, at most one on_attack.
		std::unordered_set<int> slotted;
		for (const auto& [item_id, item] : m_definitions)
		{
			slotted.insert(item.effect_ids.begin(), item.effect_ids.end());
		}
		std::unordered_map<int, int> owner_of; // effect id -> the lowest affix id naming it
		for (const auto& [affix_id, affix] : m_affixes)
		{
			for (const int effect_id : affix.effect_ids)
			{
				if (effect_id != game::no_item_effect)
				{
					int& owner = owner_of.try_emplace(effect_id, affix_id).first->second;
					owner = std::min(owner, affix_id);
				}
			}
		}
		std::erase_if(m_affixes, [this, &slotted, &owner_of](const auto& held)
		{
			const affix_definition& affix = held.second;
			// the shared rules, so the login server's doll tint drops exactly what the world drops
			std::vector<game::affix_effect_view> views;
			for (const int effect_id : affix.effect_ids)
			{
				if (effect_id == game::no_item_effect)
				{
					continue;
				}
				const effect_definition* effect = effect_of(effect_id);
				views.push_back({.effect_id = effect_id,
				                 .row = effect != nullptr ? std::optional(affix_effect_row_of(*effect)) : std::nullopt,
				                 .claims = {.slotted_by_item = slotted.contains(effect_id),
				                            .owner_affix_id = owner_of.at(effect_id)}});
			}
			const std::string fault = game::affix_serving_fault(affix, views);
			if (fault.empty())
			{
				return false;
			}
			m_report.fault("affixes: {} - the affix is not loaded; a copy naming it reads plain", fault);
			return true;
		});
		// G.7: what admission reads, from the rows that serve (the login side derives it from the same views)
		for (auto& [affix_id, affix] : m_affixes)
		{
			affix.needs_hit_location = std::ranges::any_of(affix_effects(affix_id), [](const effect_definition* effect)
			                                               { return game::effect_needs_hit_location(effect->kind); });
		}
	}

	std::vector<const effect_definition*> item_service::copy_effects(const item_definition& def, int affix_id) const
	{
		std::vector<const effect_definition*> effects;
		for (const int effect_id : def.effect_ids)
		{
			if (const effect_definition* effect = effect_of(effect_id))
			{
				effects.push_back(effect);
			}
		}
		const std::vector<const effect_definition*> own = affix_effects(affix_id);
		effects.insert(effects.end(), own.begin(), own.end());
		return effects;
	}

	std::vector<const effect_definition*> item_service::affix_effects(int affix_id) const
	{
		std::vector<const effect_definition*> effects;
		const affix_definition* affix = affix_of(affix_id);
		if (affix == nullptr)
		{
			return effects;
		}
		for (const int effect_id : affix->effect_ids)
		{
			if (const effect_definition* effect = effect_of(effect_id))
			{
				effects.push_back(effect); // G.8: each of the affix's own rows, in slot order
			}
		}
		return effects;
	}

	int item_service::copy_max_durability(const item_definition& def, int affix_id) const
	{
		std::vector<game::carried_effect> carried;
		for (const effect_definition* effect : copy_effects(def, affix_id))
		{
			carried.push_back({.kind = effect->kind, .value = effect->value_min});
		}
		return game::copy_max_durability(def.base_max_durability, carried); // the rule the items cache uses too
	}

	void item_service::check_affix_stores()
	{
		// An entry whose affix did not load rolls nothing; dropped, so a store never yields an unloaded affix.
		for (auto& [store_id, store] : m_affix_stores)
		{
			std::erase_if(store.entries, [this, &store](const affix_store_entry& entry)
			{
				if (m_affixes.contains(entry.affix_id))
				{
					return false;
				}
				m_report.fault("affix_store_entries: store '{}' (id {}) names affix {}, which is not loaded - dropped",
				               store.internal_name, store.id, entry.affix_id);
				return true;
			});
			for (affix_store_entry& entry : store.entries)
			{
				entry.multiplier_pct = m_affixes.at(entry.affix_id).price_multiplier_pct;
			}
		}
		// An item's store: it must exist, the item must be affixable, and some entry must admit the item. A store is
		// shared, so it is never trimmed per item: the roll and /createitem filter its entries by the item's class.
		for (auto& [item_id, item] : m_definitions)
		{
			if (item.affix_store_id == 0)
			{
				continue;
			}
			const auto store = m_affix_stores.find(item.affix_store_id);
			const game::affix_item_class item_class = affix_class_of(item);
			if (store == m_affix_stores.end() || item_class == game::affix_item_class::none)
			{
				m_report.fault("items: '{}' (id {}) names affix store {}, which {} - it rolls nothing", item.item_name,
				               item_id, item.affix_store_id,
				               store == m_affix_stores.end() ? "does not exist"
				                                             : "an item that is not a weapon, armor or shield may not use");
				item.affix_store_id = 0;
				continue;
			}
			const bool admits_any = std::ranges::any_of(store->second.entries, [this, &item](const affix_store_entry& entry)
			                                            { return affix_admits_item(m_affixes.at(entry.affix_id), item); });
			if (!admits_any)
			{
				m_report.fault("items: '{}' (id {}) uses affix store '{}' (id {}), which offers nothing its class may "
				               "carry - it rolls nothing",
				               item.item_name, item_id, store->second.internal_name, store->second.id);
			}
		}
	}

	const affix_definition* item_service::affix_of(int affix_id) const
	{
		const auto found = m_affixes.find(affix_id);
		return found != m_affixes.end() ? &found->second : nullptr;
	}

	const affix_store_definition* item_service::affix_store_of(int store_id) const
	{
		const auto found = m_affix_stores.find(store_id);
		return found != m_affix_stores.end() ? &found->second : nullptr;
	}

	const affix_definition* item_service::affix_by_ref(std::string_view ref) const
	{
		if (ref.empty())
		{
			return nullptr;
		}
		if (std::ranges::all_of(ref, [](char c) { return c >= '0' && c <= '9'; }))
		{
			int id = 0;
			for (const char digit : ref)
			{
				constexpr int decimal_base = 10;
				id = id * decimal_base + (digit - '0');
				if (id > game::affix_id_max)
				{
					return nullptr;
				}
			}
			return affix_of(id);
		}
		for (const auto& [affix_id, affix] : m_affixes)
		{
			if (affix.internal_name == ref)
			{
				return &affix;
			}
		}
		// #5: an attribute's name is its lowest loaded version
		const auto named = std::ranges::find_if(m_affix_attributes, [ref](const auto& held)
		                                        { return held.second.internal_name == ref; });
		if (named == m_affix_attributes.end())
		{
			return nullptr;
		}
		const affix_definition* lowest = nullptr;
		for (const auto& [affix_id, affix] : m_affixes)
		{
			if (affix.attribute_id == named->first && (lowest == nullptr || affix.version < lowest->version))
			{
				lowest = &affix;
			}
		}
		return lowest;
	}

	game::affix_item_class item_service::affix_class_of(const item_definition& item)
	{
		return game::affix_item_class_of(item.item_type, item.item_sub_type, item.equip_position, item.max_stack,
		                                 item.ammo_sub_type);
	}

	bool item_service::affix_admits_item(const affix_definition& affix, const item_definition& item)
	{
		return game::affix_admits_piece(affix, affix_class_of(item),
		                                game::has_armor_hit_location(item.equip_position, item.item_sub_type));
	}

	std::size_t item_service::sync_affix_rows(const std::unordered_set<int>& present)
	{
		std::vector<int> gone;
		for (const int affix_id : m_affix_rows)
		{
			if (!present.contains(affix_id))
			{
				gone.push_back(affix_id);
			}
		}
		for (const int affix_id : gone)
		{
			forget_affix(affix_id);
		}
		m_affix_rows = present; // a row added since the load counts as faulted until the items group reloads
		std::erase_if(m_affix_row_attributes, [&present](const auto& held) { return !present.contains(held.first); });
		m_affix_ids_read = true; // a trusted check's read
		return gone.size();
	}

	void item_service::forget_affix(int affix_id)
	{
		m_affix_rows.erase(affix_id);
		m_affix_row_attributes.erase(affix_id);
		m_affixes.erase(affix_id);
		for (auto& [store_id, store] : m_affix_stores)
		{
			std::erase_if(store.entries, [affix_id](const affix_store_entry& entry) { return entry.affix_id == affix_id; });
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void item_service::self_test_define_affix(affix_definition affix)
	{
		const int id = affix.id;
		m_affix_rows.insert(id);
		m_affix_row_attributes.insert_or_assign(id, affix.attribute_id);
		m_affixes.insert_or_assign(id, std::move(affix));
	}

	void item_service::self_test_fault_affix(int affix_id)
	{
		m_affixes.erase(affix_id);
	}

	void item_service::self_test_define_attribute(affix_attribute_definition attribute)
	{
		const int id = attribute.id;
		m_affix_attributes.insert_or_assign(id, std::move(attribute));
	}

	void item_service::self_test_define_affix_store(affix_store_definition store)
	{
		const int id = store.id;
		for (affix_store_entry& entry : store.entries)
		{
			const affix_definition* affix = affix_of(entry.affix_id);
			entry.multiplier_pct = affix != nullptr ? affix->price_multiplier_pct : game::percent_whole;
		}
		m_affix_stores.insert_or_assign(id, std::move(store));
	}

	bool item_service::self_test_affix_faults()
	{
		hb::shared::util::self_test_checks check;
		const auto weapon = static_cast<int>(game::affix_item_class::weapon);
		const auto ranged = static_cast<int>(game::affix_item_class::ranged);
		const auto armor = static_cast<int>(game::affix_item_class::armor);
		const auto on_equip = static_cast<int>(game::effect_trigger::on_equip);
		const auto on_attack = static_cast<int>(game::effect_trigger::on_attack);
		affix_definition sharp;
		sharp.id = 1;
		sharp.internal_name = "sharp";
		sharp.attribute_id = 1;
		sharp.version = game::affix_version_first;
		sharp.affix_kind = game::affix_kind_first;
		sharp.item_classes = weapon;
		sharp.effect_ids[0] = 1;
		const game::affix_effect_row damage{.id = 1,
		                                    .kind = static_cast<int>(game::item_effect::weapon_damage_bonus),
		                                    .trigger = on_equip,
		                                    .value_min = 2,
		                                    .value_max = 2};
		check(game::affix_fault(sharp).empty() && game::affix_effect_fault(sharp, damage).empty(),
		      "affix faults: a well-formed weapon affix over its damage effect loads");

		game::affix_effect_row wrong_trigger = damage;
		wrong_trigger.trigger = on_attack;
		check(!game::affix_effect_fault(sharp, wrong_trigger).empty(),
		      "affix faults: an effect on another kind's trigger is refused");
		affix_definition wrong_class = sharp;
		wrong_class.item_classes = weapon | armor;
		check(!game::affix_effect_fault(wrong_class, damage).empty(),
		      "affix faults: a weapon-only kind admitting armor is refused");
		game::affix_effect_row use_kind = damage;
		use_kind.kind = static_cast<int>(game::item_effect::heal);
		check(!game::affix_effect_fault(sharp, use_kind).empty(), "affix faults: an on-use kind is no affix kind");
		affix_definition big_id = sharp;
		big_id.id = game::affix_id_max + 1;
		affix_definition no_effect = sharp;
		no_effect.effect_ids[0] = 0;
		check(!game::affix_fault(big_id).empty() && !game::affix_fault(no_effect).empty(),
		      "affix faults: an id past the wire's u16, or an affix naming no effect, is refused");
		// G.8: slots fill from 1, and one effect id sits in one slot
		affix_definition gap = sharp;
		gap.effect_ids[2] = 2;
		affix_definition twice = sharp;
		twice.effect_ids[1] = sharp.effect_ids[0];
		affix_definition two_slots = sharp;
		two_slots.effect_ids[1] = 2;
		check(!game::affix_fault(gap).empty() && !game::affix_fault(twice).empty() &&
		          game::affix_fault(two_slots).empty(),
		      "affix faults: a slot set after an empty one, or one effect in two slots, is refused; two filled slots "
		      "load");

		// F.9 Poisonous: status_effect_id, lifetime_seconds the duration, value_min..value_max the tick
		const game::affix_effect_row poison{.kind = static_cast<int>(game::item_effect::poison_on_hit),
		                                    .trigger = on_attack,
		                                    .value_min = 1,
		                                    .value_max = 3,
		                                    .status_effect_id = 6,
		                                    .lifetime_seconds = 7};
		check(game::affix_effect_fault(sharp, poison).empty(), "affix faults: a well-formed poison effect loads");
		game::affix_effect_row no_status = poison;
		no_status.status_effect_id = 0;
		check(!game::affix_effect_fault(sharp, no_status).empty(), "affix faults: a poison naming no status is refused");
		game::affix_effect_row crossed = poison;
		crossed.value_min = 4;
		crossed.value_max = 3;
		check(!game::affix_effect_fault(sharp, crossed).empty(), "affix faults: a tick min above the tick max is refused");
		game::affix_effect_row no_expiry = poison;
		no_expiry.lifetime_seconds = 0;
		game::affix_effect_row long_seconds = poison;
		long_seconds.lifetime_seconds = game::poison_seconds_max + 1;
		check(game::affix_effect_fault(sharp, no_expiry).empty() &&
		          !game::affix_effect_fault(sharp, long_seconds).empty(),
		      "affix faults: a poison with no lifetime (G.5: no expiry) loads; one past the int milliseconds is refused");

		// G.8 over all of an affix's rows: two of one kind, or two on_attack effects, are refused
		game::affix_effect_row durable{.id = 2,
		                               .kind = static_cast<int>(game::item_effect::durability_percent),
		                               .trigger = on_equip,
		                               .value_min = 7,
		                               .value_max = 7};
		game::affix_effect_row second_damage = damage;
		second_damage.id = 3;
		game::affix_effect_row second_poison = poison;
		second_poison.kind = static_cast<int>(game::item_effect::cast_on_attack);
		check(game::affix_effects_fault(sharp, std::array{damage, durable}).empty() &&
		          !game::affix_effects_fault(sharp, std::array{damage, second_damage}).empty() &&
		          !game::affix_effects_fault(sharp, std::array{poison, second_poison}).empty(),
		      "affix faults: two effects of different kinds load; two of one kind, or two on_attack, are refused");

		game::affix_effect_row agile{.kind = static_cast<int>(game::item_effect::attack_speed_percent),
		                             .trigger = on_equip,
		                             .value_min = game::affix_haste_max + 1,
		                             .value_max = game::affix_haste_max + 1};
		game::affix_effect_row agile_top = agile;
		agile_top.value_min = game::affix_haste_max;
		agile_top.value_max = game::affix_haste_max;
		check(!game::affix_effect_fault(sharp, agile).empty() && game::affix_effect_fault(sharp, agile_top).empty(),
		      "affix faults: a haste of 100% or more is refused, the highest below it loads");
		const game::affix_effect_row critical{.kind = static_cast<int>(game::item_effect::critical_strike_capacity),
		                                      .trigger = on_equip};
		// G.6, G.7: sides per die from 1; location absorb from 1 to its cap; location absorb on armor only
		const game::affix_effect_row dice{.kind = static_cast<int>(game::item_effect::weapon_damage_dice_sides),
		                                  .trigger = on_equip,
		                                  .value_min = 1,
		                                  .value_max = 1};
		affix_definition plate = sharp;
		plate.item_classes = armor;
		game::affix_effect_row absorb{.kind = static_cast<int>(game::item_effect::physical_absorb_location),
		                              .trigger = on_equip,
		                              .value_min = game::location_absorb_cap,
		                              .value_max = game::location_absorb_cap};
		game::affix_effect_row over_absorb = absorb;
		over_absorb.value_min = game::location_absorb_cap + 1;
		check(game::affix_effect_fault(sharp, dice).empty() && game::affix_effect_fault(plate, absorb).empty() &&
		          !game::affix_effect_fault(plate, over_absorb).empty() && !game::affix_effect_fault(sharp, absorb).empty(),
		      "affix faults: dice sides load on a weapon; location absorb loads on armor up to its cap, never past it or "
		      "on a weapon");
		check(!game::affix_effect_fault(sharp, critical).empty(), "affix faults: a Critical granting no strike is refused");

		// E.2 (user, 2026-11-03): a weapon naming an ammo sub-type is ranged; Poisonous is melee only
		constexpr int arrows = 1; // any ammo sub-type
		constexpr int no_ammo = 0;
		constexpr int one = 1;    // max_stack: not stacking
		constexpr int any_sub_type = 0;
		constexpr int any_position = 0;
		const int weapon_type = static_cast<int>(game::item_type::weapon);
		check(game::affix_item_class_of(weapon_type, any_sub_type, any_position, one, arrows) ==
		              game::affix_item_class::ranged &&
		          game::affix_item_class_of(weapon_type, any_sub_type, any_position, one, no_ammo) ==
		              game::affix_item_class::weapon,
		      "affix classes: a bow (a weapon naming an ammo sub-type) is ranged, any other weapon melee");
		affix_definition both_weapons = sharp;
		both_weapons.item_classes = weapon | ranged;
		check(game::affix_effect_fault(both_weapons, damage).empty() &&
		          !game::affix_effect_fault(both_weapons, poison).empty(),
		      "affix classes: a damage affix may admit melee and ranged weapons; a Poisonous one admitting ranged is "
		      "refused");

		// HB-0846 H.3, H.4.6: kinds 43-46, the boots class and a version's own narrowing of its attribute's classes
		const auto boots = static_cast<int>(game::affix_item_class::boots);
		const auto shield_bit = static_cast<int>(game::affix_item_class::shield);
		const int armor_and_shield = armor | shield_bit;
		const int all_wearable = armor_and_shield | boots;
		constexpr int test_effect_id = 9;
		constexpr int converting_v7 = 7;      // the top Mana Converting version
		constexpr int converting_most = 100;  // a whole blow
		constexpr int recovery_v1 = 7;        // one recovery step is 7%
		constexpr int recovery_v2 = 14;
		constexpr int recovery_v3 = 21;       // the per-piece cap
		constexpr int no_value = 0;
		constexpr int past_whole = converting_most + 1;
		constexpr int health_recovery_attribute_id = 11;
		// the sql contract's numbers, held here so a drift on either side fails a test
		constexpr int contract_class_set = 31;
		constexpr int contract_last_kind = 58; // HB-0488 / HB-0776: agility_bonus
		const auto converting_kind = static_cast<int>(game::item_effect::damage_to_mana);
		const auto health_kind = static_cast<int>(game::item_effect::health_recovery_percent);
		const auto mana_kind = static_cast<int>(game::item_effect::mana_recovery_percent);
		const auto stamina_kind = static_cast<int>(game::item_effect::stamina_recovery_percent);
		const auto recovery_row = [&](int kind, int value, int trigger)
		{
			return game::affix_effect_row{.id = test_effect_id, .kind = kind, .trigger = trigger, .value_min = value, .value_max = value};
		};
		affix_definition wearable = sharp;
		wearable.item_classes = all_wearable;
		affix_definition no_boots = sharp;
		no_boots.item_classes = armor_and_shield;
		affix_definition on_weapon = sharp;
		check(game::affix_effect_fault(wearable, recovery_row(converting_kind, converting_v7, on_equip)).empty() &&
		          game::affix_effect_fault(wearable, recovery_row(health_kind, recovery_v1, on_equip)).empty() &&
		          game::affix_effect_fault(wearable, recovery_row(mana_kind, recovery_v3, on_equip)).empty() &&
		          game::affix_effect_fault(no_boots, recovery_row(stamina_kind, recovery_v2, on_equip)).empty() &&
		          !game::affix_effect_fault(on_weapon, recovery_row(converting_kind, converting_v7, on_equip)).empty() &&
		          !game::affix_effect_fault(wearable, recovery_row(health_kind, recovery_v1, on_attack)).empty(),
		      "affix kinds 43-46: Mana Converting and the recoveries load on armor, shield and boots, refuse a weapon, "
		      "and fire on equip only");
		check(!game::affix_effect_fault(wearable, recovery_row(converting_kind, no_value, on_equip)).empty() &&
		          !game::affix_effect_fault(wearable, recovery_row(converting_kind, past_whole, on_equip)).empty() &&
		          game::affix_effect_fault(wearable, recovery_row(converting_kind, converting_most, on_equip)).empty() &&
		          !game::affix_effect_fault(wearable, recovery_row(mana_kind, no_value, on_equip)).empty(),
		      "affix kinds 43-46: a converting percent of 0 or over 100, and a recovery of 0, are refused");
		affix_attribute_definition recovery_attribute{.id = health_recovery_attribute_id,
		                                              .internal_name = "health_recovery",
		                                              .affix_kind = static_cast<int>(game::affix_kind::suffix),
		                                              .item_classes = all_wearable};
		affix_definition inherits = sharp;
		inherits.attribute_id = recovery_attribute.id;
		affix_definition narrows = inherits;
		narrows.own_item_classes = armor_and_shield;
		affix_definition outside = inherits;
		outside.own_item_classes = weapon;
		affix_definition empty_set = inherits;
		empty_set.own_item_classes = no_value;
		game::attach_affix_attribute(inherits, recovery_attribute);
		game::attach_affix_attribute(narrows, recovery_attribute);
		check(inherits.item_classes == all_wearable && narrows.item_classes == armor_and_shield &&
		          game::affix_classes_fault(inherits, recovery_attribute).empty() &&
		          game::affix_classes_fault(narrows, recovery_attribute).empty() &&
		          !game::affix_classes_fault(outside, recovery_attribute).empty() &&
		          !game::affix_classes_fault(empty_set, recovery_attribute).empty(),
		      "affix classes (H.3.3): a NULL own set inherits the attribute's; a narrowing keeps its subset; a set "
		      "outside the attribute's, or empty, is refused");
		check(game::affix_admits_piece(inherits, game::affix_item_class::boots, false) &&
		          !game::affix_admits_piece(narrows, game::affix_item_class::boots, false) &&
		          game::affix_admits_piece(narrows, game::affix_item_class::armor, false) &&
		          game::affix_admits_piece(narrows, game::affix_item_class::shield, false),
		      "affix classes (H.3.3): a version narrowed off boots refuses boots and still admits armor and a shield");
		constexpr int boots_sub_type = static_cast<int>(game::item_sub_type::boots);
		constexpr int shoes_sub_type = static_cast<int>(game::item_sub_type::shoes);
		constexpr int cape_sub_type = static_cast<int>(game::item_sub_type::cape);
		const int clothing_type = static_cast<int>(game::item_type::clothing);
		const int armor_type = static_cast<int>(game::item_type::armor);
		const int feet = static_cast<int>(game::equip_position::feet);
		const int back = static_cast<int>(game::equip_position::back);
		check(game::affix_item_class_of(clothing_type, boots_sub_type, feet, one, no_ammo) ==
		              game::affix_item_class::boots &&
		          game::affix_item_class_of(armor_type, boots_sub_type, feet, one, no_ammo) ==
		              game::affix_item_class::boots &&
		          game::affix_item_class_of(clothing_type, shoes_sub_type, feet, one, no_ammo) ==
		              game::affix_item_class::none &&
		          game::affix_item_class_of(clothing_type, cape_sub_type, back, one, no_ammo) ==
		              game::affix_item_class::none &&
		          game::affix_item_class_all == contract_class_set && !game::affix_tints(game::affix_item_class::boots) &&
		          static_cast<int>(game::item_effect_last) == contract_last_kind,
		      "affix classes (H.3.2): boots (sub-type 31) are their own class whatever the item type, shoes and capes "
		      "stay unaffixable, the class set is 31, boots take no tint, and the last effect kind is 46");
		check(!game::item_effect_key(game::item_effect::damage_to_mana).empty() &&
		          game::item_effect_key(game::item_effect::health_recovery_percent) == "health_recovery_percent" &&
		          game::item_effect_key(game::item_effect::mana_recovery_percent) == "mana_recovery_percent" &&
		          game::item_effect_key(game::item_effect::stamina_recovery_percent) == "stamina_recovery_percent" &&
		          game::item_effect_key(game::item_effect::damage_to_mana) == "damage_to_mana" &&
		          game::item_effect_of_key("stamina_recovery_percent") == game::item_effect::stamina_recovery_percent,
		      "affix kinds 43-46: every kind has its localization key, and the key finds the kind");

		// F.9 dedicated rows: an affix's effect named by an item type, or by a second affix, is refused
		constexpr int dedicated_effect = 1;
		constexpr int shared_effect = 2;
		constexpr int slotted_effect = 3;
		item_service owned;
		for (const int effect_id : {dedicated_effect, shared_effect, slotted_effect})
		{
			owned.self_test_define_effect({.id = effect_id,
			                               .kind = static_cast<int>(game::item_effect::weapon_damage_bonus),
			                               .trigger = on_equip,
			                               .value_min = 2,
			                               .value_max = 2});
		}
		item_definition slotted_blade;
		slotted_blade.id = 1;
		slotted_blade.item_name = "slotted_blade";
		slotted_blade.item_type = weapon_type;
		slotted_blade.effect_ids[0] = slotted_effect;
		owned.self_test_define(slotted_blade);
		const auto affix_on = [&sharp](int affix_id, int effect_id)
		{
			affix_definition affix = sharp;
			affix.id = affix_id;
			affix.effect_ids[0] = effect_id;
			return affix;
		};
		owned.self_test_define_affix(affix_on(1, dedicated_effect));
		owned.self_test_define_affix(affix_on(2, shared_effect));
		owned.self_test_define_affix(affix_on(3, shared_effect));
		owned.self_test_define_affix(affix_on(4, slotted_effect));
		owned.self_test_define_affix(affix_on(5, 99)); // an effect that is not loaded
		owned.check_affix_effects();
		check(owned.affix_of(1) != nullptr && owned.affix_of(2) != nullptr && owned.affix_of(3) == nullptr &&
		          owned.affix_of(4) == nullptr && owned.affix_of(5) == nullptr && owned.report().faults().size() == 3,
		      "affix effects: an affix keeps its own effect row; a second affix on it, an effect an item type slots and "
		      "a missing effect are each a fault");
		check(owned.copy_effects(slotted_blade, 1).size() == 2 && owned.copy_effects(slotted_blade, 0).size() == 1 &&
		          owned.copy_effects(slotted_blade, 1).back()->id == dedicated_effect,
		      "affix effects: a copy carries its type's slots, then its affix's own row");

		// G.8: an affix acts through up to four rows; a kind twice, or a row a lower affix already owns, is refused
		constexpr int ancient_bonus_effect = 21;
		constexpr int ancient_dice_effect = 22;
		constexpr int twin_first_effect = 23;
		constexpr int twin_second_effect = 24;
		constexpr int ancient_affix = 11;
		constexpr int twin_affix = 12;
		constexpr int borrower_affix = 13;
		constexpr int dice_sides = 2;
		item_service multi;
		for (const int effect_id : {ancient_bonus_effect, twin_first_effect, twin_second_effect})
		{
			multi.self_test_define_effect({.id = effect_id,
			                               .kind = static_cast<int>(game::item_effect::weapon_damage_bonus),
			                               .trigger = on_equip,
			                               .value_min = 2,
			                               .value_max = 2});
		}
		constexpr game::item_effect dice_kind = game::item_effect::weapon_damage_dice_sides;
		multi.self_test_define_effect({.id = ancient_dice_effect,
		                               .kind = static_cast<int>(dice_kind),
		                               .trigger = static_cast<int>(game::affix_trigger_of(dice_kind)),
		                               .value_min = dice_sides,
		                               .value_max = dice_sides});
		multi.self_test_define(slotted_blade);
		affix_definition ancient = affix_on(ancient_affix, ancient_bonus_effect);
		ancient.effect_ids[1] = ancient_dice_effect;
		affix_definition twin = affix_on(twin_affix, twin_first_effect);
		twin.effect_ids[1] = twin_second_effect;
		affix_definition borrower = affix_on(borrower_affix, ancient_dice_effect);
		multi.self_test_define_affix(ancient);
		multi.self_test_define_affix(twin);
		multi.self_test_define_affix(borrower);
		multi.check_affix_effects();
		const std::vector<const effect_definition*> ancient_effects = multi.copy_effects(slotted_blade, ancient_affix);
		check(multi.affix_of(ancient_affix) != nullptr && multi.affix_of(twin_affix) == nullptr &&
		          multi.affix_of(borrower_affix) == nullptr && multi.report().faults().size() == 2 &&
		          multi.affix_effects(ancient_affix).size() == 2 && ancient_effects.size() == 2 &&
		          ancient_effects[0]->id == ancient_bonus_effect && ancient_effects[1]->id == ancient_dice_effect,
		      "affix effects (G.8): a two-row affix serves both rows in slot order; two rows of one kind, or a row a "
		      "lower affix owns, is a fault");

		// G.7: Absorption acts where a blow lands, so it goes on a chestplate but never on a cape
		constexpr int absorption_effect = 31;
		constexpr int absorption_affix = 21;
		constexpr int absorption_value = 30;
		constexpr game::item_effect absorb_kind = game::item_effect::physical_absorb_location;
		item_service located;
		located.self_test_define_effect({.id = absorption_effect,
		                                 .kind = static_cast<int>(absorb_kind),
		                                 .trigger = static_cast<int>(game::affix_trigger_of(absorb_kind)),
		                                 .value_min = absorption_value,
		                                 .value_max = absorption_value});
		affix_definition absorption = affix_on(absorption_affix, absorption_effect);
		absorption.item_classes = armor;
		located.self_test_define_affix(absorption);
		located.check_affix_effects();
		item_definition chestplate;
		chestplate.item_type = static_cast<int>(game::item_type::armor);
		chestplate.equip_position = static_cast<int>(game::equip_position::body);
		chestplate.max_stack = 1;
		item_definition cape = chestplate;
		cape.equip_position = static_cast<int>(game::equip_position::back);
		const affix_definition* served = located.affix_of(absorption_affix);
		affix_definition located_free = absorption; // the same classes, no row that needs a location
		located_free.needs_hit_location = false;
		check(served != nullptr && served->needs_hit_location && item_service::affix_admits_item(*served, chestplate) &&
		          !item_service::affix_admits_item(*served, cape) && item_service::affix_admits_item(located_free, cape) &&
		          affix_class_of(cape) == game::affix_item_class::armor,
		      "affix admission (G.7): Absorption is admitted on a chestplate and refused on a cape, which an affix "
		      "needing no location still takes");

		// #2: an affix names an attribute and a version; the attribute brings the kind, classes and tint
		affix_definition no_attribute = sharp;
		no_attribute.attribute_id = 0;
		affix_definition no_version = sharp;
		no_version.version = 0;
		affix_definition past_version = sharp;
		past_version.version = game::affix_version_max + 1;
		check(!game::affix_fault(no_attribute).empty() && !game::affix_fault(no_version).empty() &&
		          !game::affix_fault(past_version).empty(),
		      "affix faults (#2): an affix naming no attribute, or a version outside 1-255, is refused");
		constexpr int sharp_attribute_id = 1;
		constexpr int sharp_tint = 26;
		const affix_attribute_definition sharp_attribute{.id = sharp_attribute_id,
		                                                 .internal_name = "sharp",
		                                                 .affix_kind = game::affix_kind_first,
		                                                 .item_classes = weapon,
		                                                 .color_id = sharp_tint};
		affix_attribute_definition bad_kind = sharp_attribute;
		bad_kind.affix_kind = game::affix_kind_last + 1;
		affix_attribute_definition bad_classes = sharp_attribute;
		bad_classes.item_classes = 0;
		affix_attribute_definition nameless = sharp_attribute;
		nameless.internal_name.clear();
		affix_definition attached;
		game::attach_affix_attribute(attached, sharp_attribute);
		check(game::affix_attribute_fault(sharp_attribute).empty() && !game::affix_attribute_fault(bad_kind).empty() &&
		          !game::affix_attribute_fault(bad_classes).empty() && !game::affix_attribute_fault(nameless).empty() &&
		          attached.affix_kind == sharp_attribute.affix_kind && attached.item_classes == weapon &&
		          attached.color_id == sharp_tint,
		      "affix faults (#2): an attribute needs a name, a kind and classes; attaching copies its kind, classes and "
		      "tint");

		// #2 one row per attribute and version; #5 --affix by an attribute's name is its lowest loaded version
		constexpr int sharp_v2_id = 30;
		constexpr int sharp_v1_id = 31;
		constexpr int sharp_v1_twin_id = 32;
		constexpr int second_version = 2;
		item_service versions;
		versions.self_test_define_attribute(sharp_attribute);
		affix_definition sharp_v2 = sharp;
		sharp_v2.id = sharp_v2_id;
		sharp_v2.internal_name = "sharp_v2";
		sharp_v2.version = second_version;
		affix_definition sharp_v1 = sharp;
		sharp_v1.id = sharp_v1_id;
		sharp_v1.internal_name = "sharp_v1";
		affix_definition sharp_v1_twin = sharp_v1;
		sharp_v1_twin.id = sharp_v1_twin_id;
		sharp_v1_twin.internal_name = "sharp_v1_twin";
		versions.self_test_define_affix(sharp_v2);
		versions.self_test_define_affix(sharp_v1);
		versions.self_test_define_affix(sharp_v1_twin);
		versions.check_affix_versions();
		const affix_definition* by_attribute = versions.affix_by_ref("sharp");
		const affix_definition* by_version = versions.affix_by_ref("sharp_v2");
		const affix_definition* by_id = versions.affix_by_ref("30");
		check(versions.affix_of(sharp_v1_id) != nullptr && versions.affix_of(sharp_v1_twin_id) == nullptr &&
		          versions.report().faults().size() == 1,
		      "affix versions (#2): a second affix of one attribute and version is a fault, the lowest id kept");
		check(by_attribute != nullptr && by_attribute->id == sharp_v1_id && by_version != nullptr &&
		          by_version->id == sharp_v2_id && by_id != nullptr && by_id->id == sharp_v2_id &&
		          versions.affix_by_ref("dull") == nullptr,
		      "affix ref (#5): 'sharp' is its lowest version, 'sharp_v2' and '30' name that row, an unknown name none");
		affix_attribute_definition digits = sharp_attribute;
		digits.internal_name = "12";
		check(!game::affix_attribute_fault(digits).empty() && !game::affix_name_clash_fault(sharp, true).empty() &&
		          game::affix_name_clash_fault(sharp_v1, false).empty(),
		      "affix ref (#5): an attribute named by digits, or an affix sharing an attribute's name, is refused");

		// A store shared by a blade and a bow is never trimmed per item: the blade still rolls Poisonous.
		constexpr int shared_store_id = 1;
		constexpr int bow_only_store_id = 2;
		constexpr int blade_item_id = 1;
		constexpr int bow_item_id = 2;
		constexpr int certain = game::affix_roll_chance_scale;
		item_service catalog;
		affix_definition melee_poison = sharp; // melee only, as Poisonous admits
		melee_poison.id = 3;
		melee_poison.internal_name = "poisonous";
		affix_definition any_weapon_sharp = both_weapons;
		catalog.self_test_define_affix(melee_poison);
		catalog.self_test_define_affix(any_weapon_sharp);
		catalog.self_test_define_affix_store({.id = shared_store_id,
		                                      .internal_name = "weapon_common",
		                                      .entries = {{.affix_id = melee_poison.id, .chance = certain},
		                                                  {.affix_id = any_weapon_sharp.id, .chance = certain}}});
		catalog.self_test_define_affix_store({.id = bow_only_store_id, .internal_name = "poison_only",
		                                      .entries = {{.affix_id = melee_poison.id, .chance = certain}}});
		item_definition blade;
		blade.id = blade_item_id;
		blade.item_name = "blade";
		blade.item_type = weapon_type;
		blade.affix_store_id = shared_store_id;
		item_definition bow = blade;
		bow.id = bow_item_id;
		bow.item_name = "bow";
		bow.ammo_sub_type = arrows;
		catalog.self_test_define(blade);
		catalog.self_test_define(bow);
		catalog.check_affix_stores();
		const bool shared_kept = catalog.affix_store_of(shared_store_id) != nullptr &&
		                         catalog.affix_store_of(shared_store_id)->entries.size() == 2 &&
		                         catalog.report().faults().empty();
		bow.affix_store_id = bow_only_store_id;
		catalog.self_test_define(bow);
		catalog.check_affix_stores();
		const bool bow_faulted = catalog.report().faults().size() == 1 &&
		                         catalog.affix_store_of(bow_only_store_id)->entries.size() == 1;
		check(shared_kept && bow_faulted,
		      "affix stores: a store shared by a blade and a bow keeps every entry (each roll filters by class); an item "
		      "whose store offers nothing its class may carry is a fault");
		return check.ok();
	}
#endif

} // namespace hb::server
