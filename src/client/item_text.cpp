#include "item_text.h"

#include "lang.h"

#include "shared/game/item.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace hb::client::item_text
{
	// A free-function API (item_text.h), not a class, so these TU-private helpers have no class to be
	// private methods of; the anonymous namespace is their only encapsulation.
	namespace
	{
		// "On use", ...: a shared enum's label, so the client owns it like item.type.*; "" for none / unknown
		std::string effect_trigger_label(int effect_type)
		{
			switch (static_cast<hb::shared::game::effect_trigger>(effect_type))
			{
			case hb::shared::game::effect_trigger::on_use:
				return lang::localized("item.effect.trigger.on_use");
			case hb::shared::game::effect_trigger::none:
			default:
				return {};
			}
		}

	} // namespace

	std::string type_name(int code)
	{
		switch (static_cast<hb::shared::game::item_type>(code))
		{
		case hb::shared::game::item_type::weapon:
			return lang::localized("item.type.weapon");
		case hb::shared::game::item_type::armor:
			return lang::localized("item.type.armor");
		case hb::shared::game::item_type::consumable:
			return lang::localized("item.type.consumable");
		case hb::shared::game::item_type::currency:
			return lang::localized("item.type.currency");
		case hb::shared::game::item_type::clothing:
			return lang::localized("item.type.clothing");
		case hb::shared::game::item_type::resource:
			return lang::localized("item.type.resource");
		case hb::shared::game::item_type::ammunition:
			return lang::localized("item.type.ammunition");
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
			return lang::localized("item.subtype.dagger");
		case hb::shared::game::item_sub_type::shield:
			return lang::localized("item.subtype.shield");
		case hb::shared::game::item_sub_type::potion:
			return lang::localized("item.subtype.potion");
		case hb::shared::game::item_sub_type::feet:
			return lang::localized("item.subtype.feet");
		case hb::shared::game::item_sub_type::shirt:
			return lang::localized("item.subtype.shirt");
		case hb::shared::game::item_sub_type::leggings:
			return lang::localized("item.subtype.leggings");
		case hb::shared::game::item_sub_type::food:
			return lang::localized("item.subtype.food");
		case hb::shared::game::item_sub_type::cape:
			return lang::localized("item.subtype.cape");
		case hb::shared::game::item_sub_type::hat:
			return lang::localized("item.subtype.hat");
		case hb::shared::game::item_sub_type::bow:
			return lang::localized("item.subtype.bow");
		case hb::shared::game::item_sub_type::arrow:
			return lang::localized("item.subtype.arrow");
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
			return lang::localized("item.material.metal");
		case hb::shared::game::material_type::wood:
			return lang::localized("item.material.wood");
		case hb::shared::game::material_type::glass:
			return lang::localized("item.material.glass");
		case hb::shared::game::material_type::cloth:
			return lang::localized("item.material.cloth");
		case hb::shared::game::material_type::leather:
			return lang::localized("item.material.leather");
		case hb::shared::game::material_type::meat:
			return lang::localized("item.material.meat");
		case hb::shared::game::material_type::bread:
			return lang::localized("item.material.bread");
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
			return lang::localized("item.equip.head");
		case equip_position::body:
			return lang::localized("item.equip.body");
		case equip_position::arms:
			return lang::localized("item.equip.arms");
		case equip_position::pants:
			return lang::localized("item.equip.pants");
		case equip_position::leggings:
			return lang::localized("item.equip.leggings");
		case equip_position::neck:
			return lang::localized("item.equip.neck");
		case equip_position::left_hand:
			return lang::localized("item.equip.left_hand");
		case equip_position::right_hand:
			return lang::localized("item.equip.right_hand");
		case equip_position::two_hand:
			return lang::localized("item.equip.two_hand");
		case equip_position::right_finger:
			return lang::localized("item.equip.right_finger");
		case equip_position::left_finger:
			return lang::localized("item.equip.left_finger");
		case equip_position::back:
			return lang::localized("item.equip.back");
		case equip_position::none:
		default:
			return {};
		}
	}

	std::string effect_use_line(int effect_type, std::string_view effect_name,
	                            std::string_view localized_description, int value1, int value2)
	{
		// the cached 'effect.<name>.description' template with {v1}/{v2} injected, else the RAW internal name
		if (effect_name.empty())
		{
			return {};
		}
		std::string body;
		if (!localized_description.empty())
		{
			body = std::string(localized_description);
			lang::inject(body, "{v1}", std::to_string(value1));
			lang::inject(body, "{v2}", std::to_string(value2));
		}
		else
		{
			body = std::string(effect_name);
		}
		const std::string trigger = effect_trigger_label(effect_type);
		if (trigger.empty())
		{
			return body; // unknown/none trigger: show the description/name alone rather than ": body"
		}
		std::string text = lang::localized("item.tooltip.effect");
		lang::inject(text, "{trigger}", trigger);
		lang::inject(text, "{name}", body);
		return text;
	}

	std::string grouped_number(std::int64_t value)
	{
		constexpr int digits_per_group = 3; // thousands separators

		const bool negative = value < 0;
		const std::string digits = std::to_string(negative ? -value : value);
		std::string out;
		int seen = 0;
		for (auto it = digits.rbegin(); it != digits.rend(); ++it)
		{
			if (seen != 0 && seen % digits_per_group == 0)
			{
				out.push_back(',');
			}
			out.push_back(*it);
			++seen;
		}
		if (negative)
		{
			out.push_back('-');
		}
		std::reverse(out.begin(), out.end());
		return out;
	}

	std::string quantity_line(int quantity)
	{
		if (quantity <= 1)
		{
			return {};
		}
		std::string text = lang::localized("item.tooltip.quantity");
		lang::inject(text, "{n}", grouped_number(quantity));
		return text;
	}

	std::string damage_line(int damage_min, int damage_max)
	{
		if (damage_max <= 0)
		{
			return {}; // not a weapon (or no range) - the tooltip omits the line
		}
		std::string text = lang::localized("item.tooltip.damage");
		lang::inject(text, "{min}", std::to_string(damage_min));
		lang::inject(text, "{max}", std::to_string(damage_max));
		return text;
	}

	std::string defense_line(int defense)
	{
		if (defense <= 0)
		{
			return {}; // not armor/clothing (or no defense) - the tooltip omits the line
		}
		std::string text = lang::localized("item.tooltip.defense");
		lang::inject(text, "{n}", std::to_string(defense));
		return text;
	}

	std::string durability_line(int current_durability, int max_durability)
	{
		if (max_durability <= 0)
		{
			return {}; // indestructible (consumables/resources/currency) - the tooltip omits the line
		}
		std::string text = lang::localized("item.tooltip.durability");
		lang::inject(text, "{cur}", std::to_string(current_durability));
		lang::inject(text, "{max}", std::to_string(max_durability));
		return text;
	}

	std::string sex_restriction_line(int sex_restriction)
	{
		switch (static_cast<hb::shared::game::sex_requirement>(sex_restriction))
		{
		case hb::shared::game::sex_requirement::male:
			return lang::localized("item.tooltip.male_only");
		case hb::shared::game::sex_requirement::female:
			return lang::localized("item.tooltip.female_only");
		case hb::shared::game::sex_requirement::any:
		default:
			return {}; // unrestricted - the tooltip omits the line
		}
	}

} // namespace hb::client::item_text
