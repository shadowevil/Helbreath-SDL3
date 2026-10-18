#include "ui_icons.h"

#include <array>

namespace hb::client::ui_icons
{
	std::span<const int> baked_codepoints()
	{
		// Only the glyphs that DRAW (each is baked into every atlas on every density / scale change); add a glyph
		// here when it gets a draw site (see ui_icons.h).
		static constexpr auto all_icons = std::to_array<int>({info, check_box, check_box_outline_blank, lock, check,
		                                                      send, arrow_down, mail, close, group, block, person_add,
		                                                      visibility, attach_file, refresh});

		return all_icons;
	}

} // namespace hb::client::ui_icons
