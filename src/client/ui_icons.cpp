#include "ui_icons.h"

#include <array>

namespace hb::client::ui_icons
{
	std::span<const int> baked_codepoints()
	{
		// Only the glyphs that DRAW (each is baked into every atlas on every density / scale change): `info` is
		// content_box's hint marker, the two check_box glyphs its checkbox, `lock` the kit's locked-entry marker
		// (HB-0459); add a glyph here when it gets a draw site (see ui_icons.h). HB-0560: `send` is the message input's
		// button; the `close` constant stays but is not baked until an icon button draws it; mail / group / block join when the chat dialog draws them.
		// `arrow_down` is the return pill's arrow (HB-0561).
		static constexpr std::array<int, 6> all_icons{{info, check_box, check_box_outline_blank, lock, send, arrow_down}};

		return all_icons;
	}

} // namespace hb::client::ui_icons
