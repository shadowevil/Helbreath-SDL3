#pragma once

#include <cstdint>

namespace hb::shared::game
{

// NPC dialogue enums (design/plans/npc-dialogue.md) - the single source shared by the world.db loader,
// the cache codec, the server's conversation logic, and the client's dialogue bar. The numeric values
// are authored in world.db (npc_offerings.kind / npc_talk_choices.action) and ride the cache blob, so
// they are STABLE - never renumber.

// What an NPC's top-level offering button does. Only `talk` is functional in this slice; the other
// kinds are reserved rows the later shop/quest/repair slices will light up (new kinds = new values).
enum class offering_kind : std::uint8_t
{
	talk = 1,
	shop = 2,
	quest = 3,
	repair = 4,
	// the Wizard Tower magic shop (design/plans/completed/magic-shop.md sect. 6): ref_id names world.db spell_shops.id,
	// and the client opens it with spell_shop_open_request, never through the item shop's path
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
