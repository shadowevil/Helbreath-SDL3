#include "shared/game/affix_catalog.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>

namespace hb::shared::game
{

	namespace
	{
		// The values a kind's contract allows on the effect row (E.1, F.6, F.9); one-value kinds read value_min.
		constexpr int haste_low = 0;
		constexpr int least_seconds = 1;
		constexpr int least_tick = 1;
		constexpr int least_strikes = 1;
		constexpr int least_sides = 1;
		constexpr int least_absorb = 1;
		constexpr int least_percent = 1;

		// value outside [low, high], named, or empty.
		[[nodiscard]] std::string value_outside(const affix_definition& affix, const affix_effect_row& effect, int value,
		                                        int low, int high, std::string_view meaning)
		{
			if (value < low || value > high)
			{
				return std::format("affix '{}' (id {}) effect {} {} is {}, outside {}-{}", affix.internal_name, affix.id,
				                   effect.id, meaning, value, low, high);
			}
			return {};
		}

		// Poisonous (F.9, G.5): a status, value_min..value_max the per-tick roll (value_max the 1999 level), and a
		// lifetime_seconds that is NULL (no expiry, as 1999) or a real duration.
		[[nodiscard]] std::string poison_fault(const affix_definition& affix, const affix_effect_row& effect)
		{
			if (effect.status_effect_id <= 0)
			{
				return std::format("affix '{}' (id {}) poisons on hit but effect {} names no status",
				                   affix.internal_name, affix.id, effect.id);
			}
			// a set duration is lifetime_seconds x 1000 ms in an int
			std::string fault = effect.lifetime_seconds == 0
			                        ? std::string()
			                        : value_outside(affix, effect, effect.lifetime_seconds, least_seconds,
			                                        poison_seconds_max, "lifetime seconds");
			if (fault.empty())
			{
				fault = value_outside(affix, effect, effect.value_min, least_tick, std::numeric_limits<int>::max(),
				                      "tick min");
			}
			if (fault.empty() && effect.value_min > effect.value_max)
			{
				fault = std::format("affix '{}' (id {}) effect {} tick min {} is above its tick max {}",
				                    affix.internal_name, affix.id, effect.id, effect.value_min, effect.value_max);
			}
			return fault;
		}
	} // namespace

	std::string affix_fault(const affix_definition& affix)
	{
		const std::string_view name = affix.internal_name;
		if (affix.id < 1 || affix.id > affix_id_max)
		{
			return std::format("affix '{}' id {} does not fit the wire's u16", name, affix.id);
		}
		if (affix.attribute_id < 1 || affix.attribute_id > affix_id_max)
		{
			return std::format("affix '{}' (id {}) names attribute {}, outside 1-{}", name, affix.id,
			                   affix.attribute_id, affix_id_max);
		}
		if (affix.version < affix_version_first || affix.version > affix_version_max)
		{
			return std::format("affix '{}' (id {}) has version {}, outside {}-{}", name, affix.id, affix.version,
			                   affix_version_first, affix_version_max);
		}
		if (affix.effect_ids[0] < 1)
		{
			return std::format("affix '{}' (id {}) names no effect in effect_id1", name, affix.id);
		}
		for (std::size_t slot = 1; slot < affix.effect_ids.size(); ++slot)
		{
			const int effect_id = affix.effect_ids[slot];
			if (effect_id < 0 || (effect_id != 0 && affix.effect_ids[slot - 1] == 0))
			{
				return std::format("affix '{}' (id {}) effect slot {} names {} after an empty slot", name, affix.id,
				                   slot + 1, effect_id);
			}
			const auto earlier = affix.effect_ids.begin() + static_cast<std::ptrdiff_t>(slot);
			if (effect_id != 0 && std::find(affix.effect_ids.begin(), earlier, effect_id) != earlier)
			{
				return std::format("affix '{}' (id {}) names effect {} in two slots", name, affix.id, effect_id);
			}
		}
		return {};
	}

	std::string affix_attribute_fault(const affix_attribute_definition& attribute)
	{
		const std::string_view name = attribute.internal_name;
		if (attribute.id < 1 || attribute.id > affix_id_max)
		{
			return std::format("affix attribute '{}' id {} does not fit the wire's u16", name, attribute.id);
		}
		if (name.empty())
		{
			return std::format("affix attribute {} has no internal_name", attribute.id);
		}
		if (std::ranges::all_of(name, [](char c) { return c >= '0' && c <= '9'; }))
		{
			return std::format("affix attribute '{}' (id {}) is named only by digits, which an affix_ref reads as an "
			                   "affix id",
			                   name, attribute.id);
		}
		if (attribute.affix_kind < affix_kind_first || attribute.affix_kind > affix_kind_last)
		{
			return std::format("affix attribute '{}' (id {}) has affix_kind {}, not 1 prefix or 2 suffix", name,
			                   attribute.id, attribute.affix_kind);
		}
		if (attribute.item_classes < 1 || attribute.item_classes > affix_item_class_all)
		{
			return std::format("affix attribute '{}' (id {}) admits classes {}, outside 1-{}", name, attribute.id,
			                   attribute.item_classes, affix_item_class_all);
		}
		if (attribute.color_id < 0 || attribute.color_id > affix_id_max)
		{
			return std::format("affix attribute '{}' (id {}) has color_id {}, outside 0-{}", name, attribute.id,
			                   attribute.color_id, affix_id_max);
		}
		return {};
	}

