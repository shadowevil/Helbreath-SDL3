#pragma once

#include "shared/db/cell_readers.h"
#include "shared/db/database.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hb::server
{

	// A row_set's columns by name, worked out ONCE per table, for the boot loaders that read a SELECT * (their
	// content is tolerant: a column the set lacks reads as the type's zero, and has() tells the loader so). A cell
	// read is one hash of a short name and an index - no map per row (db_off_tick C9) - so a loader reads as it
	// did with hb::shared::db::cell_int(row, "name"), with the table's own `columns` in front of the row.
	class named_columns
	{
	public:
		explicit named_columns(const hb::shared::db::row_set& set)
		{
			m_positions.reserve(set.columns().size());
			for (hb::shared::db::column_index at = 0; at < set.columns().size(); ++at)
			{
				m_positions.emplace(set.columns()[at], at);
			}
		}

		[[nodiscard]] std::optional<hb::shared::db::column_index> find(std::string_view name) const
		{
			const auto found = m_positions.find(name);
			if (found == m_positions.end())
			{
				return std::nullopt;
			}
			return found->second;
		}

		[[nodiscard]] bool has(std::string_view name) const
		{
			return m_positions.contains(name);
		}

		[[nodiscard]] std::int64_t integer(const hb::shared::db::row_set::row_view& row, std::string_view name) const
		{
			return hb::shared::db::cell_int(row, find(name));
		}

		[[nodiscard]] double real(const hb::shared::db::row_set::row_view& row, std::string_view name) const
		{
			return hb::shared::db::cell_real(row, find(name));
		}

		// A reference into the set, or to one shared empty string.
		[[nodiscard]] const std::string& text(const hb::shared::db::row_set::row_view& row, std::string_view name) const
		{
			return hb::shared::db::cell_text(row, find(name));
		}

	private:
		struct name_hash
		{
			using is_transparent = void;

			[[nodiscard]] std::size_t operator()(std::string_view name) const
			{
				return std::hash<std::string_view>{}(name);
			}
		};

		std::unordered_map<std::string, hb::shared::db::column_index, name_hash, std::equal_to<>> m_positions;
	};

} // namespace hb::server
