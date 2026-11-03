#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "dev_directory.h"

#include "shared/util/config.h" // file_watch: the outside-change check

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// HB-0823: the Debug grass look menu's file, dev/grass_look.local.json, shared with the grass painter: a list of saved
// presets (a name and a whole look in the painter's shape), the index of the active one, the archive look the file
// was made over (the drift check) and a revision every writer moves on. The format is specified for the painter in
// .claude/design/plans/grass_look_menu.md. The PM merges the active preset into the painter's look and general.hba;
// the client never writes an archive. This class also holds the look the menu is editing, unsaved or not.
namespace hb::client
{

	inline constexpr std::string_view grass_look_local_file = "grass_look.local.json";

	class grass_look_presets
	{
	public:
		// the file format's cap on a preset name, in printable ASCII characters
		static constexpr std::size_t name_max_length = 48;
		// this writer's scratch file beside the target (`<file>.client.tmp`); the painter uses its own
		static constexpr std::string_view scratch_suffix = ".client.tmp";

		struct preset
		{
			std::string name;
			nlohmann::json look; // the painter's look block: globals, passes, high, variation
		};

		enum class save_result : std::uint8_t
		{
			saved,
			conflict,   // the file moved on outside the game: reloaded, the edits kept unsaved, save again
			unreadable, // the file on disk does not parse: it is never overwritten
			bad_name,   // empty, too long (name_max_length) or not printable ASCII
			no_preset,  // the index is past the list
			write_failed, // the disk refused the write: `detail` holds the system's reason
		};

		// Binds the file and the archive's look (a new file's base, and the drift check), reads the file and starts the
		// edited look from the active preset (none: the archive's). A file that does not parse is kept untouched and
		// every save refuses.
		void load(const std::filesystem::path& file, const nlohmann::json& archive_look);
		[[nodiscard]] bool is_loaded() const { return m_watch.has_value(); }

		// True once per outside change of the file, after it has held still for one call (a save in progress is never
		// read half written); this side's own reads and writes never count. The caller asks about once a second.
		[[nodiscard]] bool changed_on_disk();
		// Reads the file again; false when it does not parse (the last good state stays). The edited look is left as it is.
		bool reload();

		// the look being edited; a change marks it unsaved
		[[nodiscard]] nlohmann::json& live() { return m_live; }
		[[nodiscard]] const nlohmann::json& live() const { return m_live; }
		void mark_edited() { m_unsaved = true; }
		[[nodiscard]] bool unsaved() const { return m_unsaved; }

		[[nodiscard]] const std::vector<preset>& presets() const { return m_state.presets; }
		// the active preset's index; nullopt with none saved (the archive's look is in use)
		[[nodiscard]] std::optional<std::size_t> active() const;
		[[nodiscard]] std::int64_t revision() const { return m_state.revision; }
		[[nodiscard]] bool unreadable() const { return m_load_failed; }
		// the file was made over an archive look that is not the one loaded now
		[[nodiscard]] bool drifted() const;
		[[nodiscard]] bool name_taken(std::string_view name) const;
		[[nodiscard]] static bool valid_name(std::string_view name);
		[[nodiscard]] const std::filesystem::path& file() const { return m_file; }

		// Writes the edited look into the active preset; with none saved, adds it as `fallback_name`. `detail` is the
		// system's reason on write_failed.
		[[nodiscard]] save_result save(std::string_view fallback_name, std::string& detail);
		// Adds the edited look as a new preset named `name` and makes it active.
		[[nodiscard]] save_result save_as(std::string_view name, std::string& detail);
		// Makes preset `index` active (written at once) and edits its look; unsaved edits are dropped.
		[[nodiscard]] save_result pick(std::size_t index, std::string& detail);
		// The edited look back to the active preset as saved (the archive's with none).
		void revert();
		// The edited look to the archive's, unsaved: Save writes it into the active preset.
		void reset_to_archive();

	private:
		static constexpr std::int64_t file_format = 1;

		struct file_state
		{
			std::int64_t revision = 0;
			std::size_t active = 0;
			nlohmann::json base; // the archive look the file was made over
			std::vector<preset> presets;
		};

		// the file's state, or nullopt when it is missing (`missing`) or does not parse (logged with its reason)
		[[nodiscard]] std::optional<file_state> read_disk(bool& missing) const;
		[[nodiscard]] bool write_disk(const file_state& state, std::string& detail);
		// what this side has just read or written is the watch's new baseline
		void watch_from_now();
		// the shared write: re-reads the disk, refuses a revision this side has not seen, applies `change`, writes
		template <typename change_type>
		[[nodiscard]] save_result commit(change_type&& change, std::string& detail);
		[[nodiscard]] const nlohmann::json& saved_look() const;

		std::filesystem::path m_file;
		nlohmann::json m_archive_look;
		file_state m_state{};
		std::optional<hb::shared::config::file_watch> m_watch; // set by load
		nlohmann::json m_live;
		bool m_unsaved = false;
		bool m_load_failed = false;
	};

} // namespace hb::client

#endif
