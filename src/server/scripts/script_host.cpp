#include "server/scripts/script_host.h"

#include "server/scripts/all_scripts.h"

#include "shared/util/log.h"

#include <exception>
#include <format>
#include <limits>
#include <random>
#include <utility>

namespace hb::server::scripts
{

	script_host::script_host(const creature_service& creatures, const item_service& items, const map_service& maps,
	                         const spell_service& spells, absent_reference_policy absent)
		: m_creatures_catalog(creatures), m_items_catalog(items), m_maps_catalog(maps), m_spells_catalog(spells)
	{
		register_all(m_registry);
		m_registry.set_absent_reference_policy(absent);
		// A new sequence every boot, as the creature rng has; a self-test seeds it.
		std::random_device entropy;
		const std::uint64_t high_word = entropy();
		m_roll.seed((high_word << std::numeric_limits<std::uint32_t>::digits) | entropy());
		link_all();
		build_world_tables();
		if (!m_registry.empty())
		{
			log::info("scripts: {} script(s) registered, {} map table(s), {} link fault(s)",
			          m_registry.entries().size(), m_maps.size(), m_registry.link_faults().size());
		}
	}

	void script_host::link_all()
	{
		// The spells first: a script naming one the catalog lacks is faulted, so the links below pass it over.
		m_registry.link_spells(m_spells_catalog);
		m_registry.link_maps(m_maps_catalog.loaded_maps());
		m_registry.link_items(m_items_catalog);
		m_registry.link_creatures(m_creatures_catalog);
	}

	void script_host::build_world_tables()
	{
		m_maps.clear();
		m_map_hooks = 0;
		m_world_table = hook_table(m_cost);
		for (world_script_entry* entry : m_registry.world_scripts())
		{
			const instance_key key{.durable_id = 0, .persisted = true};
			static_cast<void>(m_world_table.add_instance(*entry, key, saved_state_of(*entry, key)));
		}
		for (const map_identity& map : m_maps_catalog.loaded_maps())
		{
			map_script_entry* entry = m_registry.map_script_of(map.id);
			if (entry == nullptr)
			{
				continue;
			}
			const instance_key key{.durable_id = static_cast<std::uint64_t>(map.id), .persisted = true};
			hook_table table(m_cost);
			if (table.add_instance(*entry, key, saved_state_of(*entry, key)))
			{
				m_map_hooks |= table.subscribed();
				m_maps.emplace(map.id, std::move(table));
			}
		}
	}

	void script_host::set_state_source(script_state_source* source)
	{
		m_state = source;
		build_world_tables();
	}

	const nlohmann::json* script_host::saved_state_of(const script_entry& entry, const instance_key& key) const
	{
		if (m_state == nullptr || !key.persisted)
		{
			return nullptr;
		}
		return m_state->saved_state(entry, key.durable_id);
	}

	// --- creatures ---

	int script_host::eligible_weight(entity_modifier_entry& modifier, const creature_view& rolled, bool summon)
	{
		if (!modifier.active() || (summon && !modifier.flags().summon_use))
		{
			return 0;
		}
		try
		{
			const int weight = modifier.weight();
			return weight > 0 && modifier.accepts_spawn(rolled) ? weight : 0;
		}
		catch (const std::exception& error)
		{
			modifier.record_fault(std::format("its accepts_spawn or weight threw: {}", error.what()));
		}
		catch (...)
		{
			modifier.record_fault("its accepts_spawn or weight threw a non-standard exception");
		}
		return 0;
	}

