#include "light_reload.h"

#ifdef DEF_CLAUDE_TESTING

#include "dev_directory.h"
#include "light_emitters.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <exception>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace hb::client
{
	void light_reload::configure(const std::filesystem::path& asset_root,
	                             std::function<std::vector<std::uint8_t>()> read_archive_copy)
	{
		m_override_path = asset_root / dev_directory / override_file;
		m_read_archive_copy = std::move(read_archive_copy);
	}

	light_reload::stamp light_reload::read_stamp() const
	{
		stamp seen;
		std::error_code error;
		seen.exists = std::filesystem::is_regular_file(m_override_path, error);
		if (seen.exists)
		{
			seen.written = std::filesystem::last_write_time(m_override_path, error);
			seen.size = std::filesystem::file_size(m_override_path, error);
		}
		return seen;
	}

	std::vector<std::uint8_t> light_reload::read_override() const
	{
		std::ifstream file(m_override_path, std::ios::binary);
		if (!file.is_open())
		{
			return {};
		}
		return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}

	std::string light_reload::dump_reply(const nlohmann::json& reply)
	{
		// an echoed parse error or an ANSI path may hold bytes that are not UTF-8; replaced, never thrown
		return reply.dump(no_indent, indent_char, ensure_ascii_off, nlohmann::json::error_handler_t::replace);
	}

	std::string light_reload::reload_json()
	{
		nlohmann::json reply;
		reply["override_path"] = m_override_path.string();
		if (m_override_path.empty())
		{
			reply["ok"] = false;
			reply["error"] = "the light reload is not configured yet";
			return dump_reply(reply);
		}
		m_seen = read_stamp(); // a forced reload is also the poll's new baseline
		const bool from_override = m_seen->exists;
		const std::vector<std::uint8_t> bytes =
			from_override ? read_override() : (m_read_archive_copy ? m_read_archive_copy() : std::vector<std::uint8_t>{});
		const std::string label = from_override ? m_override_path.string() : std::string(light_emitters::archive_source_label);
		const light_emitters::load_report report = light_emitters::load(bytes, label);
		reply["ok"] = report.ok;
		reply["source"] = from_override ? "override" : "archive";
		reply["objects"] = report.objects;
		reply["tiles"] = report.tiles;
		reply["map_spots"] = report.map_spots;
		reply["lights"] = report.lights;
		reply["skipped"] = report.skipped;
		reply["warnings"] = report.warnings;
		reply["error"] = report.error;
		reply["generation"] = light_emitters::generation();
		return dump_reply(reply);
	}

	void light_reload::poll()
	{
		const auto now = std::chrono::steady_clock::now();
		if (m_override_path.empty() || now < m_next_poll)
		{
			return;
		}
		m_next_poll = now + light_watch_interval;
		const stamp seen = read_stamp();
		// the first poll baselines; an override already there at boot is applied then, as any change is
		const bool first = !m_seen.has_value();
		if (!first && *m_seen == seen)
		{
			return;
		}
		if (first && !seen.exists)
		{
			m_seen = seen;
			return;
		}
		// the load logs its own summary and every warning; a failure here keeps the previous lights, never the process
		try
		{
			static_cast<void>(reload_json());
		}
		catch (const std::exception& error)
		{
			log::error("light reload failed: {} - the previous lights are kept", error.what());
		}
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
