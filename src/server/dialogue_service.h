#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// One top-level button of an NPC's interaction menu (hb_world npc_offerings). kind/action values are the
	// shared/game/dialogue.h enums; each functional kind has its own typed key, enforced by the npc_offerings CHECKs.
	struct npc_offering
	{
		int id = 0;
		int creature_id = 0;
		int kind = 0;
		int talk_node_id = 0;  // kind talk: npc_talk_nodes.id (0 = NULL)
		int shop_id = 0;       // kind shop: shops.id (0 = NULL)
		int spell_shop_id = 0; // kind spell_shop: spell_shops.id (0 = NULL)
		int profession_id = 0; // kind profession_trainer: professions.id (0 = NULL), HB-0645
		int sort_order = 0;
	};

	// One rollable opener (hb_world npc_greetings); the server picks one id when an interaction opens.
	struct npc_greeting
	{
		int id = 0;
		int creature_id = 0;
		std::string internal_name; // localization 'dialogue.<internal_name>.body'
	};

	// One conversation node (hb_world npc_talk_nodes).
	struct npc_talk_node
	{
		int id = 0;
		std::string internal_name; // localization 'dialogue.<internal_name>.body'
	};

	// One button inside a node (hb_world npc_talk_choices); branches to next_node_id or closes.
	struct npc_talk_choice
	{
		int id = 0;
		int node_id = 0;
		std::string internal_name; // localization 'dialogue.<internal_name>.label'
		int action = 0;            // talk_action: 0 branch, 1 close
		int next_node_id = 0;      // branch target (0 = none)
		int sort_order = 0;
	};

	// Loads the NPC dialogue authoring tables from hb_world and answers the conversation handlers' lookups.
	// Read-only, like creature_service; per-player conversation state lives on the world_runtime session.
	class dialogue_service
	{
	public:
		// Loads all four tables whole and buckets children under their parent ids (the creature_service
		// m_members fan-out idiom). Returns false only on a hard failure; empty tables are fine.
		[[nodiscard]] bool load(hb::shared::db::database& world);

		// the NPC's menu buttons / rollable openers, ordered for display (empty for an unknown creature)
		[[nodiscard]] const std::vector<npc_offering>& offerings_of(int creature_id) const;
		[[nodiscard]] const std::vector<npc_greeting>& greetings_of(int creature_id) const;

		[[nodiscard]] const npc_talk_node* node_of(int node_id) const;
		// the node's choice buttons, ordered for display (empty for an unknown node)
		[[nodiscard]] const std::vector<npc_talk_choice>& choices_of(int node_id) const;

		// What the last load dropped or repaired, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const { return m_report; }

#ifdef DEF_CLAUDE_TESTING
		// A synthetic menu button for the self-tests (HB-0834: a trainer of a profession the database may lack).
		void self_test_define_offering(const npc_offering& offering)
		{
			m_offerings[offering.creature_id].push_back(offering);
		}
#endif

	private:
		std::unordered_map<int, std::vector<npc_offering>> m_offerings; // by creature_id, sorted by sort_order
		std::unordered_map<int, std::vector<npc_greeting>> m_greetings; // by creature_id
		std::unordered_map<int, npc_talk_node> m_nodes;                 // by node id
		std::unordered_map<int, std::vector<npc_talk_choice>> m_choices; // by node_id, sorted by sort_order
		load_report m_report;
	};

} // namespace hb::server
