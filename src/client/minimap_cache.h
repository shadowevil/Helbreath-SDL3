#pragma once

#include "asset_archives.h"
#include "renderer.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// One map's minimap LOD pyramid on the GPU, finest -> coarsest. Level 0 is the full view only the big map
	// draws, so it decodes on its first use; the corner widget's levels load with the map.
	struct minimap_pyramid
	{
		struct level
		{
			std::unique_ptr<texture> sheet; // null until uploaded
			int width = 0;
			int height = 0;
		};

		std::string prefix;
		std::vector<sprite_sheet_slot> slots; // the archive handles each level decodes from
		std::vector<level> levels;            // empty for a map with no minimap group
		std::size_t resident_bytes = 0;       // texture memory of the uploaded levels
		std::uint64_t last_used = 0;
		bool full_view_failed = false;        // level 0 would not decode: not retried every frame
	};

	// The session's minimap pyramids, kept across map entries and trimmed least-recently-used to a budget of
	// texture memory (the map in use is never trimmed).
	class minimap_cache
	{
	public:
		explicit minimap_cache(const asset_archives& archives);

		// The map's pyramid with every level but the full view uploaded; nullptr when the group is missing or
		// broken. Valid until the next acquire.
		[[nodiscard]] minimap_pyramid* acquire(renderer& target, std::string_view prefix);

		// Uploads the full-view level if it is not yet; false when it cannot be decoded.
		bool ensure_full_view(renderer& target, minimap_pyramid& pyramid);

		[[nodiscard]] std::size_t resident_bytes() const;

	private:
		// 64 MiB: about ten maps' corner levels, or two with the full view (17.6 MB at 2096x2096) as well.
		static constexpr std::size_t budget_bytes = std::size_t{64} * 1024 * 1024;
		static constexpr std::size_t full_view_level = 0;
		static constexpr std::size_t bytes_per_pixel = 4;
		static constexpr std::size_t bytes_per_kilobyte = 1024;

		// Decodes slot `index` of the pyramid and uploads it; false on a decode failure.
		bool upload_level(renderer& target, minimap_pyramid& pyramid, std::size_t index);
		// Evicts least-recently-used pyramids other than `keep` until the cache fits its budget.
		void trim(const minimap_pyramid& keep);

		const asset_archives& m_archives;
		std::vector<std::unique_ptr<minimap_pyramid>> m_pyramids;
		std::uint64_t m_use_clock = 0;
	};

} // namespace hb::client
