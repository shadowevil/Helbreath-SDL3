#include "item_text.h"

#include "appearance_colors.h" // color_of: a dye's swatch
#include "content_cache.h"
#include "lang.h"
#include "mastery_display.h" // loc_namespace: a mastery name resolves through it
#include "rich_text.h" // escape: server text inside a markup line

#include "shared/game/caster_gear.h" // is_on_cast_effect: which effects are a mana save
#include "shared/game/entity.h" // faction (the faction-lock line)
#include "shared/game/item.h"
#include "shared/game/localization.h"
#include "shared/net/protocol.h"

#include <algorithm>
#include <format>
#include <string>
#include <string_view>

namespace hb::client::item_text
{
	// A free-function API (item_text.h), not a class, so these TU-private helpers have no class to be
	// private methods of; the anonymous namespace is their only encapsulation.
	namespace
	{
		// "Use", "Equip", ...: a shared enum's label, so the client owns it like item.type.*; "" for none / unknown
		std::string effect_trigger_label(int trigger)
		{
			switch (static_cast<hb::shared::game::effect_trigger>(trigger))
			{
			case hb::shared::game::effect_trigger::on_item_use:
				return lang::localized("item.effect.trigger.on_item_use");
			case hb::shared::game::effect_trigger::on_cast:
				return lang::localized("item.effect.trigger.on_cast");
			case hb::shared::game::effect_trigger::on_equipped_use:
				return lang::localized("item.effect.trigger.on_equipped_use");
			case hb::shared::game::effect_trigger::none:
			default:
				return {};
			}
		}

		// a lang.json value template with one number filled in
		std::string filled(std::string_view key, std::string_view placeholder, std::string_view value)
		{
			std::string text = lang::localized(key);
			lang::inject(text, placeholder, value);
			return text;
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
		case hb::shared::game::item_type::tool:
			return lang::localized("item.type.tool");
		case hb::shared::game::item_type::accessory:
			return lang::localized("item.type.accessory");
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
		case hb::shared::game::item_sub_type::boots:
			return lang::localized("item.subtype.boots");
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
		case hb::shared::game::item_sub_type::wand:
			return lang::localized("item.subtype.wand");
		case hb::shared::game::item_sub_type::short_sword:
			return lang::localized("item.subtype.short_sword");
		case hb::shared::game::item_sub_type::long_sword:
			return lang::localized("item.subtype.long_sword");
		case hb::shared::game::item_sub_type::one_handed_axe:
			return lang::localized("item.subtype.one_handed_axe");
		case hb::shared::game::item_sub_type::two_handed_axe:
			return lang::localized("item.subtype.two_handed_axe");
		case hb::shared::game::item_sub_type::fencing:
			return lang::localized("item.subtype.fencing");
		case hb::shared::game::item_sub_type::angelic_pendant:
			return lang::localized("item.subtype.angelic_pendant");
		case hb::shared::game::item_sub_type::scroll:
			return lang::localized("item.subtype.scroll");
		case hb::shared::game::item_sub_type::pickaxe:
			return lang::localized("item.subtype.pickaxe");
		case hb::shared::game::item_sub_type::hammer:
			return lang::localized("item.subtype.hammer");
		case hb::shared::game::item_sub_type::helmet:
			return lang::localized("item.subtype.helmet");
		case hb::shared::game::item_sub_type::chestplate:
			return lang::localized("item.subtype.chestplate");
		case hb::shared::game::item_sub_type::robe:
			return lang::localized("item.subtype.robe");
		case hb::shared::game::item_sub_type::hauberk:
			return lang::localized("item.subtype.hauberk");
		case hb::shared::game::item_sub_type::shoes:
			return lang::localized("item.subtype.shoes");
		case hb::shared::game::item_sub_type::necklace:
			return lang::localized("item.subtype.necklace");
		case hb::shared::game::item_sub_type::ring:
			return lang::localized("item.subtype.ring");
		case hb::shared::game::item_sub_type::fishing_pole:
			return lang::localized("item.subtype.fishing_pole");
		case hb::shared::game::item_sub_type::body_suit:
			return lang::localized("item.subtype.body_suit");
		case hb::shared::game::item_sub_type::fish:
			return lang::localized("item.subtype.fish");
		case hb::shared::game::item_sub_type::gem:
			return lang::localized("item.subtype.gem");
		case hb::shared::game::item_sub_type::ore:
			return lang::localized("item.subtype.ore");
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
		case hb::shared::game::material_type::fish:
			return lang::localized("item.material.fish");
		case hb::shared::game::material_type::paper:
			return lang::localized("item.material.paper");
		case hb::shared::game::material_type::rock:
			return lang::localized("item.material.rock");
		case hb::shared::game::material_type::gemstone:
			return lang::localized("item.material.gemstone");
		case hb::shared::game::material_type::plant:
			return lang::localized("item.material.plant");
		case hb::shared::game::material_type::body_part:
			return lang::localized("item.material.body_part");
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
		case equip_position::under_armor:
			return lang::localized("item.equip.under_armor");
		case equip_position::pants:
			return lang::localized("item.equip.pants");
		case equip_position::feet:
			return lang::localized("item.equip.feet");
		case equip_position::neck:
			return lang::localized("item.equip.neck");
		case equip_position::left_hand:
			return lang::localized("item.equip.left_hand");
		case equip_position::right_hand:
			return lang::localized("item.equip.right_hand");
		case equip_position::two_hand:
			return lang::localized("item.equip.two_hand");
		case equip_position::bow:
			return lang::localized("item.equip.bow");
		case equip_position::right_finger:
			return lang::localized("item.equip.right_finger");
		case equip_position::left_finger:
			return lang::localized("item.equip.left_finger");
		case equip_position::back:
			return lang::localized("item.equip.back");
		case equip_position::finger:
			return lang::localized("item.equip.finger");
		case equip_position::full_body:
			return lang::localized("item.equip.full_body");
		case equip_position::none:
		default:
			return {};
		}
	}

