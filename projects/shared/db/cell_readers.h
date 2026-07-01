#pragma once

#include "shared/db/database.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace hb::shared::db
{

// Column readers tolerant of SQLite's storage class: an INTEGER column comes back as int64 and a REAL column
// as double, but a value authored as a whole number in a REAL column (or vice versa) can land in the other
// variant, so each reader accepts both. A missing column yields the type's zero. This is the one-place
// tolerant extraction the DB layer leaves to call sites; server services share it instead of re-declaring it.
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

}
