#pragma once

#include "ui_effects.h" // backdrop_flame, backdrop_flame_style

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The torch / lantern layout of the menu-screen backdrops (HB-0546): `data/backdrops.json` in general.hba, keyed by
	// the ui_screens slot number. Loaded once at startup; a screen looks its backdrop up and draws it with
	// draw_backdrop_flames.
	class backdrop_flames
	{
	public:
		// where the table lives inside general.hba
		static constexpr std::string_view data_entry = "data/backdrops.json";

		// One backdrop's flames and the glow style they share.
		struct backdrop
		{
			std::size_t slot = 0; // ui_screens::index
			std::vector<backdrop_flame> flames;
			backdrop_flame_style style;
		};

		// Parses the table; a malformed entry is logged and skipped. False only when the document itself is bad.
		bool load(const std::vector<std::uint8_t>& json_bytes);

		// The backdrop for a ui_screens slot, or nullptr when none is authored (the screen draws no flames).
		[[nodiscard]] const backdrop* find(std::size_t slot) const;

	private:
		std::vector<backdrop> m_backdrops;
	};

} // namespace hb::client
