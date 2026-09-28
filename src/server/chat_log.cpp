#include "chat_log.h"

#include "shared/net/protocol.h"
#include "shared/util/compression.h"
#include "shared/util/log.h"

#include <array>
#include <chrono>
#include <exception>
#include <format>
#include <optional>
#include <span>
#include <system_error>
#include <utility>

namespace hb::server
{
	namespace
	{

		// --- file naming ---------------------------------------------------------------------------

		constexpr std::string_view chat_log_file_prefix = "chat-";
		constexpr std::string_view chat_log_file_extension = ".jsonl";
		constexpr std::string_view chat_log_gzip_extension = ".gz";
		constexpr std::string_view chat_log_gzip_file_extension = ".jsonl.gz";
		// "YYYY-MM-DD": what std::format's %F writes and what the file name carries.
		constexpr std::size_t chat_log_day_length = 10;
		constexpr std::size_t chat_log_year_length = 4;
		constexpr std::size_t chat_log_month_offset = 5;
		constexpr std::size_t chat_log_day_offset = 8;
		constexpr std::size_t chat_log_month_day_length = 2;
		constexpr int chat_log_number_base = 10;
		// a comfortable single-record reservation, so a typical line never reallocates
		constexpr std::size_t chat_log_record_reserve_bytes = 320;

		// --- JSON escaping -------------------------------------------------------------------------

		// The record is pure ASCII on the way out: anything outside this window becomes a \u escape.
		// ACCEPTED text is already guaranteed printable ASCII by the server's own input validation, so it
		// can carry neither a tab nor a newline and cannot forge a record boundary. REJECTED text is
		// whatever the client sent - which is exactly where a hostile newline would appear - so the
		// escaping below, not the validation, is what keeps one line one record.
		constexpr std::uint8_t json_printable_min = 0x20;
		constexpr std::uint8_t json_printable_max = 0x7E;

		void append_escaped(std::string& out, std::string_view text)
		{
			for (const char raw : text)
			{
				const auto byte = static_cast<std::uint8_t>(raw);
				switch (byte)
				{
				case '"':
					out += "\\\"";
					break;
				case '\\':
					out += "\\\\";
					break;
				case '\b':
					out += "\\b";
					break;
				case '\f':
					out += "\\f";
					break;
				case '\n':
					out += "\\n";
					break;
				case '\r':
					out += "\\r";
					break;
				case '\t':
					out += "\\t";
					break;
				default:
					if (byte < json_printable_min || byte > json_printable_max)
					{
						out += std::format("\\u{:04x}", static_cast<std::uint8_t>(byte));
					}
					else
					{
						out += raw;
					}
					break;
				}
			}
		}

		// --- field vocabularies --------------------------------------------------------------------
		// These strings ARE the moderation contract - whatever reads these files keys off them, so they
		// are never renamed silently.

		std::string_view reason_name(chat_reject_reason reason)
		{
			switch (reason)
			{
			case chat_reject_reason::rate_limited:
				return "rate_limited";
			case chat_reject_reason::too_long:
				return "too_long";
			case chat_reject_reason::not_printable:
				return "not_printable";
			case chat_reject_reason::empty:
				return "empty";
			case chat_reject_reason::traveler_faction:
				return "traveler_faction";
			case chat_reject_reason::bad_channel:
				return "bad_channel";
			case chat_reject_reason::dead:
				return "dead";
			case chat_reject_reason::accepted:
			default:
				return "";
			}
		}

		std::string_view faction_name(hb::shared::game::faction side)
		{
			switch (side)
			{
			case hb::shared::game::faction::traveler:
				return "traveler";
			case hb::shared::game::faction::neutral:
				return "neutral";
			case hb::shared::game::faction::enemy:
				return "enemy";
			case hb::shared::game::faction::aresden:
				return "aresden";
			case hb::shared::game::faction::elvine:
				return "elvine";
			default:
				return "unknown";
			}
		}

