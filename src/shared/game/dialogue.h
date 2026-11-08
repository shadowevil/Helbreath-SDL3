#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// NPC dialogue enums (.claude/design/decisions/npc-dialogue.md), authored in hb_world and carried in the cache
	// blob, so STABLE - never renumber.

	// What an NPC's top-level offering button does (quest and repair reserved). Each functional kind has its own
	// typed key in hb_world npc_offerings; the cache wire carries ONE ref_id derived from the matching column.
	enum class offering_kind : std::uint8_t
	{
		talk = 1,
		shop = 2,
		quest = 3,
		repair = 4,
		// the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 6): spell_shop_id names hb_world
		// spell_shops.id, and the client opens it with spell_shop_open_request, never through the item shop's path
		spell_shop = 5,
		// HB-0515: a traveler at traveler_level_cap becomes a citizen of the hall's town (no typed key)
		citizenship = 6,
		// HB-0519: a citizen switches civilian <-> combatant at the officer of their own town (no typed key)
		engagement = 7,
		// HB-0629: the path dialog (no typed key). The client opens it from the cache; the choice is path_choice_request
		path_choice = 8,
		// HB-0645: a profession trainer; profession_id names hb_world professions.id (learn: profession_learn_request)
		profession_trainer = 9,
		// HB-0896: Howard's warehouse (no typed key: the tabs are the player's own); opened with warehouse_open_request
		warehouse = 10,
	};

	// What picking a talk-tree choice does: branch to next_node_id, or end the conversation.
	enum class talk_action : std::uint8_t
	{
		branch = 0,
		close = 1,
	};

	// How close (Chebyshev tiles) a player must be to open - and stay in - an NPC interaction. Shared so
	// the client's click-to-approach walks exactly as far as the server's validation demands.
	inline constexpr int npc_interaction_range_tiles = 6;

} // namespace hb::shared::game
