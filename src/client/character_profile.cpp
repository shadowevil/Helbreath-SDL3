#include "character_profile.h"

#include "client_config.h" // parse_with_comments

#include "shared/util/config.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>

namespace hb::client::character_profile
{

	namespace
	{
		constexpr std::string_view key_version = "version";
		constexpr std::string_view key_character_name = "character_name";
		constexpr std::string_view key_spell_slots = "spell_slots";
		constexpr std::string_view key_layout = "layout";
		constexpr std::string_view key_windows = "windows";
		constexpr std::string_view key_chat_log = "chat_log";
		constexpr std::string_view key_open = "open";
		constexpr std::string_view key_x = "x";
		constexpr std::string_view key_y = "y";
		constexpr std::string_view key_width = "width";
		constexpr std::string_view key_height = "height";
		constexpr std::int64_t max_layout_extent = 16384; // far past any window; a wild value is clamped, not trusted
		constexpr std::size_t max_layout_windows = 64;    // a hand-edited file cannot grow the map without bound
		constexpr std::size_t max_window_name_length = 32;
		constexpr std::string_view bad_suffix = ".bad"; // an unreadable file is moved here, never overwritten
		constexpr std::string_view fallback_stem = "profile"; // the stem of a name with nothing usable in it
		constexpr std::string_view hash_separator = "-";
		constexpr int max_bad_copies = 1000; // numbered .bad copies tried before giving up
		constexpr std::int64_t max_spell_id = std::numeric_limits<std::uint16_t>::max();
		constexpr std::size_t max_stem_length = 64; // far past a character name; keeps the path short
		constexpr std::uint32_t fnv_offset = 2166136261U; // FNV-1a 32-bit, to tell sanitised names apart
		constexpr std::uint32_t fnv_prime = 16777619U;
		// Windows device names, reserved as a stem with or without an extension
		constexpr std::array<std::string_view, 22> reserved_names = {
			"con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4", "com5", "com6", "com7",
			"com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};

		std::string hash_suffix(std::string_view folded_name)
		{
			std::uint32_t hash = fnv_offset;
			for (const char c : folded_name)
			{
				hash = (hash ^ static_cast<std::uint8_t>(c)) * fnv_prime;
			}
			return std::format("{}{:08x}", hash_separator, hash);
		}

		bool allowed_char(char c)
		{
			return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
		}

		bool is_reserved(std::string_view stem)
		{
			const std::size_t dot = stem.find('.'); // "con.txt" is the device too
			const std::string_view base = stem.substr(0, dot);
			return std::find(reserved_names.begin(), reserved_names.end(), base) != reserved_names.end();
		}

		// A parsable file that is not a usable document throws, so it is moved aside like a corrupt one.
		spell_slots read_slots(const nlohmann::json& document)
		{
			spell_slots slots{};
			const auto found = document.find(std::string(key_spell_slots));
			if (found == document.end() || !found->is_array())
			{
				return slots;
			}
			for (std::size_t i = 0; i < spell_slot_count && i < found->size(); ++i)
			{
				const nlohmann::json& id = (*found)[i];
				// one bad slot is empty; the rest stand
				slots[i] = id.is_number_integer()
				               ? static_cast<std::uint16_t>(std::clamp(id.get<std::int64_t>(), std::int64_t{0}, max_spell_id))
				               : 0;
			}
			return slots;
		}

		int read_extent(const nlohmann::json& object, std::string_view key)
		{
			const auto found = object.find(std::string(key));
			if (found == object.end() || !found->is_number_integer())
			{
				return 0;
			}
			return static_cast<int>(std::clamp(found->get<std::int64_t>(), std::int64_t{0}, max_layout_extent));
		}

		// one bad window entry is skipped, the rest stand
		profile_layout read_layout(const nlohmann::json& document)
		{
			profile_layout layout;
			const auto found = document.find(std::string(key_layout));
			if (found == document.end() || !found->is_object())
			{
				return layout;
			}
			const auto windows = found->find(std::string(key_windows));
			if (windows != found->end() && windows->is_object())
			{
				for (const auto& [name, saved] : windows->items())
				{
					if (!saved.is_object() || name.empty() || name.size() > max_window_name_length
					    || layout.windows.size() >= max_layout_windows)
					{
						continue;
					}
					window_layout window;
					const auto open = saved.find(std::string(key_open));
					window.open = open != saved.end() && open->is_boolean() && open->get<bool>();
					window.x = read_extent(saved, key_x);
					window.y = read_extent(saved, key_y);
					window.width = read_extent(saved, key_width);
					window.height = read_extent(saved, key_height);
					layout.windows[name] = window;
				}
			}
			const auto chat_log = found->find(std::string(key_chat_log));
			if (chat_log != found->end() && chat_log->is_object())
			{
				layout.chat_log = {read_extent(*chat_log, key_width), read_extent(*chat_log, key_height)};
			}
			return layout;
		}

		nlohmann::json layout_to_json(const profile_layout& layout)
		{
			nlohmann::json windows = nlohmann::json::object();
			for (const auto& [name, window] : layout.windows)
			{
				windows[name] = {{std::string(key_open), window.open},
				                 {std::string(key_x), window.x},
				                 {std::string(key_y), window.y},
				                 {std::string(key_width), window.width},
				                 {std::string(key_height), window.height}};
			}
			nlohmann::json out = nlohmann::json::object();
			out[std::string(key_windows)] = std::move(windows);
			out[std::string(key_chat_log)] = {{std::string(key_width), layout.chat_log.width},
			                                  {std::string(key_height), layout.chat_log.height}};
			return out;
		}
	} // namespace

