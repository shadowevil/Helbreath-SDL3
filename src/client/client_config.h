#pragma once

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client::client_config
{

	// nlohmann::json::parse flags, named: client JSON may carry // notes, like the server configs, and a bad
	// document throws instead of yielding a discarded value.
	inline constexpr bool parse_allow_exceptions = true;
	inline constexpr bool parse_ignore_comments = true;

	// Parses any input nlohmann accepts (a stream, a byte range, a container) with comments allowed. Throws on error.
	template <typename... input>
	[[nodiscard]] nlohmann::json parse_with_comments(input&&... source)
	{
		return nlohmann::json::parse(std::forward<input>(source)..., nullptr, parse_allow_exceptions,
		                             parse_ignore_comments);
	}

	// The read-modify-write behind every client.json section save: reads the file (a missing or corrupt one starts
	// from an empty object), replaces `section_name` with `section`, writes it back. False when the file cannot be
	// written. The other sections survive untouched.
	[[nodiscard]] bool save_section(const std::filesystem::path& config_path, std::string_view section_name,
	                                nlohmann::json section);

	// One enum value and the name it travels under in client.json. A table of these is the ONE place a name is
	// spelled; both directions read it, so a value cannot be added to one half only.
	template <typename enum_type>
	struct name_entry
	{
		enum_type value;
		std::string_view name;
	};

	template <typename enum_type, std::size_t count>
	using name_table = std::array<name_entry<enum_type>, count>;

	// The enum value named `text`; an unknown name warns (`key` says which setting) and returns `fallback`.
	template <typename enum_type, std::size_t count>
	[[nodiscard]] enum_type parse_name(const name_table<enum_type, count>& table, const std::string& text,
	                                   enum_type fallback, std::string_view key)
	{
		for (const name_entry<enum_type>& entry : table)
		{
			if (entry.name == text)
			{
				return entry.value;
			}
		}
		hb::log::warning("client.json: unknown {} '{}', using default", key, text);
		return fallback;
	}

	// The name of `value`; a value no row lists (out of range) reads as the table's first row.
	template <typename enum_type, std::size_t count>
	[[nodiscard]] std::string name_of(const name_table<enum_type, count>& table, enum_type value)
	{
		for (const name_entry<enum_type>& entry : table)
		{
			if (entry.value == value)
			{
				return std::string(entry.name);
			}
		}
		return std::string(table.front().name);
	}

} // namespace hb::client::client_config
