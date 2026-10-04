#pragma once

#include "shared/game/sprite_sheet.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The per-frame logical sizes `data/ui_frame_sizes.json` (general.hba) declares for UI art whose pixel density
	// differs from its group's bake density (HB-0295). The art carries its own layout size this way, so mixed-density
	// sheets need neither a sheet per density nor size constants in code. Layout only: the sharp resampler draws
	// each frame from all of its pixels.
	class ui_frame_sizes
	{
	public:
		// where the table lives inside general.hba
		static constexpr std::string_view data_entry = "data/ui_frame_sizes.json";

		// Parses the table; a malformed entry is logged and skipped. False only when the document itself is bad.
		bool load(const std::vector<std::uint8_t>& json_bytes);

		// Overrides the design size of every listed frame of `group`'s sprite `sprite_index`.
		void apply(std::string_view group, std::size_t sprite_index,
		           std::vector<hb::shared::sprite_sheet::sprite_frame>& frames) const;

	private:
		struct entry
		{
			std::string group;
			std::size_t sprite = 0;
			std::vector<std::size_t> frames;
			float density = 0.0f; // > 0: logical = atlas / density; else the explicit size below
			int logical_width = 0;
			int logical_height = 0;
		};

		std::vector<entry> m_entries;
	};

} // namespace hb::client
