#include "dialogue_service.h"

#include "shared/db/cell_readers.h"
#include "shared/util/log.h"

#include <algorithm>

namespace hb::server
{

namespace
{

using hb::shared::db::cell_int;
using hb::shared::db::cell_text;

} // namespace

bool dialogue_service::load(hb::shared::db::database& world)
{
	m_offerings.clear();
	m_greetings.clear();
	m_nodes.clear();
	m_choices.clear();

	std::size_t offering_count = 0;
	for (const hb::shared::db::row& row :
	     world.select("npc_offerings", {"id", "creature_id", "kind", "ref_id", "sort_order"}, {}))
	{
		npc_offering offering;
		offering.id = static_cast<int>(cell_int(row, "id"));
		offering.creature_id = static_cast<int>(cell_int(row, "creature_id"));
		offering.kind = static_cast<int>(cell_int(row, "kind"));
		offering.ref_id = static_cast<int>(cell_int(row, "ref_id")); // NULL reads as 0 = none
		offering.sort_order = static_cast<int>(cell_int(row, "sort_order"));
		m_offerings[offering.creature_id].push_back(offering);
		++offering_count;
	}
	for (auto& [creature_id, offerings] : m_offerings)
	{
		std::sort(offerings.begin(), offerings.end(),
		          [](const npc_offering& a, const npc_offering& b) { return a.sort_order < b.sort_order; });
	}

	std::size_t greeting_count = 0;
	for (const hb::shared::db::row& row :
	     world.select("npc_greetings", {"id", "creature_id", "internal_name"}, {}))
	{
		npc_greeting greeting;
		greeting.id = static_cast<int>(cell_int(row, "id"));
		greeting.creature_id = static_cast<int>(cell_int(row, "creature_id"));
		greeting.internal_name = cell_text(row, "internal_name");
		m_greetings[greeting.creature_id].push_back(std::move(greeting));
		++greeting_count;
	}

	for (const hb::shared::db::row& row : world.select("npc_talk_nodes", {"id", "internal_name"}, {}))
	{
		npc_talk_node node;
		node.id = static_cast<int>(cell_int(row, "id"));
		node.internal_name = cell_text(row, "internal_name");
		m_nodes.emplace(node.id, std::move(node));
	}

	std::size_t choice_count = 0;
	for (const hb::shared::db::row& row : world.select(
	         "npc_talk_choices", {"id", "node_id", "internal_name", "action", "next_node_id", "sort_order"}, {}))
	{
		npc_talk_choice choice;
		choice.id = static_cast<int>(cell_int(row, "id"));
		choice.node_id = static_cast<int>(cell_int(row, "node_id"));
		choice.internal_name = cell_text(row, "internal_name");
		choice.action = static_cast<int>(cell_int(row, "action"));
		choice.next_node_id = static_cast<int>(cell_int(row, "next_node_id")); // NULL reads as 0
		choice.sort_order = static_cast<int>(cell_int(row, "sort_order"));
		if (!m_nodes.contains(choice.node_id))
		{
			// a choice whose home node is missing can never be reached NOR validated - drop it loudly so a
			// bad authoring edit is visible at boot instead of as a dead button
			log::warning("dialogue: choice {} references unknown node {} (skipped)", choice.id, choice.node_id);
			continue;
		}
		m_choices[choice.node_id].push_back(std::move(choice));
		++choice_count;
	}
	for (auto& [node_id, choices] : m_choices)
	{
		std::sort(choices.begin(), choices.end(),
		          [](const npc_talk_choice& a, const npc_talk_choice& b) { return a.sort_order < b.sort_order; });
	}

	log::info("dialogue: loaded {} offering(s), {} greeting(s), {} node(s), {} choice(s)", offering_count,
	          greeting_count, m_nodes.size(), choice_count);
	return true;
}

const std::vector<npc_offering>& dialogue_service::offerings_of(int creature_id) const
{
	static const std::vector<npc_offering> none;
	const auto found = m_offerings.find(creature_id);
	return found != m_offerings.end() ? found->second : none;
}

const std::vector<npc_greeting>& dialogue_service::greetings_of(int creature_id) const
{
	static const std::vector<npc_greeting> none;
	const auto found = m_greetings.find(creature_id);
	return found != m_greetings.end() ? found->second : none;
}

const npc_talk_node* dialogue_service::node_of(int node_id) const
{
	const auto found = m_nodes.find(node_id);
	return found != m_nodes.end() ? &found->second : nullptr;
}

const std::vector<npc_talk_choice>& dialogue_service::choices_of(int node_id) const
{
	static const std::vector<npc_talk_choice> none;
	const auto found = m_choices.find(node_id);
	return found != m_choices.end() ? found->second : none;
}

} // namespace hb::server
