#include "item_text.h"

#include "appearance_colors.h" // color_of: a dye's swatch
#include "content_cache.h"
#include "item_art.h" // color_of_copy: a copy's resolved tint, for its name ink
#include "lang.h"
#include "mastery_display.h" // loc_namespace: a mastery name resolves through it
#include "rich_text.h" // escape: server text inside a markup line
#include "ui_colors.h" // item_name_pale_factor: a tinted name's ink
#include "ui_math.h"   // pale_toward_white

#include "shared/game/affix.h"
#include "shared/game/caster_gear.h" // is_on_cast_effect: which effects are a mana save
#include "shared/game/entity.h" // faction (the faction-lock line)
#include "shared/game/item.h"
#include "shared/game/localization.h"
#include "shared/net/protocol.h"
#include "shared/util/units.h" // milliseconds_per_second: the poison tick in seconds

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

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
			case hb::shared::game::effect_trigger::on_attack:
				return lang::localized("item.effect.trigger.on_attack"); // HB-0840: "On hit" (user, 2026-11-03)
			case hb::shared::game::effect_trigger::none:
			default:
				return {};
			}
		}

		constexpr double ability_minutes_above_seconds = 90.0; // 1999 (C:27109): over 90 s reads in minutes
		constexpr double ability_seconds_per_minute = 60.0;

		// a lang.json value template with one number filled in
		std::string filled(std::string_view key, std::string_view placeholder, std::string_view value)
		{
			std::string text = lang::localized(key);
			lang::inject(text, placeholder, value);
			return text;
		}

		// HB-0840: composed copy names by affix, then internal name (looked up by string_view, no allocation)
		using name_table = std::unordered_map<std::string, std::string, lang::string_hash, std::equal_to<>>;
		struct name_memo
		{
			const content_cache* owner = nullptr; // a self-test's in-memory cache is another owner
			std::uint64_t generation = 0;
			std::unordered_map<int, name_table> by_affix;
		};
		name_memo& copy_names()
		{
			static name_memo memo;
			return memo;
		}

		// HB-0840: pale name inks by (usage, palette id), for the palette generation they were made from
		constexpr int ink_key_usage_shift = 16; // the id is a u16
		struct ink_memo
		{
			bool primed = false;
			std::uint64_t generation = 0;
			std::unordered_map<std::uint32_t, color> by_tint;
		};
		ink_memo& name_inks()
		{
			static ink_memo memo;
			return memo;
		}

		// HB-0840: proc_chance travels in ten-thousandths (contracts W.6), so a percent has at most two decimals:
		// 1300 -> "13", 1250 -> "12.5", 1234 -> "12.34"
		std::string chance_percent(int ticks)
		{
			constexpr int ticks_per_percent =
				hb::shared::game::affix_roll_chance_scale / hb::shared::game::percent_whole;
			constexpr int tenth = 10;
			const int whole = ticks / ticks_per_percent;
			const int hundredths = ticks % ticks_per_percent;
			if (hundredths == 0)
			{
				return std::to_string(whole);
			}
			if (hundredths % tenth == 0)
			{
				return std::format("{}.{}", whole, hundredths / tenth);
			}
			return std::format("{}.{:02}", whole, hundredths);
		}

		// HB-0840 G: an on-hit effect's {inflicts}: "inflicts" when it always lands (1999 poison), else the chance;
		// the number bold in `value_key`
		std::string inflicts_phrase(int proc_chance, std::string_view value_key)
		{
			// a proc_chance of 0 would read "0% chance to inflict"; no row authors one (on_attack rows roll above 0)
			if (proc_chance >= hb::shared::game::affix_roll_chance_scale)
			{
				return lang::localized("item.effect.inflict.always");
			}
			return lang::format("item.effect.inflict.chance", {filled(value_key, "{n}", chance_percent(proc_chance))});
		}

		// HB-0840 G: {duration}: "for N seconds", or "until resisted" with no lifetime (1999 poison, G.5)
		std::string duration_phrase(std::int32_t lifetime_seconds, std::string_view value_key)
		{
			if (lifetime_seconds <= 0)
			{
				return lang::localized("item.effect.duration.until_resisted");
			}
			return lang::format("item.effect.duration.seconds",
			                    {filled(value_key, "{n}", std::to_string(lifetime_seconds))});
		}

		// HB-0840 decision #6: {tick_interval}, "every N seconds" from the world's poison tick (whole or part seconds)
		std::string tick_interval_phrase(int tick_ms, std::string_view value_key)
		{
			const double seconds = static_cast<double>(tick_ms) / hb::shared::units::milliseconds_per_second;
			return lang::format("item.effect.tick.every_seconds",
			                    {filled(value_key, "{n}", std::format("{:g}", seconds))});
		}

		// HB-0840 decision #4: {max_damage_gain}, a dice-sides effect's real gain on this weapon (sides x its
		// damage_dice, as the server rolls it); per die when no weapon is known
		std::string max_damage_gain_phrase(std::int32_t sides, const hb::shared::net::item_cache_row* piece,
		                                   std::string_view value_key)
		{
			if (piece == nullptr)
			{
				return lang::format("item.effect.max_damage_gain.per_die",
				                    {filled(value_key, "{n}", std::to_string(sides))});
			}
			const int dice = std::max(hb::shared::game::single_damage_die, static_cast<int>(piece->damage_dice));
			return lang::format("item.effect.max_damage_gain.total",
			                    {filled(value_key, "{n}", std::to_string(static_cast<std::int64_t>(sides) * dice))});
		}

		// HB-0840 G.7: {location}, where the server applies it (world_runtime_combat): the piece's own hit location;
		// a full-body suit at all four; a shield, cape or other piece with no location nowhere (the server refuses
		// such an affix, so that line is a data fault shown plainly); "on this piece" when no piece is known
		std::string location_phrase(const hb::shared::net::item_cache_row* piece)
		{
			namespace game = hb::shared::game;
			if (piece == nullptr)
			{
				return lang::localized("item.effect.location.piece");
			}
			const game::equip_position position = static_cast<game::equip_position>(piece->equip_position);
			if (position == game::equip_position::full_body)
			{
				return lang::localized("item.effect.location.every");
			}
			const std::optional<game::hit_location> location = game::hit_location_of(position, piece->item_sub_type);
			if (!location)
			{
				return lang::localized("item.effect.location.none");
			}
			switch (*location)
			{
			case game::hit_location::body:
				return lang::localized("item.effect.location.body");
			case game::hit_location::legs:
				return lang::localized("item.effect.location.legs");
			case game::hit_location::arms:
				return lang::localized("item.effect.location.arms");
			case game::hit_location::head:
				return lang::localized("item.effect.location.head");
			case game::hit_location::shield: // G.7: never on a shield
			default:
				return lang::localized("item.effect.location.none");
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
		case hb::shared::game::item_effect::max_hp_penalty_percent: // HB-0857
			return true;
		default:
			return false;
		}
	}

	const std::string& instance_name(const content_cache& content, std::string_view internal_name, int affix_id)
	{
		using resource = hb::shared::net::cache_resource;
		// measure once (ui-kit sect. 14): a composed name is kept until the strings or affixes it reads change
		name_memo& memo = copy_names();
		const std::uint64_t generation =
			content.generation_of({resource::loc_item, resource::affixes, resource::loc_affix});
		if (memo.owner != &content || memo.generation != generation)
		{
			memo.by_affix.clear();
			memo.owner = &content;
			memo.generation = generation;
		}
		name_table& names = memo.by_affix[affix_id];
		if (const auto found = names.find(internal_name); found != names.end())
		{
			return found->second;
		}
		std::string name = display_name(content, internal_name);
		if (const hb::shared::net::affix_cache_row* affix = content.affix_of(affix_id); affix != nullptr)
		{
			// decision #2: prefix or suffix is the attribute's; a version whose attribute is not cached reads as a
			// prefix
			const hb::shared::net::affix_attribute_cache_row* attribute = content.affix_attribute_of(*affix);
			const bool is_suffix =
				attribute != nullptr &&
				attribute->affix_kind == static_cast<std::uint8_t>(hb::shared::game::affix_kind::suffix);
			// {0} the item's name, {1} the affix's (both data, never re-scanned)
			name = lang::format(is_suffix ? "item.name.with_suffix" : "item.name.with_prefix",
			                    {name, affix_name(content, *affix)});
		}
		return names.emplace(std::string(internal_name), std::move(name)).first->second;
	}

	std::string affix_name(const content_cache& content, const hb::shared::net::affix_cache_row& affix)
	{
		namespace loc = hb::shared::game::localization;
		// decision #2 / G.10: every version shares its attribute's affix.<attribute>.name; the attribute's raw
		// internal name until delivered (so labels and their sort stay grouped), the version's own name when even
		// the attribute is not cached
		const hb::shared::net::affix_attribute_cache_row* attribute = content.affix_attribute_of(affix);
		if (attribute == nullptr)
		{
			return affix.internal_name;
		}
		return content.localization().resolve(loc::ns_affix, attribute->internal_name, loc::field_name,
		                                      attribute->internal_name);
	}

	std::optional<color> tint_name_ink(const appearance::item_color& tint, int affix_id)
	{
		// only an affixed copy's name is tinted; a dye or type colour alone keeps the normal ink
		if (affix_id == hb::shared::game::no_affix || tint.id == 0)
		{
			return std::nullopt;
		}
		// measure once: a palette entry's pale ink is kept until the palette is replaced
		ink_memo& memo = name_inks();
		if (!memo.primed || memo.generation != appearance::palette_generation())
		{
			memo.by_tint.clear();
			memo.generation = appearance::palette_generation();
			memo.primed = true;
		}
		const std::uint32_t key = (static_cast<std::uint32_t>(tint.usage) << ink_key_usage_shift) | tint.id;
		if (const auto found = memo.by_tint.find(key); found != memo.by_tint.end())
		{
			return found->second;
		}
		const color swatch = appearance::swatch_of(appearance::color_of(tint.usage, tint.id));
		const color pale = pale_toward_white(swatch, ui_colors::item_name_pale_factor);
		memo.by_tint.emplace(key, pale);
		return pale;
	}

	color name_ink(const appearance::item_color& tint, int affix_id, const color& plain)
	{
		return tint_name_ink(tint, affix_id).value_or(plain);
	}

	color copy_name_ink(const content_cache& content, int item_id, std::uint16_t dye_id, int affix_id,
	                    const color& plain)
	{
		return name_ink(item_art::color_of_copy(content, item_id, dye_id, affix_id), affix_id, plain);
	}

	std::optional<color> copy_tint_name_ink(const content_cache& content, int item_id, std::uint16_t dye_id, int affix_id)
	{
		return tint_name_ink(item_art::color_of_copy(content, item_id, dye_id, affix_id), affix_id);
	}

	int affix_value_of(const content_cache& content, int affix_id, hb::shared::game::item_effect kind)
	{
		// G.8: every slot is read (the server faults two effects of one kind on one affix, so at most one adds)
		const hb::shared::net::affix_cache_row* affix = content.affix_of(affix_id);
		if (affix == nullptr)
		{
			return 0;
		}
		int total = 0;
		for (const std::uint16_t effect_id : affix->effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != 0 ? content.item_effect_of(effect_id) : nullptr;
			if (effect != nullptr && static_cast<hb::shared::game::item_effect>(effect->kind) == kind)
			{
				total += effect->value_min;
			}
		}
		return total;
	}

	int copy_effect_value(const content_cache& content, const effect_slots& type_effect_ids, int affix_id,
	                      hb::shared::game::item_effect kind)
	{
		int total = affix_value_of(content, affix_id, kind);
		for (const std::uint16_t effect_id : type_effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != 0 ? content.item_effect_of(effect_id) : nullptr;
			if (effect != nullptr && static_cast<hb::shared::game::item_effect>(effect->kind) == kind)
			{
				total += effect->value_min;
			}
		}
		return total;
	}

	std::vector<std::string> affix_lines(const content_cache& content, const hb::shared::net::affix_cache_row& affix,
	                                     const effect_context& context)
	{
		std::vector<std::string> lines;
		for (const std::uint16_t effect_id : affix.effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != 0 ? content.item_effect_of(effect_id) : nullptr;
			if (effect == nullptr)
			{
				continue;
			}
			// F.9: the same line a type's own effect row draws
			if (std::string line = effect_markup(content, *effect, context); !line.empty())
			{
				lines.push_back(std::move(line));
			}
		}
		return lines;
	}

	std::string effect_markup(const content_cache& content, const hb::shared::net::item_effect_cache_row& effect,
	                          const effect_context& context)
	{
		std::string body = effect_body(content, effect, context);
		const std::string trigger = effect_trigger_label(effect.trigger);
		if (body.empty() || trigger.empty())
		{
			return body; // unknown/none trigger: show the description/name alone rather than ": body"
		}
		std::string text = lang::localized("item.tooltip.effect");
		lang::inject(text, "{trigger}", trigger);
		lang::inject(text, "{name}", body);
		// HB-0857: an ability the wearer switches on names the wait after it (and after the item goes on)
		if (effect.trigger == static_cast<int>(hb::shared::game::effect_trigger::on_equipped_use) && effect.cooldown_ms > 0)
		{
			text += filled("item.effect.cooldown", "{time}",
			               ability_time_text(static_cast<double>(effect.cooldown_ms) / hb::shared::units::milliseconds_per_second));
		}
		return text;
	}

	std::string ability_time_text(double seconds)
	{
		if (seconds > ability_minutes_above_seconds)
		{
			return lang::format("special_ability.time_minutes",
			                    {std::to_string(static_cast<int>(std::ceil(seconds / ability_seconds_per_minute)))});
		}
		return lang::format("special_ability.time_seconds", {std::to_string(static_cast<int>(std::ceil(seconds)))});
	}

	std::string effect_body(const content_cache& content, const hb::shared::net::item_effect_cache_row& effect,
	                        const effect_context& context)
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
		const std::string status_placeholder = rich_text::escape("{status}");
		// HB-0840: kind 28 names the status it inflicts by its cached loc_status name (its raw internal name until the
		// string lands); with no status row cached yet the {status} token itself stays, raw until delivered
		const hb::shared::net::status_effect_cache_row* status =
			effect.status_effect_id != 0 ? content.status_effect_of(effect.status_effect_id) : nullptr;
		if (status != nullptr)
		{
			lang::inject(body, status_placeholder,
			             rich_text::escape(content.localization().resolve(loc::ns_status_effect, status->internal_name,
			                                                              loc::field_name, status->internal_name)));
		}
		// HB-0857: kind 41 names its creature category by the cached 'creature_category.<name>.name', raw until delivered
		const std::string category_placeholder = rich_text::escape("{category}");
		if (body.find(category_placeholder) != std::string::npos)
		{
			const hb::shared::net::creature_category_cache_row* category =
				effect.creature_category_id != 0 ? content.creature_category_of(effect.creature_category_id) : nullptr;
			if (category != nullptr)
			{
				lang::inject(body, category_placeholder,
				             rich_text::escape(content.localization().resolve(loc::ns_creature_category, category->internal_name,
				                                                              loc::field_name, category->internal_name)));
			}
		}
		lang::inject(body, rich_text::escape("{value_min}"),
		             filled(value_key, "{n}", std::to_string(effect.value_min)));
		lang::inject(body, rich_text::escape("{value_max}"),
		             filled(value_key, "{n}", std::to_string(effect.value_max)));
		lang::inject(body, rich_text::escape("{chance}"), filled(value_key, "{n}", chance_percent(effect.proc_chance)));
		lang::inject(body, rich_text::escape("{seconds}"),
		             filled(value_key, "{n}", std::to_string(effect.lifetime_seconds)));
		// HB-0840 G: the client's phrases (lang.json enum labels) inside the server's sentence
		// each phrase is built only when the sentence names it
		const auto fill_phrase = [&body](std::string_view placeholder, const auto& phrase)
		{
			const std::string escaped = rich_text::escape(placeholder);
			if (body.find(escaped) != std::string::npos)
			{
				lang::inject(body, escaped, phrase());
			}
		};
		fill_phrase("{inflicts}", [&] { return inflicts_phrase(effect.proc_chance, value_key); });
		fill_phrase("{duration}", [&] { return duration_phrase(effect.lifetime_seconds, value_key); });
		fill_phrase("{location}", [&] { return location_phrase(context.piece); });
		fill_phrase("{max_damage_gain}",
		            [&] { return max_damage_gain_phrase(effect.value_min, context.piece, value_key); });
		if (context.poison_tick_ms > 0)
		{
			fill_phrase("{tick_interval}", [&] { return tick_interval_phrase(context.poison_tick_ms, value_key); });
		}
		else
		{
			// no tick sent (an older server): the phrase drops with its leading space, so the sentence ends cleanly
			lang::inject(body, " " + rich_text::escape("{tick_interval}"), "");
			lang::inject(body, rich_text::escape("{tick_interval}"), "");
		}
		return body;
	}

	std::string dye_color_markup(int color_id)
	{
		// HB-0597: 0 restores the definition's tint; any other id shows a swatch in the colour it dyes
		if (color_id <= 0)
		{
			return lang::localized("item.tooltip.dye_clear");
		}
		const color shown = appearance::swatch_of(appearance::color_of(hb::shared::game::appearance_usage::item,
		                                                               static_cast<std::uint16_t>(color_id)));
		const std::string swatch = rich_text::ink_open(shown) +
		                           rich_text::escape(lang::localized("item.tooltip.dye_swatch")) +
		                           std::string(rich_text::ink_close);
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

	std::string unique_group_name(const content_cache& content, const hb::shared::net::unique_group_cache_row& group)
	{
		namespace loc = hb::shared::game::localization;
		return content.localization().resolve(loc::ns_item, "unique_group." + group.internal_name, loc::field_name,
		                                      group.internal_name);
	}

	std::string typed_argument_name(const content_cache& content, hb::shared::game::loc_reference::argument_kind kind,
	                                std::string_view value)
	{
		namespace loc = hb::shared::game::localization;
		using kind_type = hb::shared::game::loc_reference::argument_kind;
		switch (kind)
		{
		case kind_type::item:
			return display_name(content, value);
		case kind_type::unique_group:
		{
			hb::shared::net::unique_group_cache_row group;
			group.internal_name = std::string(value);
			return unique_group_name(content, group);
		}
		case kind_type::spell:
			return content.localization().resolve(loc::ns_spell, value, loc::field_name, value);
		case kind_type::creature:
			return content.localization().resolve(loc::ns_creature, value, loc::field_name, value);
		case kind_type::map:
			return content.localization().resolve(loc::ns_map, value, loc::field_name, value);
		case kind_type::affix:
		{
			// the server names a version; its name is its attribute's (affix_name), raw until the cache holds it
			for (const auto& [id, row] : content.affixes())
			{
				if (row.internal_name == value)
				{
					return affix_name(content, row);
				}
			}
			return std::string(value);
		}
		default:
			return std::string(value);
		}
	}

	std::vector<std::string> unique_lines(const content_cache& content, int type_group_id,
	                                      const effect_slots& type_effect_ids, int affix_id)
	{
		// a copy's groups: its type, the type's effects, its affix, the affix's effects; each counts once
		std::vector<std::uint16_t> group_ids;
		const auto add_group = [&group_ids](std::uint16_t id)
		{
			if (id != 0 && std::find(group_ids.begin(), group_ids.end(), id) == group_ids.end())
			{
				group_ids.push_back(id);
			}
		};
		const auto add_effects = [&content, &add_group](const auto& effect_ids)
		{
			for (const std::uint16_t effect_id : effect_ids)
			{
				if (const auto* effect = effect_id != 0 ? content.item_effect_of(effect_id) : nullptr; effect != nullptr)
				{
					add_group(effect->unique_group_id);
				}
			}
		};
		add_group(static_cast<std::uint16_t>(type_group_id));
		add_effects(type_effect_ids);
		if (const hb::shared::net::affix_cache_row* affix = affix_id != 0 ? content.affix_of(affix_id) : nullptr;
		    affix != nullptr)
		{
			add_group(affix->unique_group_id);
			add_effects(affix->effect_ids);
		}
		std::vector<std::string> lines;
		for (const std::uint16_t id : group_ids)
		{
			const hb::shared::net::unique_group_cache_row* group = content.unique_group_of(id);
			if (group == nullptr)
			{
				continue; // not delivered yet: draw nothing rather than guess
			}
			const bool owned = group->scope == static_cast<std::uint8_t>(hb::shared::game::unique_scope::owned);
			std::string text = lang::localized(owned ? "item.tooltip.unique_group_owned" : "item.tooltip.unique_group_worn");
			lang::inject(text, "{group}", unique_group_name(content, *group));
			lang::inject(text, "{n}", std::to_string(group->max_count));
			lines.push_back(std::move(text));
		}
		return lines;
	}

	bool has_activated_ability(const content_cache& content, const effect_slots& effect_ids)
	{
		// the trigger the "On activate" lead labels (effect_markup's on_equipped_use)
		for (const std::uint16_t id : effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				id != hb::shared::game::no_item_effect ? content.item_effect_of(id) : nullptr;
			if (effect != nullptr && effect->trigger == static_cast<int>(hb::shared::game::effect_trigger::on_equipped_use))
			{
				return true;
			}
		}
		return false;
	}

	std::string unique_ability_line()
	{
		return lang::localized("item.tooltip.unique_equipped_ability");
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
