#pragma once

namespace hb::client
{

	// Item double-click (there is no native one): a second press on the same item inside this window and slop.
	// Shared by every window hosting interactive items so the feel is identical across them.
	constexpr double item_double_click_window = 0.35; // seconds the first press stays "armed" for a second
	constexpr int item_double_click_slop = 6;         // max cursor drift (px) between the two presses

} // namespace hb::client
