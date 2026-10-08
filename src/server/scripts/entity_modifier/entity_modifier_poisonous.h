#pragma once

#include "server/scripts/entity_modifier/entity_modifier_base.h"

#include <string>
#include <string_view>

// POISONOUS (HB-0406; 1999 special ability 5, level 15, Game.cpp:54256-54269): a creature that poisons whoever strikes it in melee (user: "if you touch it you get poisoned"). The settings, the chance
// and the experience bonus are poisoning_modifier's (entity_modifier_base.h).

namespace hb::server::scripts
{

	struct poisonous_settings : poisoning_settings
	{
		static constexpr int default_magnitude = 2;      // 2 damage per second for 10 seconds
		static constexpr int default_bonus_percent = 15;
		static constexpr std::string_view default_aura = "poisonous_aura"; // hb_world status_effects.internal_name

		poisonous_settings() : poisoning_settings(default_magnitude, default_bonus_percent)
		{
			aura = std::string(default_aura);
		}

		[[nodiscard]] static localization_block default_localization()
		{
			return modifier_subtitle_text("Poisonous");
		}
	};

	class entity_modifier_poisonous final : public poisoning_modifier
	{
	public:
		static constexpr std::string_view script_name = "poisonous";
		using settings_type = poisonous_settings;

		[[nodiscard]] static bool applies_to(const creature_template& creature) { return modifier_may_target(creature); }

		explicit entity_modifier_poisonous(const settings_type& settings)
			: poisoning_modifier(subtitle_green, settings)
		{
		}

	protected:
		void subscribe_more(hook_subscriptions& hooks) override;

	private:
		hook_flow handle_after_hit(hook_creature_after_hit& hook);

		static constexpr subtitle_colour subtitle_green = {.r = 110, .g = 200, .b = 70};
	};

} // namespace hb::server::scripts
