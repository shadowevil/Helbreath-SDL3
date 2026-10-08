#include "server/scripts/entity/critical_and_spell/critical_and_spell_combat.h"

namespace hb::server::scripts
{

	attack_list critical_and_spell_combat::attacks() const
	{
		using settings = critical_and_spell_settings;
		const int critical_reach = m_settings.critical_reach_tiles;
		const attack_option critical_swing{
			.kind = attack_kind::swing,
			.reach = {.min_tiles = settings::min_reach_tiles, .max_tiles = critical_reach},
			.critical = true};
		const attack_option spell_swing{
			.kind = attack_kind::spell,
			.spell_id = m_settings.ranged_spell_id,
			.reach = {.min_tiles = critical_reach + settings::spell_past_critical_tiles,
		              .max_tiles = m_settings.cast_max_tiles},
			.cast_with_swing = true,
			.cooldown_ms = m_settings.cast_pause_ms};
		return {critical_swing, spell_swing};
	}

} // namespace hb::server::scripts
