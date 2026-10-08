#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_enums.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE ITEM HOOKS (HB-0395, hook_catalogue.md sect. 5, every SHOULD). Fired into one item instance's own table,
// keyed by its guid; the player is the one holding it.

namespace hb::server::scripts
{

	// handle_use_item, before the default effect. stop: the default effect is skipped; consume and cooldown_ms
	// still apply as they stand.
	struct item_use
	{
		static constexpr hook_id id = hook_id::item_use;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_guid = 0;
		const int item_id = 0;
		bool& consume;
		int& cooldown_ms;
	};

	// handle_equip, before it is worn. stop: the equip is refused.
	struct item_equipping
	{
		static constexpr hook_id id = hook_id::item_equipping;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_guid = 0;
		const int item_id = 0;
	};

	// The one unequip path.
	struct item_unequipped
	{
		static constexpr hook_id id = hook_id::item_unequipped;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_guid = 0;
		const int item_id = 0;
		const unequip_reason reason = unequip_reason::requested;
	};

	// wear_item. stop: no wear.
	struct item_durability_loss
	{
		static constexpr hook_id id = hook_id::item_durability_loss;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_guid = 0;
		const int item_id = 0;
		const int base_amount = 0;
		int& amount;
	};

	// wear_item, as its durability reaches 0.
	struct item_broken
	{
		static constexpr hook_id id = hook_id::item_broken;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_guid = 0;
		const int item_id = 0;
	};

} // namespace hb::server::scripts