	std::string affix_name_clash_fault(const affix_definition& affix, bool names_an_attribute)
	{
		if (names_an_attribute)
		{
			return std::format("affix '{}' (id {}) has an attribute's internal_name; an affix_ref could mean either",
			                   affix.internal_name, affix.id);
		}
		return {};
	}

	void attach_affix_attribute(affix_definition& affix, const affix_attribute_definition& attribute)
	{
		affix.affix_kind = attribute.affix_kind;
		affix.item_classes = affix.own_item_classes.value_or(attribute.item_classes);
		affix.color_id = attribute.color_id;
	}

	std::string affix_classes_fault(const affix_definition& affix, const affix_attribute_definition& attribute)
	{
		if (!affix.own_item_classes.has_value())
		{
			return {};
		}
		const int own = *affix.own_item_classes;
		if (own < 1 || (own & ~attribute.item_classes) != 0)
		{
			return std::format("affix '{}' (id {}) narrows to classes {}, which are not a non-empty subset of attribute "
			                   "'{}' classes {}",
			                   affix.internal_name, affix.id, own, attribute.internal_name, attribute.item_classes);
		}
		return {};
	}

	std::string affix_claim_fault(const affix_definition& affix, int effect_id, const affix_effect_claims& claims)
	{
		if (claims.slotted_by_item)
		{
			return std::format("affix '{}' (id {}) names effect {}, which an item type's effect slot also names; an "
			                   "affix's effect row is its own",
			                   affix.internal_name, affix.id, effect_id);
		}
		if (claims.owner_affix_id != affix.id)
		{
			return std::format("affix '{}' (id {}) names effect {}, which affix {} already names", affix.internal_name,
			                   affix.id, effect_id, claims.owner_affix_id);
		}
		return {};
	}

	std::string affix_effect_fault(const affix_definition& affix, const affix_effect_row& effect)
	{
		const std::string_view name = affix.internal_name;
		const auto kind = static_cast<item_effect>(effect.kind);
		if (effect.kind < 0 || effect.kind > static_cast<int>(item_effect_last) || !is_affix_effect_kind(kind))
		{
			return std::format("affix '{}' (id {}) effect {} has kind {}, which no affix may carry", name, affix.id,
			                   effect.id, effect.kind);
		}
		if (effect.trigger != static_cast<int>(affix_trigger_of(kind)))
		{
			return std::format("affix '{}' (id {}) effect {} pairs kind {} with trigger {}; the kind fires on {}", name,
			                   affix.id, effect.id, effect.kind, effect.trigger, static_cast<int>(affix_trigger_of(kind)));
		}
		const int allowed = affix_kind_classes(kind);
		if ((affix.item_classes & ~allowed) != 0)
		{
			return std::format("affix '{}' (id {}) admits classes {}, but kind {} acts only on classes {}", name,
			                   affix.id, affix.item_classes, effect.kind, allowed);
		}
		switch (kind)
		{
		case item_effect::poison_on_hit:
			return poison_fault(affix, effect);
		case item_effect::attack_speed_percent:
			return value_outside(affix, effect, effect.value_min, haste_low, affix_haste_max, "attack speed %");
		case item_effect::critical_strike_capacity:
			return value_outside(affix, effect, effect.value_min, least_strikes,
			                     std::numeric_limits<std::uint8_t>::max(), "critical strikes");
		case item_effect::weapon_damage_dice_sides:
			return value_outside(affix, effect, effect.value_min, least_sides, std::numeric_limits<std::uint8_t>::max(),
			                     "sides per die");
		case item_effect::physical_absorb_location:
			return value_outside(affix, effect, effect.value_min, least_absorb, location_absorb_cap, "location absorb");
		case item_effect::damage_to_mana:
			return value_outside(affix, effect, effect.value_min, least_percent, percent_whole, "damage to mana %");
		case item_effect::health_recovery_percent:
		case item_effect::mana_recovery_percent:
		case item_effect::stamina_recovery_percent:
			return value_outside(affix, effect, effect.value_min, least_percent, std::numeric_limits<std::uint8_t>::max(),
			                     "recovery %");
		default:
			return {};
		}
	}