	std::filesystem::path move_aside_as_bad(const std::filesystem::path& file, std::error_code& failure)
	{
		failure.clear();
		std::filesystem::path kept;
		for (int copy = 0; copy < max_bad_copies; ++copy)
		{
			kept = file;
			kept += copy == 0 ? std::string(bad_suffix) : std::format("{}{}", bad_suffix, copy);
			if (!std::filesystem::exists(kept, failure) && !failure)
			{
				std::filesystem::rename(file, kept, failure);
				return kept;
			}
			if (failure)
			{
				return kept;
			}
		}
		failure = std::make_error_code(std::errc::file_exists);
		return kept;
	}

	std::string safe_file_stem(std::string_view character_name)
	{
		// case is folded first and is not an alteration; the hash is of the folded name, so "Bo/b" and "bo/b" agree
		std::string folded(character_name);
		for (char& c : folded)
		{
			c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
		}
		std::string stem;
		bool altered = false;
		for (const char c : folded)
		{
			if (allowed_char(c))
			{
				stem += c;
			}
			else
			{
				stem += '_';
				altered = true;
			}
		}
		while (!stem.empty() && stem.back() == '.')
		{
			stem.pop_back(); // Windows drops trailing dots and spaces, so two names would meet
			altered = true;
		}
		if (stem.size() > max_stem_length)
		{
			stem.resize(max_stem_length);
			altered = true;
		}
		if (stem.empty())
		{
			stem = std::string(fallback_stem);
			altered = true;
		}
		if (is_reserved(stem))
		{
			altered = true;
		}
		return altered ? stem + hash_suffix(folded) : stem;
	}

	void profile_store::open(const std::filesystem::path& data_directory, std::uint32_t character_id,
	                         std::string_view character_name)
	{
		*this = profile_store{};
		m_character_name = std::string(character_name);
		if (character_id == 0 || character_name.empty())
		{
			return; // no stable identity: the profile lasts the session only
		}
		if (data_directory.empty())
		{
			hb::log::warning("no client data folder: the profile of '{}' lasts this session only", character_name);
			return;
		}
		m_path = data_directory / directory_name / (safe_file_stem(character_name) + std::string(file_extension));
		std::ifstream file(m_path);
		if (!file.is_open())
		{
			std::error_code probe_failure;
			if (!std::filesystem::exists(m_path, probe_failure) && !probe_failure)
			{
				save(); // first entry on this machine: the character's profile exists from the start
			}
			return;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(file);
			if (!document.is_object())
			{
				throw std::runtime_error("not an object");
			}
			// a missing, non-integer or non-positive version is an unusable file, never a v1 to overwrite
			const auto version = document.find(std::string(key_version));
			if (version == document.end() || !version->is_number_integer() || version->get<std::int64_t>() < 1)
			{
				throw std::runtime_error("no valid version");
			}
			m_slots = read_slots(document);
			m_layout = read_layout(document);
			if (version->get<std::int64_t>() > static_cast<std::int64_t>(current_version))
			{
				hb::log::warning("{} is from a newer client (version {}); read only this session", m_path.string(),
				                 version->get<std::int64_t>());
				m_path.clear(); // never overwritten
			}
		}
		catch (const std::exception& error)
		{
			file.close();
			// kept aside, never overwritten by the next save, so its contents can be recovered by hand
			std::error_code move_failure;
			const std::filesystem::path kept = move_aside_as_bad(m_path, move_failure);
			hb::log::warning("{} unreadable ({}); kept as {}, starting empty", m_path.string(), error.what(),
			                 move_failure ? m_path.string() + " (could not move: " + move_failure.message() + ")"
			                              : kept.string());
			m_slots = spell_slots{};
			m_layout = profile_layout{};
			if (move_failure)
			{
				m_path.clear(); // a file we could not move aside is never overwritten
			}
		}
	}

	void profile_store::set_slots(const spell_slots& slots)
	{
		m_slots = slots;
		save();
	}

	void profile_store::set_window(std::string_view name, const window_layout& window)
	{
		if (name.empty() || name.size() > max_window_name_length)
		{
			return;
		}
		const auto found = m_layout.windows.find(std::string(name));
		if (found != m_layout.windows.end() && found->second == window)
		{
			return;
		}
		if (found == m_layout.windows.end() && m_layout.windows.size() >= max_layout_windows)
		{
			return;
		}
		m_layout.windows[std::string(name)] = window;
		save();
	}

	void profile_store::set_chat_log(const chat_log_layout& chat_log)
	{
		if (m_layout.chat_log == chat_log)
		{
			return;
		}
		m_layout.chat_log = chat_log;
		save();
	}

	void profile_store::save()
	{
		if (m_path.empty())
		{
			return;
		}
		nlohmann::json document = nlohmann::json::object();
		document[std::string(key_version)] = current_version;
		document[std::string(key_character_name)] = m_character_name;
		document[std::string(key_spell_slots)] = m_slots;
		document[std::string(key_layout)] = layout_to_json(m_layout);

		std::error_code failure;
		std::filesystem::create_directories(m_path.parent_path(), failure);
		std::string error;
		if (failure || !hb::shared::config::write_authored_json_atomic(m_path, document, error))
		{
			hb::log::warning("could not write {}: {}", m_path.string(), failure ? failure.message() : error);
		}
	}

} // namespace hb::client::character_profile
