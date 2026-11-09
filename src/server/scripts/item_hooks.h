#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_enums.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE ITEM HOOKS (HB-0395, named by HB-0405; hook_catalogue.md sect. 5). Fired into one item instance's own table,
// keyed by its script key (world_runtime::script_key_of: a whole item's uiid, a stack's row id); the player is the one
// holding it. end_chain only skips the later scripts.

namespace hb::server::scripts
{

	// handle_equip, after the broken check, before it is worn. cancel: the equip is refused (the bag is sent again).
	struct hook_item_before_equip
	{
		static constexpr hook_id id = hook_id::item_before_equip;
		static constexpr hook_family family = hook_family::item;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_key = 0;
		const int item_type_id = 0;
		bool& cancel;
	};

	// handle_use_item, after the cooldown gate, before the effect. apply_effect false skips the effect; use_up and
	// cooldown_ms apply as they stand either way.
	struct hook_item_before_use
	{
		static constexpr hook_id id = hook_id::item_before_use;
		static constexpr hook_family family = hook_family::item;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_key = 0;
		const int item_type_id = 0;
		bool& apply_effect;
		bool& use_up;
		int& cooldown_ms;
	};

	// wear_item, before its durability drops: the wear as it stands (0 wears nothing).
	struct hook_item_on_lose_durability
	{
		static constexpr hook_id id = hook_id::item_on_lose_durability;
		static constexpr hook_family family = hook_family::item;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_key = 0;
		const int item_type_id = 0;
		const int base_wear = 0;
		int& wear;
	};

	// wear_item, as its durability reaches 0, before it is taken off as broken.
	struct hook_item_after_break
	{
		static constexpr hook_id id = hook_id::item_after_break;
		static constexpr hook_family family = hook_family::item;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_key = 0;
		const int item_type_id = 0;
	};

	// The one unequip path.
	struct hook_item_after_unequip
	{
		static constexpr hook_id id = hook_id::item_after_unequip;
		static constexpr hook_family family = hook_family::item;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint64_t item_key = 0;
		const int item_type_id = 0;
		const unequip_reason reason = unequip_reason::taken_off;
	};

} // namespace hb::server::scripts
