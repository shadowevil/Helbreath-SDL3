#include "server/scripts/script_registry.h"

#include "shared/util/log.h"

#include <algorithm>
#include <exception>
#include <format>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace hb::server::scripts
{

	void script_registry::add(std::unique_ptr<script_entry> entry)
	{
		if (entry == nullptr)
		{
			throw std::runtime_error("scripts: a register list added an empty entry");
		}
		if (entry->id() == 0)
		{
			throw std::runtime_error(std::format("scripts: '{}' is registered under id 0, which is every kind's none",
			                                     entry->file_stem()));
		}
		for (const std::unique_ptr<script_entry>& held : m_entries)
		{
			if (held->type() == entry->type() && (held->id() == entry->id() || held->name() == entry->name()))
			{
				throw std::runtime_error(std::format("scripts: '{}' (id {}) duplicates '{}' (id {}) - ids and names "
				                                     "are unique within a kind",
				                                     entry->file_stem(), entry->id(), held->file_stem(), held->id()));
			}
		}
		script_entry* const added = entry.get();
		bool typed = false;
		switch (added->type())
		{
		case script_type::entity:
		case script_type::behavior:
			if (auto* creature = dynamic_cast<creature_script_entry*>(added))
			{
				m_creature_scripts.push_back(creature);
				typed = true;
			}
			break;
		case script_type::entity_modifier:
			if (auto* modifier = dynamic_cast<entity_modifier_entry*>(added))
			{
				m_creature_scripts.push_back(modifier);
				typed = true;
			}
			break;
		case script_type::item:
			if (auto* item = dynamic_cast<item_script_entry*>(added))
			{
				m_item_scripts.push_back(item);
				typed = true;
			}
			break;
		case script_type::map:
			if (auto* map = dynamic_cast<map_script_entry*>(added))
			{
				m_map_scripts.push_back(map);
				typed = true;
			}
			break;
		case script_type::world:
			if (auto* world = dynamic_cast<world_script_entry*>(added))
			{
				m_world_scripts.push_back(world);
				typed = true;
			}
			break;
		}
		if (!typed)
		{
			throw std::runtime_error(std::format("scripts: '{}' is not an entry of its own kind", added->file_stem()));
		}
		m_entries.push_back(std::move(entry));
	}

	script_entry* script_registry::find(script_type type, std::uint16_t id) const
	{
		for (const std::unique_ptr<script_entry>& entry : m_entries)
		{
			if (entry->type() == type && entry->id() == id)
			{
				return entry.get();
			}
		}
		return nullptr;
	}

	template <typename entry_type, typename target_type>
	bool script_registry::ask_applies_to(entry_type& entry, const target_type& target)
	{
		try
		{
			return entry.applies_to(target);
		}
		catch (const std::exception& error)
		{
			entry.record_fault(std::format("its filter step threw: {}", error.what()));
		}
		catch (...)
		{
			entry.record_fault("its filter step threw a non-standard exception");
		}
		return false;
	}

	template <typename lookup>
	void script_registry::check_references(reference_kind kind, const lookup& internal_name_of)
	{
		for (const std::unique_ptr<script_entry>& entry : m_entries)
		{
			if (entry->faulted())
			{
				continue;
			}
			for (const named_reference& reference : entry->references())
			{
				if (reference.kind != kind)
				{
					continue;
				}
				const std::optional<std::string_view> held = internal_name_of(reference.id);
				if (held.has_value() && *held == reference.internal_name)
				{
					continue;
				}
				const std::string_view kind_name = reference_kind_name(kind);
				if (!held.has_value() && m_absent_policy == absent_reference_policy::skip_quietly)
				{
					entry->record_absent(std::format("it names {} {} '{}', which this trimmed catalog does not hold",
					                                 kind_name, reference.id, reference.internal_name));
					break;
				}
				entry->record_fault(held.has_value()
				                        ? std::format("it names {} {} '{}', which the catalog holds as '{}'", kind_name,
				                                      reference.id, reference.internal_name, *held)
				                        : std::format("it names {} {} '{}', which the catalog does not hold", kind_name,
				                                      reference.id, reference.internal_name));
				break;
			}
		}
	}

	void script_registry::link_fault(std::vector<std::string>& faults, std::string fault)
	{
		log::error("scripts: link fault - {}", fault);
		faults.push_back(std::move(fault));
	}

	template <typename entry_type>
	std::string script_registry::stems_of(const std::vector<entry_type*>& entries)
	{
		std::string joined;
		for (const entry_type* entry : entries)
		{
			joined += joined.empty() ? "" : ", ";
			joined += entry->file_stem();
		}
		return joined;
	}

	void script_registry::link_creatures(const creature_service& creatures)
	{
		m_creature_links.clear();
		m_creature_faults.clear();
		check_references(reference_kind::creature,
		                 [&creatures](std::int64_t id) -> std::optional<std::string_view>
		                 {
			                 const creature_template* tmpl = creatures.template_of(static_cast<int>(id));
			                 return tmpl != nullptr ? std::optional<std::string_view>(tmpl->internal_name) : std::nullopt;
		                 });
		std::vector<int> ids;
		ids.reserve(creatures.templates().size());
		for (const auto& [id, tmpl] : creatures.templates())
		{
			ids.push_back(id);
		}
		std::sort(ids.begin(), ids.end());

		// The candidates per type first: a conflict is only known once every filter step has answered.
		std::unordered_map<int, creature_candidates> named;
		for (creature_script_entry* entry : m_creature_scripts)
		{
			if (entry->faulted())
			{
				continue;
			}
			std::vector<int> matched;
			for (const int id : ids)
			{
				if (ask_applies_to(*entry, *creatures.template_of(id)))
				{
					matched.push_back(id);
				}
			}
			if (entry->faulted())
			{
				continue;
			}
			switch (entry->type())
			{
			case script_type::entity:
				if (matched.empty() && m_absent_policy == absent_reference_policy::skip_quietly)
				{
					// A trimmed catalog left its creature out (HB-0568): it runs nowhere, quietly.
					entry->record_absent("its creature type is not in this trimmed catalog");
					break;
				}
				if (matched.size() != 1)
				{
					link_fault(m_creature_faults,
					           std::format("entity script '{}' matches {} creature types; an entity script names "
					                       "exactly one, so it runs nowhere",
					                       entry->file_stem(), matched.size()));
					break;
				}
				named[matched.front()].entity.push_back(entry);
				break;
			case script_type::behavior:
				if (matched.empty())
				{
					link_fault(m_creature_faults,
					           std::format("behavior script '{}' matches no creature type", entry->file_stem()));
				}
				for (const int id : matched)
				{
					named[id].behavior.push_back(entry);
				}
				break;
			default:
				if (matched.empty())
				{
					link_fault(m_creature_faults,
					           std::format("entity modifier '{}' matches no creature type", entry->file_stem()));
				}
				for (const int id : matched)
				{
					m_creature_links[id].modifiers.push_back(static_cast<entity_modifier_entry*>(entry));
				}
				break;
			}
		}
		for (const int id : ids)
		{
			const auto found = named.find(id);
			if (found == named.end())
			{
				continue;
			}
			const creature_template& tmpl = *creatures.template_of(id);
			const creature_candidates& contest = found->second;
			if (contest.entity.size() > 1)
			{
				link_fault(m_creature_faults,
				           std::format("creature '{}' ({}) is named by {} entity scripts ({}); it runs without them",
				                       tmpl.internal_name, id, contest.entity.size(), stems_of(contest.entity)));
			}
			else if (contest.entity.size() == 1)
			{
				m_creature_links[id].entity = contest.entity.front();
			}
			if (contest.behavior.size() > 1)
			{
				link_fault(m_creature_faults,
				           std::format("creature '{}' ({}) is named by {} behavior scripts ({}); it runs without them",
				                       tmpl.internal_name, id, contest.behavior.size(), stems_of(contest.behavior)));
			}
			else if (contest.behavior.size() == 1)
			{
				m_creature_links[id].behavior = contest.behavior.front();
			}
		}
		std::erase_if(m_creature_links,
		              [](const auto& link)
		              {
			              return link.second.entity == nullptr && link.second.behavior == nullptr &&
			                     link.second.modifiers.empty();
		              });
	}

	void script_registry::link_items(const item_service& items)
	{
		m_item_links.clear();
		m_item_faults.clear();
		const auto& definitions = items.definitions();
		check_references(reference_kind::item,
		                 [&definitions](std::int64_t id) -> std::optional<std::string_view>
		                 {
			                 const auto found = definitions.find(static_cast<int>(id));
			                 return found != definitions.end() ? std::optional<std::string_view>(found->second.item_name)
			                                                   : std::nullopt;
		                 });
		std::vector<int> ids;
		ids.reserve(definitions.size());
		for (const auto& [id, definition] : definitions)
		{
			ids.push_back(id);
		}
		std::sort(ids.begin(), ids.end());
		std::unordered_map<int, std::vector<item_script_entry*>> named;
		for (item_script_entry* entry : m_item_scripts)
		{
			if (entry->faulted())
			{
				continue;
			}
			std::vector<int> matched;
			for (const int id : ids)
			{
				if (ask_applies_to(*entry, definitions.at(id)))
				{
					matched.push_back(id);
				}
			}
			if (entry->faulted())
			{
				continue;
			}
			if (matched.size() != 1)
			{
				link_fault(m_item_faults, std::format("item script '{}' matches {} item types; an item script names "
				                                      "exactly one, so it runs nowhere",
				                                      entry->file_stem(), matched.size()));
				continue;
			}
			named[matched.front()].push_back(entry);
		}
		for (const auto& [id, contest] : named)
		{
			if (contest.size() == 1)
			{
				m_item_links.emplace(id, contest.front());
				continue;
			}
			link_fault(m_item_faults,
			           std::format("item {} is named by {} item scripts ({}); it runs without them", id, contest.size(),
			                       stems_of(contest)));
		}
	}

	void script_registry::link_maps(const std::vector<map_identity>& maps)
	{
		m_map_links.clear();
		m_map_faults.clear();
		check_references(reference_kind::map,
		                 [&maps](std::int64_t id) -> std::optional<std::string_view>
		                 {
			                 const auto found = std::find_if(maps.begin(), maps.end(),
			                                                 [id](const map_identity& map) { return map.id == id; });
			                 return found != maps.end() ? std::optional<std::string_view>(found->name) : std::nullopt;
		                 });
		std::unordered_map<std::int64_t, std::vector<map_script_entry*>> named;
		for (map_script_entry* entry : m_map_scripts)
		{
			if (entry->faulted())
			{
				continue;
			}
			std::vector<std::int64_t> matched;
			for (const map_identity& map : maps)
			{
				if (ask_applies_to(*entry, map))
				{
					matched.push_back(map.id);
				}
			}
			if (entry->faulted())
			{
				continue;
			}
			if (matched.size() != 1)
			{
				link_fault(m_map_faults, std::format("map script '{}' matches {} maps; a map script names exactly one, "
				                                     "so it runs nowhere",
				                                     entry->file_stem(), matched.size()));
				continue;
			}
			named[matched.front()].push_back(entry);
		}
		for (const auto& [id, contest] : named)
		{
			if (contest.size() == 1)
			{
				m_map_links.emplace(id, contest.front());
				continue;
			}
			link_fault(m_map_faults, std::format("map {} is named by {} map scripts ({}); it runs without them", id,
			                                     contest.size(), stems_of(contest)));
		}
	}

	void script_registry::link_spells(const spell_service& spells)
	{
		check_references(reference_kind::spell,
		                 [&spells](std::int64_t id) -> std::optional<std::string_view>
		                 {
			                 const spell_definition* spell = spells.definition_of(static_cast<int>(id));
			                 return spell != nullptr ? std::optional<std::string_view>(spell->spell_name) : std::nullopt;
		                 });
	}

	std::vector<std::string> script_registry::link_faults() const
	{
		std::vector<std::string> faults = m_creature_faults;
		faults.insert(faults.end(), m_item_faults.begin(), m_item_faults.end());
		faults.insert(faults.end(), m_map_faults.begin(), m_map_faults.end());
		return faults;
	}

	const creature_links* script_registry::links_of(int creature_id) const
	{
		const auto found = m_creature_links.find(creature_id);
		return found != m_creature_links.end() ? &found->second : nullptr;
	}

	std::span<entity_modifier_entry* const> script_registry::modifiers_for(int creature_id) const
	{
		const creature_links* links = links_of(creature_id);
		return links != nullptr ? std::span<entity_modifier_entry* const>(links->modifiers)
		                        : std::span<entity_modifier_entry* const>();
	}

	item_script_entry* script_registry::item_script_of(int item_id) const
	{
		const auto found = m_item_links.find(item_id);
		return found != m_item_links.end() ? found->second : nullptr;
	}

	map_script_entry* script_registry::map_script_of(std::int64_t map_id) const
	{
		const auto found = m_map_links.find(map_id);
		return found != m_map_links.end() ? found->second : nullptr;
	}

	std::string script_registry::report_line(const script_entry& entry, const creature_service& creatures,
	                                         const item_service& items) const
	{
		std::string line = std::format("{} (id {})", entry.file_stem(), entry.id());
		if (entry.faulted())
		{
			line += std::format(" [faulted: {}]", entry.fault());
		}
		else if (!entry.enabled())
		{
			line += " [disabled]";
		}
		std::vector<std::string> targets;
		for (const auto& [id, links] : m_creature_links)
		{
			const bool linked = links.entity == &entry || links.behavior == &entry ||
			                    std::find(links.modifiers.begin(), links.modifiers.end(), &entry) != links.modifiers.end();
			if (linked)
			{
				targets.push_back(std::format("{} ({})", creatures.template_of(id)->internal_name, id));
			}
		}
		for (const auto& [id, linked] : m_item_links)
		{
			if (linked == &entry)
			{
				targets.push_back(std::format("item {} ({})", items.definitions().at(id).item_name, id));
			}
		}
		for (const auto& [id, linked] : m_map_links)
		{
			if (linked == &entry)
			{
				targets.push_back(std::format("map {}", id));
			}
		}
		std::sort(targets.begin(), targets.end());
		if (entry.type() == script_type::world)
		{
			targets.push_back("the world");
		}
		line += targets.empty() ? std::string(": runs nowhere") : ": ";
		for (std::size_t index = 0; index < targets.size(); ++index)
		{
			line += index == 0 ? targets[index] : ", " + targets[index];
		}
		return line;
	}

	std::vector<std::string> script_registry::target_report(const creature_service& creatures,
	                                                        const item_service& items,
	                                                        const std::vector<map_identity>& maps) const
	{
		std::vector<std::string> lines;
		lines.push_back(std::format("{} script(s) registered", m_entries.size()));
		for (const std::unique_ptr<script_entry>& entry : m_entries)
		{
			lines.push_back("script " + report_line(*entry, creatures, items));
		}
		std::vector<int> creature_ids;
		for (const auto& [id, links] : m_creature_links)
		{
			creature_ids.push_back(id);
		}
		std::sort(creature_ids.begin(), creature_ids.end());
		for (const int id : creature_ids)
		{
			const creature_links& links = m_creature_links.at(id);
			std::string modifiers;
			for (const entity_modifier_entry* modifier : links.modifiers)
			{
				modifiers += modifiers.empty() ? "" : ", ";
				modifiers += modifier->file_stem();
			}
			lines.push_back(std::format("creature {} ({}): entity {}, behavior {}, modifiers {}",
			                            creatures.template_of(id)->internal_name, id,
			                            links.entity != nullptr ? links.entity->file_stem() : "-",
			                            links.behavior != nullptr ? links.behavior->file_stem() : "-",
			                            modifiers.empty() ? "-" : modifiers));
		}
		for (const auto& [id, entry] : m_item_links)
		{
			lines.push_back(std::format("item {} ({}): {}", items.definitions().at(id).item_name, id, entry->file_stem()));
		}
		for (const map_identity& map : maps)
		{
			if (const map_script_entry* entry = map_script_of(map.id))
			{
				lines.push_back(std::format("map {} ({}): {}", map.name, map.id, entry->file_stem()));
			}
		}
		for (const std::string& fault : link_faults())
		{
			lines.push_back("fault: " + fault);
		}
		return lines;
	}

} // namespace hb::server::scripts