		// The channel byte as it came off the wire. An unrecognised value is the bad_channel rejection and
		// is recorded as "unknown" rather than being coerced into say.
		std::string_view channel_name(std::uint8_t channel)
		{
			if (channel == static_cast<std::uint8_t>(hb::shared::net::chat_channel::say))
			{
				return "say";
			}
			if (channel == static_cast<std::uint8_t>(hb::shared::net::chat_channel::faction))
			{
				return "faction";
			}
			return "unknown";
		}

		// --- UTC clock -----------------------------------------------------------------------------

		struct utc_stamp
		{
			std::string iso; // ISO 8601 UTC with milliseconds, e.g. 2026-09-04T18:22:07.431Z
			std::string day; // YYYY-MM-DD, the file's identity
		};

		utc_stamp utc_now()
		{
			const auto now = std::chrono::system_clock::now();
			const auto millis = std::chrono::floor<std::chrono::milliseconds>(now);
			const auto days = std::chrono::floor<std::chrono::days>(now);
			return {std::format("{:%FT%T}Z", millis), std::format("{:%F}", days)};
		}

		std::string day_file_name(std::string_view day)
		{
			return std::format("{}{}{}", chat_log_file_prefix, day, chat_log_file_extension);
		}

		// Reads the day out of "chat-YYYY-MM-DD.jsonl" / ".jsonl.gz". Anything else in the directory is
		// not ours and yields nothing (so the retention sweep can never delete a stranger's file).
		std::optional<std::chrono::sys_days> day_of_file(std::string_view name)
		{
			if (!name.starts_with(chat_log_file_prefix))
			{
				return std::nullopt;
			}
			name.remove_prefix(chat_log_file_prefix.size());
			if (name.size() < chat_log_day_length)
			{
				return std::nullopt;
			}
			const std::string_view day = name.substr(0, chat_log_day_length);
			const std::string_view tail = name.substr(chat_log_day_length);
			if (tail != chat_log_file_extension && tail != chat_log_gzip_file_extension)
			{
				return std::nullopt;
			}
			const auto number = [](std::string_view digits) -> std::optional<int>
			{
				int value = 0;
				for (const char digit : digits)
				{
					if (digit < '0' || digit > '9')
					{
						return std::nullopt;
					}
					value = value * chat_log_number_base + (digit - '0');
				}
				return value;
			};
			const std::optional<int> year = number(day.substr(0, chat_log_year_length));
			const std::optional<int> month = number(day.substr(chat_log_month_offset, chat_log_month_day_length));
			const std::optional<int> date = number(day.substr(chat_log_day_offset, chat_log_month_day_length));
			if (!year.has_value() || !month.has_value() || !date.has_value())
			{
				return std::nullopt;
			}
			const std::chrono::year_month_day parsed{std::chrono::year{*year},
			                                         std::chrono::month{static_cast<unsigned>(*month)},
			                                         std::chrono::day{static_cast<unsigned>(*date)}};
			if (!parsed.ok())
			{
				return std::nullopt;
			}
			return std::chrono::sys_days{parsed};
		}

		// --- gzip ----------------------------------------------------------------------------------
		// A .gz member is a 10-byte header, a RAW DEFLATE stream, then CRC-32 and the uncompressed size.
		// hb::shared::util::deflate hands back a ZLIB stream, which is the same deflate body wrapped in a
		// 2-byte header and a 4-byte Adler-32 trailer - so the body is lifted out of the middle and re-framed
		// here. That reuses the codec the project already vendors rather than adding a compression dependency.

		constexpr std::uint8_t gzip_magic_first = 0x1F;
		constexpr std::uint8_t gzip_magic_second = 0x8B;
		constexpr std::uint8_t gzip_method_deflate = 0x08;
		constexpr std::uint8_t gzip_no_flags = 0x00;
		constexpr std::uint8_t gzip_no_mtime_byte = 0x00; // MTIME 0 = "no timestamp available"
		constexpr std::uint8_t gzip_no_extra_flags = 0x00;
		constexpr std::uint8_t gzip_os_unknown = 0xFF;
		// MTIME, CRC-32 and ISIZE are each a little-endian 32-bit field.
		constexpr std::size_t gzip_field_bytes = 4;
		constexpr std::size_t zlib_header_bytes = 2;
		constexpr std::size_t zlib_adler_bytes = 4;

