#pragma once

#include "shared/game/map_file.h"

#include <filesystem>

namespace hb::tools::mapedit
{

// Serializes a map_data back to the compiled "HBM1" v2 binary at <path>, recomputing the
// content hash from the (edited) planes. This mirrors the byte layout the assetc converter
// writes - the shared module only reads maps, so the editor owns its own writer. Only the
// .map is written; the object/teleport sidecars are unaffected by tile/attribute edits and
// are deliberately left untouched on disk. Throws std::runtime_error on an IO failure.
void write_map(const std::filesystem::path& path, const hb::shared::game::map_data& map);

} // namespace hb::tools::mapedit
