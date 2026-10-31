#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "dev_directory.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0802: the Object Editor's dev placements, a DEF_CLAUDE_TESTING authoring tool. Each one is an object art (a
// display id) set on a map tile on this client only; the server never hears of it. The file
// dev/object_placements.local.json is what the PM maps to catalog types and authors into a world data migration, then
// clears. A placement the server does not stream is "not authored".
namespace hb::client
{

	// the loose authoring file beside the client archives; never inside one
	inline constexpr std::string_view object_placements_local_file = "object_placements.local.json";

	struct dev_placement
	{
		std::uint32_t map_id = 0;    // the map's own hb_world id (0 = an older server that sends none)
		std::string map_name;        // its raw internal name when the client knew it, for the reader; never read back
		std::uint16_t display_id = 0;
		int x = 0;                   // the anchor tile
		int y = 0;
		// a catalog type the client saw with this display id; its footprint is the one this placement blocks
		std::optional<std::uint32_t> gameobject_id_hint;
		bool authored = false;       // the server streams an object of this display id on this tile
	};

	class object_placements
	{
	public:
		// Reads the file (a missing file is an empty set). A file that exists but does not parse, or holds an entry the
		// editor did not write, is kept untouched: save() then refuses, so the file is never destroyed.
		void load(const std::filesystem::path& file);
		// Writes the file (scratch beside it, then rename). False with `error` set on failure.
		[[nodiscard]] bool save(std::string& error) const;

		[[nodiscard]] std::size_t count() const { return m_entries.size(); }
		[[nodiscard]] const std::vector<dev_placement>& entries() const { return m_entries; }
		[[nodiscard]] std::vector<dev_placement>& entries() { return m_entries; }
		[[nodiscard]] const std::filesystem::path& file() const { return m_file; }

		void add(dev_placement placement) { m_entries.push_back(std::move(placement)); }
		// Drops the newest not-yet-authored placement on `map_id`; false when that map has none.
		bool remove_last_on(std::uint32_t map_id);

	private:
		std::filesystem::path m_file;
		bool m_load_failed = false;
		std::vector<dev_placement> m_entries; // in the order they were placed
	};

} // namespace hb::client

#endif
