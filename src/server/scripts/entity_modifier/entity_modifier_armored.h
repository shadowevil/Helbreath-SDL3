#pragma once

#include "server/scripts/entity_modifier/entity_modifier_base.h"

#include <string_view>

// ARMORED (HB-0406; 1999 special ability 3, absorbing physical damage, Game.cpp:16945-16982): a creature that takes a share off the blows that reach it (a swing, an arrow). The rolled share, its saved
// state and the experience bonus are absorbing_modifier's (entity_modifier_base.h).

namespace hb::server::scripts
{

	struct armored_settings : absorbing_settings
	{
		[[nodiscard]] static localization_block default_localization()
		{
			return modifier_subtitle_text("Armored");
		}
	};

	class entity_modifier_armored final : public absorbing_modifier
	{
	public:
		static constexpr std::string_view script_name = "armored";
		using settings_type = armored_settings;

		[[nodiscard]] static bool applies_to(const creature_template& creature) { return modifier_may_target(creature); }

		explicit entity_modifier_armored(const settings_type& settings)
			: absorbing_modifier(subtitle_steel, settings, &absorbs)
		{
		}

	private:
		[[nodiscard]] static bool absorbs(delivery_kind delivery);

		static constexpr subtitle_colour subtitle_steel = {.r = 170, .g = 170, .b = 180};
	};

} // namespace hb::server::scripts
