#pragma once

#include "shared/db/database.h"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>

namespace hb::shared::db
{

	// TOLERANT readers over a row_set, for AUTHORED CONTENT (the hb_world loaders): a missing column or a NULL reads as
	// zero. CHARACTER data uses row_view's strict readers (database.h), which throw instead.
	[[nodiscard]] inline std::int64_t cell_int(const row_set::row_view& r, std::optional<column_index> column)
	{
		if (!column || *column >= r.width())
		{
			return 0;
		}
		const value& cell = r.cell(*column);
		if (const auto* whole = std::get_if<std::int64_t>(&cell))
		{
			return *whole;
		}
		if (const auto* real = std::get_if<double>(&cell))
		{
			return static_cast<std::int64_t>(*real);
		}
		return 0;
	}

	[[nodiscard]] inline double cell_real(const row_set::row_view& r, std::optional<column_index> column)
	{
		if (!column || *column >= r.width())
		{
			return 0.0;
		}
		const value& cell = r.cell(*column);
		if (const auto* real = std::get_if<double>(&cell))
		{
			return *real;
		}
		if (const auto* whole = std::get_if<std::int64_t>(&cell))
		{
			return static_cast<double>(*whole);
		}
		return 0.0;
	}

	// A reference into the set (no copy), or to one shared empty string when there is no text to give.
	[[nodiscard]] inline const std::string& cell_text(const row_set::row_view& r, std::optional<column_index> column)
	{
		static const std::string no_text;
		if (!column || *column >= r.width())
		{
			return no_text;
		}
		if (const auto* text = std::get_if<std::string>(&r.cell(*column)))
		{
			return *text;
		}
		return no_text;
	}

}
