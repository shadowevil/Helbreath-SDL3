#include "dialogue_service.h"

#include "service_util.h"

#include "shared/db/cell_readers.h"
#include "shared/game/dialogue.h"
#include "shared/util/log.h"

#include <algorithm>

namespace hb::server
{

	namespace
	{

		using hb::shared::db::cell_int;
		using hb::shared::db::cell_text;

	} // namespace

	std::string_view offering_reference_column(int kind)
	{
		switch (static_cast<hb::shared::game::offering_kind>(kind))
		{
		case hb::shared::game::offering_kind::talk:
			return "talk_node_id";
		case hb::shared::game::offering_kind::shop:
			return "shop_id";
		case hb::shared::game::offering_kind::spell_shop:
			return "spell_shop_id";
		default:
			return {};
		}
	}

	bool dialogue_service::load(hb::shared::db::database& world)
	{
		m_offerings.clear();
		m_greetings.clear();
		m_nodes.clear();
		m_choices.clear();

		std::size_t offering_count = 0;
		for (const hb::shared::db::row& row :
		     world.select("npc_offerings",
		                  {"id", "creature_id", "kind", "talk_node_id", "shop_id", "spell_shop_id", "sort_order"}, {}))
		{
			npc_offering offering;
			offering.id = static_cast<int>(cell_int(row, "id"));
			offering.creature_id = static_cast<int>(cell_int(row, "creature_id"));
			offering.kind = static_cast<int>(cell_int(row, "kind"));
			// the three typed keys, NULL reading as 0 = none. Each handler reads only the one its kind names.
			offering.talk_node_id = static_cast<int>(cell_int(row, "talk_node_id"));
			offering.shop_id = static_cast<int>(cell_int(row, "shop_id"));
			offering.spell_shop_id = static_cast<int>(cell_int(row, "spell_shop_id"));
			offering.sort_order = static_cast<int>(cell_int(row, "sort_order"));
			m_offerings[offering.creature_id].push_back(offering);
			++offering_count;
		}
		sort_buckets_by_order(m_offerings, &npc_offering::sort_order);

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
		sort_buckets_by_order(m_choices, &npc_talk_choice::sort_order);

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
