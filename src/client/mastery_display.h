#pragma once

#include "asset_ids.h" // mastery_icons::frame

#include <array>
#include <cstdint>
#include <string_view>

// How the client DRAWS the server's mastery roster (HB-0489): group headings, icons and the "raised by" phrasing.
// The roster itself (ids, groups, gain types, bonuses) and its names come from the content cache; art and UI
// phrasing are client concerns, keyed by the roster's stable codes and internal names.
namespace hb::client::mastery_display
{

	// the server content namespace a mastery's strings resolve through: 'mastery.<internal_name>.name' (loc_mastery)
	inline constexpr std::string_view loc_namespace = "mastery";

	// masteries.mastery_group, in display order (0 melee, 1 ranged, 2 magic, 3 defense)
	enum class mastery_group : std::uint8_t
	{
		melee,
		ranged,
		magic,
		defense,
	};
	inline constexpr std::size_t group_count = 4;

	inline constexpr std::array<std::string_view, group_count> group_name_keys{
		"skills.group.melee", "skills.group.ranged", "skills.group.magic", "skills.group.defense"};

	// Each group heading's icon, in group order.
	inline constexpr std::array<mastery_icons::frame, group_count> group_icons{
		mastery_icons::melee_category, mastery_icons::ranged_category, mastery_icons::magic_category,
		mastery_icons::defense_category};

	// masteries.gain_type: how a mastery rises; each maps to its lang.json "raised by" line
	enum class gain_type : std::uint8_t
	{
		attack,
		block,
		magic_cast,
		element_resist,
		poison_tick,
	};
	inline constexpr std::size_t gain_type_count = 5;

	inline constexpr std::array<std::string_view, gain_type_count> raised_by_keys{
		"skills.raised_by.attack", "skills.raised_by.block", "skills.raised_by.magic_cast",
		"skills.raised_by.element_resist", "skills.raised_by.poison_tick"};

	// One roster internal_name and the art it draws; a name not listed draws the empty slot. A new roster mastery
	// is bound here deliberately, or stays empty.
	struct icon_binding
	{
		std::string_view internal_name;
		mastery_icons::frame icon = mastery_icons::none;
	};

	inline constexpr std::array<icon_binding, 16> icon_bindings{{
		{"hand_to_hand", mastery_icons::hand_to_hand},
		{"short_sword", mastery_icons::one_handed_sword},
		{"long_sword", mastery_icons::two_handed_sword},
		{"fencing", mastery_icons::fencing},
		{"axe", mastery_icons::axe},
		{"hammer", mastery_icons::hammer},
		{"staff_and_wand", mastery_icons::staff},
		{"archery", mastery_icons::bow},
		{"magic", mastery_icons::magic},
		{"shield", mastery_icons::shield},
		{"magic_resistance", mastery_icons::magic_resist},
		{"poison_resistance", mastery_icons::poison_resist},
		{"fire_resistance", mastery_icons::fire_resist},
		{"earth_resistance", mastery_icons::earth_resist},
		{"ice_resistance", mastery_icons::ice_resist},
		{"lightning_resistance", mastery_icons::lightning_resist},
	}};
	// the roster holds 16 masteries (hb_world 0050_masteries.sql), every one bound
	inline constexpr std::size_t roster_size_at_binding = 16;
	inline constexpr std::size_t unbound_on_purpose = 0;
	static_assert(icon_bindings.size() + unbound_on_purpose == roster_size_at_binding,
	              "a mastery was added or bound: update the bindings and these counts together");

	[[nodiscard]] constexpr mastery_icons::frame icon_of(std::string_view internal_name)
	{
		for (const icon_binding& binding : icon_bindings)
		{
			if (binding.internal_name == internal_name)
			{
				return binding.icon;
			}
		}
		return mastery_icons::none;
	}

	// PLACEHOLDER: the total mastery points a character may hold (the 1999 DEF_MAXSKILLPOINTS), until the server
	// sends a cap.
	inline constexpr int mastery_points_cap = 700;

} // namespace hb::client::mastery_display