		constexpr std::uint32_t crc32_polynomial = 0xEDB88320u;
		constexpr std::uint32_t crc32_seed = 0xFFFFFFFFu;
		constexpr std::size_t crc32_table_size = 256;
		constexpr std::uint32_t byte_mask = 0xFFu;
		constexpr int bits_per_byte = 8;

		std::uint32_t crc32_of(std::span<const std::uint8_t> bytes)
		{
			static const std::array<std::uint32_t, crc32_table_size> table = []
			{
				std::array<std::uint32_t, crc32_table_size> built{};
				for (std::size_t index = 0; index < crc32_table_size; ++index)
				{
					std::uint32_t value = static_cast<std::uint32_t>(index);
					for (int bit = 0; bit < bits_per_byte; ++bit)
					{
						value = (value & 1u) != 0u ? (crc32_polynomial ^ (value >> 1)) : (value >> 1);
					}
					built[index] = value;
				}
				return built;
			}();

			std::uint32_t crc = crc32_seed;
			for (const std::uint8_t byte : bytes)
			{
				crc = table[(crc ^ byte) & byte_mask] ^ (crc >> bits_per_byte);
			}
			return crc ^ crc32_seed;
		}

		void append_little_endian(std::vector<std::uint8_t>& out, std::uint32_t value)
		{
			for (std::size_t index = 0; index < gzip_field_bytes; ++index)
			{
				out.push_back(static_cast<std::uint8_t>((value >> (index * bits_per_byte)) & byte_mask));
			}
		}

		// Compresses one finished day file to <name>.gz and deletes the source. Returns false and leaves
		// the plain file exactly as it was on any failure - a moderation record is never destroyed for the
		// sake of saving space.
		bool compress_day_file(const std::filesystem::path& source)
		{
			std::error_code code;
			const auto size = std::filesystem::file_size(source, code);
			if (code)
			{
				return false;
			}
			if (size == 0)
			{
				std::filesystem::remove(source, code); // an empty day is nothing to keep
				return true;
			}
			if (size > chat_log_max_compress_bytes)
			{
				log::warning("chat log: '{}' is {} bytes - left uncompressed (over the {}-byte ceiling)",
				             source.filename().string(), size, chat_log_max_compress_bytes);
				return false;
			}

			std::vector<std::uint8_t> raw(static_cast<std::size_t>(size));
			{
				std::ifstream input(source, std::ios::binary);
				if (!input)
				{
					return false;
				}
				input.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
				if (static_cast<std::size_t>(input.gcount()) != raw.size())
				{
					return false;
				}
			}

			const std::vector<std::uint8_t> zlib = hb::shared::util::deflate(raw);
			if (zlib.size() <= zlib_header_bytes + zlib_adler_bytes)
			{
				return false;
			}

			std::vector<std::uint8_t> gzipped;
			gzipped.reserve(zlib.size());
			gzipped.push_back(gzip_magic_first);
			gzipped.push_back(gzip_magic_second);
			gzipped.push_back(gzip_method_deflate);
			gzipped.push_back(gzip_no_flags);
			for (std::size_t index = 0; index < gzip_field_bytes; ++index)
			{
				gzipped.push_back(gzip_no_mtime_byte);
			}
			gzipped.push_back(gzip_no_extra_flags);
			gzipped.push_back(gzip_os_unknown);
			gzipped.insert(gzipped.end(), zlib.begin() + zlib_header_bytes, zlib.end() - zlib_adler_bytes);
			append_little_endian(gzipped, crc32_of(raw));
			append_little_endian(gzipped, static_cast<std::uint32_t>(raw.size()));

			std::filesystem::path target = source;
			target += chat_log_gzip_extension;
			{
				std::ofstream output(target, std::ios::binary | std::ios::trunc);
				if (!output)
				{
					return false;
				}
				output.write(reinterpret_cast<const char*>(gzipped.data()),
				             static_cast<std::streamsize>(gzipped.size()));
				output.flush();
				if (!output)
				{
					output.close();
					std::filesystem::remove(target, code); // never leave a half-written archive behind
					return false;
				}
			}
			log::info("chat log: compressed '{}' ({} -> {} bytes)", source.filename().string(), raw.size(),
			          gzipped.size());
			if (!std::filesystem::remove(source, code))
			{
				// The archive is written and sound; only the plain original is still sitting there.
				log::warning("chat log: '{}' is compressed but the plain file could not be removed",
				             source.filename().string());
			}
			return true;
		}

	} // namespace

