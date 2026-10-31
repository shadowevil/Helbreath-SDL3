#include "object_pivot_overrides.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/util/config.h" // write_authored_json_atomic
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace hb::client
{

	namespace
	{
		constexpr std::string_view key_version = "version";
		constexpr std::string_view key_pivots = "pivots";
		constexpr std::string_view key_display_id = "display_id";
		constexpr std::string_view key_group = "group";
		constexpr std::string_view key_sheet = "sheet";
		constexpr std::string_view key_frames = "frames";
		constexpr std::string_view key_frame = "frame";
		constexpr std::string_view key_pivot = "pivot";
		constexpr std::string_view key_base = "base";
		constexpr int file_version = 1;               // the pivots file's own version
		constexpr std::size_t document_key_count = 2; // version + pivots; anything else is not the editor's file
		constexpr std::size_t entry_key_count = 4;    // display_id + group + sheet + frames
		constexpr std::size_t frame_key_count = 3;    // frame + pivot + base
		constexpr std::size_t pair_size = 2;          // [x, y]

		const nlohmann::json& member(const nlohmann::json& entry, std::string_view key)
		{
			return entry.at(std::string(key));
		}

		std::uint64_t unsigned_of(const nlohmann::json& entry, std::string_view key, std::uint64_t high)
		{
			const nlohmann::json& value = member(entry, key);
			if (!value.is_number_unsigned() || value.get<std::uint64_t>() > high)
			{
				throw std::runtime_error(std::string(key) + " is not a whole number in range");
			}
			return value.get<std::uint64_t>();
		}

		void pair_of(const nlohmann::json& entry, std::string_view key, std::int16_t& x, std::int16_t& y)
		{
			const nlohmann::json& pair = member(entry, key);
			constexpr int low = std::numeric_limits<std::int16_t>::min();
			constexpr int high = std::numeric_limits<std::int16_t>::max();
			if (!pair.is_array() || pair.size() != pair_size || !pair[0].is_number_integer() ||
			    !pair[1].is_number_integer())
			{
				throw std::runtime_error(std::string(key) + " is not [x, y]");
			}
			const int raw_x = pair[0].get<int>();
			const int raw_y = pair[1].get<int>();
			if (raw_x < low || raw_x > high || raw_y < low || raw_y > high)
			{
				throw std::runtime_error(std::string(key) + " is out of range");
			}
			x = static_cast<std::int16_t>(raw_x);
			y = static_cast<std::int16_t>(raw_y);
		}

		pivot_override entry_from_json(const nlohmann::json& entry)
		{
			if (!entry.is_object() || entry.size() != entry_key_count || !member(entry, key_group).is_string() ||
			    !member(entry, key_frames).is_array())
			{
				throw std::runtime_error("an entry is not one the editor wrote");
			}
			pivot_override loaded;
			loaded.display_id = static_cast<std::uint16_t>(
				unsigned_of(entry, key_display_id, std::numeric_limits<std::uint16_t>::max()));
			if (loaded.display_id == 0)
			{
				throw std::runtime_error("a display id is 0");
			}
			loaded.group = member(entry, key_group).get<std::string>();
			loaded.sheet = static_cast<std::size_t>(
				unsigned_of(entry, key_sheet, std::numeric_limits<std::uint16_t>::max()));
			for (const nlohmann::json& frame : member(entry, key_frames))
			{
				if (!frame.is_object() || frame.size() != frame_key_count)
				{
					throw std::runtime_error("a frame is not one the editor wrote");
				}
				pivot_frame_override row;
				row.frame = static_cast<std::size_t>(
					unsigned_of(frame, key_frame, std::numeric_limits<std::uint16_t>::max()));
				pair_of(frame, key_pivot, row.pivot_x, row.pivot_y);
				pair_of(frame, key_base, row.base_x, row.base_y);
				loaded.frames.push_back(row);
			}
			return loaded;
		}

		bool all_on_base(const pivot_override& entry)
		{
			return std::ranges::all_of(entry.frames, [](const pivot_frame_override& frame)
			                           { return frame.pivot_x == frame.base_x && frame.pivot_y == frame.base_y; });
		}
	} // namespace

	void object_pivot_overrides::load(const std::filesystem::path& file)
	{
		m_file = file;
		m_entries.clear();
		m_load_failed = false;
		std::error_code file_error;
		if (!std::filesystem::exists(file, file_error))
		{
			return;
		}
		try
		{
			std::ifstream stream(file, std::ios::binary);
			const nlohmann::json document = nlohmann::json::parse(stream);
			if (!document.is_object() || document.size() != document_key_count ||
			    document.at(std::string(key_version)) != file_version)
			{
				throw std::runtime_error("the file is not the editor's shape"); // saving would drop what it holds
			}
			const nlohmann::json& pivots = document.at(std::string(key_pivots));
			if (!pivots.is_array())
			{
				throw std::runtime_error("pivots is not an array");
			}
			for (const nlohmann::json& entry : pivots)
			{
				pivot_override loaded = entry_from_json(entry);
				if (find(loaded.display_id) != nullptr)
				{
					throw std::runtime_error("a display id repeats");
				}
				m_entries.push_back(std::move(loaded));
			}
			std::ranges::sort(m_entries, {}, &pivot_override::display_id);
		}
		catch (const std::exception& problem)
		{
			m_entries.clear();
			m_load_failed = true;
			hb::log::error("object pivots: {} did not parse ({}); it is left untouched", file.string(), problem.what());
		}
	}

	bool object_pivot_overrides::save(std::string& error) const
	{
		if (m_file.empty() || m_load_failed)
		{
			error = m_load_failed ? "the existing file did not parse" : "no file path";
			return false;
		}
		nlohmann::ordered_json pivots = nlohmann::ordered_json::array();
		for (const pivot_override& entry : m_entries)
		{
			nlohmann::ordered_json frames = nlohmann::ordered_json::array();
			for (const pivot_frame_override& frame : entry.frames)
			{
				nlohmann::ordered_json row;
				row[std::string(key_frame)] = frame.frame;
				row[std::string(key_pivot)] = nlohmann::ordered_json::array({frame.pivot_x, frame.pivot_y});
				row[std::string(key_base)] = nlohmann::ordered_json::array({frame.base_x, frame.base_y});
				frames.push_back(std::move(row));
			}
			nlohmann::ordered_json row;
			row[std::string(key_display_id)] = entry.display_id;
			row[std::string(key_group)] = entry.group;
			row[std::string(key_sheet)] = entry.sheet;
			row[std::string(key_frames)] = std::move(frames);
			pivots.push_back(std::move(row));
		}
		nlohmann::ordered_json document;
		document[std::string(key_version)] = file_version;
		document[std::string(key_pivots)] = std::move(pivots);
		ensure_parent_directory(m_file);
		return hb::shared::config::write_authored_json_atomic(m_file, document, error);
	}

	const pivot_override* object_pivot_overrides::find(std::uint16_t display_id) const
	{
		const auto found = std::ranges::find(m_entries, display_id, &pivot_override::display_id);
		return found != m_entries.end() ? &*found : nullptr;
	}

	void object_pivot_overrides::set(pivot_override entry)
	{
		const auto found = std::ranges::find(m_entries, entry.display_id, &pivot_override::display_id);
		if (all_on_base(entry))
		{
			if (found != m_entries.end())
			{
				m_entries.erase(found); // back where the archive has it: no override left
			}
			return;
		}
		if (found != m_entries.end())
		{
			*found = std::move(entry);
			return;
		}
		const auto slot = std::ranges::lower_bound(m_entries, entry.display_id, {}, &pivot_override::display_id);
		m_entries.insert(slot, std::move(entry));
	}

	bool object_pivot_overrides::revert(std::uint16_t display_id)
	{
		const auto found = std::ranges::find(m_entries, display_id, &pivot_override::display_id);
		if (found == m_entries.end())
		{
			return false;
		}
		m_entries.erase(found);
		return true;
	}

} // namespace hb::client

#endif
