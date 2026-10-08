#pragma once

#include "server/scripts/entity_modifier/entity_modifier_base.h"

#include <string_view>
#include <tuple>

// BERSERK (HB-0406; 1999 "bFirmBerserk", Game.cpp:8916 and :53947): an enraged creature. In 1999 the berserk flag
// doubled the damage of every melee blow it struck (not arrows, not spells) and tinted the creature red; it changed
// nothing else (the doubled experience was commented out), so there is no faster swing and no experience bonus here.

namespace hb::server::scripts
{

	struct berserk_settings : aura_setting
	{
		int weight = modifier_limits::default_weight;
		int melee_damage_percent = default_melee_damage_percent; // 1999: iAP_SM * 2 and iAP_L * 2

		static constexpr int default_melee_damage_percent = 200;
		static constexpr int min_melee_damage_percent = 100;
		static constexpr int max_melee_damage_percent = 1000;
		static constexpr std::string_view default_aura = "berserk"; // hb_world status_effects.internal_name

		berserk_settings() : aura_setting()
		{
			aura = std::string(default_aura);
		}

		static constexpr auto fields = std::tuple{
			whole_number("weight", &berserk_settings::weight, modifier_limits::min_weight, modifier_limits::max_weight),
			whole_number("melee_damage_percent", &berserk_settings::melee_damage_percent, min_melee_damage_percent,
		                 max_melee_damage_percent),
			aura_setting::field};

		[[nodiscard]] static localization_block default_localization()
		{
			return modifier_subtitle_text("Berserk");
		}
	};

	class entity_modifier_berserk final : public labelled_modifier
	{
	public:
		static constexpr std::string_view script_name = "berserk";
		using settings_type = berserk_settings;

		[[nodiscard]] static bool applies_to(const creature_template& creature) { return modifier_may_target(creature); }

		explicit entity_modifier_berserk(const settings_type& settings)
			: labelled_modifier(subtitle_red, settings), m_settings(settings)
		{
		}

	protected:
		void subscribe_more(hook_subscriptions& hooks) override;

	private:
		hook_flow handle_on_attack(hook_creature_on_attack& hook);

		static constexpr subtitle_colour subtitle_red = {.r = 220, .g = 40, .b = 40};

		const settings_type& m_settings;
	};

} // namespace hb::server::scripts
