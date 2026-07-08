#pragma once

#include "renderer.h"
#include "sprite.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace hb::client
{

class asset_archives;

// Indexed sprite container - the remake's answer to the original's m_pSprite[] slots.
//
// - Fast indexing: dense vector, true O(1) array access, cache-friendly.
// - Never crashes: operator[] ALWAYS returns a usable sprite reference. A missing or
//   out-of-range index reports once (per index) and returns the shared empty sprite,
//   whose draws are safe no-ops - a missing asset renders as nothing, with a log
//   trail, never as a fault.
// - load_pak() fills consecutive slots from a pak file (slot order = pak sprite order,
//   which recipes define; see reference/historical/src/assetc/recipes/).
class sprite_collection
{
public:
	explicit sprite_collection(std::string name);

	sprite_collection(const sprite_collection&) = delete;
	sprite_collection& operator=(const sprite_collection&) = delete;
	sprite_collection(sprite_collection&&) = default;
	sprite_collection& operator=(sprite_collection&&) = default;

	// Always-valid access; missing index -> one-time report + empty fallback sprite.
	[[nodiscard]] sprite& operator[](std::size_t index);

	// Number of loaded slots (= sprite/action-sheet count of the pak). 0 before load_pak.
	[[nodiscard]] std::size_t slot_count() const { return m_slots.size(); }

	// Loads every sprite of the pak into consecutive slots starting at first_slot.
	// Returns false (after logging) when the pak cannot be loaded - recoverable.
	// smooth=true makes the loaded sheets sample LINEAR (for full-screen backgrounds scaled to fill);
	// the default NEAREST keeps pixel-art chrome crisp.
	// render_density > 1 means the sheet was baked that many times denser than its on-screen (logical)
	// footprint: the client fills each frame's design size as atlas / render_density and samples LINEAR.
	// The pak stays resolution-agnostic (original byte layout) - this is the ONLY place the HD->logical
	// mapping lives. 1.0 = the art IS its on-screen size (world paks, scale-to-fill backgrounds).
	[[nodiscard]] bool load_pak(renderer& target, const std::filesystem::path& pak_path,
	                            std::size_t first_slot = 0, bool smooth = false, float render_density = 1.0f);

	// The .hba equivalent of load_pak: loads every sprite of a logical pak GROUP ("<prefix>/NN"
	// entries) from the mounted archive set into consecutive slots. The archives hand back raw
	// RGBA sheets already decoded, so this skips the PNG decode load_pak does; render_density and
	// slot ordering (gaps preserved as empty slots) behave exactly as load_pak.
	[[nodiscard]] bool load_group(renderer& target, const asset_archives& archives,
	                              std::string_view prefix, std::size_t first_slot = 0,
	                              bool smooth = false, float render_density = 1.0f);

	void set(std::size_t index, std::unique_ptr<sprite> loaded);
	void clear();

private:
	std::string m_name;
	std::vector<std::unique_ptr<sprite>> m_slots;
	std::unordered_set<std::size_t> m_reported;
};

} // namespace hb::client
