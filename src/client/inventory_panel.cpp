#include "inventory_panel.h"

#include "attribute_labels.h" // the Requires rows name each stat as character creation does
#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect (the shared tooltip chrome)
#include "content_cache.h"
#include "dialog.h" // dialog_view_height
#include "font.h"
#include "font_cache.h"
#include "item_text.h"
#include "lang.h"
#include "mastery_display.h" // loc_namespace: the Mastery row names the roster entry
#include "screen.h"
#include "spell_text.h" // the book's requirement lines, reused for a cast-on-attack spell
#include "tooltip_style.h"
#include "ui_colors.h"
#include "ui_icons.h" // check: the tick on a worn set piece

#include "shared/game/affix.h" // affixed_damage_range, no_affix
#include "shared/game/item.h" // sex_can_wear / faction_can_use (red requirement lines)
#include "shared/game/localization.h"
#include "shared/net/protocol.h" // mastery_not_applicable, the cache rows

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
	// the LOOK is tooltip_style.h's, shared with the spell book (plans/partial/spells.md 4.28); only the item's rows live here
	// (see .claude/design/decisions/dialog-base-and-routing.md). Layout B: the approved mockup of HB-0493.

	void panel_item::apply_affix_block(const hb::shared::net::item_affix_block& affix, std::int32_t copy_unit_value)
	{
		affix_id = static_cast<int>(affix.affix_id);
		unit_value = affix.affix_id != hb::shared::game::no_affix ? static_cast<int>(copy_unit_value) : 0;
	}

	int worn_effect_total(const content_cache& content, std::span<const panel_item> worn,
	                      hb::shared::game::item_effect kind)
	{
		int total = 0;
		for (const panel_item& piece : worn)
		{
			if (!piece.is_broken())
			{
				total += item_text::copy_effect_value(content, piece.effect_ids, piece.affix_id, kind);
			}
		}
		return total;
	}

	rich_text::faces inventory_panel::faces_of(row_kind kind, const tooltip_style::item_fonts& faces)
	{
		switch (kind)
		{
		case row_kind::name:
		case row_kind::currency:
			return rich_text::faces{faces.name, &faces.name, nullptr, nullptr, tooltip_style::item_name_scale};
		case row_kind::description:
			return rich_text::faces{faces.desc, nullptr, nullptr, nullptr, tooltip_style::item_desc_scale};
		default:
			return rich_text::faces{faces.stat, &faces.stat_bold, nullptr, nullptr, tooltip_style::item_stat_scale};
		}
	}

	void inventory_panel::add_binding_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item)
	{
		// binding and uniqueness read first, straight under the band; HB-0874: an on-activate ability is unique-equipped
		// HB-0843: the copy's uniqueness groups (the special-ability group carries that line once delivered)
		std::vector<std::string> lines{item_text::bind_line(item.bind_type, item.is_soulbound)};
		for (std::string& line : item_text::unique_lines(ctx.content, item.unique_group_id, item.effect_ids, item.affix_id))
		{
			lines.push_back(std::move(line));
		}
		if (lines.size() == 1 && item_text::has_activated_ability(ctx.content, item.effect_ids))
		{
			lines.push_back(item_text::unique_ability_line()); // groups not delivered yet: the HB-0874 line stands
		}
		for (const std::string& line : lines)
		{
			if (!line.empty())
			{
				rows.push_back(row_spec{row_kind::line, rich_text::escape(line), {}, ui_colors::tooltip_name});
			}
		}
	}

	void inventory_panel::add_stat_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item)
	{
		const auto grid = [&rows](std::string_view label_key, std::string value, const color& value_ink)
		{
			if (!value.empty())
			{
				rows.push_back(row_spec{row_kind::grid, lang::localized(label_key), std::move(value),
				                        ui_colors::tooltip_desc, value_ink});
			}
		};
		// HB-0840 E.9 / G.6: the copy's flat damage (type slots and affix) raises both ends of the type's range, its
		// dice sides the max once per die, as the server rolls it (the effect lines say by how much)
		namespace game = hb::shared::game;
		const game::affix_damage_range damage = game::affixed_damage_range(
			item.damage_min, item.damage_max,
			item_text::copy_effect_value(ctx.content, item.effect_ids, item.affix_id,
			                             game::item_effect::weapon_damage_bonus),
			item_text::copy_effect_value(ctx.content, item.effect_ids, item.affix_id,
			                             game::item_effect::weapon_damage_dice_sides),
			item.damage_dice);
		grid("item.tooltip.label.damage",
		     item.damage_max > 0 ? item_text::damage_value(damage.min, damage.max) : std::string{},
		     ui_colors::tooltip_name);
		grid("item.tooltip.label.defense", item_text::defense_value(item.defense), ui_colors::tooltip_name);
		grid("item.tooltip.label.block_chance", item_text::block_chance_value(item.block_chance),
		     ui_colors::tooltip_name);
		// red when broken: unusable until repaired
		const bool broken = item.max_durability > 0 && item.current_durability == 0;
		grid("item.tooltip.label.durability", item_text::durability_value(item.current_durability, item.max_durability),
		     broken ? ui_colors::requirement_unmet : ui_colors::tooltip_name);
		for (const hb::shared::net::mastery_cache_row& mastery : ctx.content.masteries())
		{
			if (item.mastery_id == hb::shared::net::mastery_not_applicable
			    || static_cast<int>(mastery.id) != item.mastery_id)
			{
				continue;
			}
			const std::string name = item_text::mastery_name(ctx.content, mastery.id);
			const std::size_t slot = static_cast<std::size_t>(mastery.id);
			const int held = slot < ctx.wearer_mastery_pct.size() ? ctx.wearer_mastery_pct[slot] : no_mastery_pct;
			grid("item.tooltip.label.mastery", item_text::mastery_value(name, std::max(0, held)),
			     ui_colors::tooltip_name);
		}
		// HB-0750: a gathering tool names its profession, after the other stats
		grid("item.tooltip.label.tool", item_text::tool_value(ctx.content, item.profession_id), ui_colors::tooltip_name);
	}

	void inventory_panel::add_requirement_rows(std::vector<row_spec>& rows, screen_context& ctx,
	                                           const panel_item& item)
	{
		// HB-0775: level and stat requirements first, under their "Requires" line; the faction line stays last
		std::vector<row_spec> lines;
		add_stat_requirement_rows(lines, ctx, item);
		const std::string sex = item_text::sex_restriction_line(item.sex_restriction);
		if (!sex.empty())
		{
			const bool unmet =
				ctx.wearer_sex >= 0 && !hb::shared::game::sex_can_wear(item.sex_restriction, ctx.wearer_sex);
			lines.push_back(row_spec{row_kind::line, rich_text::escape(sex), {},
			                         unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_stat});
		}
		const std::string faction = item_text::faction_restriction_line(item.faction_restriction);
		if (!faction.empty())
		{
			// GM mode wears either side's items (HB-0492), so nothing reads unmet there
			const bool unmet = !ctx.wearer_gm_mode && ctx.wearer_faction != unknown_wearer_faction &&
			                   !hb::shared::game::faction_can_use(item.faction_restriction, ctx.wearer_faction);
			lines.push_back(row_spec{row_kind::line, rich_text::escape(faction), {},
			                         unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_stat});
		}
		if (lines.empty())
		{
			return;
		}
		rows.push_back(row_spec{row_kind::rule});
		rows.insert(rows.end(), lines.begin(), lines.end());
	}

	void inventory_panel::add_stat_requirement_rows(std::vector<row_spec>& lines, screen_context& ctx,
	                                                const panel_item& item)
	{
		namespace game = hb::shared::game;
		const game::item_requirements& needs = item.requirements;
		// no local character (menus): nothing reads unmet, and the full-swing figure is not dimmed
		const bool judged = ctx.wearer_requirement_stats.has_value();
		const game::requirement_stats held = ctx.wearer_requirement_stats.value_or(game::requirement_stats{});
		std::vector<row_spec> rows;
		const auto add = [&rows, judged](std::string_view label_key, int have, int need, std::string value)
		{
			const bool unmet = judged && have < need;
			rows.push_back(row_spec{row_kind::grid, lang::localized(label_key), std::move(value),
			                        unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_desc,
			                        unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_stat});
		};
		// the shared rule's order, level -> STR -> VIT -> DEX -> INT -> MAG -> SPI -> AGI; a stat at or below the starting stat never shows
		if (needs.level > 0)
		{
			add("item.tooltip.label.level", held.level, needs.level, item_text::requirement_value(needs.level));
		}
		const int equip_strength = game::equip_strength_of(needs);
		if (equip_strength > 0)
		{
			std::string value = item_text::requirement_value(equip_strength);
			if (needs.melee)
			{
				// "Strength 52 (104)": the full-swing figure dims while this STR would swing it slow
				const bool slow =
					judged && game::swing_slow_pct(held.strength, needs, ctx.wearer_full_swing_slowest_pct) > 0;
				value = item_text::full_swing_strength_value(equip_strength, needs.strength,
				                                             slow ? &ui_colors::tooltip_dim : nullptr);
			}
			add(attribute_lang_ids[attribute_strength], held.strength, equip_strength, std::move(value));
		}
		const auto add_stat = [&add](std::size_t attribute, int have, int need)
		{
			if (game::stat_requirement_applies(need))
			{
				add(attribute_lang_ids[attribute], have, need, item_text::requirement_value(need));
			}
		};
		add_stat(attribute_vitality, held.vitality, needs.vitality);
		add_stat(attribute_dexterity, held.dexterity, needs.dexterity);
		add_stat(attribute_intelligence, held.intelligence, needs.intelligence);
		add_stat(attribute_magic, held.magic, needs.magic);
		add_stat(attribute_spirit, held.spirit, needs.spirit);
		add_stat(attribute_agility, held.agility, needs.agility);
		if (rows.empty())
		{
			return;
		}
		lines.push_back(
			row_spec{row_kind::line, lang::localized("item.tooltip.requires"), {}, ui_colors::tooltip_accent});
		lines.insert(lines.end(), rows.begin(), rows.end());
	}

	void inventory_panel::add_effect_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item)
	{
		bool first = true;
		// HB-0840: the item's own definition (a {location}, a {max_damage_gain}) and the world's poison tick
		const item_text::effect_context context{
			item.item_id > 0 ? ctx.content.item_of(static_cast<std::uint16_t>(item.item_id)) : nullptr,
			ctx.weapon_poison_tick_ms};
		for (const std::uint16_t effect_id : item.effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != hb::shared::game::no_item_effect ? ctx.content.item_effect_of(effect_id) : nullptr;
			if (effect == nullptr)
			{
				continue;
			}
			std::string line = item_text::effect_markup(ctx.content, *effect, context);
			if (line.empty())
			{
				continue;
			}
			if (first)
			{
				rows.push_back(row_spec{row_kind::rule});
				first = false;
			}
			// a penalty reads red with the same "<when>:" lead (user ruling, HB-0388)
			const bool penalty = item_text::effect_is_penalty(effect->kind);
			rows.push_back(row_spec{row_kind::line, std::move(line), {},
			                        penalty ? ui_colors::requirement_unmet : ui_colors::tooltip_effect});
			if (static_cast<hb::shared::game::item_effect>(effect->kind) == hb::shared::game::item_effect::dye_item)
			{
				rows.push_back(row_spec{row_kind::line, item_text::dye_color_markup(effect->value_min), {},
				                        ui_colors::tooltip_effect});
			}
			const auto kind = static_cast<hb::shared::game::item_effect>(effect->kind);
			if (kind == hb::shared::game::item_effect::learn_recipe && teaches_known_recipe(ctx, item))
			{
				rows.push_back(row_spec{row_kind::line, lang::localized("item.tooltip.recipe_known"), {},
				                        ui_colors::tooltip_dim});
			}
			if (kind == hb::shared::game::item_effect::cast_on_attack ||
			    kind == hb::shared::game::item_effect::grants_spell_while_equipped)
			{
				add_cast_gate_rows(rows, ctx, *effect);
			}
		}
		add_affix_rows(rows, ctx, item, context, first);
	}

	void inventory_panel::add_affix_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item,
	                                     const item_text::effect_context& context, bool opens_section)
	{
		// HB-0840 (plan sect. 10, G.8): one line per affix effect after the type's own effects, each in the normal
		// effect ink (user, 2026-11-03: "Normal effect-line colour")
		const hb::shared::net::affix_cache_row* affix = ctx.content.affix_of(item.affix_id);
		if (affix == nullptr)
		{
			return; // none, or not cached yet: the generation key rebuilds the tooltip once it lands
		}
		std::vector<std::string> lines = item_text::affix_lines(ctx.content, *affix, context);
		if (lines.empty())
		{
			return;
		}
		if (opens_section)
		{
			rows.push_back(row_spec{row_kind::rule});
		}
		for (std::string& line : lines)
		{
			rows.push_back(row_spec{row_kind::line, std::move(line), {}, ui_colors::tooltip_effect});
		}
	}

	bool inventory_panel::teaches_known_recipe(screen_context& ctx, const panel_item& item)
	{
		// the learn_recipe effect carries its recipe id in value_min (effect_wire_values)
		for (const std::uint16_t effect_id : item.effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != hb::shared::game::no_item_effect ? ctx.content.item_effect_of(effect_id) : nullptr;
			if (effect != nullptr
			    && static_cast<hb::shared::game::item_effect>(effect->kind) == hb::shared::game::item_effect::learn_recipe
			    && std::ranges::binary_search(ctx.known_recipe_ids, static_cast<std::uint32_t>(std::max(0, effect->value_min))))
			{
				return true;
			}
		}
		return false;
	}

	void inventory_panel::add_cast_gate_rows(std::vector<row_spec>& rows, screen_context& ctx,
	                                         const hb::shared::net::item_effect_cache_row& effect)
	{
		// HB-0642/HB-0643: the spell a swing casts or the gear grants keeps its own cast gate; the book's requirement lines, red while unmet
		const hb::shared::net::spell_cache_row* spell =
			ctx.content.spell_of(static_cast<std::uint16_t>(std::max(0, effect.value_min)));
		if (spell == nullptr)
		{
			return;
		}
		const auto add_gate = [&rows](std::string line, int have, int need, bool waived)
		{
			if (line.empty())
			{
				return;
			}
			const bool unmet = !waived && have != unknown_wearer_stat && have < need;
			rows.push_back(row_spec{row_kind::line, rich_text::escape(line), {},
			                        unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_stat});
		};
		const int need_int = static_cast<int>(spell->required_int);
		const int need_spirit = static_cast<int>(spell->required_spirit);
		const int need_level = static_cast<int>(spell->required_level);
		add_gate(spell_text::required_int_line(need_int), ctx.wearer_intelligence, need_int, ctx.wearer_int_gate_waived);
		add_gate(spell_text::required_spirit_line(need_spirit), ctx.wearer_spirit, need_spirit, false);
		add_gate(spell_text::required_level_line(need_level), ctx.wearer_level, need_level, false);
	}

	void inventory_panel::add_set_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item)
	{
		for (const item_text::set_block& set : item_text::set_blocks(ctx.content, item.item_id, ctx.worn_item_ids))
		{
			rows.push_back(row_spec{row_kind::rule});
			rows.push_back(row_spec{row_kind::line, set.header, {}, ui_colors::tooltip_accent});
			for (const item_text::set_piece& piece : set.pieces)
			{
				const color& ink = piece.worn ? ui_colors::tooltip_stat : ui_colors::tooltip_dim;
				rows.push_back(row_spec{row_kind::piece, rich_text::escape(piece.name), {}, ink, ink, piece.worn});
			}
			for (const item_text::set_step& step : set.steps)
			{
				rows.push_back(row_spec{row_kind::line, step.text, {},
				                        step.active ? ui_colors::tooltip_effect : ui_colors::tooltip_dim});
			}
		}
	}

	std::uint64_t inventory_panel::worn_items_hash(std::span<const int> worn_item_ids)
	{
		std::uint64_t hash = fnv_offset_basis;
		for (const int id : worn_item_ids)
		{
			hash = (hash ^ static_cast<std::uint64_t>(static_cast<std::uint32_t>(id))) * fnv_prime;
		}
		return hash;
	}

	inventory_panel::tooltip_key inventory_panel::key_of(screen_context& ctx, const panel_item& item,
	                                                    const font& stat_face)
	{
		using resource = hb::shared::net::cache_resource;
		tooltip_key key;
		key.row_id = item.row_id;
		key.uiid = item.uiid;
		key.item_id = item.item_id;
		key.affix_id = item.affix_id;
		key.color_id = item.color_id;
		key.current_durability = item.current_durability;
		key.quantity = item.quantity;
		key.is_soulbound = item.is_soulbound;
		key.stat_face = &stat_face;
		key.wearer_sex = ctx.wearer_sex;
		key.wearer_faction = ctx.wearer_faction;
		key.wearer_gm_mode = ctx.wearer_gm_mode;
		key.wearer_intelligence = ctx.wearer_intelligence;
		key.wearer_spirit = ctx.wearer_spirit;
		key.wearer_level = ctx.wearer_level;
		key.wearer_int_gate_waived = ctx.wearer_int_gate_waived;
		const hb::shared::game::requirement_stats unknown{.level = unknown_wearer_stat,
		                                                  .strength = unknown_wearer_stat,
		                                                  .vitality = unknown_wearer_stat,
		                                                  .dexterity = unknown_wearer_stat,
		                                                  .intelligence = unknown_wearer_stat,
		                                                  .magic = unknown_wearer_stat,
		                                                  .spirit = unknown_wearer_stat,
		                                                  .agility = unknown_wearer_stat};
		const hb::shared::game::requirement_stats full = ctx.wearer_requirement_stats.value_or(unknown);
		key.full_level = full.level;
		key.full_strength = full.strength;
		key.full_vitality = full.vitality;
		key.full_dexterity = full.dexterity;
		key.full_intelligence = full.intelligence;
		key.full_magic = full.magic;
		key.full_spirit = full.spirit;
		key.full_agility = full.agility;
		key.wearer_full_swing_slowest_pct = ctx.wearer_full_swing_slowest_pct;
		key.weapon_poison_tick_ms = ctx.weapon_poison_tick_ms;
		key.worn_items_hash = worn_items_hash(ctx.worn_item_ids);
		const std::size_t slot = static_cast<std::size_t>(std::max(0, item.mastery_id));
		key.mastery_pct = item.mastery_id >= 0 && slot < ctx.wearer_mastery_pct.size() ? ctx.wearer_mastery_pct[slot]
		                                                                                 : no_mastery_pct;
		key.recipe_known = teaches_known_recipe(ctx, item);
		key.content_generation = ctx.content.generation_of({resource::items, resource::loc_item, resource::loc_effect,
		                                                    resource::masteries, resource::loc_mastery,
		                                                    resource::professions, resource::loc_profession,
		                                                    resource::spells, resource::loc_spell,
		                                                    resource::affixes, resource::loc_affix,
		                                                    resource::status_effects, resource::loc_status,
		                                                    resource::appearance_colors});
		return key;
	}

	std::vector<inventory_panel::row_spec> inventory_panel::build_rows(screen_context& ctx, const panel_item& item)
	{
		std::vector<row_spec> rows;
		// server content (the name, the description) goes in escaped, so it is shown whole and never read as markup
		const std::string name = rich_text::escape(item_text::instance_name(ctx.content, item.name, item.affix_id));
		// HB-0840: the title takes the pale version of the copy's tint (dye > affix > type); untinted keeps its ink
		const color name_ink =
			item_text::copy_name_ink(ctx.content, item.item_id, item.color_id, item.affix_id, ui_colors::tooltip_name);
		if (item.item_type == static_cast<std::uint16_t>(hb::shared::game::item_type::currency))
		{
			// currency is one line: the name, and the amount growing leftward from the right edge
			rows.push_back(row_spec{row_kind::currency, name, item_text::currency_amount(item.quantity), name_ink,
			                        ui_colors::tooltip_name});
			add_binding_rows(rows, ctx, item);
			return rows;
		}
		rows.push_back(row_spec{row_kind::name, name, {}, name_ink});
		const std::string sub = item_text::sub_line(item.item_sub_type, item.equip_position, item.quantity);
		if (!sub.empty())
		{
			rows.push_back(row_spec{row_kind::sub, sub, {}, ui_colors::tooltip_accent});
		}
		add_binding_rows(rows, ctx, item);
		add_stat_rows(rows, ctx, item);
		add_requirement_rows(rows, ctx, item);
		add_effect_rows(rows, ctx, item);
		add_set_rows(rows, ctx, item);
		// with no stat grid, the first section opens straight under the band, whose edge is already its rule
		const auto body = std::find_if(rows.begin(), rows.end(),
		                               [](const row_spec& row) { return row.kind != row_kind::name && row.kind != row_kind::sub; });
		if (body != rows.end() && body->kind == row_kind::rule)
		{
			rows.erase(body);
		}
		// with no body between the band and the footer, the band's own rule is the divider: the footer then reads as a
		// plain two-column line, so no empty band is left between two rules
		const bool has_body = std::any_of(rows.begin(), rows.end(), [](const row_spec& row)
		                                  { return row.kind != row_kind::name && row.kind != row_kind::sub; });
		rows.push_back(row_spec{has_body ? row_kind::footer : row_kind::grid, item_text::footer_material(item.material_type),
		                        footer_price_of(item), ui_colors::tooltip_desc,
		                        ui_colors::tooltip_desc});
		namespace loc = hb::shared::game::localization;
		const std::string description =
			ctx.content.localization().resolve(loc::ns_item, item.name, loc::field_description, item.description);
		if (!description.empty())
		{
			std::string text = lang::localized("item.tooltip.description");
			lang::inject(text, "{text}", rich_text::escape(description));
			rows.push_back(row_spec{row_kind::description, std::move(text), {}, ui_colors::tooltip_faint});
		}
#ifdef _DEBUG
		// HB-0898: a whole copy's identity, for testing; a stack (uiid 0) has none
		if (item.uiid != 0)
		{
			std::string text = lang::localized("item.tooltip.uiid");
			lang::inject(text, "{uiid}", std::to_string(item.uiid));
			rows.push_back(row_spec{row_kind::line, std::move(text), {}, ui_colors::secondary_ink});
		}
#endif
		return rows;
	}

	std::string inventory_panel::footer_price_of(const panel_item& item)
	{
		if (item.shop_buy_price)
		{
			// a ware or buy-back row: the total the player pays (a gold-free ware shows its costs elsewhere)
			return *item.shop_buy_price > 0 ? item_text::footer_price(*item.shop_buy_price, 1) : std::string{};
		}
		return item.shop_offer ? item_text::footer_price(*item.shop_offer, item.quantity) : std::string{};
	}

	int inventory_panel::block_width(const rich_text::block& block)
	{
		int width = 0;
		for (const rich_text::row& each : block.rows)
		{
			width = std::max(width, each.width);
		}
		return width;
	}

	int inventory_panel::tick_width(const tooltip_style::item_fonts& faces)
	{
		return static_cast<int>(
			std::lround(static_cast<float>(faces.icons.measure_icon(ui_icons::check)) * tooltip_style::item_stat_scale));
	}

	void inventory_panel::lay_out(tooltip_layout& layout, const tooltip_style::item_fonts& faces)
	{
		layout.rows.clear();
		int widest = 0;
		for (const row_spec& spec : layout.specs)
		{
			const rich_text::faces face_set = faces_of(spec.kind, faces);
			const int wrap =
				spec.kind == row_kind::description ? tooltip_style::desc_wrap : tooltip_style::max_content_width;
			laid_row row;
			row.left = rich_text::make(spec.left, {}, face_set, wrap);
			int row_width = block_width(row.left);
			if (!spec.right.empty())
			{
				row.right = rich_text::make(spec.right, {}, face_set, tooltip_style::max_content_width);
				row_width += tooltip_style::stat_gap + block_width(row.right);
			}
			if (spec.kind == row_kind::piece)
			{
				row_width += tooltip_style::piece_indent + tooltip_style::stat_gap + tick_width(faces);
			}
			widest = std::max(widest, row_width);
			layout.rows.push_back(std::move(row));
		}
		layout.width = std::min(widest, tooltip_style::max_content_width) + 2 * tooltip_style::pad_x;

		// stack the rows: the band (name + sub, or the currency line) between its pads, then the body
		int y = tooltip_style::pad_y;
		layout.band_height = 0;
		for (std::size_t i = 0; i < layout.rows.size(); ++i)
		{
			const row_kind kind = layout.specs[i].kind;
			const bool band_row = kind == row_kind::name || kind == row_kind::sub || kind == row_kind::currency;
			if (layout.band_height == 0 && !band_row)
			{
				layout.band_height = y + tooltip_style::pad_y;
				y = layout.band_height + tooltip_style::pad_y;
			}
			laid_row& row = layout.rows[i];
			if (kind == row_kind::rule || kind == row_kind::footer)
			{
				// a rule sits in a gap above and below; the footer's text follows its own rule
				y += tooltip_style::section_gap;
				row.top = y;
				y += tooltip_style::divider_thickness + tooltip_style::section_gap;
				if (kind == row_kind::footer)
				{
					y += std::max(row.left.height, row.right.height);
				}
				continue;
			}
			if (kind == row_kind::description)
			{
				y += tooltip_style::section_gap;
			}
			row.top = y;
			y += std::max(row.left.height, row.right.height);
		}
		if (layout.band_height == 0)
		{
			layout.band_height = y + tooltip_style::pad_y; // currency: the band is the whole tooltip
			layout.height = layout.band_height;
			return;
		}
		layout.height = y + tooltip_style::pad_y;
	}

	void inventory_panel::draw_layout(renderer& target, const tooltip_layout& layout,
	                                  const tooltip_style::item_fonts& faces, int box_x, int box_y)
	{
		constexpr double opaque_alpha = 1.0;

		// minimal rounded chrome: the backing, the header band inside its top corners, the line under the band and
		// the 1px border last, all smooth at the output pixels (HB-0493)
		tooltip_style::draw_box(target, rect{box_x, box_y, layout.width, layout.height}, layout.band_height);

		const int left = box_x + tooltip_style::pad_x;
		const int right = box_x + layout.width - tooltip_style::pad_x;
		const int content_w = right - left;
		for (std::size_t i = 0; i < layout.rows.size(); ++i)
		{
			const row_spec& spec = layout.specs[i];
			const laid_row& row = layout.rows[i];
			int text_top = box_y + row.top;
			if (spec.kind == row_kind::rule || spec.kind == row_kind::footer)
			{
				tooltip_style::draw_divider(target, left, text_top, content_w);
				if (spec.kind == row_kind::rule)
				{
					continue;
				}
				text_top += tooltip_style::divider_thickness + tooltip_style::section_gap;
			}
			const rich_text::faces face_set = faces_of(spec.kind, faces);
			const int text_x = spec.kind == row_kind::piece ? left + tooltip_style::piece_indent : left;
			rich_text::draw(target, row.left, face_set, text_x, content_w, static_cast<float>(text_top),
			                rich_text::align::left, spec.left_ink, ui_colors::no_shadow, opaque_alpha);
			if (!row.right.rows.empty())
			{
				const int right_w = block_width(row.right); // a value is one line, right-aligned
				rich_text::draw(target, row.right, face_set, right - right_w, right_w, static_cast<float>(text_top),
				                rich_text::align::left, spec.right_ink, ui_colors::no_shadow, opaque_alpha);
			}
			if (spec.kind == row_kind::piece && spec.ticked)
			{
				faces.icons.draw_icon_scaled(target, ui_icons::check, static_cast<float>(right - tick_width(faces)),
				                             static_cast<float>(text_top), tooltip_style::item_stat_scale,
				                             ui_colors::tooltip_effect);
			}
		}
	}

	void inventory_panel::render_item_tooltip(renderer& target, screen_context& ctx,
	                                          const tooltip_style::scope& tip, const panel_item& item, bool held,
	                                          const rect* avoid)
	{
		const float overlay_scale = tip.scale();
		const tooltip_style::item_fonts faces = tooltip_style::bind_item_fonts(ctx, tip);

		// rows and layout are rebuilt only when what they show changes (ui-kit.md sect. 14: measure once)
		static tooltip_layout layout;
		tooltip_key key = key_of(ctx, item, faces.stat);
		if (key != layout.key || layout.specs.empty())
		{
			layout.specs = build_rows(ctx, item);
			layout.key = std::move(key);
			lay_out(layout, faces);
		}

		// the kit tooltip anchor at the cursor tip (tooltip_style::cursor_anchor); a held sprite is centred on the
		// cursor, so it needs its half-size clearance on every side
		const tooltip_style::anchor_point at =
			tooltip_style::cursor_anchor(ctx, tip, layout.width, layout.height, dialog_view_height,
			                             held ? tooltip_style::held_item_clearance : 0);
		int box_x = at.x;
		int box_y = at.y;
		if (avoid != nullptr && avoid->width > 0 && avoid->height > 0)
		{
			const overlay_bounds x_range =
				cursor_overlay_bounds(overlay_scale, ctx.mouse_x, layout.width, ctx.target.ui_width());
			const overlay_bounds y_range =
				cursor_overlay_bounds(overlay_scale, ctx.mouse_y, layout.height, dialog_view_height);
			// the region into the pre-image of the scale-about-cursor scope the box is placed in
			const auto pre = [&](int screen, int cursor)
			{ return cursor + static_cast<int>(std::lround(static_cast<float>(screen - cursor) / overlay_scale)); };
			const rect keep_clear{pre(avoid->x, ctx.mouse_x), pre(avoid->y, ctx.mouse_y),
			                      static_cast<int>(std::lround(static_cast<float>(avoid->width) / overlay_scale)),
			                      static_cast<int>(std::lround(static_cast<float>(avoid->height) / overlay_scale))};
			const auto overlaps = [&](int x, int y)
			{
				return x < keep_clear.x + keep_clear.width && x + layout.width > keep_clear.x &&
				       y < keep_clear.y + keep_clear.height && y + layout.height > keep_clear.y;
			};
			if (overlaps(box_x, box_y))
			{
				// above the region first, then beside it (left, else right), each kept inside the view
				const int above = std::max(y_range.low, keep_clear.y - layout.height - tooltip_style::cursor_art_gap);
				if (!overlaps(box_x, above))
				{
					box_y = above;
				}
				else
				{
					const int left = keep_clear.x - layout.width - tooltip_style::cursor_art_gap;
					box_x = left >= x_range.low
					            ? left
					            : std::min(x_range.high, keep_clear.x + keep_clear.width + tooltip_style::cursor_art_gap);
				}
			}
		}
		draw_layout(target, layout, faces, box_x, box_y);
	}

	void inventory_panel::render_held_tooltip(renderer& target, screen_context& ctx, const tooltip_style::scope& tip,
	                                          std::span<const panel_item> items, std::uint64_t held_row_id)
	{
		if (held_row_id == 0)
		{
			return;
		}
		for (const panel_item& item : items)
		{
			if (item.row_id == held_row_id)
			{
				render_item_tooltip(target, ctx, tip, item, true);
				return;
			}
		}
	}

} // namespace hb::client
