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

// The minimal use-effect line for a consumable's tooltip: a client-side label for the effect enum code
// (item_effect, from lang.json) with the item's two values injected into its {v1}/{v2} keys - e.g. heal ->
// "Restores 5 to 35 HP". An interim view until the cache delivers the server's full effect_localization
// template; a "none" / unknown effect returns an empty string, which the tooltip omits.
[[nodiscard]] std::string effect_use_line(int effect_id, int value1, int value2);

// The tooltip's stack-size line (lang.json "item.tooltip.quantity" with {n} injected), e.g. "Quantity: 50".
// Empty for a single (quantity <= 1), which the tooltip omits.
[[nodiscard]] std::string quantity_line(int quantity);

} // namespace hb::client::item_text
