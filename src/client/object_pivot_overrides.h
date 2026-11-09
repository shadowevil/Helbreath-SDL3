#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "dev_directory.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// HB-0802: the Object Editor's pivot overrides, a DEF_CLAUDE_TESTING authoring tool. An entry moves the pivot of every
// frame one display id draws with (its object cell, or its whole animation cycle) on this client. The file
// dev/object_pivots.local.json is what the PM merges into the frame pivots in tiles.hba, then clears. The client never
// writes the archive.
namespace hb::client
{

	// the loose authoring file beside the client archives; never inside one
	inline constexpr std::string_view object_pivots_local_file = "object_pivots.local.json";

	struct pivot_frame_override
	{
		std::size_t frame = 0; // the frame index in its sheet
		std::int16_t pivot_x = 0;
		std::int16_t pivot_y = 0;
		std::int16_t base_x = 0; // what the archive had at the first edit (the drift check, and Revert)
		std::int16_t base_y = 0;
	};

	struct pivot_override
	{
		std::uint16_t display_id = 0;
		// the sprite group the sheet belongs to ("sprites/objects"), or a dynamic object's own sheet path (object_art.h)
		std::string group;
		std::size_t sheet = 0; // the sheet's number in that group; 0 for an own sheet
		std::vector<pivot_frame_override> frames;
	};

	class object_pivot_overrides
	{
	public:
		// Reads the file (a missing file is an empty set). A file that exists but does not parse is kept untouched:
		// save() then refuses, so the file is never destroyed.
		void load(const std::filesystem::path& file);
		// Writes the file (scratch beside it, then rename). False with `error` set on failure.
		[[nodiscard]] bool save(std::string& error) const;

		[[nodiscard]] std::size_t count() const { return m_entries.size(); }
		[[nodiscard]] const std::filesystem::path& file() const { return m_file; }
		[[nodiscard]] const std::vector<pivot_override>& entries() const { return m_entries; }
		[[nodiscard]] const pivot_override* find(std::uint16_t display_id) const;
		// Adds or replaces the display id's entry; an entry whose every frame is back on its base is dropped instead.
		void set(pivot_override entry);
		// Drops the display id's entry; false when it had none.
		bool revert(std::uint16_t display_id);

	private:
		std::filesystem::path m_file;
		bool m_load_failed = false;
		std::vector<pivot_override> m_entries; // ascending display id
	};

} // namespace hb::client

#endif
