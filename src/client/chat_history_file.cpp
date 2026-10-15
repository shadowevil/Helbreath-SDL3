#include "chat_history_file.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <system_error>

namespace hb::client::chat_history_file
{
	namespace
	{
		constexpr std::string_view directory_name = "chat_history";
		constexpr std::string_view file_prefix = "character_";
		constexpr char escape_lead = '_';
		constexpr std::string_view hex_digits = "0123456789ABCDEF";
		constexpr int nibble_bits = 4;
		constexpr int nibble_mask = 0x0F;
		constexpr int seconds_per_minute = 60;
		constexpr int minutes_per_hour = 60;
		constexpr int minutes_per_day = 24 * minutes_per_hour;
		constexpr std::int64_t seconds_per_day = static_cast<std::int64_t>(minutes_per_day) * seconds_per_minute;
		// a stored side must be one a player can speak for; anything else reads back as the unaffiliated traveler
		constexpr int side_traveler = 0;
		constexpr int side_aresden = 3;
		constexpr int side_elvine = 4;
		constexpr std::string_view file_extension = ".jsonl";
		constexpr std::string_view temp_extension = ".tmp";

		constexpr std::string_view key_time = "time";
		constexpr std::string_view key_channel = "channel";
		constexpr std::string_view key_speaker = "speaker";
		constexpr std::string_view key_side = "side";
		constexpr std::string_view key_text = "text";
		constexpr std::string_view key_own = "own";
		constexpr std::string_view key_gm = "gm";

		[[nodiscard]] std::string_view channel_name(line_channel channel)
		{
			switch (channel)
			{
			case line_channel::say:
				return "say";
			case line_channel::faction:
				return "faction";
			case line_channel::system:
				return "system";
			}
			return "faction";
		}

		[[nodiscard]] bool parse_channel(std::string_view name, line_channel& out)
		{
			for (const line_channel candidate : {line_channel::say, line_channel::faction, line_channel::system})
			{
				if (channel_name(candidate) == name)
				{
					out = candidate;
					return true;
				}
			}
			return false;
		}

		// one line of the file -> an entry; false = malformed, skipped
		[[nodiscard]] bool parse_entry(const std::string& line, entry& out)
		{
			const nlohmann::json document = nlohmann::json::parse(line, nullptr, false); // no exceptions
			if (!document.is_object())
			{
				return false;
			}
			const auto time = document.find(key_time);
			const auto channel = document.find(key_channel);
			const auto text = document.find(key_text);
			if (time == document.end() || !time->is_number_integer() || channel == document.end()
			    || !channel->is_string() || text == document.end() || !text->is_string())
			{
				return false;
			}
			entry parsed;
			parsed.arrived_at = time->get<std::int64_t>();
			if (!parse_channel(channel->get<std::string>(), parsed.channel))
			{
				return false;
			}
			parsed.text = text->get<std::string>();
			const auto speaker = document.find(key_speaker);
			if (speaker != document.end() && speaker->is_string())
			{
				parsed.speaker_name = speaker->get<std::string>();
			}
			const auto side = document.find(key_side);
			if (side != document.end() && side->is_number_integer())
			{
				const int stored = side->get<int>();
				parsed.side = static_cast<std::uint8_t>(stored == side_aresden || stored == side_elvine ? stored : side_traveler);
			}
			const auto own = document.find(key_own);
			parsed.own = own != document.end() && own->is_boolean() && own->get<bool>();
			const auto gm = document.find(key_gm);
			parsed.gm = gm != document.end() && gm->is_boolean() && gm->get<bool>();
			out = std::move(parsed);
			return true;
		}

		[[nodiscard]] std::string entry_line(const entry& line)
		{
			nlohmann::json document = nlohmann::json::object();
			document[std::string(key_time)] = line.arrived_at;
			document[std::string(key_channel)] = std::string(channel_name(line.channel));
			document[std::string(key_speaker)] = line.speaker_name;
			document[std::string(key_side)] = static_cast<int>(line.side);
			document[std::string(key_text)] = line.text;
			document[std::string(key_own)] = line.own;
			document[std::string(key_gm)] = line.gm;
			// invalid UTF-8 from the wire is replaced, never thrown on
			return document.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
		}
	} // namespace

