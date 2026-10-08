#include "server/scripts/entity/guard_combat.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>

namespace hb::server::scripts
{

	bool guard_combat::read_bounded(const nlohmann::json& document, std::string_view key, int low, int high, int& field,
	                                std::string& fault)
	{
		const auto found = document.find(key);
		if (found == document.end())
		{
			return true;
		}
		const std::int64_t value = found->is_number_integer() ? found->get<std::int64_t>() : std::int64_t{low} - 1;
		if (value < low || value > high)
		{
			fault = std::format("'{}' must be a whole number from {} to {}", key, low, high);
			return false;
		}
		field = static_cast<int>(value);
		return true;
	}

	guard_combat::settings_type guard_combat::default_settings()
	{
		return {.critical_reach_tiles = default_critical_reach_tiles,
		        .ranged_spell_id = lightning.id,
		        .cast_max_tiles = default_cast_max_tiles,
		        .cast_pause_ms = default_cast_pause_ms};
	}

	bool guard_combat::read_settings(const nlohmann::json& document, settings_type& settings, std::string& fault)
	{
		int spell_id = settings.ranged_spell_id;
		const bool read = read_bounded(document, "critical_reach_tiles", min_reach_tiles, max_critical_reach_tiles,
		                               settings.critical_reach_tiles, fault) &&
		                  read_bounded(document, "ranged_spell_id", no_spell, max_spell_id, spell_id, fault) &&
		                  read_bounded(document, "cast_max_tiles", min_cast_max_tiles, max_cast_max_tiles,
		                               settings.cast_max_tiles, fault) &&
		                  read_bounded(document, "cast_pause_ms", no_pause, max_cast_pause_ms, settings.cast_pause_ms,
		                               fault);
		settings.ranged_spell_id = spell_id;
		// The spell swing always starts past the critical reach.
		settings.cast_max_tiles = std::max(settings.cast_max_tiles, settings.critical_reach_tiles + 1);
		return read;
	}

	nlohmann::json guard_combat::write_settings(const settings_type& settings)
	{
		return {{"critical_reach_tiles", settings.critical_reach_tiles},
		        {"ranged_spell_id", settings.ranged_spell_id},
		        {"cast_max_tiles", settings.cast_max_tiles},
		        {"cast_pause_ms", settings.cast_pause_ms}};
	}

	void guard_combat::subscribe(hook_subscriptions& hooks)
	{
		hooks.subscribe<creature_choose_action>(this, &guard_combat::on_choose_action);
		hooks.subscribe<creature_cast_refused>(this, &guard_combat::on_cast_refused);
	}

	bool guard_combat::may_cast(script_world& world, std::uint32_t self_guid, std::int64_t now_ms) const
	{
		return m_settings.ranged_spell_id != no_spell && now_ms >= m_next_cast_ms &&
		       world.can_afford(self_guid, m_settings.ranged_spell_id);
	}

	hook_flow guard_combat::on_choose_action(creature_choose_action& hook)
	{
		const creature_view& self = hook.context.view();
		script_world& world = hook.context.world();
		const std::int64_t now_ms = hook.context.now_ms();
		const bool can_cast = may_cast(world, self.guid(), now_ms);
		// It attacks out to the spell swing's reach when it can cast, else only within the critical reach; the chase
		// closes to whichever it chose.
		hook.reach_tiles = can_cast ? m_settings.cast_max_tiles : m_settings.critical_reach_tiles;
		hook.critical = true;
		const std::optional<int> gap = world.distance(self.guid(), hook.target_id);
		if (!can_cast || !gap.has_value() || *gap <= m_settings.critical_reach_tiles ||
		    *gap > m_settings.cast_max_tiles)
		{
			return hook_flow::proceed;
		}
		// Past the critical reach: the swing carries the spell, and the spell's damage is what lands.
		hook.critical = false;
		hook.spell_id = m_settings.ranged_spell_id;
		hook.spell_as_swing = true;
		m_pause_before_ms = m_next_cast_ms;
		m_next_cast_ms = now_ms + m_settings.cast_pause_ms;
		return hook_flow::proceed;
	}

	hook_flow guard_combat::on_cast_refused(creature_cast_refused& hook)
	{
		// A refused cast never went out, so it starts no pause - except one out of the spell's range, which keeps it:
		// a target past the spell's reach is then asked about once a pause, not at every tick of the chase.
		if (hook.spell_id == m_settings.ranged_spell_id && hook.reason != cast_refusal::out_of_range)
		{
			m_next_cast_ms = m_pause_before_ms;
		}
		return hook_flow::proceed;
	}

} // namespace hb::server::scripts
