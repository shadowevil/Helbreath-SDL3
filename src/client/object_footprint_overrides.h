#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "dev_directory.h"

#include "shared/game/object_footprint.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// HB-0755: the Object Editor's footprint overrides, a DEF_CLAUDE_TESTING authoring tool. An entry replaces the whole
// footprint of one gameobject catalog type on the client (blocking, tints, path planning, walk-behind) while the
// server keeps the authored one. The file dev/object_footprints.local.json is what the PM merges into
// stage/server/db/world/authoring/object_footprints.json and a footprint migration, then clears.
// HB-0802: the same model, keyed by display id, holds the footprints of not-authored dev placements (art no catalog
// type carries yet) in dev/object_display_footprints.local.json; the PM carries those into the new gameobjects /
// gameobject_footprints rows when authoring them.
namespace hb::client
{

	// the loose authoring files beside the client archives; never inside one
	inline constexpr std::string_view object_footprints_local_file = "object_footprints.local.json";
	inline constexpr std::string_view object_display_footprints_local_file = "object_display_footprints.local.json";
	// the farthest a footprint tile sits from its anchor: the table's gameobject_footprint_offset_limit (models.h)
	inline constexpr int footprint_reach = 32;

	// what an entry's id is: a catalog type, or a display id (a dev placement's art)
	enum class footprint_key
	{
		gameobject,
		display,
	};

	struct footprint_override
	{
		std::uint32_t id = 0; // a gameobject id or a display id, as the set is keyed
		std::vector<hb::shared::game::footprint_offset> tiles; // what it blocks now, canonical order
		std::vector<hb::shared::game::footprint_offset> base;  // what it blocked at the first edit (drift check)
	};

	class object_footprint_overrides
	{
	public:
		explicit object_footprint_overrides(footprint_key key = footprint_key::gameobject) : m_key(key) {}

		// Reads the file (a missing file is an empty set). A file that exists but does not parse, or holds an entry the
		// editor did not write, is kept untouched: save() then refuses, so the file is never destroyed.
		void load(const std::filesystem::path& file);
		// Writes the file (scratch beside it, then rename). False with `error` set on failure.
		[[nodiscard]] bool save(std::string& error) const;

		[[nodiscard]] bool empty() const { return m_entries.empty(); }
		[[nodiscard]] std::size_t count() const { return m_entries.size(); }
		[[nodiscard]] const std::vector<footprint_override>& entries() const { return m_entries; }
		[[nodiscard]] const footprint_override* find(std::uint32_t id) const;

		// Flips one offset of the entry; `cached` is what it blocks without one (the cache's footprint), the start of an
		// id not yet edited. An edit that lands back on it drops the entry.
		void toggle(std::uint32_t id, hb::shared::game::footprint_offset tile,
		            std::span<const hb::shared::game::footprint_offset> cached);
		// Drops the id's entry; false when it had none.
		bool revert(std::uint32_t id);
		void clear() { m_entries.clear(); }

		[[nodiscard]] static bool in_reach(int dx, int dy);

	private:
		footprint_key m_key = footprint_key::gameobject;
		std::filesystem::path m_file;
		bool m_load_failed = false;
		std::vector<footprint_override> m_entries; // ascending id
	};

} // namespace hb::client

#endif
