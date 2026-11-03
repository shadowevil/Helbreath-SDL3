#include "grass_look_presets.h"

#ifdef DEF_CLAUDE_TESTING

#include "grass_tiles.h" // parse_look: a preset that is no look refuses the file

#include "shared/util/log.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace hb::client
{

	namespace
	{
		constexpr std::string_view key_format = "format";
		constexpr std::string_view key_revision = "revision";
		constexpr std::string_view key_active = "active";
		constexpr std::string_view key_base = "base";
		constexpr std::string_view key_presets = "presets";
		constexpr std::string_view key_name = "name";
		constexpr std::string_view key_look = "look";
		constexpr char name_first_printable = ' ';
		constexpr char name_last_printable = '~';

		[[nodiscard]] bool same_name(std::string_view left, std::string_view right)
		{
			return std::ranges::equal(left, right, [](char a, char b)
			                          { return std::tolower(static_cast<unsigned char>(a)) ==
			                                   std::tolower(static_cast<unsigned char>(b)); });
		}

		// a block the table would refuse is no look (the reason goes to the console log only)
		void require_look(const nlohmann::json& look)
		{
			grass_tiles::look_set parsed{};
			if (!grass_tiles::parse_look(look, parsed))
			{
				throw std::runtime_error("a look has no globals or passes");
			}
		}
	} // namespace

	bool grass_look_presets::valid_name(std::string_view name)
	{
		return !name.empty() && name.size() <= name_max_length &&
		       std::ranges::all_of(name, [](char c) { return c >= name_first_printable && c <= name_last_printable; });
	}

	void grass_look_presets::load(const std::filesystem::path& file, const nlohmann::json& archive_look)
	{
		m_file = file;
		m_archive_look = archive_look;
		static_cast<void>(reload()); // also starts the watch
		revert();
	}

	void grass_look_presets::watch_from_now()
	{
		m_watch.emplace(std::vector<std::filesystem::path>{m_file});
	}

	bool grass_look_presets::changed_on_disk()
	{
		return m_watch.has_value() && m_watch->poll();
	}

	bool grass_look_presets::reload()
	{
		bool missing = false;
		std::optional<file_state> read = read_disk(missing);
		watch_from_now();
		if (missing)
		{
			m_state = file_state{};
			m_load_failed = false;
			return true;
		}
		if (!read.has_value())
		{
			m_load_failed = true; // read_disk logged why
			return false;
		}
		m_state = std::move(*read);
		m_load_failed = false;
		return true;
	}

	std::optional<grass_look_presets::file_state> grass_look_presets::read_disk(bool& missing) const
	{
		missing = false;
		std::error_code exists_error;
		if (!std::filesystem::exists(m_file, exists_error))
		{
			missing = true;
			return std::nullopt;
		}
		try
		{
			std::ifstream stream(m_file, std::ios::binary);
			const nlohmann::json document = nlohmann::json::parse(stream);
			if (!document.is_object() || document.value(std::string(key_format), std::int64_t{0}) != file_format)
			{
				throw std::runtime_error("not format 1");
			}
			file_state state{};
			state.revision = document.at(std::string(key_revision)).get<std::int64_t>();
			const std::int64_t active = document.at(std::string(key_active)).get<std::int64_t>();
			state.base = document.at(std::string(key_base));
			require_look(state.base);
			for (const nlohmann::json& entry : document.at(std::string(key_presets)))
			{
				preset loaded{entry.at(std::string(key_name)).get<std::string>(), entry.at(std::string(key_look))};
				require_look(loaded.look);
				state.presets.push_back(std::move(loaded));
			}
			// out of range reads as the first, and the file is left as it is
			state.active = active >= 0 && static_cast<std::size_t>(active) < state.presets.size()
			                   ? static_cast<std::size_t>(active)
			                   : 0;
			return state;
		}
		catch (const std::exception& failure)
		{
			hb::log::warning("grass look: {} does not parse ({}) - kept as it is, saving is off", m_file.string(),
			                 failure.what());
			return std::nullopt;
		}
	}

	bool grass_look_presets::write_disk(const file_state& state, std::string& detail)
	{
		nlohmann::ordered_json presets = nlohmann::ordered_json::array();
		for (const preset& entry : state.presets)
		{
			nlohmann::ordered_json row;
			row[std::string(key_name)] = entry.name;
			row[std::string(key_look)] = nlohmann::ordered_json::parse(entry.look.dump());
			presets.push_back(std::move(row));
		}
		nlohmann::ordered_json document;
		document[std::string(key_format)] = file_format;
		document[std::string(key_revision)] = state.revision;
		document[std::string(key_active)] = state.active;
		document[std::string(key_base)] = nlohmann::ordered_json::parse(state.base.dump());
		document[std::string(key_presets)] = std::move(presets);
		ensure_parent_directory(m_file);
		if (!hb::shared::config::write_authored_json_atomic(m_file, document, detail, scratch_suffix))
		{
			return false;
		}
		watch_from_now(); // our own write is no outside change
		return true;
	}

	template <typename change_type>
	grass_look_presets::save_result grass_look_presets::commit(change_type&& change, std::string& detail)
	{
		if (!is_loaded() || m_load_failed)
		{
			return save_result::unreadable;
		}
		bool missing = false;
		std::optional<file_state> disk = read_disk(missing);
		file_state next{};
		if (missing)
		{
			next.base = m_archive_look; // a new file (or one deleted outside) is made over the archive's look
		}
		else if (!disk.has_value())
		{
			m_load_failed = true;
			return save_result::unreadable;
		}
		else if (disk->revision != m_state.revision)
		{
			// the painter (or a second client) wrote since this side read: take theirs, keep the edits unsaved
			m_state = std::move(*disk);
			watch_from_now();
			return save_result::conflict;
		}
		else
		{
			next = std::move(*disk);
		}
		change(next);
		++next.revision;
		if (!write_disk(next, detail))
		{
			return save_result::write_failed;
		}
		m_state = std::move(next);
		return save_result::saved;
	}

	std::optional<std::size_t> grass_look_presets::active() const
	{
		if (m_state.presets.empty())
		{
			return std::nullopt;
		}
		return m_state.active;
	}

	bool grass_look_presets::drifted() const
	{
		return !m_state.base.is_null() && m_state.base != m_archive_look;
	}

	bool grass_look_presets::name_taken(std::string_view name) const
	{
		return std::ranges::any_of(m_state.presets, [name](const preset& entry) { return same_name(entry.name, name); });
	}

	grass_look_presets::save_result grass_look_presets::save(std::string_view fallback_name, std::string& detail)
	{
		if (m_state.presets.empty())
		{
			return save_as(fallback_name, detail);
		}
		const std::size_t index = m_state.active;
		const save_result result = commit(
			[this, index, fallback_name](file_state& next)
			{
				if (index < next.presets.size())
				{
					next.presets[index].look = m_live;
					return;
				}
				// the file went outside the game since it was read: the look is saved as a new one
				next.presets.push_back(preset{std::string(fallback_name), m_live});
				next.active = next.presets.size() - 1;
			},
			detail);
		if (result == save_result::saved)
		{
			m_unsaved = false;
		}
		return result;
	}

	grass_look_presets::save_result grass_look_presets::save_as(std::string_view name, std::string& detail)
	{
		if (!valid_name(name))
		{
			return save_result::bad_name;
		}
		const save_result result = commit(
			[this, name](file_state& next)
			{
				next.presets.push_back(preset{std::string(name), m_live});
				next.active = next.presets.size() - 1;
			},
			detail);
		if (result == save_result::saved)
		{
			m_unsaved = false;
		}
		return result;
	}

	grass_look_presets::save_result grass_look_presets::pick(std::size_t index, std::string& detail)
	{
		if (index >= m_state.presets.size())
		{
			return save_result::no_preset;
		}
		const save_result result = commit(
			[index](file_state& next)
			{
				if (index < next.presets.size())
				{
					next.active = index;
				}
			},
			detail);
		if (result == save_result::saved)
		{
			revert();
		}
		return result;
	}

	const nlohmann::json& grass_look_presets::saved_look() const
	{
		const std::optional<std::size_t> index = active();
		return index.has_value() ? m_state.presets[*index].look : m_archive_look;
	}

	void grass_look_presets::revert()
	{
		m_live = saved_look();
		m_unsaved = false;
	}

	void grass_look_presets::reset_to_archive()
	{
		m_live = m_archive_look;
		m_unsaved = m_live != saved_look();
	}

} // namespace hb::client

#endif