	std::string display_name(const content_cache& content, std::string_view internal_name)
	{
		namespace loc = hb::shared::game::localization;
		return content.localization().resolve(loc::ns_item, internal_name, loc::field_name, internal_name);
	}

	int mana_save_pct(const content_cache& content, const effect_slots& effect_ids)
	{
		int total = 0;
		for (const std::uint16_t id : effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				id != hb::shared::game::no_item_effect ? content.item_effect_of(id) : nullptr;
			if (effect != nullptr && hb::shared::game::is_on_cast_effect(effect->kind, effect->trigger,
			                                                             hb::shared::game::item_effect::mana_save))
			{
				total += std::max(0, effect->value_min);
			}
		}
		return total;
	}

	bool effect_is_penalty(int kind)
	{
		switch (static_cast<hb::shared::game::item_effect>(kind))
		{
		case hb::shared::game::item_effect::magic_damage_penalty:
			return true;
		default:
			return false;
		}
	}

	std::string effect_markup(const content_cache& content, const hb::shared::net::item_effect_cache_row& effect)
	{
		// the cached 'effect.<kind>.description' (escaped: server text) with its band injected bold, else the RAW key
		namespace loc = hb::shared::game::localization;
		const std::string_view key =
			hb::shared::game::item_effect_key(static_cast<hb::shared::game::item_effect>(effect.kind));
		if (key.empty())
		{
			return {};
		}
		std::string body =
			rich_text::escape(content.localization().resolve(loc::ns_effect, key, loc::field_description, key));
		// a penalty line is red throughout, so only a benefit's figures take the bright green
		const std::string_view value_key =
			effect_is_penalty(effect.kind) ? "item.tooltip.value.penalty" : "item.tooltip.value.effect";
		// escape() guards the placeholders' underscores, so they are looked up in their escaped spelling
		const std::string spell_placeholder = rich_text::escape("{spell}");
		if (body.find(spell_placeholder) != std::string::npos)
		{
			// HB-0524/HB-0630: any description carrying {spell} names its spell id in value_min; name from the cache
			const hb::shared::net::spell_cache_row* spell =
				content.spell_of(static_cast<std::uint16_t>(std::max(0, effect.value_min)));
			const std::string spell_name =
				spell != nullptr
					? content.localization().resolve(loc::ns_spell, spell->spell_name, loc::field_name, spell->spell_name)
					: std::string{};
			lang::inject(body, spell_placeholder, rich_text::escape(spell_name));
		}
		const std::string object_placeholder = rich_text::escape("{gameobject}");
		if (body.find(object_placeholder) != std::string::npos)
		{
			// HB-0666: kind 14 names the placed object (gameobject id in value_min) by its cached 'gameobject.<id>.name', raw id until delivered
			const std::string object_key = std::to_string(effect.value_min);
			lang::inject(body, object_placeholder,
			             rich_text::escape(content.localization().resolve(loc::ns_gameobject, object_key, loc::field_name, object_key)));
		}
		lang::inject(body, rich_text::escape("{value_min}"), filled(value_key, "{n}", std::to_string(effect.value_min)));
		lang::inject(body, rich_text::escape("{value_max}"), filled(value_key, "{n}", std::to_string(effect.value_max)));
		const std::string trigger = effect_trigger_label(effect.trigger);
		if (trigger.empty())
		{
			return body; // unknown/none trigger: show the description/name alone rather than ": body"
		}
		std::string text = lang::localized("item.tooltip.effect");
		lang::inject(text, "{trigger}", trigger);
		lang::inject(text, "{name}", body);
		return text;
	}

