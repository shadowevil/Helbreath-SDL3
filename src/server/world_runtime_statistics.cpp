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

	void world_runtime::handle_statistics_request(client_session& session,
	                                              const hb::shared::net::statistics_request& request, double now)
	{
		using hb::shared::net::statistics_request;
		if (request.subscribe == statistics_request::unsubscribe_value)
		{
			session.statistics_subscribed = false;
			session.statistics_owed = false;
			return;
		}
		if (request.subscribe != statistics_request::subscribe_value)
		{
			log::warning("world: refused statistics_request with subscribe {} (character {})",
			             static_cast<int>(request.subscribe), session.character_id);
			return;
		}
		session.statistics_subscribed = true;
		session.statistics_owed = true;
		// At most one snapshot per push interval, however often the tab is opened: inside it the next pass sends.
		const bool sent_recently = session.statistics_sent_at >= 0.0 &&
		                           now - session.statistics_sent_at < m_statistics_tuning.push_seconds;
		if (!sent_recently)
		{
			static_cast<void>(send_statistics_snapshot(session, now));
		}
	}

	bool world_runtime::send_statistics_snapshot(client_session& session, double now)
	{
		statistics_view view;
		const statistics_view_state state = m_statistics.view(session.character_id, statistics_time::now(), view);
		if (state == statistics_view_state::loading)
		{
			session.statistics_owed = true; // sent once the writer's read of the file lands
			return false;
		}
		const bool moved = state == statistics_view_state::ready && view.revision != session.statistics_sent_revision;
		if (!session.statistics_owed && !moved)
		{
			return false;
		}
		// Offline (no session open): both blocks go empty.
		hb::shared::net::statistics_snapshot snapshot;
		if (state == statistics_view_state::ready)
		{
			snapshot.session = player_statistics_store::wire_block_of(view.session);
			snapshot.lifetime = player_statistics_store::wire_block_of(view.lifetime);
		}
		session.conn.queue_message(snapshot.serialize());
		session.statistics_sent_revision = view.revision;
		session.statistics_sent_at = now;
		session.statistics_owed = false;
		return true;
	}

	void world_runtime::flush_statistics_pushes(double now)
	{
		const bool landed = m_statistics.take_landed(); // a read any caller took since the last pass counts
		const bool due = now - m_last_statistics_push_seconds >= m_statistics_tuning.push_seconds;
		if (!due && !landed)
		{
			return;
		}
		if (due)
		{
			m_last_statistics_push_seconds = now;
		}
		for (client_session& session : m_clients)
		{
			if (!session.entered || !session.statistics_subscribed)
			{
				continue;
			}
			// Between passes only an owed snapshot whose lifetime read just landed goes, and only past the rate limit.
			const bool rate_free = session.statistics_sent_at < 0.0 ||
			                       now - session.statistics_sent_at >= m_statistics_tuning.push_seconds;
			if (!due && !(session.statistics_owed && rate_free))
			{
				continue;
			}
			static_cast<void>(send_statistics_snapshot(session, now));
		}
	}

} // namespace hb::server
