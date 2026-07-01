#include "item_text.h"

#include "lang.h"

#include "shared/game/item.h"

#include <string_view>

namespace hb::client::item_text
{
namespace
{

// lang.json id -> string; the translated value for the id
std::string localized(std::string_view id)
{
	return std::string(lang::get(id));
}

// replaces every occurrence of `key` in `text` with `value` (the {v1}/{v2} injection for effect lines)
void inject(std::string& text, std::string_view key, std::string_view value)
{
	for (std::size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + value.size()))
	{
		text.replace(at, key.size(), value);
	}
}

} // namespace

std::string type_name(int code)
{
	switch (static_cast<hb::shared::game::item_type>(code))
	{
	case hb::shared::game::item_type::weapon:
		return localized("item.type.weapon");
	case hb::shared::game::item_type::armor:
		return localized("item.type.armor");
	case hb::shared::game::item_type::consumable:
		return localized("item.type.consumable");
	case hb::shared::game::item_type::currency:
		return localized("item.type.currency");
	case hb::shared::game::item_type::none:
	default:
		return {};
	}
}

std::string sub_type_name(int code)
{
	switch (static_cast<hb::shared::game::item_sub_type>(code))
	{
	case hb::shared::game::item_sub_type::dagger:
		return localized("item.subtype.dagger");
	case hb::shared::game::item_sub_type::shield:
		return localized("item.subtype.shield");
	case hb::shared::game::item_sub_type::potion:
		return localized("item.subtype.potion");
	case hb::shared::game::item_sub_type::none:
	default:
		return {};
	}
}

std::string material_name(int code)
{
	switch (static_cast<hb::shared::game::material_type>(code))
	{
	case hb::shared::game::material_type::metal:
		return localized("item.material.metal");
	case hb::shared::game::material_type::wood:
		return localized("item.material.wood");
	case hb::shared::game::material_type::glass:
		return localized("item.material.glass");
	case hb::shared::game::material_type::none:
	default:
		return {};
	}
}

std::string equip_position_name(int code)
{
	using hb::shared::game::equip_position;
	switch (static_cast<equip_position>(code))
	{
	case equip_position::head:
		return localized("item.equip.head");
	case equip_position::body:
		return localized("item.equip.body");
	case equip_position::arms:
		return localized("item.equip.arms");
	case equip_position::pants:
		return localized("item.equip.pants");
	case equip_position::leggings:
		return localized("item.equip.leggings");
	case equip_position::neck:
		return localized("item.equip.neck");
	case equip_position::left_hand:
		return localized("item.equip.left_hand");
	case equip_position::right_hand:
		return localized("item.equip.right_hand");
	case equip_position::two_hand:
		return localized("item.equip.two_hand");
	case equip_position::right_finger:
		return localized("item.equip.right_finger");
	case equip_position::left_finger:
		return localized("item.equip.left_finger");
	case equip_position::back:
		return localized("item.equip.back");
	case equip_position::none:
	default:
		return {};
	}
}

std::string effect_use_line(int effect_id, int value1, int value2)
{
	std::string_view id;
	switch (static_cast<hb::shared::game::item_effect>(effect_id))
	{
	case hb::shared::game::item_effect::heal:
		id = "item.effect.heal";
		break;
	case hb::shared::game::item_effect::none:
	default:
		return {};
	}
	std::string text = localized(id);
	inject(text, "{v1}", std::to_string(value1));
	inject(text, "{v2}", std::to_string(value2));
	return text;
}

std::string quantity_line(int quantity)
{
	if (quantity <= 1)
	{
		return {};
	}
	std::string text = localized("item.tooltip.quantity");
	inject(text, "{n}", std::to_string(quantity));
	return text;
}

} // namespace hb::client::item_text
