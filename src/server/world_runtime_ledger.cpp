#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/util/log.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

// HB-0794: the world runtime's side of the player ledger - the boot sweep and the taps shared by several paths.
// Members declared in world_runtime.h; the store is player_ledger.h.

namespace hb::server
{

	void world_runtime::sweep_player_ledgers(hb::shared::db::database& player)
	{
		if (!m_ledger.is_open())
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
		// A failed read is not "no characters": sweeping on it would delete every ledger. The call clears the
		// connection's failure first (begin_call), so any failure recorded now, a fetch error mid-read included, is
		// this read's, even should a partial count come back.
		if (read < 0 || player.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			log::warning("ledger: the characters read failed - the boot sweep is skipped, every ledger file stays");
			return;
		}
		m_ledger.sweep(std::move(existing));
	}

	void world_runtime::ledger_note_strike(const client_session& attacker, bool landed, bool critical)
	{
		if (!landed)
		{
			m_ledger.add(attacker.character_id, ledger_stat::physical_misses);
			return;
		}
		m_ledger.add(attacker.character_id, ledger_stat::physical_hits);
		if (critical)
		{
			m_ledger.add(attacker.character_id, ledger_stat::critical_hits);
		}
	}

	void world_runtime::ledger_note_harm(const health_source& source, const client_session* victim_player,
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
				m_ledger.add(attacker, ledger_stat::damage_dealt_players, amount);
			}
			else
			{
				m_ledger.add(attacker, ledger_stat::damage_dealt_creatures, amount);
				m_ledger.add(attacker, ledger_table::damage_to_creature, victim_creature_id, amount);
			}
		}
		if (victim_player == nullptr)
		{
			return;
		}
		if (source.player != nullptr)
		{
			m_ledger.add(victim_player->character_id, ledger_stat::damage_taken_players, amount);
		}
		else if (find_npc(source.id) != nullptr)
		{
			m_ledger.add(victim_player->character_id, ledger_stat::damage_taken_creatures, amount);
		}
	}

	void world_runtime::ledger_note_death(const client_session& victim, const health_source& source, bool self_inflicted)
	{
		if (source.player != nullptr && !self_inflicted)
		{
			m_ledger.add(victim.character_id, ledger_stat::deaths_by_player);
			m_ledger.add(source.player->character_id, ledger_stat::player_kills);
			return;
		}
		if (const npc* killer = self_inflicted ? nullptr : find_npc(source.id); killer != nullptr)
		{
			m_ledger.add(victim.character_id, ledger_stat::deaths_by_creature);
			m_ledger.add(victim.character_id, ledger_table::deaths_to_creature, killer->creature_id);
			return;
		}
		m_ledger.add(victim.character_id, ledger_stat::deaths_other);
	}

} // namespace hb::server
