#pragma once

#include <cstddef>
#include <filesystem>

namespace hb::tools::assetc
{

struct object_registry_stats
{
	std::size_t maps_with_objects = 0;
	std::size_t total_placements = 0;
	std::size_t resolved_placements = 0;
	std::size_t unresolved_placements = 0; // object_id/frame with no registered sprite (drawn as nothing)
	std::size_t registered = 0;            // distinct (object_id, frame) in the registry after this run
};

// O1 - the translation table. Scans every <name>.mapobj.json in maps_dir, resolves each
// (object_id, frame) to its source object sprite (pak/sprite + cell size/pivot) via the
// original sprite load-order band table (shadows excluded by omission), and grows the
// append-only object registry that maps a stable display_id back to that source art. The raw
// sidecars are left untouched (provenance); the registry IS the translation from raw .amd
// object ids to display ids. Throws on a missing/invalid registry or unreadable source paks.
object_registry_stats build_object_registry(const std::filesystem::path& registry_path,
                                            const std::filesystem::path& maps_dir,
                                            const std::filesystem::path& tiles_dir);

} // namespace hb::tools::assetc
