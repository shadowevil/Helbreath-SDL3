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
namespace hb::client
{

	// the loose authoring file beside the client archives; never inside one
	inline constexpr std::string_view object_footprints_local_file = "object_footprints.local.json";
	// the farthest a footprint tile sits from its anchor: the table's gameobject_footprint_offset_limit (models.h)
	inline constexpr int footprint_reach = 32;

	struct footprint_override
	{
		std::uint32_t gameobject_id = 0;
		std::vector<hb::shared::game::footprint_offset> tiles; // what the type blocks now, canonical order
		std::vector<hb::shared::game::footprint_offset> base;  // what the cache said at the first edit (drift check)
	};

	class object_footprint_overrides
	{
	public:
		// Reads the file (a missing file is an empty set). A file that exists but does not parse, or holds an entry the
		// editor did not write, is kept untouched: save() then refuses, so the file is never destroyed.
		void load(const std::filesystem::path& file);
		// Writes the file (scratch beside it, then rename). False with `error` set on failure.
		[[nodiscard]] bool save(std::string& error) const;

		[[nodiscard]] bool empty() const { return m_entries.empty(); }
		[[nodiscard]] std::size_t count() const { return m_entries.size(); }
		[[nodiscard]] const std::vector<footprint_override>& entries() const { return m_entries; }
		[[nodiscard]] const footprint_override* find(std::uint32_t gameobject_id) const;

		// Flips one offset of the type; `cached` is the cache's footprint, the start of a type not yet edited. An edit
		// that lands back on the cache's footprint drops the entry.
		void toggle(std::uint32_t gameobject_id, hb::shared::game::footprint_offset tile,
		            std::span<const hb::shared::game::footprint_offset> cached);
		// Drops the type's entry; false when it had none.
		bool revert(std::uint32_t gameobject_id);
		void clear() { m_entries.clear(); }

		[[nodiscard]] static bool in_reach(int dx, int dy);

	private:
		std::filesystem::path m_file;
		bool m_load_failed = false;
		std::vector<footprint_override> m_entries; // ascending gameobject_id
	};

} // namespace hb::client

#endif