	entity_modifier_id script_host::pick_modifier(const npc& rolled, const creature_template& tmpl, bool summon)
	{
		const std::span<entity_modifier_entry* const> modifiers = m_registry.modifiers_for(tmpl.id);
		if (m_modifier_chance_percent <= 0 || modifiers.empty())
		{
			return entity_modifier_id{};
		}
		// The world's chance first: a miss spawns plain, whatever the modifiers weigh (plan sect. 2c).
		if (m_roll.range(1, percent_whole) > m_modifier_chance_percent)
		{
			return entity_modifier_id{};
		}
		const creature_view view(rolled, &tmpl);
		m_pick_scratch.clear();
		int total = 0;
		for (entity_modifier_entry* modifier : modifiers)
		{
			const int weight = eligible_weight(*modifier, view, summon);
			if (weight > 0)
			{
				m_pick_scratch.push_back(weighted_modifier{.entry = modifier, .weight = weight});
				total += weight;
			}
		}
		if (m_pick_scratch.empty())
		{
			return entity_modifier_id{};
		}
		int ticket = m_roll.range(1, total);
		for (const weighted_modifier& candidate : m_pick_scratch)
		{
			ticket -= candidate.weight;
			if (ticket <= 0)
			{
				return static_cast<entity_modifier_id>(candidate.entry->id());
			}
		}
		return static_cast<entity_modifier_id>(m_pick_scratch.back().entry->id());
	}

	script_host::creature_set script_host::resolve_creature(const npc& creature) const
	{
		const auto usable = [](script_entry* entry) -> script_entry*
		{
			// A summon runs its type's scripts as the wild one does (HB-0455); the world keeps its owner and allies off
			// its prey list, so no script decides allegiance.
			return entry != nullptr && !entry->faulted() ? entry : nullptr;
		};
		creature_set set;
		if (const creature_links* links = m_registry.links_of(creature.creature_id))
		{
			set.entity = usable(links->entity);
			set.behavior = usable(links->behavior);
		}
		if (creature.modifier != entity_modifier_id{})
		{
			// Chosen at the roll with summon_use already asked, so only a fault takes it away here.
			script_entry* modifier =
				m_registry.find(script_type::entity_modifier, static_cast<std::uint16_t>(creature.modifier));
			set.modifier = modifier != nullptr && !modifier->faulted() ? modifier : nullptr;
		}
		return set;
	}

	void script_host::build_creature_table(npc& creature, const creature_set& set,
	                                       const std::unordered_map<const script_entry*, nlohmann::json>& carried)
	{
		creature.scripted = false;
		creature.boss_mode = false;
		if (set == creature_set{})
		{
			return;
		}
		const instance_key key{.durable_id = creature.entity.id(), .persisted = creature.is_persisted()};
		hook_table table(m_cost);
		bool boss_mode = false;
		for (script_entry* entry : {set.entity, set.modifier, set.behavior})
		{
			if (entry == nullptr)
			{
				continue;
			}
			const auto held = carried.find(entry);
			const nlohmann::json* state = held != carried.end() ? &held->second : saved_state_of(*entry, key);
			const bool built = table.add_instance(*entry, key, state);
			boss_mode = boss_mode || (built && entry != set.modifier && entry->flags().boss_mode);
		}
		if (table.empty())
		{
			return;
		}
		creature.scripted = true;
		creature.boss_mode = boss_mode;
		m_creatures.insert_or_assign(creature.entity.id(), std::move(table));
	}

	void script_host::build_creature(npc& placed, bool resumed)
	{
		if (resumed && m_state != nullptr)
		{
			placed.modifier = m_state->saved_modifier(placed.entity.id()).value_or(entity_modifier_id{});
		}
		const creature_set set = resolve_creature(placed);
		build_creature_table(placed, set, {});
		if (set.modifier == nullptr || resumed || !placed.is_persisted() || m_state == nullptr)
		{
			return;
		}
		const hook_table* table = creature_table(placed);
		if (table != nullptr && table->instance_of(*set.modifier) != nullptr)
		{
			m_state->modifier_assigned(*set.modifier, placed.entity.id());
		}
	}

	void script_host::destroy_creature(const npc& leaving)
	{
		if (leaving.scripted)
		{
			m_creatures.erase(leaving.entity.id());
		}
		if (m_text != nullptr)
		{
			m_text->creature_removed(leaving.entity.id());
		}
	}

