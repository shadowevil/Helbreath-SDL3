#pragma once

#include "server/scripts/entity/attack_modules/physical_attack_module.h"
#include "server/scripts/entity/attack_modules/spellcasting_module.h"
#include "server/scripts/script_api.h"

#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

// COMPOSING THE COMBAT MODULES (HB-0413): an entity script's settings are `combat_settings<modules...>`, the modules'
// settings side by side (physical_attack_settings, spellcasting_settings, either or both); its class is
// `combat_script<script, settings>`, which declares the attacks of every module in the settings. A creature type's
// script is its settings struct (the module defaults) and a class naming its creature - data and composition, no logic.
//
//   struct skeleton_settings : combat_settings<physical_attack_settings>
//   {
//       static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 4};
//       skeleton_settings() : combat_settings(physical) {}
//   };
//   class entity_skeleton final : public combat_script<entity_skeleton, skeleton_settings> { ... creature, script_name };
//
// A settings struct that includes the spellcasting module also holds `static constexpr spell_table` (an array of
// spell_default) so the registry checks the spells' ids against the catalog at link. A script class may set
// `bind_by_id_only` to skip checking its creature's internal name (a creature whose name is changing).

namespace hb::server::scripts
{

	template <typename... modules>
	struct combat_settings : modules...
	{
		static constexpr auto fields = std::tuple_cat(modules::fields...);

		explicit combat_settings(const typename modules::defaults_type&... defaults) : modules(defaults)... {}

		[[nodiscard]] bool check(std::string& fault) const
		{
			return (modules::check(fault) && ...);
		}
	};

	template <typename script_class, typename settings_struct>
	class combat_script : public entity_script
	{
	public:
		using settings_type = settings_struct;

		explicit combat_script(const settings_type& settings) : m_settings(settings) {}
		void initialize([[maybe_unused]] hook_subscriptions& hooks) override {}

		// Each module's attacks, the swings first.
		[[nodiscard]] attack_list attacks() const
		{
			attack_list declared;
			if constexpr (std::is_base_of_v<physical_attack_settings, settings_type>)
			{
				add_physical_attacks(declared, m_settings);
			}
			if constexpr (std::is_base_of_v<spellcasting_settings, settings_type>)
			{
				add_spell_attacks(declared, m_settings);
			}
			return declared;
		}

		[[nodiscard]] static bool applies_to(const creature_template& creature)
		{
			return creature.id == script_class::creature.id;
		}

		[[nodiscard]] static std::vector<named_reference> references()
		{
			std::vector<named_reference> named;
			if constexpr (!requires { script_class::bind_by_id_only; })
			{
				named.emplace_back(script_class::creature);
			}
			if constexpr (requires { settings_type::spell_table; })
			{
				for (const spell_default& shipped : settings_type::spell_table)
				{
					named.emplace_back(shipped.spell);
				}
			}
			return named;
		}

	protected:
		[[nodiscard]] const settings_type& settings() const { return m_settings; }

	private:
		const settings_type& m_settings;
	};

} // namespace hb::server::scripts
