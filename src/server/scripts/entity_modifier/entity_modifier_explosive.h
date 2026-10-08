#pragma once

#include "server/scripts/entity_modifier/entity_modifier_base.h"

#include <array>
#include <cstdint>
#include <string_view>
#include <tuple>

// EXPLOSIVE (HB-0406; 1999 special abilities 7 and 8, Game.cpp:11222-11231; user 2026-10-07: "uses fire-strike spell
// for the explosion, cast at death tile"): a creature that blows up when it dies. 1999 gave it 100 mana and a
// certain hit and cast magic 30 (ability 7) or 61 (ability 8) on its own tile; here the death spell is Fire Strike,
// cast free on the tile it dies on, and the blast hits whoever stands in it (a 1999 area blast spared no one).
// The experience bonus is the 1999 one (+20% for 7, +25% for 8).

namespace hb::server::scripts
{

	struct explosive_settings : aura_setting
	{
		int weight = modifier_limits::default_weight;
		std::int32_t death_spell_id = fire_strike.id; // 0 = no blast
		int hits_everyone = 1;                        // 1 = friend and foe alike; 0 = only what it would attack
		int experience_bonus_percent = default_experience_bonus_percent;

		// The blast, checked against the spell catalog at link.
		static constexpr spell_ref fire_strike = {.id = 14, .internal_name = "fire_strike"};
		static constexpr int default_experience_bonus_percent = 20; // 1999: ability 7
		static constexpr int no_spell = 0;
		static constexpr int max_spell_id = 65'535; // spells.id fits the wire's u16
		static constexpr int max_flag = 1;

		static constexpr auto fields = std::tuple{
			whole_number("weight", &explosive_settings::weight, modifier_limits::min_weight,
		                 modifier_limits::max_weight),
			whole_number("death_spell_id", &explosive_settings::death_spell_id, no_spell, max_spell_id),
			whole_number("hits_everyone", &explosive_settings::hits_everyone, 0, max_flag),
			whole_number("experience_bonus_percent", &explosive_settings::experience_bonus_percent, 0,
		                 modifier_limits::max_experience_bonus_percent),
			aura_setting::field};

		[[nodiscard]] static localization_block default_localization()
		{
			return modifier_subtitle_text("Explosive");
		}
	};

	class entity_modifier_explosive final : public labelled_modifier
	{
	public:
		static constexpr std::string_view script_name = "explosive";
		using settings_type = explosive_settings;

		[[nodiscard]] static bool applies_to(const creature_template& creature) { return modifier_may_target(creature); }
		[[nodiscard]] static std::array<named_reference, 1> references()
		{
			return {named_reference(settings_type::fire_strike)};
		}

		explicit entity_modifier_explosive(const settings_type& settings)
			: labelled_modifier(subtitle_orange, settings), m_settings(settings)
		{
		}

	protected:
		void subscribe_more(hook_subscriptions& hooks) override;

	private:
		hook_flow handle_before_death(hook_creature_before_death& hook);
		hook_flow handle_on_cast(hook_creature_on_cast& hook);
		hook_flow handle_on_death(hook_creature_on_death& hook);

		static constexpr subtitle_colour subtitle_orange = {.r = 255, .g = 140, .b = 30};

		const settings_type& m_settings;
		bool m_blast_set = false; // creature_before_death set the blast: the next cast of it is the death cast
	};

} // namespace hb::server::scripts
