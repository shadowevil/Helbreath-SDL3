#pragma once

#include "events.h"

#include "shared/util/claude_testing.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// HB-0633: the in-game hotkeys. Every action is bound to one exact key combination (Ctrl+R is not Ctrl), no two
// actions share a combination, and each action fires either on the key's RELEASE or for as long as it is HELD.
namespace hb::client
{

	// Every bindable action. Never persisted by number (client.json keys by name), so it may be reordered freely.
	enum class input_action : std::uint8_t
	{
		combat_mode,
		safe_mode,
		toggle_run,
		run,             // hold
		attack_friendly, // hold
		critical_strike, // hold
		health_potion,
		mana_potion,
		stamina_potion,
		spell_slot_1,
		spell_slot_2,
		spell_slot_3,
		save_spell_slot_1,
		save_spell_slot_2,
		save_spell_slot_3,
		recast_spell,
		inventory,
		character,
		spellbook,
		mini_map,
		big_map,
		friends,
		settings,
		cycle_shadows,
		minimap_zoom_in,
		minimap_zoom_out,
		fishing_strike, // HB-0715: strike the own bobber
		special_ability, // HB-0857: switch on the worn item's special ability
#ifdef DEF_CLAUDE_TESTING
		debug_camera_zoom,
		debug_grid,
		debug_overview,
		debug_path,
		debug_tints,
		debug_free_cam,
		debug_teleport_editor,
#endif

		count, // the number of actions (a per-action table's size), never an action itself
	};

	inline constexpr std::size_t input_action_count = static_cast<std::size_t>(input_action::count);
	inline constexpr std::size_t key_code_count = static_cast<std::size_t>(key_code::count);

	// When a bound action fires (user, 2026-10-18): on the key's release, or continuously while it is held.
	enum class action_trigger : std::uint8_t
	{
		release,
		hold,
	};

	// One exact combination. A bare modifier is its own key (key = ctrl) with its own flag clear; `other` = unbound.
	struct key_combo
	{
		key_code key = key_code::other;
		bool shift = false;
		bool ctrl = false;
		bool alt = false;

		bool operator==(const key_combo&) const = default;
		[[nodiscard]] bool empty() const { return key == key_code::other; }
	};

	// One action's fixed facts: its trigger, its client.json name, its lang ids and its default combination.
	struct action_def
	{
		input_action action{};
		action_trigger trigger = action_trigger::release;
		std::string_view name;    // the client.json "hotkeys" key
		std::string_view label;   // lang.json id of the row label
		std::string_view section; // lang.json id of the heading the row sits under
		key_combo default_combo{};
	};

	// Every action in display order (grouped by section); the table is indexed by input_action.
	[[nodiscard]] std::span<const action_def> action_defs();
	[[nodiscard]] const action_def& def_of(input_action action);

	// The combination a key event stands for: its key plus the modifiers held, a modifier key's own flag dropped.
	[[nodiscard]] key_combo combo_of_event(const event& incoming);
	// True for the modifier keys, which a capture waits past (a bare modifier binds on its release).
	[[nodiscard]] bool is_modifier_key(key_code key);
	// Escape (cancel) and Enter (chat) are never bindable.
	[[nodiscard]] bool is_reserved_key(key_code key);
	// A HOLD combination is held while its key and every modifier it names are down (more may be down too).
	[[nodiscard]] bool combo_held(const key_combo& combo, const input_modifiers& modifiers,
	                              const std::array<bool, key_code_count>& keys_down);

	// The player-facing text of a combination ("Ctrl+R"), every key name through lang.json.
	[[nodiscard]] std::string combo_text(const key_combo& combo);

	// The live table of bindings: the "hotkeys" section of client.json, a missing one meaning the defaults.
	class keybindings
	{
	public:
		keybindings();

		[[nodiscard]] const key_combo& combo_of(input_action action) const;
		// The RELEASE action bound exactly to `combo`, if any.
		[[nodiscard]] std::optional<input_action> release_action_for(const key_combo& combo) const;
		// The action already holding `combo` other than `action`, if any (the refusal names it).
		[[nodiscard]] std::optional<input_action> holder_of(const key_combo& combo, input_action action) const;
		// Binds `combo` to `action`; false (nothing changed) when another action holds it.
		bool bind(input_action action, const key_combo& combo);
		void reset_defaults();

		[[nodiscard]] nlohmann::json to_json() const;
		// Reads a saved section over the defaults; a bad or clashing entry keeps its default (or stays unbound).
		void load_json(const nlohmann::json& section);

	private:
		std::array<key_combo, input_action_count> m_combos{};
	};

} // namespace hb::client
