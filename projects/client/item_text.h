#pragma once

#include <string>

namespace hb::client::item_text
{

// Localized display names for the item gameplay enum codes (shared/game/item.h), looked up from lang.json
// (all user-facing text lives there). Each takes the int code the server sends on the wire; an unknown or
// "none" code returns an empty string, which the tooltip simply omits.
[[nodiscard]] std::string type_name(int item_type);
[[nodiscard]] std::string sub_type_name(int item_sub_type);
[[nodiscard]] std::string material_name(int material_type);
[[nodiscard]] std::string equip_position_name(int equip_position);

} // namespace hb::client::item_text