	std::int64_t now_seconds()
	{
		return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
		    .count();
	}

	std::string clock_text(std::int64_t unix_seconds)
	{
		std::int64_t clock_seconds = unix_seconds; // UTC unless the zone database answers
		try
		{
			const std::chrono::sys_seconds when{std::chrono::seconds{unix_seconds}};
			clock_seconds = std::chrono::current_zone()->to_local(when).time_since_epoch().count();
		}
		catch (const std::exception&)
		{
			// no time-zone database on this machine: the clock reads as UTC rather than not at all
		}
		const std::int64_t into_day = ((clock_seconds % seconds_per_day) + seconds_per_day) % seconds_per_day;
		const int minute_of_day = static_cast<int>(into_day / seconds_per_minute);
		return std::format("{:02}:{:02}", minute_of_day / minutes_per_hour, minute_of_day % minutes_per_hour);
	}

	std::filesystem::path path_for(const std::filesystem::path& root, std::string_view character)
	{
		std::string name(file_prefix);
		for (const char letter : character)
		{
			const bool plain = (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9');
			if (plain)
			{
				name += letter;
				continue;
			}
			const auto byte = static_cast<unsigned char>(letter);
			name += escape_lead;
			name += hex_digits[(byte >> nibble_bits) & nibble_mask];
			name += hex_digits[byte & nibble_mask];
		}
		name += file_extension;
		return root / directory_name / name;
	}

	std::vector<entry> load(const std::filesystem::path& file, std::int64_t now)
	{
		std::vector<entry> loaded;
		try
		{
			std::error_code failure;
			const std::uintmax_t size = std::filesystem::file_size(file, failure);
			std::ifstream input(file, std::ios::binary);
			if (failure || !input.is_open())
			{
				return loaded;
			}
			std::string line;
			if (size > max_file_bytes)
			{
				// only the tail is read; the first line after the cut is partial and dropped
				input.seekg(static_cast<std::streamoff>(size - max_file_bytes));
				std::getline(input, line);
			}
			while (std::getline(input, line))
			{
				entry parsed;
				if (line.size() <= max_line_bytes && parse_entry(line, parsed) && now - parsed.arrived_at < retention_seconds)
				{
					loaded.push_back(std::move(parsed));
				}
			}
			if (loaded.size() > max_loaded_entries)
			{
				loaded.erase(loaded.begin(), loaded.end() - static_cast<std::ptrdiff_t>(max_loaded_entries));
			}
		}
		catch (const std::exception& failure)
		{
			hb::log::warning("chat history: {} is unreadable ({})", file.string(), failure.what());
		}
		return loaded;
	}

	bool save(const std::filesystem::path& file, const std::vector<entry>& entries, std::int64_t now)
	{
		std::error_code failure;
		std::filesystem::path temp = file;
		temp += std::string(temp_extension);
		try
		{
			std::filesystem::create_directories(file.parent_path(), failure);
			if (failure)
			{
				return false;
			}
			std::filesystem::remove(temp, failure); // a stale temp from a crashed save
			{
				std::ofstream output(temp, std::ios::trunc | std::ios::binary);
				if (!output.is_open())
				{
					return false;
				}
				for (const entry& line : entries)
				{
					if (now - line.arrived_at < retention_seconds)
					{
						output << entry_line(line) << '\n';
					}
				}
				output.flush();
				output.close();
				if (output.fail())
				{
					std::filesystem::remove(temp, failure);
					return false;
				}
			}
			std::filesystem::rename(temp, file, failure); // replaces the old file
			if (failure)
			{
				std::filesystem::remove(temp, failure);
				return false;
			}
			return true;
		}
		catch (const std::exception&)
		{
			std::filesystem::remove(temp, failure);
			return false;
		}
	}

} // namespace hb::client::chat_history_file