	hook_table* script_host::creature_hooks(const npc& creature, hook_id id)
	{
		hook_table* table = creature_table(creature);
		return table != nullptr && (table->subscribed() & hook_bit(id)) != 0 ? table : nullptr;
	}

	hook_table* script_host::item_hooks(std::uint64_t item_key, hook_id id)
	{
		if ((m_item_hooks & hook_bit(id)) == 0)
		{
			return nullptr;
		}
		hook_table* table = item_table(item_key);
		return table != nullptr && (table->subscribed() & hook_bit(id)) != 0 ? table : nullptr;
	}

	std::optional<attack_list> script_host::declared_attacks(const npc& creature)
	{
		hook_table* table = creature_table(creature);
		if (table == nullptr)
		{
			return std::nullopt;
		}
		// Build order is entity, modifier, behavior: the first active entity or behavior script that declares wins.
		for (const script_instance& built : table->instances())
		{
			const script_type type = built.entry->type();
			const bool may_declare = type == script_type::entity || type == script_type::behavior;
			if (!may_declare || !built.entry->active())
			{
				continue;
			}
			const auto& declarer = static_cast<const creature_script_entry&>(*built.entry);
			if (!declarer.declares_attacks())
			{
				continue;
			}
			try
			{
				return declarer.attacks_of(*built.instance);
			}
			catch (const std::exception& error)
			{
				built.entry->record_fault(std::format("its attacks() threw: {}", error.what()));
			}
			catch (...)
			{
				built.entry->record_fault("its attacks() threw a non-standard exception");
			}
		}
		return std::nullopt;
	}

	hook_table* script_host::creature_table(const npc& creature)
	{
		if (!creature.scripted)
		{
			return nullptr;
		}
		const auto found = m_creatures.find(creature.entity.id());
		return found != m_creatures.end() ? &found->second : nullptr;
	}

	nlohmann::json script_host::guarded_save_state(script_entry& entry, const script& instance)
	{
		try
		{
			return instance.save_state();
		}
		catch (const std::exception& error)
		{
			entry.record_fault(std::format("its save_state threw: {}", error.what()));
		}
		catch (...)
		{
			entry.record_fault("its save_state threw a non-standard exception");
		}
		return nullptr;
	}

	std::size_t script_host::relink_creatures(std::vector<npc>& population)
	{
		m_registry.link_creatures(m_creatures_catalog);
		std::size_t rebuilt = 0;
		for (npc& creature : population)
		{
			// A modifier whose filter no longer offers this type leaves it.
			if (creature.modifier != entity_modifier_id{})
			{
				bool offered = false;
				for (const entity_modifier_entry* modifier : m_registry.modifiers_for(creature.creature_id))
				{
					offered = offered || modifier->id() == static_cast<std::uint16_t>(creature.modifier);
				}
				creature.modifier = offered ? creature.modifier : entity_modifier_id{};
			}
			const creature_set wanted = resolve_creature(creature);
			creature_set held;
			std::unordered_map<const script_entry*, nlohmann::json> carried;
			if (hook_table* table = creature_table(creature))
			{
				for (const script_instance& built : table->instances())
				{
					const bool modifier = built.entry->type() == script_type::entity_modifier;
					const bool entity = built.entry->type() == script_type::entity;
					(modifier ? held.modifier : entity ? held.entity : held.behavior) = built.entry;
				}
			}
			if (wanted == held)
			{
				continue;
			}
			if (hook_table* table = creature_table(creature))
			{
				for (const script_instance& built : table->instances())
				{
					// A script the creature no longer runs takes its subtitle line with it.
					const bool kept = built.entry == wanted.entity || built.entry == wanted.modifier ||
					                  built.entry == wanted.behavior;
					if (!kept && m_text != nullptr)
					{
						m_text->clear_subtitle(creature.entity.id(), *built.entry);
					}
					nlohmann::json state = guarded_save_state(*built.entry, *built.instance);
					if (!state.is_null())
					{
						carried.emplace(built.entry, std::move(state));
					}
				}
				m_creatures.erase(creature.entity.id());
			}
			build_creature_table(creature, wanted, carried);
			++rebuilt;
		}
		return rebuilt;
	}