	chat_log_config parse_chat_log_config(const nlohmann::json& block)
	{
		chat_log_config config;
		try
		{
			if (!block.is_object())
			{
				return config;
			}
			config.enabled = block.value("enabled", config.enabled);
			config.directory = block.value("directory", config.directory);
			config.retention_days = block.value("retention_days", config.retention_days);
			config.compress_rotated = block.value("compress_rotated", config.compress_rotated);
			if (config.directory.empty())
			{
				config.directory = std::string(chat_log_default_directory);
			}
		}
		catch (const std::exception& error)
		{
			log::warning("chat log: malformed 'chat_log' config block ({}) - using defaults", error.what());
			return chat_log_config{};
		}
		return config;
	}

	chat_log::chat_log(const chat_log_config& config) : m_config(config)
	{
		if (!m_config.enabled)
		{
			log::info("chat log: disabled by configuration - no moderation record is being kept");
			return;
		}
		try
		{
			m_directory = std::filesystem::path(m_config.directory);
			std::filesystem::create_directories(m_directory);
		}
		catch (const std::exception& error)
		{
			// A moderation log must never stop the world server from booting.
			log::error("chat log: cannot create '{}' ({}) - chat logging is OFF for this run",
			           m_config.directory, error.what());
			m_config.enabled = false;
			return;
		}
		if (m_config.retention_days > 0)
		{
			log::info("chat log: writing '{}', {} day retention, rotated files {}", m_config.directory,
			          m_config.retention_days, m_config.compress_rotated ? "gzipped" : "left plain");
		}
		else
		{
			log::info("chat log: writing '{}', retention DISABLED (files are kept forever), rotated files {}",
			          m_config.directory, m_config.compress_rotated ? "gzipped" : "left plain");
		}

		// Sweep FIRST, so a file that is already past the window is deleted rather than queued for a
		// compression it does not need (and never raced against by the worker).
		sweep_retention();
		// Then retire what an earlier run left behind: any day file that is not today's is finished,
		// whether the previous process shut down cleanly or crashed at 23:59. Compression runs on the
		// worker so boot is never held up by it.
		if (m_config.compress_rotated)
		{
			std::vector<std::filesystem::path> stale;
			try
			{
				const std::string today = utc_now().day;
				const std::string current = day_file_name(today);
				std::error_code code;
				for (const auto& item : std::filesystem::directory_iterator(m_directory, code))
				{
					const std::string name = item.path().filename().string();
					if (name != current && name.ends_with(chat_log_file_extension) &&
					    day_of_file(name).has_value())
					{
						stale.push_back(item.path());
					}
				}
			}
			catch (const std::exception& error)
			{
				log::warning("chat log: could not scan '{}' for finished day files ({})", m_config.directory,
				             error.what());
			}
			start_compression(std::move(stale));
		}
	}

	chat_log::~chat_log()
	{
		flush();
		close_stream(); // the current day is NOT retired here - it is still today's file
		join_worker();
	}