	std::string affix_effects_fault(const affix_definition& affix, std::span<const affix_effect_row> effects)
	{
		int on_attack = 0;
		for (std::size_t at = 0; at < effects.size(); ++at)
		{
			const auto later = effects.subspan(at + 1);
			const bool kind_again = std::ranges::any_of(later, [&effects, at](const affix_effect_row& other)
			                                            { return other.kind == effects[at].kind; });
			if (kind_again)
			{
				return std::format("affix '{}' (id {}) carries two effects of kind {}", affix.internal_name, affix.id,
				                   effects[at].kind);
			}
			on_attack += effects[at].trigger == static_cast<int>(effect_trigger::on_attack) ? 1 : 0;
		}
		if (on_attack > 1)
		{
			return std::format("affix '{}' (id {}) carries {} on_attack effects; at most one fires per hit",
			                   affix.internal_name, affix.id, on_attack);
		}
		return {};
	}

	std::string affix_serving_fault(const affix_definition& affix, std::span<const affix_effect_view> effects)
	{
		std::vector<affix_effect_row> rows;
		for (const affix_effect_view& view : effects)
		{
			if (!view.row.has_value())
			{
				return std::format("affix '{}' (id {}) names effect {}, which is not loaded", affix.internal_name,
				                   affix.id, view.effect_id);
			}
			std::string fault = affix_claim_fault(affix, view.effect_id, view.claims);
			if (fault.empty())
			{
				fault = affix_effect_fault(affix, *view.row);
			}
			if (!fault.empty())
			{
				return fault;
			}
			rows.push_back(*view.row);
		}
		return affix_effects_fault(affix, rows);
	}

	bool affix_needs_hit_location(std::span<const affix_effect_view> effects)
	{
		return std::ranges::any_of(effects, [](const affix_effect_view& view)
		                           { return view.row.has_value() && effect_needs_hit_location(view.row->kind); });
	}

	bool affix_admits_piece(const affix_definition& affix, affix_item_class item_class, bool armor_located)
	{
		return affix_admits(affix.item_classes, item_class) && (!affix.needs_hit_location || armor_located);
	}

	std::vector<std::string> affix_row_columns()
	{
		std::vector<std::string> columns = {"id", "internal_name", "attribute_id", "version", "item_classes"};
		columns.insert(columns.end(), affix_effect_slot_columns.begin(), affix_effect_slot_columns.end());
		columns.insert(columns.end(), {"price_flat", "price_multiplier_pct", "unique_group_id"});
		return columns;
	}

	namespace
	{
		using row_set = hb::shared::db::row_set;

		// An integer cell by name, NULL as 0, held in an int.
		[[nodiscard]] int integer_of(const row_set& rows, const row_set::row_view& row, std::string_view name)
		{
			const hb::shared::db::column_index column = rows.column(name);
			return row.is_null(column) ? 0 : static_cast<int>(row.int64(column));
		}
	} // namespace

	affix_definition read_affix_row(const row_set& rows, const row_set::row_view& row)
	{
		affix_definition affix;
		affix.id = integer_of(rows, row, "id");
		affix.internal_name = row.text(rows.column("internal_name"));
		affix.attribute_id = integer_of(rows, row, "attribute_id");
		affix.version = integer_of(rows, row, "version");
		const hb::shared::db::column_index classes_column = rows.column("item_classes");
		if (!row.is_null(classes_column))
		{
			affix.own_item_classes = static_cast<int>(row.int64(classes_column));
		}
		for (std::size_t slot = 0; slot < affix.effect_ids.size(); ++slot)
		{
			affix.effect_ids[slot] = integer_of(rows, row, affix_effect_slot_columns[slot]); // NULL = an empty slot
		}
		affix.price_flat = integer_of(rows, row, "price_flat");
		affix.price_multiplier_pct = integer_of(rows, row, "price_multiplier_pct");
		affix.unique_group_id = integer_of(rows, row, "unique_group_id"); // HB-0843; NULL = none
		return affix;
	}

	std::vector<std::string> affix_attribute_columns()
	{
		return {"id", "internal_name", "affix_kind", "item_classes", "color_id"};
	}

	affix_attribute_definition read_affix_attribute_row(const row_set& rows, const row_set::row_view& row)
	{
		affix_attribute_definition attribute;
		attribute.id = integer_of(rows, row, "id");
		attribute.internal_name = row.text(rows.column("internal_name"));
		attribute.affix_kind = integer_of(rows, row, "affix_kind");
		attribute.item_classes = integer_of(rows, row, "item_classes");
		attribute.color_id = integer_of(rows, row, "color_id");
		return attribute;
	}

} // namespace hb::shared::game