	std::string dye_color_markup(int color_id)
	{
		// HB-0597: 0 restores the definition's tint; any other id shows a swatch in the colour it dyes
		if (color_id <= 0)
		{
			return lang::localized("item.tooltip.dye_clear");
		}
		constexpr int channel_max = 255;
		constexpr int add_base = 128; // an Add tint offsets the art, so its swatch is that offset over mid grey
		const appearance::palette_tint tint = appearance::color_of(hb::shared::game::appearance_usage::item,
		                                                         static_cast<std::uint16_t>(color_id));
		const int base = tint.mode == hb::shared::game::tint_blend::add ? add_base : 0;
		const auto channel = [&](int value) { return std::clamp(base + value, 0, channel_max); };
		const std::string swatch = std::format("[#{:02x}{:02x}{:02x}]{}[/]", channel(tint.r), channel(tint.g), channel(tint.b),
		                                       rich_text::escape(lang::localized("item.tooltip.dye_swatch")));
		std::string text = lang::localized("item.tooltip.dye_color");
		lang::inject(text, "{swatch}", swatch);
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

	std::string sub_line(int item_sub_type, int equip_position, int quantity)
	{
		const std::string sub = rich_text::escape(sub_type_name(item_sub_type));
		const std::string slot = quantity > 1 ? filled("item.tooltip.stack_of", "{count}", grouped_number(quantity))
		                                      : rich_text::escape(equip_position_name(equip_position));
		if (sub.empty() || slot.empty() || sub == slot)
		{
			return sub.empty() ? slot : sub; // one name when both read the same ("Bow")
		}
		std::string text = lang::localized("item.tooltip.sub_line");
		lang::inject(text, "{sub}", sub);
		lang::inject(text, "{slot}", slot);
		return text;
	}

	std::string damage_value(int damage_min, int damage_max)
	{
		if (damage_max <= 0)
		{
			return {}; // not a weapon (or no range)
		}
		std::string text = lang::localized("item.tooltip.value.range");
		lang::inject(text, "{min}", std::to_string(damage_min));
		lang::inject(text, "{max}", std::to_string(damage_max));
		return text;
	}

	std::string defense_value(int defense)
	{
		return defense <= 0 ? std::string{} : filled("item.tooltip.value.number", "{n}", std::to_string(defense));
	}

	std::string requirement_value(int required)
	{
		return filled("item.tooltip.value.requirement", "{n}", std::to_string(required));
	}

	std::string full_swing_strength_value(int equip_minimum, int full_swing, const color* full_swing_ink)
	{
		if (equip_minimum >= full_swing)
		{
			return requirement_value(full_swing);
		}
		std::string full = std::to_string(full_swing);
		if (full_swing_ink != nullptr)
		{
			full = rich_text::ink_open(*full_swing_ink) + full + std::string(rich_text::ink_close);
		}
		std::string text = lang::localized("item.tooltip.value.full_swing_strength");
		lang::inject(text, "{min}", std::to_string(equip_minimum));
		lang::inject(text, "{full}", full);
		return text;
	}

	std::string block_chance_value(int block_chance)
	{
		return block_chance <= 0 ? std::string{} : filled("item.tooltip.value.percent", "{n}", std::to_string(block_chance));
	}

	std::string durability_value(int current_durability, int max_durability)
	{
		if (max_durability <= 0)
		{
			return {}; // indestructible (consumables, resources, currency)
		}
		std::string text = lang::localized("item.tooltip.value.durability");
		lang::inject(text, "{cur}", std::to_string(current_durability));
		lang::inject(text, "{max}", std::to_string(max_durability));
		return text;
	}

	std::string mastery_value(std::string_view mastery_name, int percent)
	{
		std::string text = lang::localized("item.tooltip.value.mastery");
		lang::inject(text, "{mastery}", rich_text::escape(mastery_name));
		lang::inject(text, "{pct}", std::to_string(percent));
		return text;
	}

	std::string tool_value(const content_cache& content, int profession_id)
	{
		constexpr int not_a_tool = 0; // items.profession_id 0 = no profession
		if (profession_id == not_a_tool)
		{
			return {};
		}
		return rich_text::escape(content.profession_name(static_cast<std::uint16_t>(profession_id)));
	}

	std::string footer_material(int material_type)
	{
		return rich_text::escape(material_name(material_type));
	}

	std::string footer_price(int unit_offer, int quantity)
	{
		if (unit_offer <= 0)
		{
			return lang::localized("item.tooltip.not_sold");
		}
		return filled(quantity > 1 ? "item.tooltip.price_each" : "item.tooltip.price", "{n}", grouped_number(unit_offer));
	}

	std::string currency_amount(int quantity)
	{
		return filled("item.tooltip.value.number", "{n}", grouped_number(quantity));
	}

	std::string mastery_name(const content_cache& content, int mastery_id)
	{
		for (const hb::shared::net::mastery_cache_row& mastery : content.masteries())
		{
			if (static_cast<int>(mastery.id) == mastery_id)
			{
				return content.localization().resolve(mastery_display::loc_namespace, mastery.internal_name,
				                                      hb::shared::game::localization::field_name,
				                                      mastery.internal_name);
			}
		}
		return {};
	}

	std::string bind_line(int bind_type, bool is_soulbound)
	{
		switch (static_cast<hb::shared::game::item_bind>(bind_type))
		{
		case hb::shared::game::item_bind::soulbound_on_pickup:
			return lang::localized("item.tooltip.bind.soulbound");
		case hb::shared::game::item_bind::soulbound_on_equip:
			return lang::localized(is_soulbound ? "item.tooltip.bind.soulbound" : "item.tooltip.bind.soulbound_on_equip");
		case hb::shared::game::item_bind::account_bound:
			return lang::localized("item.tooltip.bind.account_bound");
		case hb::shared::game::item_bind::none:
		default:
			return {};
		}
	}

	bool is_bound(int bind_type, bool is_soulbound)
	{
		switch (static_cast<hb::shared::game::item_bind>(bind_type))
		{
		case hb::shared::game::item_bind::soulbound_on_pickup:
		case hb::shared::game::item_bind::account_bound:
			return true;
		case hb::shared::game::item_bind::soulbound_on_equip:
			return is_soulbound;
		case hb::shared::game::item_bind::none:
		default:
			return false;
		}
	}

	std::string unique_line(bool is_unique, int unique_equipped_limit)
	{
		if (is_unique)
		{
			return lang::localized("item.tooltip.unique");
		}
		if (unique_equipped_limit <= 0)
		{
			return {};
		}
		if (unique_equipped_limit == 1)
		{
			return lang::localized("item.tooltip.unique_equipped");
		}
		std::string text = lang::localized("item.tooltip.unique_equipped_count");
		lang::inject(text, "{n}", std::to_string(unique_equipped_limit));
		return text;
	}

	std::string currency_label(std::string_view name, int quantity)
	{
		std::string text = lang::localized("item.ground_label.currency");
		lang::inject(text, "{n}", grouped_number(quantity));
		lang::inject(text, "{name}", name);
		return text;
	}

	std::string faction_restriction_line(int faction_restriction)
	{
		switch (static_cast<hb::shared::game::faction>(faction_restriction))
		{
		case hb::shared::game::faction::aresden:
			return lang::localized("item.tooltip.aresden_only");
		case hb::shared::game::faction::elvine:
			return lang::localized("item.tooltip.elvine_only");
		default:
			return {}; // unrestricted - the tooltip omits the line
		}
	}

	std::vector<set_block> set_blocks(const content_cache& content, int item_id, std::span<const int> worn_item_ids)
	{
		namespace loc = hb::shared::game::localization;
		std::vector<set_block> blocks;
		for (const hb::shared::net::item_set_cache_row& set : content.item_sets())
		{
			const auto member = [&set](int id)
			{
				return std::find(set.item_ids.begin(), set.item_ids.end(), static_cast<std::uint16_t>(id)) !=
				       set.item_ids.end();
			};
			if (!member(item_id))
			{
				continue;
			}
			const int worn = static_cast<int>(std::count_if(worn_item_ids.begin(), worn_item_ids.end(), member));
			const int required = static_cast<int>(set.pieces_required);
			set_block block;
			block.header = lang::localized("item.tooltip.set_header");
			lang::inject(block.header, "{set}",
			             rich_text::escape(content.localization().resolve(loc::ns_item, "set." + set.set_name,
			                                                              loc::field_name, set.set_name)));
			lang::inject(block.header, "{worn}", std::to_string(std::min(worn, required)));
			lang::inject(block.header, "{max}", std::to_string(required));
			for (const std::uint16_t piece_id : set.item_ids)
			{
				const hb::shared::net::item_cache_row* piece = content.item_of(piece_id);
				set_piece row;
				row.name = piece != nullptr ? display_name(content, piece->item_name)
				                            : std::to_string(piece_id); // raw until the cache has it
				row.worn = std::find(worn_item_ids.begin(), worn_item_ids.end(), static_cast<int>(piece_id)) !=
				           worn_item_ids.end();
				block.pieces.push_back(std::move(row));
			}
			// the bonus is one step today: the whole set; a stepped set adds one entry per step here
			const bool complete = worn >= required;
			const auto add_step = [&block, required, complete](std::string_view key, int pct)
			{
				if (pct <= 0)
				{
					return;
				}
				std::string text = lang::localized(key);
				lang::inject(text, "{n}", std::to_string(required));
				lang::inject(text, "{pct}", std::to_string(pct));
				block.steps.push_back({std::move(text), complete});
			};
			add_step("item.tooltip.set_physical_bonus", set.physical_damage_bonus_pct);
			add_step("item.tooltip.set_magic_bonus", set.magic_damage_bonus_pct);
			blocks.push_back(std::move(block));
		}
		return blocks;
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