	void chat_log::write(const chat_log_entry& entry)
	{
		if (!m_config.enabled)
		{
			return;
		}
		try
		{
			const utc_stamp stamp = utc_now();
			if (!m_buffer.empty() && m_buffer_day != stamp.day)
			{
				flush(); // the pending lines belong to the day that just ended
			}
			m_buffer_day = stamp.day;

			// A rejected line carries whatever the client sent, so its length is not the protocol's to
			// promise. Cap what the record holds; "reason":"too_long" already tells the reader why.
			std::string_view text = entry.text;
			if (text.size() > chat_log_max_text_bytes)
			{
				text = text.substr(0, chat_log_max_text_bytes);
			}
			const bool accepted = entry.reason == chat_reject_reason::accepted;

			std::string record;
			record.reserve(chat_log_record_reserve_bytes);
			record += "{\"ts\":\"";
			record += stamp.iso;
			record += std::format("\",\"account_id\":{},\"character_id\":{},\"character\":\"", entry.account_id,
			                      entry.character_id);
			append_escaped(record, entry.character);
			record += "\",\"faction\":\"";
			record += faction_name(entry.side);
			record += "\",\"channel\":\"";
			record += channel_name(entry.channel);
			record += "\",\"map\":\"";
			append_escaped(record, entry.map);
			record += std::format("\",\"x\":{},\"y\":{},\"text\":\"", entry.x, entry.y);
			append_escaped(record, text);
			record += "\",\"accepted\":";
			record += accepted ? "true" : "false";
			if (!accepted)
			{
				record += ",\"reason\":\"";
				record += reason_name(entry.reason);
				record += '"';
			}
			record += std::format(",\"recipients\":{}}}\n", entry.recipients);

			m_buffer += record;
			++m_pending_lines;
			if (m_pending_lines >= chat_log_flush_line_threshold)
			{
				flush();
			}
		}
		catch (const std::exception& error)
		{
			// The line still went out to the players; only its record is lost.
			log::warning("chat log: dropped one record ({})", error.what());
		}
	}

	void chat_log::update(double now_seconds)
	{
		if (!m_config.enabled)
		{
			return;
		}
		if (m_last_flush_seconds <= 0.0)
		{
			m_last_flush_seconds = now_seconds; // seed on the first tick
			return;
		}
		if (now_seconds - m_last_flush_seconds < chat_log_flush_interval_seconds)
		{
			return;
		}
		m_last_flush_seconds = now_seconds;
		flush();
		try
		{
			// Roll at UTC midnight even on a silent server, so yesterday's file is retired and gzipped
			// promptly rather than waiting for the next thing anyone says.
			const std::string today = utc_now().day;
			if (!m_open_day.empty() && m_open_day != today)
			{
				retire_day();
			}
		}
		catch (const std::exception& error)
		{
			log::warning("chat log: midnight roll check failed ({})", error.what());
		}
	}

	void chat_log::flush()
	{
		if (!m_config.enabled || m_buffer.empty())
		{
			return;
		}
		try
		{
			if (m_open_day != m_buffer_day)
			{
				if (!m_open_day.empty())
				{
					retire_day(); // the buffered lines belong to a later day than the open file
				}
				open_day(m_buffer_day);
			}
			if (m_file.is_open())
			{
				m_file.write(m_buffer.data(), static_cast<std::streamsize>(m_buffer.size()));
				m_file.flush(); // to the OS, never an fsync - the chat path does not wait on a disk
				if (!m_file)
				{
					if (!m_open_failure_logged)
					{
						log::error("chat log: write to the day file failed - records are being lost");
						m_open_failure_logged = true;
					}
					m_file.clear();
				}
				m_buffer.clear();
				m_pending_lines = 0;
				return;
			}
			// No writable file: hold the lines in the hope the next open succeeds, but never without
			// bound - past the ceiling the buffer is dropped rather than eating the server's memory.
			if (m_buffer.size() > chat_log_max_buffer_bytes)
			{
				log::error("chat log: no writable file and the buffer passed {} bytes - dropping {} record(s)",
				           chat_log_max_buffer_bytes, m_pending_lines);
				m_buffer.clear();
				m_pending_lines = 0;
			}
		}
		catch (const std::exception& error)
		{
			log::warning("chat log: flush failed ({}) - dropping {} record(s)", error.what(), m_pending_lines);
			m_buffer.clear();
			m_pending_lines = 0;
		}
	}

