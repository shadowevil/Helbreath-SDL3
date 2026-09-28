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

		// The trigger prefix for an effect line ("On use", "On hit", ...): a label for the shared effect_trigger enum
		// code, looked up from lang.json. Because the trigger is a SHARED enum (shared/game/item.h) the client owns its
		// label, exactly like the item.type.* / item.material.* codes - this is client UI chrome, not the server's
		// effect description. `none` / unknown returns "".
		std::string effect_trigger_label(int effect_type)
		{
			switch (static_cast<hb::shared::game::effect_trigger>(effect_type))
			{
			case hb::shared::game::effect_trigger::on_use:
				return localized("item.effect.trigger.on_use");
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
			return localized("item.type.weapon");
		case hb::shared::game::item_type::armor:
			return localized("item.type.armor");
		case hb::shared::game::item_type::consumable:
			return localized("item.type.consumable");
		case hb::shared::game::item_type::currency:
			return localized("item.type.currency");
		case hb::shared::game::item_type::clothing:
			return localized("item.type.clothing");
		case hb::shared::game::item_type::resource:
			return localized("item.type.resource");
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
		case hb::shared::game::item_sub_type::feet:
			return localized("item.subtype.feet");
		case hb::shared::game::item_sub_type::shirt:
			return localized("item.subtype.shirt");
		case hb::shared::game::item_sub_type::leggings:
			return localized("item.subtype.leggings");
		case hb::shared::game::item_sub_type::food:
			return localized("item.subtype.food");
		case hb::shared::game::item_sub_type::cape:
			return localized("item.subtype.cape");
		case hb::shared::game::item_sub_type::hat:
			return localized("item.subtype.hat");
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
		case hb::shared::game::material_type::cloth:
			return localized("item.material.cloth");
		case hb::shared::game::material_type::leather:
			return localized("item.material.leather");
		case hb::shared::game::material_type::meat:
			return localized("item.material.meat");
		case hb::shared::game::material_type::bread:
			return localized("item.material.bread");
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

	std::string effect_use_line(int effect_type, std::string_view effect_name,
	                            std::string_view localized_description, int value1, int value2)
	{
		// "<trigger>: <description>". The TRIGGER label is the client's (a shared effect_trigger enum code, like
		// item.type.*). The DESCRIPTION is server-authored: when the cache has delivered the effect's localized
		// template (key 'effect.<name>.description', with {v1}/{v2}) we inject its two values; otherwise we show
		// the effect's RAW internal name until the cache lands. No effect -> "".
		if (effect_name.empty())
		{
			return {};
		}
		std::string body;
		if (!localized_description.empty())
		{
			body = std::string(localized_description);
			inject(body, "{v1}", std::to_string(value1));
			inject(body, "{v2}", std::to_string(value2));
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
		std::string text = localized("item.tooltip.effect");
		inject(text, "{trigger}", trigger);
		inject(text, "{name}", body);
		return text;
	}

	std::string grouped_number(std::int64_t value)
	{
		const bool negative = value < 0;
		const std::string digits = std::to_string(negative ? -value : value);
		std::string out;
		int seen = 0;
		for (auto it = digits.rbegin(); it != digits.rend(); ++it)
		{
			if (seen != 0 && seen % 3 == 0)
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
		std::string text = localized("item.tooltip.quantity");
		inject(text, "{n}", grouped_number(quantity));
		return text;
	}

	std::string damage_line(int damage_min, int damage_max)
	{
		if (damage_max <= 0)
		{
			return {}; // not a weapon (or no range) - the tooltip omits the line
		}
		std::string text = localized("item.tooltip.damage");
		inject(text, "{min}", std::to_string(damage_min));
		inject(text, "{max}", std::to_string(damage_max));
		return text;
	}

	std::string defense_line(int defense)
	{
		if (defense <= 0)
		{
			return {}; // not armor/clothing (or no defense) - the tooltip omits the line
		}
		std::string text = localized("item.tooltip.defense");
		inject(text, "{n}", std::to_string(defense));
		return text;
	}

	std::string durability_line(int current_durability, int max_durability)
	{
		if (max_durability <= 0)
		{
			return {}; // indestructible (consumables/resources/currency) - the tooltip omits the line
		}
		std::string text = localized("item.tooltip.durability");
		inject(text, "{cur}", std::to_string(current_durability));
		inject(text, "{max}", std::to_string(max_durability));
		return text;
	}

	std::string sex_restriction_line(int sex_restriction)
	{
		switch (static_cast<hb::shared::game::sex_requirement>(sex_restriction))
		{
		case hb::shared::game::sex_requirement::male:
			return localized("item.tooltip.male_only");
		case hb::shared::game::sex_requirement::female:
			return localized("item.tooltip.female_only");
		case hb::shared::game::sex_requirement::any:
		default:
			return {}; // unrestricted - the tooltip omits the line
		}
	}

} // namespace hb::client::item_text
