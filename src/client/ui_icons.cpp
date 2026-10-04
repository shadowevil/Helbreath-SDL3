#include "ui_icons.h"

#include <array>

namespace hb::client::ui_icons
{
	std::span<const int> baked_codepoints()
	{
		// Only the glyphs that DRAW (each is baked into every atlas on every density / scale change): `info` is
		// content_box's hint marker and the two check_box glyphs its checkbox draws; add a glyph here when it gets a
		// draw site (see ui_icons.h).
		static constexpr std::array<int, 3> all_icons{{info, check_box, check_box_outline_blank}};

		return all_icons;
	}

} // namespace hb::client::ui_icons