	bool chat_log::open_day(const std::string& day)
	{
		const std::filesystem::path path = m_directory / day_file_name(day);
		// A crash can leave the final line truncated. Read ONE byte - the file is never parsed - and
		// start a fresh line when it did not end cleanly, so the truncated record stays a single bad
		// line rather than being fused with this run's first record.
		bool needs_newline = false;
		std::error_code code;
		const auto existing = std::filesystem::file_size(path, code);
		if (!code && existing > 0)
		{
			std::ifstream tail(path, std::ios::binary);
			if (tail && tail.seekg(static_cast<std::streamoff>(existing) - 1))
			{
				char last = '\0';
				if (tail.get(last))
				{
					needs_newline = last != '\n';
				}
			}
		}

		m_file.clear();
		m_file.open(path, std::ios::binary | std::ios::app); // binary: a record separator stays one LF
		if (!m_file.is_open())
		{
			if (!m_open_failure_logged)
			{
				log::error("chat log: cannot open '{}' - records are being held, then dropped",
				           path.string());
				m_open_failure_logged = true;
			}
			return false;
		}
		if (needs_newline)
		{
			m_file.put('\n');
		}
		m_open_day = day;
		m_open_failure_logged = false;
		return true;
	}

	void chat_log::close_stream()
	{
		if (m_file.is_open())
		{
			m_file.flush();
			m_file.close();
		}
		m_file.clear();
		m_open_day.clear();
	}

	void chat_log::retire_day()
	{
		if (m_open_day.empty())
		{
			return;
		}
		const std::filesystem::path finished = m_directory / day_file_name(m_open_day);
		log::info("chat log: rolling over at UTC midnight - '{}' is closed", finished.filename().string());
		close_stream();
		// the window moved by a day, so this is exactly when a file falls out of it. Swept BEFORE the
		// compression job is queued, so the worker and the sweep can never contend for one file.
		sweep_retention();
		if (m_config.compress_rotated)
		{
			start_compression({finished});
		}
	}

	void chat_log::sweep_retention()
	{
		if (!m_config.enabled || m_config.retention_days <= 0)
		{
			return;
		}
		try
		{
			const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
			const auto oldest_kept = today - std::chrono::days{m_config.retention_days};
			std::error_code code;
			std::size_t removed = 0;
			for (const auto& item : std::filesystem::directory_iterator(m_directory, code))
			{
				const std::optional<std::chrono::sys_days> day = day_of_file(item.path().filename().string());
				if (!day.has_value() || *day >= oldest_kept)
				{
					continue; // not one of ours, or still inside the window
				}
				if (std::filesystem::remove(item.path(), code))
				{
					++removed;
				}
			}
			if (removed != 0)
			{
				log::info("chat log: retention swept {} file(s) older than {} day(s)", removed,
				          m_config.retention_days);
			}
		}
		catch (const std::exception& error)
		{
			log::warning("chat log: retention sweep failed ({})", error.what());
		}
	}

	void chat_log::start_compression(std::vector<std::filesystem::path> finished)
	{
		if (finished.empty())
		{
			return;
		}
		join_worker(); // one compression job at a time; rotation is a once-a-day event
		try
		{
			m_worker = std::thread(
				[jobs = std::move(finished)]()
				{
					for (const std::filesystem::path& job : jobs)
					{
						try
						{
							if (!compress_day_file(job))
							{
								log::warning("chat log: could not compress '{}' - the plain file is kept",
								             job.filename().string());
							}
						}
						catch (const std::exception& error)
						{
							log::warning("chat log: compressing '{}' failed ({}) - the plain file is kept",
							             job.filename().string(), error.what());
						}
					}
				});
		}
		catch (const std::system_error& error)
		{
			// No worker: leave the plain files. The next boot retries them.
			log::warning("chat log: could not start the compression worker ({})", error.what());
		}
	}

	void chat_log::join_worker()
	{
		if (m_worker.joinable())
		{
			m_worker.join();
		}
	}

} // namespace hb::server
