#pragma once

#include "renderer.h"
#include "sprite.h"

#include <cstddef>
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
	// - load_group() fills consecutive slots from a mounted archive group (slot order = the group's
	//   sprite order, which recipes define; see working/reference/historical/projects/assetc/recipes/).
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

		// The sprite in `index`, or NULLPTR when that slot is a gap or out of range - the QUIET counterpart
		// of operator[], which reports and substitutes the shared empty sprite. For a caller ASKING whether a
		// slot is loaded rather than about to draw it, where a gap is an ordinary answer and not a fault.
		[[nodiscard]] sprite* find(std::size_t index);

		// Number of loaded slots (= sprite/action-sheet count of the group). 0 before load_group.
		[[nodiscard]] std::size_t slot_count() const { return m_slots.size(); }

		// Loads every sprite of a logical pak GROUP ("<prefix>/NN" entries) from the mounted archive set
		// into consecutive slots starting at first_slot. The archives hand back raw RGBA sheets already
		// decoded (no PNG decode). Returns false (after logging) when the group is empty/absent - recoverable.
		// smooth=true makes the loaded sheets sample LINEAR (for full-screen backgrounds scaled to fill);
		// the default NEAREST keeps pixel-art chrome crisp.
		// render_density > 1 means the sheet was baked that many times denser than its on-screen (logical)
		// footprint: the client fills each frame's design size as atlas / render_density and samples LINEAR.
		// The archive stays resolution-agnostic (original byte layout) - this is the ONLY place the HD->logical
		// mapping lives. 1.0 = the art IS its on-screen size (world groups, scale-to-fill backgrounds).
		// Slot ordering preserves gaps as empty slots.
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
