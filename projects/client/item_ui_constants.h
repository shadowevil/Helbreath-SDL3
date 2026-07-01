#pragma once

namespace hb::client
{

// Item double-click (there is no native double-click event): a second press on the same item within this
// time window and pixel slop of the first is treated as a double-click - it equips a bag item or unequips a
// worn slot. Shared by every window that hosts interactive items (inventory panel, inventory dialog, and the
// character sheet's equip slots) so the feel stays identical across them.
constexpr double item_double_click_window = 0.35; // seconds the first press stays "armed" for a second
constexpr int item_double_click_slop = 6;         // max cursor drift (px) between the two presses

}
