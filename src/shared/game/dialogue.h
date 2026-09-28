#pragma once

#include <cstdint>

namespace hb::shared::game
{

	// NPC dialogue enums (working/reference/historical/docs/plans/npc-dialogue.md) - the single source shared by the world.db loader,
	// the cache codec, the server's conversation logic, and the client's dialogue bar. The numeric values
	// are authored in world.db (npc_offerings.kind / npc_talk_choices.action) and ride the cache blob, so
	// they are STABLE - never renumber.

	// What an NPC's top-level offering button does. talk, shop and spell_shop are functional; quest and
	// repair are reserved rows a later slice will light up (new kinds = new values).
	//
	// EACH FUNCTIONAL KIND HAS ITS OWN TYPED KEY in world.db npc_offerings (standards wave, 2026-09-16):
	// talk -> talk_node_id (npc_talk_nodes.id), shop -> shop_id (shops.id), spell_shop -> spell_shop_id
	// (spell_shops.id). Exactly the column matching `kind` may be set and the other two are NULL; quest and
	// repair set none. The cache wire still carries ONE ref_id, derived from the matching column.
	enum class offering_kind : std::uint8_t
	{
		talk = 1,
		shop = 2,
		quest = 3,
		repair = 4,
		// the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 6): spell_shop_id names world.db
		// spell_shops.id, and the client opens it with spell_shop_open_request, never through the item shop's path
		spell_shop = 5,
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
