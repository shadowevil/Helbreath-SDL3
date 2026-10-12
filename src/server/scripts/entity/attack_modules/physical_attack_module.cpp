#include "server/scripts/entity/attack_modules/physical_attack_module.h"

namespace hb::server::scripts
{

	bool physical_attack_settings::check(std::string& fault) const
	{
		if (critical_reach_tiles != no_swing && critical_from_tiles > critical_reach_tiles)
		{
			fault = "'critical_from_tiles' must not be greater than 'critical_reach_tiles'";
			return false;
		}
		if (basic_reach_tiles != no_swing && basic_from_tiles > basic_reach_tiles)
		{
			fault = "'basic_from_tiles' must not be greater than 'basic_reach_tiles'";
			return false;
		}
		return true;
	}

	void add_physical_attacks(attack_list& attacks, const physical_attack_settings& settings)
	{
		if (settings.basic_reach_tiles != physical_attack_settings::no_swing)
		{
			attacks.add({.kind = attack_kind::swing,
			             .reach = {.min_tiles = settings.basic_from_tiles, .max_tiles = settings.basic_reach_tiles}});
		}
		if (settings.critical_reach_tiles != physical_attack_settings::no_swing)
		{
			attacks.add({.kind = attack_kind::swing,
			             .reach = {.min_tiles = settings.critical_from_tiles, .max_tiles = settings.critical_reach_tiles},
			             .critical = true,
			             .critical_bonus = settings.critical_adds_bonus_damage});
		}
	}

} // namespace hb::server::scripts
