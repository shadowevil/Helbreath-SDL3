#pragma once

#include <nlohmann/json.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// A SCRIPT'S SETTINGS AS ONE STRUCT (HB-0403, user 2026-10-07: "defining a struct which gets populated by the
// framework or fails"). The struct's default member initializers are the defaults; its `fields` table names each
// JSON key, the member it fills and the bounds a file must keep:
//
//   struct my_settings
//   {
//       int reach_tiles = default_reach_tiles;
//       static constexpr auto fields = std::tuple{
//           whole_number("reach_tiles", &my_settings::reach_tiles, min_reach_tiles, max_reach_tiles)};
//       bool check(std::string& fault) const;   // optional: a rule across fields, after every field is read
//   };
//
// The framework reads a file onto a fresh my_settings{} (an absent key keeps its default, a present key out of
// bounds faults the whole file, a key the table does not name is warned about and ignored), writes every field in
// table order (an ordered_json document), and writes the default file from my_settings{}.
// A new kind of field is one more struct with read() and write(): here a whole number, a list, a text and a flag; a
// script may also declare its own (the spell list of spellcasting_module.h).

namespace hb::server::scripts
{

	// Whether a JSON value is a whole number inside [low, high].
	[[nodiscard]] inline bool is_whole_number_in(const nlohmann::json& value, std::int64_t low, std::int64_t high)
	{
		return value.is_number_integer() && value.get<std::int64_t>() >= low && value.get<std::int64_t>() <= high;
	}

	// One whole number, inside [low, high].
	template <typename owner_type, std::integral value_type>
	struct whole_number_field
	{
		std::string_view key;
		value_type owner_type::*member = nullptr;
		std::int64_t low = 0;
		std::int64_t high = 0;

		[[nodiscard]] bool read(const nlohmann::json& value, owner_type& settings, std::string& fault) const
		{
			if (!is_whole_number_in(value, low, high))
			{
				fault = std::format("'{}' must be a whole number from {} to {}", key, low, high);
				return false;
			}
			settings.*member = static_cast<value_type>(value.get<std::int64_t>());
			return true;
		}
		void write(nlohmann::ordered_json& document, const owner_type& settings) const
		{
			document[std::string(key)] = settings.*member;
		}
	};

	// A list of whole numbers, each inside [low, high].
	template <typename owner_type, std::integral value_type>
	struct whole_number_list_field
	{
		std::string_view key;
		std::vector<value_type> owner_type::*member = nullptr;
		std::int64_t low = 0;
		std::int64_t high = 0;

		[[nodiscard]] bool read(const nlohmann::json& value, owner_type& settings, std::string& fault) const
		{
			const auto in_bounds = [this](const nlohmann::json& element)
			{
				return is_whole_number_in(element, low, high);
			};
			if (!value.is_array() || !std::all_of(value.begin(), value.end(), in_bounds))
			{
				fault = std::format("'{}' holds whole numbers from {} to {}", key, low, high);
				return false;
			}
			std::vector<value_type> read_values;
			for (const nlohmann::json& element : value)
			{
				read_values.push_back(static_cast<value_type>(element.get<std::int64_t>()));
			}
			settings.*member = std::move(read_values);
			return true;
		}
		void write(nlohmann::ordered_json& document, const owner_type& settings) const
		{
			document[std::string(key)] = settings.*member;
		}
	};

	// One text, at most `max_length` bytes long (empty is allowed).
	template <typename owner_type>
	struct text_field
	{
		std::string_view key;
		std::string owner_type::*member = nullptr;
		std::size_t max_length = 0;

		[[nodiscard]] bool read(const nlohmann::json& value, owner_type& settings, std::string& fault) const
		{
			if (!value.is_string() || value.get_ref<const std::string&>().size() > max_length)
			{
				fault = std::format("'{}' must be a text of at most {} characters", key, max_length);
				return false;
			}
			settings.*member = value.get<std::string>();
			return true;
		}
		void write(nlohmann::ordered_json& document, const owner_type& settings) const
		{
			document[std::string(key)] = settings.*member;
		}
	};

	// One flag: JSON true or false.
	template <typename owner_type>
	struct flag_field
	{
		std::string_view key;
		bool owner_type::*member = nullptr;

		[[nodiscard]] bool read(const nlohmann::json& value, owner_type& settings, std::string& fault) const
		{
			if (!value.is_boolean())
			{
				fault = std::format("'{}' must be true or false", key);
				return false;
			}
			settings.*member = value.get<bool>();
			return true;
		}
		void write(nlohmann::ordered_json& document, const owner_type& settings) const
		{
			document[std::string(key)] = settings.*member;
		}
	};

	// The table's spellings: whole_number("key", &my_settings::member, low, high), the same for a list,
	// text("key", &my_settings::member, max_length) and flag("key", &my_settings::member).
	template <typename owner_type>
	[[nodiscard]] constexpr text_field<owner_type> text(std::string_view key, std::string owner_type::*member,
	                                                    std::size_t max_length)
	{
		return {.key = key, .member = member, .max_length = max_length};
	}
	template <typename owner_type>
	[[nodiscard]] constexpr flag_field<owner_type> flag(std::string_view key, bool owner_type::*member)
	{
		return {.key = key, .member = member};
	}
	template <typename owner_type, std::integral value_type>
	[[nodiscard]] constexpr whole_number_field<owner_type, value_type> whole_number(std::string_view key,
	                                                                               value_type owner_type::*member,
	                                                                               std::int64_t low, std::int64_t high)
	{
		return {.key = key, .member = member, .low = low, .high = high};
	}
	template <typename owner_type, std::integral value_type>
	[[nodiscard]] constexpr whole_number_list_field<owner_type, value_type>
	whole_number_list(std::string_view key, std::vector<value_type> owner_type::*member, std::int64_t low,
	                  std::int64_t high)
	{
		return {.key = key, .member = member, .low = low, .high = high};
	}

	template <typename settings_type>
	concept declares_setting_check = requires(const settings_type& settings, std::string& fault) {
		{ settings.check(fault) } -> std::same_as<bool>;
	};

	// A document read onto `settings` key by key, then the struct's own check. False leaves the fault; the caller
	// discards the half-read struct (all or nothing).
	template <typename settings_type>
	[[nodiscard]] bool read_setting_fields(const nlohmann::json& document, settings_type& settings, std::string& fault)
	{
		const auto read_one = [&](const auto& field)
		{
			const auto found = document.find(field.key);
			return found == document.end() || field.read(*found, settings, fault);
		};
		const bool read =
			std::apply([&](const auto&... field) { return (read_one(field) && ...); }, settings_type::fields);
		if constexpr (declares_setting_check<settings_type>)
		{
			return read && settings.check(fault);
		}
		else
		{
			return read;
		}
	}

	// Whether the struct's table names `key`.
	template <typename settings_type>
	[[nodiscard]] bool has_setting_field(std::string_view key)
	{
		return std::apply([key](const auto&... field) { return ((field.key == key) || ...); }, settings_type::fields);
	}

	// Every field of `settings`, one key each, in table order.
	template <typename settings_type>
	[[nodiscard]] nlohmann::ordered_json write_setting_fields(const settings_type& settings)
	{
		nlohmann::ordered_json document = nlohmann::ordered_json::object();
		std::apply([&](const auto&... field) { (field.write(document, settings), ...); }, settings_type::fields);
		return document;
	}

} // namespace hb::server::scripts
