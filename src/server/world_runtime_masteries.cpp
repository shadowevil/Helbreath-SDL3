#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

// The world runtime's masteries (HB-0489, skills plan sect. 7.7): the roster, the character's values, and the one
// write path. Members declared in world_runtime.h.

namespace hb::server
{

	void world_runtime::load_mastery_roster()
	{
		namespace net = hb::shared::net;
		m_mastery_roster = net::parse_masteries_blob(m_cache.structure_bytes(net::cache_resource::masteries));
	}

	const hb::shared::net::mastery_cache_row* world_runtime::mastery_of(int mastery_id) const
	{
		const auto found = std::ranges::find_if(m_mastery_roster, [mastery_id](const hb::shared::net::mastery_cache_row& row)
		                                        { return row.id == mastery_id; });
		return found != m_mastery_roster.end() ? &*found : nullptr;
	}

	bool world_runtime::item_masteries_resolve(std::string& fault) const
	{
		for (const auto& [id, item] : m_items.definitions())
		{
			if (mastery_of(item.mastery_id) == nullptr)
			{
				fault = std::format("items: '{}' (id {}) names mastery_id {}, which masteries has no row for",
				                    item.item_name, item.id, item.mastery_id);
				return false;
			}
		}
		return true;
	}

	void world_runtime::load_character_masteries(client_session& session, const std::vector<stored_mastery>& masteries)
	{
		session.masteries.clear();
		for (const stored_mastery& row : masteries)
		{
			const auto mastery_id = static_cast<int>(row.mastery_id);
			if (mastery_of(mastery_id) == nullptr)
			{
				log::warning("masteries: character {} holds mastery id {}, which the roster did not load - kept in the "
				             "table, not served",
				             session.character_id, mastery_id);
				continue;
			}
			session.masteries.push_back(hb::shared::net::character_mastery_entry{
				.mastery_id = static_cast<std::uint8_t>(mastery_id),
				.mastery = static_cast<std::uint8_t>(
					std::clamp<std::int64_t>(row.mastery, 0, hb::shared::net::mastery_max)),
				.progress = static_cast<std::uint32_t>(
					std::clamp<std::int64_t>(row.progress, 0, std::numeric_limits<std::uint32_t>::max()))});
		}
		std::ranges::sort(session.masteries, {}, &hb::shared::net::character_mastery_entry::mastery_id);
	}

	void world_runtime::send_character_masteries(client_session& session)
	{
		hb::shared::net::character_masteries message;
		message.masteries = session.masteries;
		session.conn.queue_message(message.serialize());
	}

	bool world_runtime::set_mastery(client_session& session, int mastery_id, int mastery, std::uint32_t progress)
	{
		if (mastery_of(mastery_id) == nullptr)
		{
			return false;
		}
		const auto value = static_cast<std::uint8_t>(std::clamp<int>(mastery, 0, hb::shared::net::mastery_max));
		const auto held = std::ranges::find(session.masteries, static_cast<std::uint8_t>(mastery_id),
		                                    &hb::shared::net::character_mastery_entry::mastery_id);
		if (held != session.masteries.end())
		{
			held->mastery = value;
			held->progress = progress;
		}
		else
		{
			session.masteries.push_back(hb::shared::net::character_mastery_entry{
				.mastery_id = static_cast<std::uint8_t>(mastery_id), .mastery = value, .progress = progress});
			std::ranges::sort(session.masteries, {}, &hb::shared::net::character_mastery_entry::mastery_id);
		}
		write_unit unit = atomic_unit(unit_mastery_set);
		unit.ops.push_back(mastery_row_overwrite(session.character_id, mastery_id, value, progress));
		enqueue_player_unit(session.character_id, std::move(unit));
		send_character_masteries(session);
		return true;
	}

} // namespace hb::server
