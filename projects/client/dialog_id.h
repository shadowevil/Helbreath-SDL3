#pragma once

#include <cstdint>
#include <string_view>

namespace hb::client
{

// Every dialog the game can show, named once. The dialog_manager registry is keyed on this, so this closed
// list IS the set of registerable windows (a new window adds a value here, and must be registered before it
// can be opened). Each dialog carries its value as its identity; the manager opens / finds / closes by it -
// no magic id strings, no drift between a registry key and a dialog's own id. `settings_confirm` is the
// spawned confirm-revert modal: never registry-opened, but it still needs an identity for find / close.
enum class dialog_id : std::uint8_t
{
	inventory,
	character_sheet,
	minimap,
	big_map,
	settings,
	settings_confirm,
	entering,       // the connecting/entering-world popup (spawned modal, not registry-opened)
	drop_confirm,   // "drop this item?" confirmation modal (Yes/No + don't-ask-again)
	quantity,       // "how many?" amount picker modal (numeric field + -/+ steppers) for a stack drop/transfer
	revive,         // "You have died" window: a movable, non-closable prompt with the single Revive action
	stat_allocate,  // the Level-Up window: stage stat-point spends from the unspent pool, then submit the batch
};

// A short stable name for logs / diagnostics only - NOT user-facing text (that lives in lang.json).
[[nodiscard]] constexpr std::string_view dialog_id_name(dialog_id id)
{
	switch (id)
	{
	case dialog_id::inventory:
		return "inventory";
	case dialog_id::character_sheet:
		return "character_sheet";
	case dialog_id::minimap:
		return "minimap";
	case dialog_id::big_map:
		return "big_map";
	case dialog_id::settings:
		return "settings";
	case dialog_id::settings_confirm:
		return "settings_confirm";
	case dialog_id::entering:
		return "entering";
	case dialog_id::drop_confirm:
		return "drop_confirm";
	case dialog_id::quantity:
		return "quantity";
	case dialog_id::revive:
		return "revive";
	case dialog_id::stat_allocate:
		return "stat_allocate";
	default:
		return "unknown";
	}
}

} // namespace hb::client
