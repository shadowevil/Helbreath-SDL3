#pragma once

#include "shared/db/database.h"
#include "shared/util/log.h"

#include <algorithm>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace hb::server
{

	// Sort each bucket's vector ascending by a member field. The db access layer has no ORDER BY, so
	// services that group loaded rows into per-key buckets impose their display order here after load.
	template <class bucket_map, class element_type, class field_type>
	void sort_buckets_by_order(bucket_map& buckets, field_type element_type::*field)
	{
		for (auto& [key, entries] : buckets)
		{
			std::sort(entries.begin(), entries.end(),
			          [field](const element_type& a, const element_type& b) { return a.*field < b.*field; });
		}
	}

	// WHAT ONE CATALOG LOAD NOTICED (HB-0253): every row it dropped or repaired, logged as it is found, and whether
	// a read failed. A boot serves past its faults; a live reload that brings a NEW one is refused.
	class load_report
	{
	public:
		// A row dropped, skipped or clamped: logged as a warning and remembered.
		template <typename... arguments>
		void fault(std::format_string<arguments...> format, arguments&&... values)
		{
			m_faults.push_back(std::format(format, std::forward<arguments>(values)...));
			hb::log::warning("{}", m_faults.back());
		}

		// The same, for a fault that disables part of the catalog: logged as an error.
		template <typename... arguments>
		void severe(std::format_string<arguments...> format, arguments&&... values)
		{
			m_faults.push_back(std::format(format, std::forward<arguments>(values)...));
			hb::log::error("{}", m_faults.back());
		}

		// database::select_rows, with a failure remembered: an empty set is otherwise both "no rows" and "failed".
		[[nodiscard]] hb::shared::db::row_set read(hb::shared::db::database& world, const std::string& table,
		                                           const std::vector<std::string>& columns,
		                                           const hb::shared::db::where& condition)
		{
			hb::shared::db::row_set rows = world.select_rows(table, columns, condition);
			if (world.last_failure().kind != hb::shared::db::failure_kind::none)
			{
				m_failed_read = table;
			}
			return rows;
		}

		[[nodiscard]] const std::vector<std::string>& faults() const
		{
			return m_faults;
		}

		// The table of the last read that failed, empty when every read answered.
		[[nodiscard]] const std::string& failed_read() const
		{
			return m_failed_read;
		}

		// The first fault here that `serving` does not carry, or nullptr: what a reload is refused for.
		[[nodiscard]] const std::string* first_new_fault(const load_report& serving) const
		{
			for (const std::string& entry : m_faults)
			{
				if (std::find(serving.m_faults.begin(), serving.m_faults.end(), entry) == serving.m_faults.end())
				{
					return &entry;
				}
			}
			return nullptr;
		}

	private:
		std::vector<std::string> m_faults;
		std::string m_failed_read;
	};

} // namespace hb::server
