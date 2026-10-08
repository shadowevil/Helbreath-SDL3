#pragma once

#include "server/scripts/entity_modifier/entity_modifier_base.h"

#include <string_view>

// WARDED (HB-0406; 1999 special ability 4, absorbing magical damage, Game.cpp:16945-16982): a creature that takes a share off the magic that reaches it (a spell, a field). The rolled share, its saved
// state and the experience bonus are absorbing_modifier's (entity_modifier_base.h).

namespace hb::server::scripts
{

	struct warded_settings : absorbing_settings
	{
		[[nodiscard]] static localization_block default_localization()
		{
			return modifier_subtitle_text("Warded");
		}
	};

	class entity_modifier_warded final : public absorbing_modifier
	{
	public:
		static constexpr std::string_view script_name = "warded";
		using settings_type = warded_settings;

		[[nodiscard]] static bool applies_to(const creature_template& creature) { return modifier_may_target(creature); }

		explicit entity_modifier_warded(const settings_type& settings)
			: absorbing_modifier(subtitle_blue, settings, &absorbs)
		{
		}

	private:
		[[nodiscard]] static bool absorbs(delivery_kind delivery);

		static constexpr subtitle_colour subtitle_blue = {.r = 90, .g = 150, .b = 255};
	};

} // namespace hb::server::scripts