	// --- items, maps and the world ---

	void script_host::build_item(std::uint64_t item_key, int item_id)
	{
		item_script_entry* entry = m_registry.item_script_of(item_id);
		if (entry == nullptr)
		{
			return;
		}
		const instance_key key{.durable_id = item_key, .persisted = true};
		hook_table table(m_cost);
		if (table.add_instance(*entry, key, saved_state_of(*entry, key)))
		{
			m_item_hooks |= table.subscribed();
			m_items.insert_or_assign(item_key, std::move(table));
		}
	}

	std::size_t script_host::relink_items(std::span<const live_item> held)
	{
		m_registry.link_items(m_items_catalog);
		std::size_t changed = 0;
		for (const live_item& item : held)
		{
			item_script_entry* wanted = m_registry.item_script_of(item.item_id);
			wanted = wanted != nullptr && !wanted->faulted() ? wanted : nullptr;
			const hook_table* table = item_table(item.item_key);
			const script_entry* built = table != nullptr && !table->instances().empty()
			                                ? table->instances().front().entry
			                                : nullptr;
			if (built == wanted)
			{
				continue;
			}
			destroy_item(item.item_key);
			build_item(item.item_key, item.item_id);
			++changed;
		}
		return changed;
	}

	void script_host::destroy_item(std::uint64_t item_key)
	{
		if (!m_items.empty())
		{
			m_items.erase(item_key);
		}
	}

	hook_table* script_host::item_table(std::uint64_t item_key)
	{
		if (m_items.empty())
		{
			return nullptr;
		}
		const auto found = m_items.find(item_key);
		return found != m_items.end() ? &found->second : nullptr;
	}

	hook_table* script_host::map_table(std::int64_t map_id)
	{
		if (m_maps.empty())
		{
			return nullptr;
		}
		const auto found = m_maps.find(map_id);
		return found != m_maps.end() ? &found->second : nullptr;
	}

	// --- state ---

	template <typename visitor_type>
	void script_host::for_each_table(const visitor_type& visit) const
	{
		visit(m_world_table);
		for (const auto& [map_id, table] : m_maps)
		{
			visit(table);
		}
		for (const auto& [guid, table] : m_creatures)
		{
			visit(table);
		}
		for (const auto& [item_key, table] : m_items)
		{
			visit(table);
		}
	}

	void script_host::for_each_instance(const instance_visitor& visit) const
	{
		for_each_table(
			[&visit](const hook_table& table)
			{
				for (const script_instance& built : table.instances())
				{
					visit(*built.entry, built.key, *built.instance);
				}
			});
	}

	void script_host::for_each_saved_state(const state_visitor& visit)
	{
		for_each_table(
			[&visit](const hook_table& table)
			{
				for (const script_instance& built : table.instances())
				{
					if (!built.key.persisted)
					{
						continue;
					}
					const nlohmann::json state = guarded_save_state(*built.entry, *built.instance);
					if (!state.is_null())
					{
						visit(*built.entry, built.key, state);
					}
				}
			});
	}

#ifdef DEF_CLAUDE_TESTING
	void script_host::self_test_replace_registry(script_registry registry)
	{
		m_creatures.clear();
		m_items.clear();
		m_item_hooks = 0;
		m_maps.clear();
		m_world_table = hook_table(m_cost);
		m_refused_answers = {};
		m_registry = std::move(registry);
		link_all();
		build_world_tables();
	}
#endif

} // namespace hb::server::scripts
