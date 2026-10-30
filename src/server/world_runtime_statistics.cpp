#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/util/log.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

// HB-0794: the world runtime's side of the player statistics - the boot sweep and the taps shared by several paths.
// Members declared in world_runtime.h; the store is player_statistics.h.

namespace hb::server
{

	void world_runtime::sweep_player_statistics(hb::shared::db::database& player)
	{
		if (!m_statistics.is_open())
		{
			return;
		}
		constexpr std::string_view character_key = "id";
		constexpr std::string_view created_key = "created_at"; // the identity check against a reused id
		std::unordered_map<std::int64_t, std::int64_t> existing;
		const std::int64_t read = player.for_each_row(
			std::string(characters_table), {std::string(character_key), std::string(created_key)}, {},
			[&existing](const hb::shared::db::live_row& row)
			{
				existing[row.int64(0)] = row.int64(1);
				return true;
			});
		// A failed read is not "no characters": sweeping on it would delete every statistics. The call clears the
		// connection's failure first (begin_call), so any failure recorded now, a fetch error mid-read included, is
		// this read's, even should a partial count come back.
		if (read < 0 || player.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::warning("statistics: the characters read failed - the boot sweep is skipped, every statistics file stays");
			return;
		}
		m_statistics.sweep(std::move(existing));
	}

	void world_runtime::statistics_note_strike(const client_session& attacker, bool landed, bool critical)
	{
		if (!landed)
		{
			m_statistics.add(attacker.character_id, statistic::physical_misses);
			return;
		}
		m_statistics.add(attacker.character_id, statistic::physical_hits);
		if (critical)
		{
			m_statistics.add(attacker.character_id, statistic::critical_hits);
		}
	}

	void world_runtime::statistics_note_harm(const health_source& source, const client_session* victim_player,
	                                     int victim_creature_id, int hp_lost, bool self_inflicted)
	{
		if (hp_lost <= 0 || self_inflicted)
		{
			return;
		}
		const std::uint64_t amount = static_cast<std::uint64_t>(hp_lost);
		if (source.player != nullptr)
		{
			const std::int64_t attacker = source.player->character_id;
			if (victim_player != nullptr)
			{
				m_statistics.add(attacker, statistic::damage_dealt_players, amount);
			}
			else
			{
				m_statistics.add(attacker, statistic::damage_dealt_creatures, amount);
				m_statistics.add(attacker, statistic_table::damage_to_creature, victim_creature_id, amount);
			}
		}
		if (victim_player == nullptr)
		{
			return;
		}
		if (source.player != nullptr)
		{
			m_statistics.add(victim_player->character_id, statistic::damage_taken_players, amount);
		}
		else if (find_npc(source.id) != nullptr)
		{
			m_statistics.add(victim_player->character_id, statistic::damage_taken_creatures, amount);
		}
	}

	void world_runtime::statistics_note_death(const client_session& victim, const health_source& source, bool self_inflicted)
	{
		if (source.player != nullptr && !self_inflicted)
		{
			m_statistics.add(victim.character_id, statistic::deaths_by_player);
			m_statistics.add(source.player->character_id, statistic::player_kills);
			return;
		}
		if (const npc* killer = self_inflicted ? nullptr : find_npc(source.id); killer != nullptr)
		{
			m_statistics.add(victim.character_id, statistic::deaths_by_creature);
			m_statistics.add(victim.character_id, statistic_table::deaths_to_creature, killer->creature_id);
			return;
		}
		m_statistics.add(victim.character_id, statistic::deaths_other);
	}

} // namespace hb::server
