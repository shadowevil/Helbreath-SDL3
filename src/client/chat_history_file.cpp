#include "chat_history_file.h"

#include "shared/util/log.h"
#include "shared/util/unix_time.h" // now_unix_seconds

#include <nlohmann/json.hpp>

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
		constexpr std::string_view file_extension = ".jsonl";
		constexpr std::string_view legacy_temp_extension = ".jsonl.tmp";
		// a stamp collision is resolved with _2.._N; past this the last name is reused
		constexpr int max_session_suffix = 99;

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
			case line_channel::whisper:
				return "whisper";
			}
			return "faction";
		}

		// the local wall clock for a unix time; UTC when the machine has no time-zone database
		[[nodiscard]] std::chrono::local_seconds local_time(std::int64_t unix_seconds)
		{
			const std::chrono::sys_seconds when{std::chrono::seconds{unix_seconds}};
			try
			{
				return std::chrono::current_zone()->to_local(when);
			}
			catch (const std::exception&)
			{
				return std::chrono::local_seconds{when.time_since_epoch()};
			}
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
		return hb::shared::util::to_db(hb::shared::util::now_unix_seconds());
	}

	std::string clock_text(std::int64_t unix_seconds)
	{
		const std::int64_t clock_seconds = local_time(unix_seconds).time_since_epoch().count();
		const std::int64_t into_day = ((clock_seconds % seconds_per_day) + seconds_per_day) % seconds_per_day;
		const int minute_of_day = static_cast<int>(into_day / seconds_per_minute);
		return std::format("{:02}:{:02}", minute_of_day / minutes_per_hour, minute_of_day % minutes_per_hour);
	}

	std::string date_time_text(std::int64_t unix_seconds)
	{
		return std::format("{:%Y-%m-%d %H:%M}", std::chrono::floor<std::chrono::minutes>(local_time(unix_seconds)));
	}

	std::filesystem::path session_path(const std::filesystem::path& root, std::string_view character,
	                                   std::int64_t session_start)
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
		const std::chrono::sys_seconds start{std::chrono::seconds{session_start}};
		const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(start);
		const std::chrono::year_month_day date{day};
		const std::chrono::hh_mm_ss<std::chrono::seconds> time_of_day{start - day};
		name += std::format("_{:04}{:02}{:02}-{:02}{:02}{:02}", static_cast<int>(date.year()),
		                    static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
		                    static_cast<int>(time_of_day.hours().count()), static_cast<int>(time_of_day.minutes().count()),
		                    static_cast<int>(time_of_day.seconds().count()));
		std::filesystem::path path = root / directory_name / (name + std::string(file_extension));
		std::error_code failure;
		for (int suffix = 2; suffix <= max_session_suffix && std::filesystem::exists(path, failure); ++suffix)
		{
			path = root / directory_name / (name + std::format("_{}", suffix) + std::string(file_extension));
		}
		return path;
	}

	bool append(const std::filesystem::path& file, const std::vector<entry>& entries)
	{
		try
		{
			std::error_code failure;
			std::filesystem::create_directories(file.parent_path(), failure);
			if (failure)
			{
				return false;
			}
			std::string block; // one write, so a crash can only cut the last line
			for (const entry& line : entries)
			{
				block += entry_line(line);
				block += '\n';
			}
			std::error_code size_failure;
			const std::uintmax_t size_before = std::filesystem::exists(file, size_failure)
			    ? std::filesystem::file_size(file, size_failure)
			    : 0;
			bool written = false;
			{
				std::ofstream output(file, std::ios::app | std::ios::binary);
				if (!output.is_open())
				{
					return false;
				}
				output.write(block.data(), static_cast<std::streamsize>(block.size()));
				output.flush();
				written = !output.fail();
			}
			if (!written && !size_failure)
			{
				std::filesystem::resize_file(file, size_before, failure); // cut a torn write back, so a retry is clean
			}
			return written;
		}
		catch (const std::exception&)
		{
			return false;
		}
	}

	std::size_t sweep_expired(const std::filesystem::path& root, std::int64_t now)
	{
		std::size_t removed = 0;
		try
		{
			std::error_code failure;
			std::filesystem::directory_iterator walk(root / directory_name, failure);
			if (failure)
			{
				return 0;
			}
			for (const std::filesystem::directory_entry& item : walk)
			{
				const std::filesystem::path& file = item.path();
				const std::string name = file.filename().string();
				const bool ours = name.starts_with(file_prefix)
				    && (file.extension() == file_extension || name.ends_with(legacy_temp_extension));
				if (!item.is_regular_file(failure) || !ours)
				{
					continue; // only our own files; anything else in the folder is left alone
				}
				const auto written = std::filesystem::last_write_time(file, failure);
				if (failure)
				{
					continue;
				}
				const auto written_system = std::chrono::clock_cast<std::chrono::system_clock>(written);
				const std::int64_t written_seconds =
				    std::chrono::duration_cast<std::chrono::seconds>(written_system.time_since_epoch()).count();
				if (now - written_seconds >= retention_seconds && std::filesystem::remove(file, failure))
				{
					++removed;
				}
			}
		}
		catch (const std::exception& failure)
		{
			hb::log::warning("chat history: sweep stopped ({})", failure.what());
		}
		return removed;
	}

} // namespace hb::client::chat_history_file
