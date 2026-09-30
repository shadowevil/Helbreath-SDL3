#pragma once

#include "shared/db/database.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace hb::shared::db
{

	// Column readers tolerant of SQLite's storage class: an INTEGER column comes back as int64 and a REAL column
	// as double, but a value authored as a whole number in a REAL column (or vice versa) can land in the other
	// variant, so each reader accepts both. A missing column yields the type's zero.
	//
	// HALF OF THAT IS NOW HISTORY, AND THE READERS ARE KEPT ANYWAY. Since the layer moved onto schemata,
	// `database::select` reads through schemata::read_column, which returns what the MODEL says the COLUMN is
	// (shared/db/models/), not what SQLite stored for the value. So a column declared INTEGER now always arrives
	// as int64 even where a row holds 1.0, and a REAL always as double: the cross-variant case these readers were
	// written for cannot occur on a modelled column any more.
	// What remains, and is the reason they stay, is the OTHER tolerance - a column simply ABSENT from the row,
	// which is what a running binary sees when it is newer than the database it opened. That case is unchanged
	// and still yields the type's zero.
	//
	// WHO USES THESE, AND WHO DELIBERATELY DOES NOT. The tolerance is right for AUTHORED CONTENT - the world.db
	// tables a migration seeds, where a column the running binary predates is simply absent from a SELECT * and
	// must read as its default rather than throw. Every content loader takes that route: creature_service,
	// dialogue_service, item_service, shop_service, spell_service, net/cache_service.
	//
	// The PLAYER and RUNTIME paths (server/world_runtime.cpp, server/map_service.cpp,
	// loginserver/accounts.cpp) deliberately do NOT, and read `std::get<std::int64_t>(row.at(key))` instead.
	// That is strict on purpose and is not an oversight: a missing or misnamed column there throws at the first
	// row, where these readers would hand back a zero that becomes a stat, a level or an item quantity written
	// straight back to player.db on the next save. Loud beats silent for character data.
	//
	// The split is therefore CONTENT = tolerant, CHARACTER = strict. Neither side is free: the strict side can
	// take the world server down on a bad_variant_access where the tolerant side would only corrupt one row.
	// Which failure mode each new call site wants is a decision, not a style choice - pick the side by what the
	// table holds, and do not convert an existing one without saying why.
	[[nodiscard]] inline std::int64_t cell_int(const row& r, std::string_view key)
	{
		const auto found = r.find(std::string(key));
		if (found == r.end())
		{
			return 0;
		}
		if (const auto* whole = std::get_if<std::int64_t>(&found->second))
		{
			return *whole;
		}
		if (const auto* real = std::get_if<double>(&found->second))
		{
			return static_cast<std::int64_t>(*real);
		}
		return 0;
	}

	[[nodiscard]] inline double cell_real(const row& r, std::string_view key)
	{
		const auto found = r.find(std::string(key));
		if (found == r.end())
		{
			return 0.0;
		}
		if (const auto* real = std::get_if<double>(&found->second))
		{
			return *real;
		}
		if (const auto* whole = std::get_if<std::int64_t>(&found->second))
		{
			return static_cast<double>(*whole);
		}
		return 0.0;
	}

	[[nodiscard]] inline std::string cell_text(const row& r, std::string_view key)
	{
		const auto found = r.find(std::string(key));
		if (found == r.end())
		{
			return {};
		}
		if (const auto* text = std::get_if<std::string>(&found->second))
		{
			return *text;
		}
		return {};
	}

	// THE SAME TOLERANCE OVER A row_set (db_off_tick C9): the column is resolved once, by
	// row_set::find_column, and nullopt - a column the set lacks - reads as the type's zero, as a missing
	// key does above. A NULL reads as zero too.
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
