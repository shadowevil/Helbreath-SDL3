#include "world_runtime.h"

#include "persistence_ledger.h"
#include "persistence_player.h"

#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <cstddef>
#include <cstdint>

// HB-0887 S6: hb_player stack_ledger_types, the record of which types the ledger covers and since when. This file and
// the S6 block of persistence_ledger are the only code that knows the table: a change to S6 lands here.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	bool world_runtime::sync_ledger_types(hb::shared::db::database& player)
	{
		const auto stored = read_ledger_types(player);
		if (!stored.has_value())
		{
			log::error("ledger: stack_ledger_types could not be read - the world will not serve");
			return false;
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		m_ledger_boot_seconds = now;
		m_ledger_types.clear();
		write_unit unit = atomic_unit(unit_ledger_types);
		std::size_t opened = 0;
		for (const auto& [item_id, def] : m_items.definitions())
		{
			if (stack_cap(def) == 1)
			{
				continue; // whole: provenance (HB-0885) tracks it
			}
			const auto found = stored->find(item_id);
			if (found != stored->end() && found->second.has_value())
			{
				m_ledger_types[item_id] = *found->second;
				continue;
			}
			// new to the ledger (a type nobody held at 0009, or a max_stack change), or 0009's row not yet stamped
			m_ledger_types[item_id] = now;
			unit.ops.push_back(ledger_type_write(item_id, now));
			++opened;
		}
		std::size_t retired = 0;
		for (const auto& [item_id, opened_at] : *stored)
		{
			if (!m_ledger_types.contains(item_id))
			{
				// whole now (or gone): its balances retire to the sink as each holder loads
				unit.ops.push_back(ledger_type_remove(item_id));
				++retired;
			}
		}
		if (!unit.ops.empty())
		{
			log::info("ledger: {} type(s) joined the ledger at this boot, {} left it", opened, retired);
			m_persistence.enqueue(std::move(unit));
		}
		return true;
	}

	bool world_runtime::ledger_predates(int item_id, std::int64_t held_since) const
	{
		const auto found = m_ledger_types.find(item_id);
		return found != m_ledger_types.end() && held_since < found->second;
	}

	bool world_runtime::ledger_opened_this_boot(int item_id) const
	{
		const auto found = m_ledger_types.find(item_id);
		return found != m_ledger_types.end() && found->second == m_ledger_boot_seconds;
	}

} // namespace hb::server
