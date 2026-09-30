#pragma once

#include "shared/db/database.h"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>

namespace hb::shared::db
{

	// TOLERANT readers over a row_set, for AUTHORED CONTENT: the hb_world loaders (the creature, dialogue, item,
	// shop, spell and spell shop services through server/named_columns.h, and net/cache_service). The column is
	// resolved once, by row_set::find_column; nullopt - a column the set lacks, as a binary newer than its schema
	// sees after a SELECT * - and a NULL both read as the type's zero.
	//
	// CHARACTER data deliberately does not use them: the player and runtime paths read with row_view's strict
	// readers (database.h), which throw where these would hand back a zero that becomes a stat written straight
	// back to hb_player on the next save. CONTENT = tolerant, CHARACTER = strict: pick the side by what the table
	// holds, and do not convert a call site without saying why.
	//
	// A cell arrives as its MODEL column's type (schemata::read_column), so an integer column never yields a
	// double; each numeric reader still takes the other type, which costs nothing.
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
