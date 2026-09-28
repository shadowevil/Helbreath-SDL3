#include "ui_icons.h"

#include <array>

namespace hb::client::ui_icons
{
	namespace
	{

		// DELIBERATELY narrower than the declared set (see ui_icons.h): every codepoint listed here rasterizes
		// into EVERY icon atlas, at every pinned density and again after each display / UI-scale change, so the
		// bake list carries what actually draws rather than what exists. `info` is the hint marker in
		// content_box; add a line here the moment a second glyph gets a draw site.
		constexpr std::array<int, 1> all_icons{{info}};

	} // namespace

	std::span<const int> baked_codepoints()
	{
		return all_icons;
	}

} // namespace hb::client::ui_icons
