#include "ui_icons.h"

#include <array>

namespace hb::client::ui_icons
{
	namespace
	{

		// Only the glyphs that DRAW (each is baked into every atlas on every density / scale change): `info` is
		// content_box's hint marker; add a glyph here when it gets a draw site (see ui_icons.h).
		constexpr std::array<int, 1> all_icons{{info}};

	} // namespace

	std::span<const int> baked_codepoints()
	{
		return all_icons;
	}

} // namespace hb::client::ui_icons
