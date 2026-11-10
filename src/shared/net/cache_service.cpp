#include "shared/net/cache_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/affix.h"
#include "shared/game/animation_table.h"
#include "shared/game/appearance.h"
#include "shared/game/attack_reach.h"
#include "shared/game/damage.h"
#include "shared/game/dialogue.h"
#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/localization.h"
#include "shared/game/object_footprint.h"
#include "shared/game/profession.h"
#include "shared/game/shop.h"
#include "shared/game/spell.h"
#include "shared/game/spell_magnitude.h"
#include "shared/net/cache_catalog_columns.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::shared::net
{

	// rebuild_all's loaders and projections: free functions over rows, which the self-tests drive directly.
	namespace
	{

		using hb::shared::db::cell_int;
		using hb::shared::db::cell_real;
		using hb::shared::db::cell_text;
		using hb::shared::db::live_row;
		using hb::shared::db::row_set;
		using row_view = hb::shared::db::row_set::row_view;
		using outcome_column = spell_outcome_columns;
		using status_column = status_effect_columns;

		// Every catalog the cache carries is sorted by id, so the same rows always hash the same.
		struct by_id
		{
			template <typename row_type>
			[[nodiscard]] bool operator()(const row_type& a, const row_type& b) const
			{
				return a.id < b.id;
			}
		};

		// THE TOLERANT READERS OVER A ROW STILL BEING READ (cell_readers.h has the row_set ones): no column or a NULL
		// reads as zero or empty, and the text is a view of the driver's row - copy what outlives the visit.
		[[nodiscard]] std::int64_t cell_int(const live_row& record, std::optional<hb::shared::db::column_index> column)
		{
			if (!column)
			{
				return 0;
			}
			return record.int64(*column);
		}

		[[nodiscard]] std::string_view cell_text(const live_row& record, hb::shared::db::column_index column)
		{
			return record.text(column);
		}

		// whether a stored value fits the wire's u8
		[[nodiscard]] constexpr bool fits_u8(std::int64_t value)
		{
			return value >= 0 && value <= std::numeric_limits<std::uint8_t>::max();
		}

		// HB-0843: a unique_group_id as the wire's u16; NULL, or an id the CHECK should have kept out, travels as none
		[[nodiscard]] constexpr std::uint16_t wire_unique_group(std::int64_t group_id)
		{
			const bool fits = group_id > 0 && group_id <= hb::shared::game::unique_group_id_max;
			return static_cast<std::uint16_t>(fits ? group_id : 0);
		}

		// the per-locale localization slices (protocol.h's explicit list)
		[[nodiscard]] constexpr bool is_localized(cache_resource resource)
		{
			return is_localized_cache_resource(resource);
		}

		// the namespace a loc_* resource takes beside namespace_of's: loc_chat_command serves 'chatcmd' AND 'role'
		[[nodiscard]] std::string_view second_namespace_of(cache_resource resource)
		{
			switch (resource)
			{
			case cache_resource::loc_chat_command:
				return "role";
			case cache_resource::loc_mastery:
				return "mastery_bonus";
			case cache_resource::loc_creature:
				return hb::shared::game::localization::ns_creature_category; // HB-0862 W.6
			default:
				return {};
			}
		}

		// the loc_* resources that each name their namespace(s); loc_other serves every namespace none of them claims
		inline constexpr std::array claiming_resources = {
			cache_resource::loc_archetype, cache_resource::loc_item,    cache_resource::loc_effect,
			cache_resource::loc_map,       cache_resource::loc_creature, cache_resource::loc_dialogue,
			cache_resource::loc_spell,     cache_resource::loc_status,   cache_resource::loc_chat_command,
			cache_resource::loc_mastery,   cache_resource::loc_profession, cache_resource::loc_affix};
		// namespaces deliberately kept off the wire (none today)
		inline constexpr std::array<std::string_view, 0> unshipped_namespaces = {};

		[[nodiscard]] std::string_view namespace_of(cache_resource resource);

		[[nodiscard]] bool is_claimed_namespace(std::string_view name_space)
		{
			return std::ranges::any_of(claiming_resources, [name_space](cache_resource resource)
			                           { return namespace_of(resource) == name_space ||
			                                    second_namespace_of(resource) == name_space; }) ||
			       std::ranges::find(unshipped_namespaces, name_space) != unshipped_namespaces.end();
		}

		// the localization key NAMESPACE a loc_* resource serves (the segment before its keys' first '.'); empty for a
		// non-localized resource
		[[nodiscard]] std::string_view namespace_of(cache_resource resource)
		{
			switch (resource)
			{
			case cache_resource::loc_archetype:
				return "archetype";
			case cache_resource::loc_item:
				return "item";
			case cache_resource::loc_effect:
				return "effect";
			case cache_resource::loc_map:
				return "map";
			case cache_resource::loc_creature:
				return "creature";
			case cache_resource::loc_dialogue:
				return "dialogue";
			case cache_resource::loc_spell:
				return "spell";
			case cache_resource::loc_status:
				return "status_effect";
			case cache_resource::loc_chat_command:
				return "chatcmd";
			case cache_resource::loc_mastery:
				return "mastery";
			case cache_resource::loc_profession:
				return "profession";
			case cache_resource::loc_affix:
				return hb::shared::game::localization::ns_affix;
			case cache_resource::archetype_presets:
			default:
				return {};
			}
		}

		// one locale's localization rows, keyed by namespace (the key's segment before its first '.').
		using localization_by_namespace = std::unordered_map<std::string, std::vector<localization_row>>;

		// Files one row under its namespace; a key with no namespace (no dot, or a leading dot) is served by no slice.
		void group_localization_row(localization_by_namespace& grouped, std::string_view key, std::string_view text)
		{
			const std::size_t separator = key.find('.');
			if (separator == std::string_view::npos || separator == 0)
			{
				return;
			}
			localization_row row;
			row.key = key;
			row.text = text;
			grouped[std::string(key.substr(0, separator))].push_back(std::move(row));
		}

		// The rows one localized resource serves from a locale's grouped rows, sorted by key so the hash is stable:
		// its namespace and second namespace, or for loc_other every namespace no other slice claims.
		[[nodiscard]] std::vector<localization_row> slice_rows(const localization_by_namespace& grouped,
		                                                       cache_resource resource)
		{
			std::vector<localization_row> slice;
			const auto take = [&grouped, &slice](std::string_view name_space)
			{
				const auto found = grouped.find(std::string(name_space));
				if (found != grouped.end())
				{
					slice.insert(slice.end(), found->second.begin(), found->second.end());
				}
			};
			if (resource == cache_resource::loc_other)
			{
				for (const auto& [group_name, group_rows] : grouped)
				{
					if (!is_claimed_namespace(group_name))
					{
						take(group_name);
					}
				}
			}
			else
			{
				take(namespace_of(resource));
				if (!second_namespace_of(resource).empty())
				{
					take(second_namespace_of(resource));
				}
			}
			std::sort(slice.begin(), slice.end(),
			          [](const localization_row& a, const localization_row& b) { return a.key < b.key; });
			return slice;
		}

		// ONE READ of a locale's localization rows for every loc_* resource (db_off_tick P5; each resource used
		// to read all of them). Each namespace's rows are sorted by key, so the bytes and hash are stable.
		[[nodiscard]] localization_by_namespace load_localization(cache_catalog_reader& world,
		                                                          const std::string& locale, std::size_t& rows_read)
		{
			localization_by_namespace grouped;
			world.for_each("localization", column_list(localization_columns::names), {{"locale", locale}},
			               [&grouped, &rows_read](const live_row& record)
			{
				++rows_read;
				group_localization_row(grouped, cell_text(record, localization_columns::key),
				                       cell_text(record, localization_columns::text));
				return true;
			});
			for (auto& [name_space, rows] : grouped)
			{
				std::sort(rows.begin(), rows.end(),
				          [](const localization_row& a, const localization_row& b) { return a.key < b.key; });
			}
			return grouped;
		}

		// the creation archetype presets: each row stores only the points allocated per stat (0..4, HB-0644); they are
		// validated against the creation rules, the base is added, and the list is sorted by name for a stable hash. A
		// malformed row is logged and skipped. The name rides raw.
		[[nodiscard]] std::vector<archetype_preset> load_archetype_presets(cache_catalog_reader& world)
		{
			constexpr int base = character_stat_base;
			constexpr int stat_points_max = character_creation_stat_points_max;
			using columns = archetype_preset_columns;
			static_assert(columns::names.size() == columns::first_stat + character_stat_count,
			              "archetype_preset_columns holds the code and one column per stat");

			std::vector<archetype_preset> presets;
			world.for_each("archetype_presets", column_list(columns::names), {}, [&presets](const live_row& record)
			{
				archetype_preset preset;
				preset.name = cell_text(record, columns::code);

				int sum = 0;
				bool valid = !preset.name.empty();
				for (std::size_t i = 0; i < character_stat_count; ++i)
				{
					const int allocated = static_cast<int>(cell_int(record, columns::first_stat + i));
					if (allocated < 0 || allocated > stat_points_max)
					{
						valid = false;
					}
					preset.stats[i] = static_cast<std::uint16_t>(base + allocated);
					sum += allocated;
				}
				if (!valid || sum != character_creation_points)
				{
					log::warning("cache: archetype preset '{}' invalid (allocated {} != {}, or a stat outside 0..{}) - skipped",
					             preset.name, sum, character_creation_points, character_creation_stat_points_max);
					return true;
				}
				presets.push_back(std::move(preset));
				return true;
			});
			// sort by name BEFORE the cap, so the surviving subset (and its hash) does not depend on MySQL's row order
			std::sort(presets.begin(), presets.end(),
			          [](const archetype_preset& a, const archetype_preset& b) { return a.name < b.name; });
			if (presets.size() > max_archetype_presets)
			{
				presets.resize(max_archetype_presets);
			}
			return presets;
		}

		// the item_effects rows and the item DEFINITIONS the cache carries (HB-0388), each list sorted by id.
		// Server-authority columns (cooldowns, max_usage) are not projected.
		[[nodiscard]] item_catalog_cache load_items(cache_catalog_reader& world, const cache_build_options& options)
		{
			namespace game = hb::shared::game;
			using effect_columns = item_effect_columns;
			using columns = item_columns;
			static_assert(columns::first_effect_id + game::item_effect_slot_count - 1 ==
			                  position_of(columns::names, "effect_id4"),
			              "item_columns holds the four effect slots consecutively");

			item_catalog_cache catalog;
			world.for_each("item_effects", column_list(effect_columns::names), {}, [&catalog](const live_row& record)
			{
				item_effect_cache_row row;
				row.id = static_cast<std::uint16_t>(cell_int(record, effect_columns::id));
				row.kind = static_cast<std::uint8_t>(cell_int(record, effect_columns::kind));
				row.trigger = static_cast<std::uint8_t>(cell_int(record, effect_columns::trigger_type));
				// HB-0665: the named columns fold back into the same wire pair, so the client is unchanged.
				const auto named_int = [&record](hb::shared::db::column_index column)
				{ return static_cast<int>(cell_int(record, column)); };
				const game::effect_named_values named{.spell_id = named_int(effect_columns::spell_id),
				                                      .pet_id = named_int(effect_columns::pet_id),
				                                      .pet_tier = named_int(effect_columns::pet_tier),
				                                      .gameobject_id = named_int(effect_columns::gameobject_id),
				                                      .color_id = named_int(effect_columns::color_id),
				                                      .lifetime_seconds = named_int(effect_columns::lifetime_seconds),
				                                      .status_effect_id = named_int(effect_columns::status_effect_id),
				                                      .recipe_id = named_int(effect_columns::recipe_id)};
				const auto [wire_min, wire_max] = game::effect_wire_values(
					row.kind, named, named_int(effect_columns::value_min), named_int(effect_columns::value_max));
				row.value_min = wire_min;
				row.value_max = wire_max;
				// HB-0840 F.9: what a poison_on_hit tooltip quotes; proc_chance in ten-thousandths, as the server rolls it
				row.proc_chance = static_cast<std::uint16_t>(
					game::affix_roll_chance_ticks(record.real(effect_columns::proc_chance)));
				row.lifetime_seconds = static_cast<std::int32_t>(named.lifetime_seconds);
				row.status_effect_id = static_cast<std::uint16_t>(named.status_effect_id);
				// HB-0857 W.3: an ability's wait (CHECK >= 0) and kind 41's category; out-of-range reads as 0. Other
				// rows' use cooldowns stay server-only, so only an on_equipped_use row carries one.
				const bool ability_row = row.trigger == static_cast<std::uint8_t>(game::effect_trigger::on_equipped_use);
				const std::int64_t cooldown = ability_row ? cell_int(record, effect_columns::cooldown_ms) : 0;
				row.cooldown_ms = static_cast<std::uint32_t>(
					std::clamp<std::int64_t>(cooldown, 0, std::numeric_limits<std::uint32_t>::max()));
				const std::int64_t category = cell_int(record, effect_columns::creature_category_id);
				const bool category_fits = category > 0 && category <= std::numeric_limits<std::uint16_t>::max();
				row.creature_category_id = static_cast<std::uint16_t>(category_fits ? category : 0);
				row.unique_group_id = wire_unique_group(cell_int(record, effect_columns::unique_group_id)); // HB-0843
				catalog.effects.push_back(row);
				return true;
			});

			// HB-0840 D12: each effect as the durability rule reads it, so a row's max_durability is a plain copy's
			std::unordered_map<int, game::carried_effect> carried_by_id;
			for (const item_effect_cache_row& effect : catalog.effects)
			{
				carried_by_id.emplace(effect.id, game::carried_effect{.kind = effect.kind, .value = effect.value_min});
			}
			bool mastery_range_warned = false; // one warning per load, however many rows are out of range
			bool binding_range_warned = false; // HB-0502, likewise once per load
			world.for_each("items", column_list(columns::names), {},
			               [&catalog, &mastery_range_warned, &binding_range_warned, &options,
			                &carried_by_id](const live_row& record)
			{
				item_cache_row row;
				row.id = static_cast<std::uint16_t>(cell_int(record, columns::id));
				row.item_name = cell_text(record, columns::item_name);
				row.display_id = static_cast<std::uint16_t>(cell_int(record, columns::display_id));
				row.equip_position = static_cast<std::uint16_t>(cell_int(record, columns::equip_position));
				row.material_type = static_cast<std::uint16_t>(cell_int(record, columns::material_type));
				row.item_type = static_cast<std::uint16_t>(cell_int(record, columns::item_type));
				row.item_sub_type = static_cast<std::uint16_t>(cell_int(record, columns::item_sub_type));
				for (std::size_t slot = 0; slot < game::item_effect_slot_count; ++slot)
				{
					// NULL or 0 reads as an empty slot
					row.effect_ids[slot] = static_cast<std::uint16_t>(cell_int(record, columns::first_effect_id + slot));
				}
				row.max_stack = static_cast<std::int16_t>(cell_int(record, columns::max_stack));
				row.damage_min = static_cast<std::uint16_t>(cell_int(record, columns::damage_min));
				row.damage_max = static_cast<std::uint16_t>(cell_int(record, columns::damage_max));
				row.defense = static_cast<std::uint16_t>(cell_int(record, columns::defense));
				row.sex_restriction = static_cast<std::uint8_t>(cell_int(record, columns::sex_restriction));
				// HB-0516: the after-tax unit value, what a shop actually pays; the rate itself never travels.
				// HB-0516 / HB-0521: the after-tax unit payout at the default buy rate; the rate itself never travels.
				row.sell_price = static_cast<std::int32_t>(hb::shared::game::after_city_tax(
					static_cast<int>(cell_int(record, columns::value)), options.city_tax_percent));
				row.is_sellable = cell_int(record, columns::is_sellable) != 0 ? 1 : 0;
				// HB-0840 D12: raised by the type's own durability_percent slots, as the server mints the copy
				std::vector<game::carried_effect> carried;
				for (const std::uint16_t effect_id : row.effect_ids)
				{
					if (const auto found = carried_by_id.find(effect_id); found != carried_by_id.end())
					{
						carried.push_back(found->second);
					}
				}
				const int authored_max =
					static_cast<int>(std::max<std::int64_t>(0, cell_int(record, columns::max_durability)));
				row.max_durability = static_cast<std::uint16_t>(game::copy_max_durability(authored_max, carried));
				row.ammo_sub_type = static_cast<std::uint8_t>(cell_int(record, columns::ammo_sub_type));
				row.color_id = static_cast<std::uint16_t>(cell_int(record, columns::color_id));
				row.faction_restriction = static_cast<std::uint8_t>(cell_int(record, columns::faction_restriction));
				// HB-0493: -1 (mastery_not_applicable) is a real value, hence signed; masteries ids fit i8 (0..15 today).
				// Outside -1..127 is never clamped (it would name the wrong mastery): it travels as not applicable.
				const std::int64_t mastery_id = cell_int(record, columns::mastery_id);
				const bool mastery_fits =
					mastery_id >= mastery_not_applicable && mastery_id <= std::numeric_limits<std::int8_t>::max();
				if (!mastery_fits && !mastery_range_warned)
				{
					log::warning("cache: item {} names mastery_id {}, outside the wire's -1..127 - sent as not applicable",
					             row.id, mastery_id);
					mastery_range_warned = true;
				}
				row.mastery_id = static_cast<std::int8_t>(mastery_fits ? mastery_id : mastery_not_applicable);
				// HB-0502: an unknown bind travels as none (the server still enforces it). HB-0843: the two retired
				// uniqueness bytes stay 0; the group id replaces them.
				const std::int64_t bind = cell_int(record, columns::bind_type);
				const bool bind_known = bind >= static_cast<std::int64_t>(game::item_bind::none) &&
				                        bind <= static_cast<std::int64_t>(game::item_bind::account_bound);
				if (!bind_known && !binding_range_warned)
				{
					log::warning("cache: item {} has bind_type {}, outside the wire's range - sent as none", row.id, bind);
					binding_range_warned = true;
				}
				row.unique_group_id = wire_unique_group(cell_int(record, columns::unique_group_id));
				row.bind_type = static_cast<std::uint8_t>(bind_known ? bind : static_cast<std::int64_t>(game::item_bind::none));
				row.is_dyable = cell_int(record, columns::is_dyable) != 0 ? 1 : 0; // HB-0597
				// HB-0750: NULL reads 0 (none); the boot refuses an id professions lacks, so only a corrupt row is outside
				// the wire's u16, and it travels as none rather than naming another profession
				const std::int64_t profession_id = cell_int(record, columns::profession_id);
				const bool profession_fits =
					profession_id > 0 && profession_id <= std::numeric_limits<std::uint16_t>::max();
				row.profession_id = static_cast<std::uint16_t>(profession_fits ? profession_id : 0);
				// HB-0770 RULE (mirrors item_service): defense counts only on a piece with a hit location (an armor slot or
				// a shield); zero it anywhere else (a cape, a ring) so the client never shows a defense the item lacks.
				if (!game::hit_location_of(static_cast<game::equip_position>(row.equip_position), row.item_sub_type)
				         .has_value())
				{
					row.defense = 0;
				}
				// HB-0770 (mirrors item_service): block chance counts on a shield only, so no other item shows one
				if (row.item_sub_type == static_cast<std::uint16_t>(game::item_sub_type::shield))
				{
					row.block_chance = static_cast<std::uint8_t>(std::clamp<std::int64_t>(
						cell_int(record, columns::block_chance), 0, hb::shared::game::percent_whole));
				}
				// HB-0775: the schema's CHECKs hold each within 0..200; a u8 on the wire, clamped against a corrupt row
				const auto requirement = [&record](hb::shared::db::column_index column)
				{
					constexpr std::int64_t wire_max = std::numeric_limits<std::uint8_t>::max();
					return static_cast<std::uint8_t>(std::clamp<std::int64_t>(cell_int(record, column), 0, wire_max));
				};
				row.required_level = requirement(columns::required_level);
				row.required_str = requirement(columns::required_str);
				row.required_dex = requirement(columns::required_dex);
				row.required_spi = requirement(columns::required_spi);
				row.required_agi = requirement(columns::required_agi);
				row.required_vit = requirement(columns::required_vit);
				row.required_int = requirement(columns::required_int);
				row.required_mag = requirement(columns::required_mag);
				// HB-0840 G.6: the dice count the server rolls with (CHECK >= 1; a u8 on the wire)
				row.damage_dice = static_cast<std::uint8_t>(std::clamp<std::int64_t>(
					cell_int(record, columns::damage_dice), hb::shared::game::single_damage_die,
					std::numeric_limits<std::uint8_t>::max()));
				// HB-0858 W.4: a glow id 0..item_glow_id_max; anything else travels as none (item_service logs it)
				const std::int64_t glow = cell_int(record, columns::glow);
				const bool glow_known = glow >= 0 && glow <= static_cast<std::int64_t>(game::item_glow_id_max);
				row.glow = static_cast<std::uint8_t>(glow_known ? glow : 0);
				catalog.items.push_back(std::move(row));
				return true;
			});
			// the item SETS (HB-0465): definitions, then the tall membership rows folded onto them
			using set_columns = item_set_definition_columns;
			world.for_each("item_set_definitions", column_list(set_columns::names), {}, [&catalog](const live_row& record)
			{
				item_set_cache_row row;
				row.id = static_cast<std::uint16_t>(cell_int(record, set_columns::id));
				row.set_name = cell_text(record, set_columns::set_name);
				row.pieces_required = static_cast<std::uint8_t>(cell_int(record, set_columns::pieces_required));
				row.physical_damage_bonus_pct =
					static_cast<std::uint8_t>(cell_int(record, set_columns::physical_damage_bonus_pct));
				row.magic_damage_bonus_pct = static_cast<std::uint8_t>(cell_int(record, set_columns::magic_damage_bonus_pct));
				row.bonus_kind = static_cast<std::uint8_t>(cell_int(record, set_columns::bonus_kind));
				catalog.sets.push_back(std::move(row));
				return true;
			});
			std::sort(catalog.sets.begin(), catalog.sets.end(), by_id{});
			using member_columns = item_set_member_columns;
			world.for_each("item_sets", column_list(member_columns::names), {}, [&catalog](const live_row& record)
			{
				const auto set_id = static_cast<std::uint16_t>(cell_int(record, member_columns::set_id));
				const auto found = std::lower_bound(catalog.sets.begin(), catalog.sets.end(), set_id,
				                                    [](const item_set_cache_row& set, std::uint16_t id) { return set.id < id; });
				if (found != catalog.sets.end() && found->id == set_id)
				{
					found->item_ids.push_back(static_cast<std::uint16_t>(cell_int(record, member_columns::item_id)));
				}
				return true;
			});
			for (item_set_cache_row& set : catalog.sets)
			{
				std::sort(set.item_ids.begin(), set.item_ids.end());
			}
			// HB-0843: the uniqueness groups; a row the CHECKs should have kept out of the wire's ranges is left out
			using group_columns = unique_group_columns;
			world.for_each("unique_groups", column_list(group_columns::names), {}, [&catalog](const live_row& record)
			{
				const std::int64_t id = cell_int(record, group_columns::id);
				const std::int64_t scope = cell_int(record, group_columns::scope);
				const std::int64_t max_count = cell_int(record, group_columns::max_count);
				const bool scope_known = scope >= static_cast<std::int64_t>(game::unique_scope_first) &&
				                         scope <= static_cast<std::int64_t>(game::unique_scope_last);
				if (wire_unique_group(id) == 0 || !scope_known || max_count < game::unique_group_max_count_min ||
				    max_count > game::unique_group_max_count_max)
				{
					log::warning("cache: unique group {} is outside the wire's ranges - left out", id);
					return true;
				}
				unique_group_cache_row row;
				row.id = static_cast<std::uint16_t>(id);
				row.internal_name = std::string(cell_text(record, group_columns::internal_name));
				row.scope = static_cast<std::uint8_t>(scope);
				row.max_count = static_cast<std::uint8_t>(max_count);
				catalog.unique_groups.push_back(std::move(row));
				return true;
			});
			std::sort(catalog.unique_groups.begin(), catalog.unique_groups.end(), by_id{});
			std::sort(catalog.effects.begin(), catalog.effects.end(), by_id{});
			std::sort(catalog.items.begin(), catalog.items.end(), by_id{});
			return catalog;
		}

		// the creature TEMPLATES the client cache carries (template id -> art display_id + internal name). Sorted by
		// id for a stable hash. Gameplay stats (hp/damage/aggro/...) are server-only and not projected.
		[[nodiscard]] std::vector<creature_cache_row> load_creatures(cache_catalog_reader& world)
		{
			std::vector<creature_cache_row> rows;
			using columns = creature_columns;
			world.for_each("creatures", column_list(columns::names), {}, [&rows](const live_row& record)
			{
				creature_cache_row row;
				row.id = static_cast<std::uint16_t>(cell_int(record, columns::id));
				row.display_id = static_cast<std::uint16_t>(cell_int(record, columns::display_id));
				row.internal_name = cell_text(record, columns::internal_name);
				row.walk_ms = static_cast<std::uint16_t>(cell_int(record, columns::walk_ms));
				rows.push_back(std::move(row));
				return true;
			});
			std::sort(rows.begin(), rows.end(), by_id{});
			return rows;
		}

		// HB-0862 W.6: the creature categories (id + internal name; membership stays server-only), sorted by id. An id
		// past the wire's u16 is left out.
		[[nodiscard]] std::vector<creature_category_cache_row> load_creature_categories(cache_catalog_reader& world)
		{
			std::vector<creature_category_cache_row> rows;
			using columns = creature_category_columns;
			world.for_each("creature_categories", column_list(columns::names), {}, [&rows](const live_row& record)
			{
				const std::int64_t id = cell_int(record, columns::id);
				if (id <= 0 || id > std::numeric_limits<std::uint16_t>::max())
				{
					log::warning("cache: creature category {} does not fit the wire's u16 - left out", id);
					return true;
				}
				creature_category_cache_row row;
				row.id = static_cast<std::uint16_t>(id);
				row.internal_name = std::string(cell_text(record, columns::internal_name));
				rows.push_back(std::move(row));
				return true;
			});
			std::sort(rows.begin(), rows.end(), by_id{});
			return rows;
		}

		// HB-0840: the affix catalog - the attributes (#2), then the affixes, each naming its attribute and effects
		// (F.9, G.8) - each sorted by id. A value past its wire width is left out (the world server refuses it too).
		[[nodiscard]] affix_catalog_cache load_affixes(cache_catalog_reader& world)
		{
			namespace game = hb::shared::game;
			affix_catalog_cache catalog;
			const auto fits = [](std::int64_t value, std::int64_t low, std::int64_t high)
			{ return value >= low && value <= high; };
			using attribute_columns = affix_attribute_columns;
			world.for_each("affix_attributes", column_list(attribute_columns::names), {},
			               [&catalog, &fits](const live_row& record)
			{
				const std::int64_t id = cell_int(record, attribute_columns::id);
				const std::int64_t color = cell_int(record, attribute_columns::color_id);
				if (!fits(id, 1, game::affix_id_max) || !fits(color, 0, game::affix_id_max))
				{
					log::warning("cache: affix attribute {} does not fit the attribute row's u16s - left out", id);
					return true;
				}
				affix_attribute_cache_row row;
				row.id = static_cast<std::uint16_t>(id);
				row.internal_name = std::string(cell_text(record, attribute_columns::internal_name));
				row.affix_kind = static_cast<std::uint8_t>(cell_int(record, attribute_columns::affix_kind));
				row.item_classes = static_cast<std::uint8_t>(cell_int(record, attribute_columns::item_classes));
				row.color_id = static_cast<std::uint16_t>(color);
				catalog.attributes.push_back(std::move(row));
				return true;
			});
			using columns = affix_columns;
			world.for_each("affixes", column_list(columns::names), {}, [&catalog, &fits](const live_row& record)
			{
				const std::int64_t id = cell_int(record, columns::id);
				const std::int64_t attribute_id = cell_int(record, columns::attribute_id);
				const std::int64_t version = cell_int(record, columns::version);
				if (!fits(id, 1, game::affix_id_max) || !fits(attribute_id, 1, game::affix_id_max) ||
				    !fits(version, game::affix_version_first, game::affix_version_max))
				{
					log::warning("cache: affix {} does not fit the affixes row's u16 / u8 - left out", id);
					return true;
				}
				affix_cache_row row;
				row.id = static_cast<std::uint16_t>(id);
				row.internal_name = std::string(cell_text(record, columns::internal_name));
				row.attribute_id = static_cast<std::uint16_t>(attribute_id);
				row.version = static_cast<std::uint8_t>(version);
				for (std::size_t slot = 0; slot < row.effect_ids.size(); ++slot)
				{
					// NULL reads 0: an empty slot (G.8)
					row.effect_ids[slot] = static_cast<std::uint16_t>(cell_int(record, columns::first_effect_id + slot));
				}
				row.unique_group_id = wire_unique_group(cell_int(record, columns::unique_group_id)); // HB-0843
				catalog.affixes.push_back(std::move(row));
				return true;
			});
			std::ranges::sort(catalog.attributes, {}, &affix_attribute_cache_row::id);
			std::ranges::sort(catalog.affixes, {}, &affix_cache_row::id);
			return catalog;
		}

		// HB-0794: every map's id and raw internal name (the loc_map key), sorted by id for a stable hash. A row whose
		// id or name does not fit the wire is left out, never truncated.
		[[nodiscard]] std::vector<map_roster_cache_row> load_map_roster(cache_catalog_reader& world)
		{
			std::vector<map_roster_cache_row> rows;
			using columns = map_roster_columns;
			world.for_each("maps", column_list(columns::names), {}, [&rows](const live_row& record)
			{
				const std::int64_t id = cell_int(record, columns::id);
				std::string name(cell_text(record, columns::internal_name));
				if (id < 0 || id > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()) ||
				    name.size() > map_name_size)
				{
					log::warning("cache: map {} ('{}') does not fit the map roster's row - left out", id, name);
					return true;
				}
				rows.push_back({.map_id = static_cast<std::uint32_t>(id), .map_name = std::move(name)});
				return true;
			});
			std::ranges::sort(rows, {}, &map_roster_cache_row::map_id);
			return rows;
		}

		// The blocked tiles of each object type (HB-0321), types sorted by id and tiles by (dy, dx) for a stable hash. A
		// type with an offset outside the wire's i8 is left out whole, never truncated; the world server refuses to boot
		// on one, so this is unreachable while it runs.
		[[nodiscard]] std::vector<object_footprint_cache_row> load_object_footprints(cache_catalog_reader& world)
		{
			namespace game = hb::shared::game;
			using columns = gameobject_footprint_columns;
			std::map<std::int64_t, std::vector<game::footprint_offset>> tiles_by_type;
			std::vector<std::int64_t> refused_types;
			world.for_each("gameobject_footprints", column_list(columns::names), {},
			               [&tiles_by_type, &refused_types](const live_row& record)
			{
				const std::int64_t gameobject_id = cell_int(record, columns::gameobject_id);
				const std::int64_t dx = cell_int(record, columns::dx);
				const std::int64_t dy = cell_int(record, columns::dy);
				if (gameobject_id <= 0 || gameobject_id > std::numeric_limits<std::uint32_t>::max() ||
				    !game::is_valid_footprint_offset(dx) || !game::is_valid_footprint_offset(dy))
				{
					refused_types.push_back(gameobject_id);
					return true;
				}
				tiles_by_type[gameobject_id].push_back(
					game::footprint_offset{.dx = static_cast<std::int8_t>(dx), .dy = static_cast<std::int8_t>(dy)});
				return true;
			});
			for (const std::int64_t refused : refused_types)
			{
				tiles_by_type.erase(refused);
			}
			// HB-0655: a flagged type is listed even with no tile, so the flag reaches the client
			std::set<std::int64_t> flagged_types;
			world.for_each("gameobjects", column_list(gameobject_type_columns::names), {},
			               [&flagged_types](const live_row& record)
			{
				if (cell_int(record, gameobject_type_columns::no_see_through) != 0)
				{
					flagged_types.insert(cell_int(record, gameobject_type_columns::id));
				}
				return true;
			});
			for (const std::int64_t flagged : flagged_types)
			{
				if (flagged > 0 && flagged <= std::numeric_limits<std::uint32_t>::max())
				{
					tiles_by_type.try_emplace(flagged);
				}
			}
			std::vector<object_footprint_cache_row> rows;
			rows.reserve(tiles_by_type.size());
			for (auto& [gameobject_id, tiles] : tiles_by_type)
			{
				std::ranges::sort(tiles, game::footprint_offset_before);
				const auto [first_duplicate, end] = std::ranges::unique(tiles);
				tiles.erase(first_duplicate, end);
				object_footprint_cache_row row;
				row.gameobject_id = static_cast<std::uint32_t>(gameobject_id);
				row.tiles = std::move(tiles);
				row.no_see_through = flagged_types.contains(gameobject_id) ? 1 : 0;
				rows.push_back(std::move(row));
			}
			return rows; // std::map iterates by id, so the rows are already sorted
		}

		// the NPC dialogue structure (offerings, greetings, talk nodes, choices) as one snapshot, each list sorted by id
		// for a stable hash; the display text is the loc_dialogue slice
		[[nodiscard]] npc_dialogue_cache load_npc_dialogue(cache_catalog_reader& world)
		{
			npc_dialogue_cache data;
			using offering = npc_offering_columns;
			world.for_each("npc_offerings", column_list(offering::names), {}, [&data](const live_row& record)
			{
				npc_offering_row row;
				row.id = static_cast<std::uint32_t>(cell_int(record, offering::id));
				row.creature_id = static_cast<std::uint16_t>(cell_int(record, offering::creature_id));
				row.kind = static_cast<std::uint8_t>(cell_int(record, offering::kind));
				// the wire's ref_id is the one typed key matching `kind`, which keeps the blob byte-identical to the old single
				// ref_id column
				std::optional<hb::shared::db::column_index> column;
				switch (static_cast<hb::shared::game::offering_kind>(row.kind))
				{
				case hb::shared::game::offering_kind::talk:
					column = offering::talk_node_id;
					break;
				case hb::shared::game::offering_kind::shop:
					column = offering::shop_id;
					break;
				case hb::shared::game::offering_kind::spell_shop:
					column = offering::spell_shop_id;
					break;
				case hb::shared::game::offering_kind::profession_trainer:
					column = offering::profession_id;
					break;
				default:
					break; // quest / repair / citizenship / engagement / path_choice: no typed key, so the wire says 0
				}
				row.ref_id = static_cast<std::uint32_t>(cell_int(record, column)); // no column or NULL -> 0
				row.sort_order = static_cast<std::uint16_t>(cell_int(record, offering::sort_order));
				data.offerings.push_back(row);
				return true;
			});
			using greeting = npc_greeting_columns;
			world.for_each("npc_greetings", column_list(greeting::names), {}, [&data](const live_row& record)
			{
				npc_greeting_row row;
				row.id = static_cast<std::uint32_t>(cell_int(record, greeting::id));
				row.creature_id = static_cast<std::uint16_t>(cell_int(record, greeting::creature_id));
				row.internal_name = cell_text(record, greeting::internal_name);
				data.greetings.push_back(std::move(row));
				return true;
			});
			using node = npc_talk_node_columns;
			world.for_each("npc_talk_nodes", column_list(node::names), {}, [&data](const live_row& record)
			{
				npc_talk_node_row row;
				row.id = static_cast<std::uint32_t>(cell_int(record, node::id));
				row.internal_name = cell_text(record, node::internal_name);
				data.nodes.push_back(std::move(row));
				return true;
			});
			using choice = npc_talk_choice_columns;
			world.for_each("npc_talk_choices", column_list(choice::names), {}, [&data](const live_row& record)
			{
				npc_talk_choice_row row;
				row.id = static_cast<std::uint32_t>(cell_int(record, choice::id));
				row.node_id = static_cast<std::uint32_t>(cell_int(record, choice::node_id));
				row.internal_name = cell_text(record, choice::internal_name);
				row.action = static_cast<std::uint8_t>(cell_int(record, choice::action));
				row.next_node_id = static_cast<std::uint32_t>(cell_int(record, choice::next_node_id)); // NULL reads as 0
				row.sort_order = static_cast<std::uint16_t>(cell_int(record, choice::sort_order));
				data.choices.push_back(std::move(row));
				return true;
			});
			std::sort(data.offerings.begin(), data.offerings.end(), by_id{});
			std::sort(data.greetings.begin(), data.greetings.end(), by_id{});
			std::sort(data.nodes.begin(), data.nodes.end(), by_id{});
			std::sort(data.choices.begin(), data.choices.end(), by_id{});
			return data;
		}

		// IS THIS AN OUTCOME KIND WHOSE MAGNITUDE A TOOLTIP MAY QUOTE? Four kinds share one band; place_field stays out,
		// since a field's numbers are its payload's, per tick.
		[[nodiscard]] constexpr bool quotable_magnitude(hb::shared::game::outcome_kind kind)
		{
			namespace game = hb::shared::game;
			return kind == game::outcome_kind::damage || kind == game::outcome_kind::heal ||
			       kind == game::outcome_kind::restore_pool || kind == game::outcome_kind::drain_pool;
		}

		// status id -> its default_tick_ms: the half of "does this status tick" that a row does not carry. spell_service
		// loads the same column into status_effect_definition::default_tick_ms, which both resolvers fall back to.
		using status_tick_lookup = std::unordered_map<int, int>;

		// ONE ROW'S MAGNITUDE AS AUTHORED: the six columns the server's roll reads, unclamped, as spell_service loads them
		[[nodiscard]] hb::shared::game::magnitude_band band_of_record(const row_view record)
		{
			hb::shared::game::magnitude_band band;
			band.magnitude_min = static_cast<int>(cell_int(record, outcome_column::magnitude_min));
			band.magnitude_max = static_cast<int>(cell_int(record, outcome_column::magnitude_max));
			band.magnitude_bonus = static_cast<int>(cell_int(record, outcome_column::magnitude_bonus));
			band.scale_stat = static_cast<hb::shared::game::stat_code>(cell_int(record, outcome_column::scale_stat));
			band.scale_floor = static_cast<int>(cell_int(record, outcome_column::scale_floor));
			band.scale_percent_per = cell_real(record, outcome_column::scale_percent_per);
			return band;
		}

		// THE PER-TICK BAND an apply_status row lets a tooltip quote: zero unless the status is catalogued, the row
		// authors a magnitude_max above 0, and the status really ticks (row tick_ms, else default_tick_ms).
		[[nodiscard]] hb::shared::game::magnitude_band rider_tick_band(const row_view record,
		                                                               const status_tick_lookup& status_ticks)
		{
			const auto status = status_ticks.find(static_cast<int>(cell_int(record, outcome_column::status_effect_id)));
			if (status == status_ticks.end() || cell_int(record, outcome_column::magnitude_max) <= 0)
			{
				return {};
			}
			const int row_tick_ms = static_cast<int>(cell_int(record, outcome_column::tick_ms));
			const int tick_ms = row_tick_ms > 0 ? row_tick_ms : status->second;
			if (tick_ms <= 0)
			{
				return {};
			}
			return band_of_record(record);
		}

		// WALK ONE OUTCOME SET, ordered by `ordinal`: first-wins across all four magnitude kinds, so the author picks
		// by ordering rows.
		[[nodiscard]] spell_tooltip_numbers scan_outcome_set(const std::vector<row_view>& records,
		                                                     const status_tick_lookup& status_ticks)
		{
			namespace game = hb::shared::game;

			std::vector<row_view> ordered = records;
			std::sort(ordered.begin(), ordered.end(),
			          [](const row_view a, const row_view b)
			          { return cell_int(a, outcome_column::ordinal) < cell_int(b, outcome_column::ordinal); });

			spell_tooltip_numbers numbers;
			for (const row_view record : ordered)
			{
				const auto kind = static_cast<game::outcome_kind>(cell_int(record, outcome_column::kind));
				if (quotable_magnitude(kind) && !numbers.has_magnitude)
				{
					numbers.magnitude = band_of_record(record);
					numbers.has_magnitude = true;
				}
				else if (kind == game::outcome_kind::apply_status && !numbers.has_status)
				{
					numbers.status_ms = static_cast<std::int32_t>(cell_int(record, outcome_column::duration_ms));
					numbers.status_tick = rider_tick_band(record, status_ticks);
					numbers.has_status = true;
				}
				else if (kind == game::outcome_kind::place_field && !numbers.has_field)
				{
					// the field's LIFETIME is on this row, never the spell, and is not the apply_status duration above
					numbers.field_duration_ms = static_cast<std::int32_t>(cell_int(record, outcome_column::duration_ms));
					numbers.field_payload_set_id = static_cast<int>(cell_int(record, outcome_column::field_outcome_set_id));
					numbers.has_field = true;
				}
			}
			return numbers;
		}

		// EVERY SET'S TOOLTIP NUMBERS, the field payload hop followed. Two passes, since a payload set may be walked
		// after the set naming it.
		[[nodiscard]] std::unordered_map<int, spell_tooltip_numbers> project_spell_tooltips(
			const std::map<int, std::vector<row_view>>& by_set, const status_tick_lookup& status_ticks)
		{
			std::unordered_map<int, spell_tooltip_numbers> tooltips;
			tooltips.reserve(by_set.size());
			for (const auto& [set_id, records] : by_set)
			{
				tooltips.emplace(set_id, scan_outcome_set(records, status_ticks));
			}
			// pass two reads only what pass one wrote, so the copy cannot chain through a second field
			for (auto& [set_id, numbers] : tooltips)
			{
				if (!numbers.has_field || numbers.field_payload_set_id == 0)
				{
					continue;
				}
				const auto payload = tooltips.find(numbers.field_payload_set_id);
				if (payload == tooltips.end())
				{
					continue; // a dangling reference; the boot validator warns about it and drops the row
				}
				numbers.field_magnitude = payload->second.magnitude;
				numbers.field_status_ms = payload->second.status_ms;
				numbers.field_status_tick = payload->second.status_tick;
			}
			return tooltips;
		}

		// THE DAMAGE-TYPE MODEL'S TWO PROJECTIONS (legacy world 0112; spells.md 4.73b): derived with the same shared walk
		// spell_service uses, and silent, since these loaders re-run on every recheck.

		// hb_world `aspects` as code -> parent (0 = a root). Empty on a database without the table.
		[[nodiscard]] std::unordered_map<int, int> load_aspect_parents(cache_catalog_reader& world)
		{
			std::unordered_map<int, int> parents;
			world.for_each("aspects", column_list(aspect_columns::names), {}, [&parents](const live_row& record)
			{
				const int id = static_cast<int>(cell_int(record, aspect_columns::id));
				if (id > static_cast<int>(hb::shared::game::damage_type::none))
				{
					parents.emplace(id, static_cast<int>(cell_int(record, aspect_columns::parent_id)));
				}
				return true;
			});
			return parents;
		}

		// the parent-lookup shape hb::shared::game::aspect_closure_of and damage_model_seeded ask for
		[[nodiscard]] auto parent_lookup_over(const std::unordered_map<int, int>& parents)
		{
			return [&parents](int type_code) -> std::optional<int>
			{
				const auto found = parents.find(type_code);
				return found != parents.end() ? std::optional<int>(found->second) : std::nullopt;
			};
		}

		// WHAT ONE SPELL DISPLAYS AS, from its declared types (pure, for the self-test): on a seeded forest the display
		// element of their closures, below 0112 the legacy `spells.element` column.
		[[nodiscard]] std::uint16_t project_spell_element(const std::unordered_map<int, int>& parents,
		                                                  const std::vector<int>& declared, std::int64_t legacy_element)
		{
			namespace game = hb::shared::game;

			const auto parent_of = parent_lookup_over(parents);
			if (!game::damage_model_seeded(parent_of))
			{
				return static_cast<std::uint16_t>(legacy_element);
			}
			game::aspect_set carried;
			for (const int type_code : declared)
			{
				const game::aspect_set closure = game::aspect_closure_of(type_code, parent_of);
				if (game::is_elemental_pass(closure))
				{
					carried.add_all(closure);
				}
			}
			return static_cast<std::uint16_t>(game::display_element_of(carried));
		}

		// WHICH status_effect_damage_modifiers ROW IS "MAGIC PROTECTION": the `elemental` row on a seeded forest,
		// where 0112 keys the ward, and the `magic` row below it, where 0080 put it. PURE, for the same reason.
		[[nodiscard]] hb::shared::game::damage_type magic_protection_type(const std::unordered_map<int, int>& parents)
		{
			namespace game = hb::shared::game;

			return game::damage_model_seeded(parent_lookup_over(parents)) ? game::damage_type::elemental
			                                                              : game::damage_type::magic;
		}

		// the SPELL definitions the cache carries (spells.md 4.32): tooltip bands resolved from the outcome set at build
		// time (4.74), and area_*_tiles as the client's preview, never spell_outcomes.radius. Sorted by id.
		[[nodiscard]] std::vector<spell_cache_row> load_spells(cache_catalog_reader& world)
		{
			// the widest duration the u16 tooltip status fields carry; a longer one is clamped, never wrapped
			constexpr std::int32_t tooltip_status_ms_max = 0xffff;

			// named columns, read by position (the schema is built from the model); each set holds views into `outcomes`,
			// so this one read stays a row_set (all numbers, and the rows are sorted and walked twice)
			const row_set outcomes = world.select("spell_outcomes", column_list(outcome_column::names), {});
			std::map<int, std::vector<row_view>> by_set;
			for (const row_view record : outcomes)
			{
				by_set[static_cast<int>(cell_int(record, outcome_column::set_id))].push_back(record);
			}
			// WHICH STATUSES TICK, for the rider bands (rider_tick_band).
			status_tick_lookup status_ticks;
			world.for_each("status_effects", column_list(status_tick_columns::names), {},
			               [&status_ticks](const live_row& record)
			{
				status_ticks.emplace(static_cast<int>(cell_int(record, status_tick_columns::id)),
				                     static_cast<int>(cell_int(record, status_tick_columns::default_tick_ms)));
				return true;
			});
			const std::unordered_map<int, spell_tooltip_numbers> tooltips = project_spell_tooltips(by_set, status_ticks);

			// THE FOREST AND EVERY SPELL'S DECLARED TYPES, for the displayed element (project_spell_element). Read once
			// per rebuild beside the outcome rows, never per spell.
			const std::unordered_map<int, int> aspect_parents = load_aspect_parents(world);
			std::unordered_map<int, std::vector<int>> declared_by_spell;
			world.for_each("spell_aspects", column_list(spell_aspect_columns::names), {},
			               [&declared_by_spell](const live_row& record)
			{
				declared_by_spell[static_cast<int>(cell_int(record, spell_aspect_columns::spell_id))].push_back(
					static_cast<int>(cell_int(record, spell_aspect_columns::aspect_id)));
				return true;
			});
			const std::vector<int> nothing_declared;

			std::vector<spell_cache_row> rows;
			world.for_each("spells", column_list(spell_columns::names), {}, [&](const live_row& record)
			{
				spell_cache_row row;
				row.id = static_cast<std::uint16_t>(cell_int(record, spell_columns::id));
				row.spell_name = cell_text(record, spell_columns::spell_name);
				row.display_id = cell_text(record, spell_columns::display_id);
				row.behaviour = static_cast<std::uint16_t>(cell_int(record, spell_columns::behaviour));
				row.target_kind = static_cast<std::uint16_t>(cell_int(record, spell_columns::target_kind));
				row.area_shape = static_cast<std::uint16_t>(cell_int(record, spell_columns::area_shape));
				// the displayed element is DERIVED (legacy world 0112; spells.md 4.73b); `spells.element` is read only below 0112
				const auto declared = declared_by_spell.find(static_cast<int>(cell_int(record, spell_columns::id)));
				row.element = project_spell_element(
					aspect_parents, declared != declared_by_spell.end() ? declared->second : nothing_declared,
					cell_int(record, spell_columns::element));
				row.category = static_cast<std::uint16_t>(cell_int(record, spell_columns::category));
				row.required_int = static_cast<std::uint16_t>(cell_int(record, spell_columns::required_int));
				row.required_level = static_cast<std::uint16_t>(cell_int(record, spell_columns::required_level));
				// the third gate, projected so the row can grey itself; spell_service.cpp enforces it
				row.required_spirit = static_cast<std::uint16_t>(cell_int(record, spell_columns::required_spirit));
				// the two cast gates of HB-0388, projected so the book can grey the row (NULL item reads 0 = none);
				// world_runtime_casting.cpp enforces both
				row.required_item_id = static_cast<std::uint16_t>(cell_int(record, spell_columns::required_item_id));
				row.requires_wand =
					static_cast<std::uint8_t>(cell_int(record, spell_columns::requires_wand) != 0 ? 1 : 0);
				row.mana_cost = static_cast<std::int32_t>(cell_int(record, spell_columns::mana_cost));
				row.learn_cost = static_cast<std::int32_t>(cell_int(record, spell_columns::learn_cost));
				row.circle = static_cast<std::uint16_t>(cell_int(record, spell_columns::circle));
				row.cast_ms = static_cast<std::uint16_t>(cell_int(record, spell_columns::cast_ms));
				row.cooldown_ms = static_cast<std::uint16_t>(cell_int(record, spell_columns::cooldown_ms));
				// the shared attack circle's radius (HB-0415), the client's half: server/spell_service.cpp sets the same
				row.cast_range_tiles = static_cast<std::uint16_t>(hb::shared::game::attack_reach_tiles);
				// the visible footprint, projected whole so the client derives its visual (spells.md 4.33), corridor included
				row.area_x_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::area_x_tiles));
				row.area_y_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::area_y_tiles));
				row.line_start_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::line_start_tiles));
				row.line_length_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::line_length_tiles));
				row.line_width_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::line_width_tiles));
				row.tick_count = static_cast<std::uint16_t>(cell_int(record, spell_columns::tick_count));
				row.tick_interval_ms = static_cast<std::uint16_t>(cell_int(record, spell_columns::tick_interval_ms));
				const auto found = tooltips.find(static_cast<int>(cell_int(record, spell_columns::outcome_set_id)));
				if (found != tooltips.end())
				{
					row.tooltip_magnitude = found->second.magnitude;
					row.tooltip_status_ms = static_cast<std::uint16_t>(
						std::clamp<std::int32_t>(found->second.status_ms, 0, tooltip_status_ms_max));
					row.tooltip_status_tick = found->second.status_tick;
					// the field bands stay off the headline, so "per cast" and "per tick" never share a token
					row.tooltip_field_duration_ms =
						static_cast<std::uint32_t>(std::max<std::int32_t>(0, found->second.field_duration_ms));
					row.tooltip_field_magnitude = found->second.field_magnitude;
					row.tooltip_field_status_ms = static_cast<std::uint16_t>(
						std::clamp<std::int32_t>(found->second.field_status_ms, 0, tooltip_status_ms_max));
					row.tooltip_field_status_tick = found->second.field_status_tick;
				}
				rows.push_back(std::move(row));
				return true;
			});
			std::sort(rows.begin(), rows.end(), by_id{});
			return rows;
		}

		// ONE status_effects RECORD PROJECTED ONTO ITS CACHE ROW, kept apart so self_test_status_effect_projection can
		// drive it. magic_protection_pct arrives looked up; the load reads live rows, the self-test a row_set.
		template <class record_type>
		[[nodiscard]] status_effect_cache_row project_status_effect_row(const record_type& record,
		                                                                int magic_protection_pct,
		                                                                int arrow_protection_pct)
		{
			status_effect_cache_row row;
			row.id = static_cast<std::uint16_t>(cell_int(record, status_column::id));
			row.internal_name = cell_text(record, status_column::internal_name);
			row.display_id = cell_text(record, status_column::display_id); // NULL -> "" = no aura drawn
			row.positive = static_cast<std::uint8_t>(cell_int(record, status_column::positive) != 0 ? 1 : 0);
			row.physical_absorb_pct = static_cast<std::int32_t>(cell_int(record, status_column::physical_absorb_pct));
			// clamped to the resolver's range; silent, since spell_service warns once at boot and this re-runs every recheck
			row.magic_protection_pct = static_cast<std::uint16_t>(
				std::clamp(magic_protection_pct, hb::shared::game::protection_pct_none,
				           hb::shared::game::protection_pct_immune));
			row.arrow_protection_pct = static_cast<std::uint16_t>(
				std::clamp(arrow_protection_pct, hb::shared::game::protection_pct_none,
				           hb::shared::game::protection_pct_immune));
			// THE THREE ILLUSION FLAGS (legacy world 0101 / 0103 / 0106; spells.md 4.50 items 25-28), normalized to 0/1. A NULL
			// reads 0, which is already the neutral "nobody is deceived".
			row.disguises_factions = static_cast<std::uint8_t>(cell_int(record, status_column::disguises_factions) != 0 ? 1 : 0);
			row.inverts_movement = static_cast<std::uint8_t>(cell_int(record, status_column::inverts_movement) != 0 ? 1 : 0);
			// The same argument a third time (legacy world 0106): a boolean whose neutral value is its type's zero
			// needs no presence test, and 0 here means "nobody's identity is masked".
			row.masks_identity = static_cast<std::uint8_t>(cell_int(record, status_column::masks_identity) != 0 ? 1 : 0);
			// HB-0542: NULL -> "" / 0 = nothing authored (the plate draws alone, the HP bar is unchanged)
			row.icon_frame_name = cell_text(record, status_column::icon_frame_name);
			row.hp_bar_fill_frame_name = cell_text(record, status_column::hp_bar_fill_frame_name);
			row.hp_bar_tint = static_cast<std::uint32_t>(cell_int(record, status_column::hp_bar_tint));
			return row;
		}

		// the STATUS catalog the cache carries (spells.md 4.39); the gate columns are permissions and stay server-only.
		// Sorted by id.
		[[nodiscard]] std::vector<status_effect_cache_row> load_status_effects(cache_catalog_reader& world)
		{
			// the magic protection, gathered first from status_effect_damage_modifiers (legacy world 0078); only that one row
			// travels, keyed on `elemental` from 0112 (magic_protection_type).
			const int magic_protection_key = static_cast<int>(magic_protection_type(load_aspect_parents(world)));
			std::unordered_map<int, int> magic_protection_by_status;
			std::unordered_map<int, int> arrow_protection_by_status; // the `arrow` delivery row (HB-0380)
			using modifier = status_effect_damage_modifier_columns;
			world.for_each("status_effect_damage_modifiers", column_list(modifier::names), {},
			               [&magic_protection_by_status, &arrow_protection_by_status,
			                magic_protection_key](const live_row& record)
			{
				const int type_code = static_cast<int>(cell_int(record, modifier::damage_type));
				const int status_id = static_cast<int>(cell_int(record, modifier::status_effect_id));
				if (type_code == magic_protection_key)
				{
					magic_protection_by_status[status_id] = static_cast<int>(cell_int(record, modifier::protection_pct));
				}
				else if (type_code == static_cast<int>(hb::shared::game::damage_type::arrow))
				{
					arrow_protection_by_status[status_id] = static_cast<int>(cell_int(record, modifier::protection_pct));
				}
				return true;
			});

			std::vector<status_effect_cache_row> rows;
			world.for_each("status_effects", column_list(status_column::names), {},
			               [&rows, &magic_protection_by_status, &arrow_protection_by_status](const live_row& record)
			{
				// SPARSE: a status with no Magic Protection row protects against nothing, which is the default and the safe
				// direction - never immunity.
				const auto protection =
					magic_protection_by_status.find(static_cast<int>(cell_int(record, status_column::id)));
				const auto arrow_protection =
					arrow_protection_by_status.find(static_cast<int>(cell_int(record, status_column::id)));
				rows.push_back(project_status_effect_row(
					record,
					protection != magic_protection_by_status.end() ? protection->second
					                                               : hb::shared::game::magic_protection_pct_none,
					arrow_protection != arrow_protection_by_status.end()
						? arrow_protection->second
						: hb::shared::game::protection_pct_none));
				return true;
			});
			std::sort(rows.begin(), rows.end(), by_id{});
			return rows;
		}

		// Every appearance colour (HB-0442), sorted by (usage, id). A row outside the wire's ranges is left out and logged;
		// the table's CHECKs make that unreachable.
		[[nodiscard]] std::vector<appearance_color_cache_row> load_appearance_colors(cache_catalog_reader& world)
		{
			using columns = appearance_color_columns;
			constexpr std::int64_t channel_max = 255;
			std::vector<appearance_color_cache_row> rows;
			world.for_each("appearance_colors", column_list(columns::names), {}, [&rows](const live_row& record)
			{
				const std::int64_t usage = cell_int(record, columns::usage);
				const std::int64_t id = cell_int(record, columns::id);
				const std::int64_t blend_mode = cell_int(record, columns::blend_mode);
				const std::int64_t red = cell_int(record, columns::red);
				const std::int64_t green = cell_int(record, columns::green);
				const std::int64_t blue = cell_int(record, columns::blue);
				const bool luminance = blend_mode == static_cast<std::int64_t>(hb::shared::game::tint_blend::luminance);
				const bool add = blend_mode == static_cast<std::int64_t>(hb::shared::game::tint_blend::add);
				const std::int64_t channel_min = luminance ? 0 : -channel_max; // luminance 0..255, add a signed offset
				const auto channel_ok = [channel_min](std::int64_t value)
				{ return value >= channel_min && value <= channel_max; };
				if ((!luminance && !add) || usage <= 0 || usage > std::numeric_limits<std::uint8_t>::max() || id <= 0 ||
				    id > std::numeric_limits<std::uint16_t>::max() || !channel_ok(red) || !channel_ok(green) ||
				    !channel_ok(blue))
				{
					log::warning("cache: appearance colour usage {} id {} is outside the wire's ranges - skipped", usage,
					             id);
					return true;
				}
				rows.push_back(appearance_color_cache_row{.usage = static_cast<std::uint8_t>(usage),
				                                          .id = static_cast<std::uint16_t>(id),
				                                          .blend_mode = static_cast<std::uint8_t>(blend_mode),
				                                          .red = static_cast<std::int16_t>(red),
				                                          .green = static_cast<std::int16_t>(green),
				                                          .blue = static_cast<std::int16_t>(blue)});
				return true;
			});
			std::ranges::sort(rows, [](const appearance_color_cache_row& a, const appearance_color_cache_row& b)
			                  { return a.usage != b.usage ? a.usage < b.usage : a.id < b.id; });
			return rows;
		}

		// hb_world action_timings.actor_kind values (HB-0544).
		constexpr std::int64_t actor_kind_player = 1;
		constexpr std::int64_t actor_kind_creature = 2;

		// One action_timings row as read, before its range checks.
		struct action_timing_row
		{
			std::int64_t action = 0;
			std::int64_t period = 0;
			std::int64_t frames = 0;
			std::int64_t loops = 0;
		};

		// One actor kind's action_timings rows into `timings`; false names the first gap, duplicate or out-of-range row.
		[[nodiscard]] bool fill_action_timings(const std::vector<action_timing_row>& rows,
		                                       std::span<hb::shared::game::action_timing> timings, std::string_view kind)
		{
			std::vector<bool> seen(timings.size(), false);
			for (const auto& [action, period, frames, loops] : rows)
			{
				if (action < 0 || static_cast<std::size_t>(action) >= timings.size() ||
				    seen[static_cast<std::size_t>(action)] || period <= 0 ||
				    period > std::numeric_limits<std::uint16_t>::max() || frames <= 0 ||
				    frames > std::numeric_limits<std::uint8_t>::max())
				{
					log::error("cache: action_timings {} action {} is a duplicate or outside the wire's ranges", kind,
					           action);
					return false;
				}
				seen[static_cast<std::size_t>(action)] = true;
				timings[static_cast<std::size_t>(action)] = hb::shared::game::action_timing{
					.frame_period_ms = static_cast<int>(period),
					.frames_per_direction = static_cast<std::size_t>(frames),
					.loops = loops != 0};
			}
			if (std::ranges::find(seen, false) != seen.end())
			{
				log::error("cache: action_timings lacks a {} action (needs all {})", kind, timings.size());
				return false;
			}
			return true;
		}

		// The animation table (HB-0544) from action_timings + hair_styles; nullopt (logged) when a kind's actions
		// are not exactly its enum's, or the hair ids are not exactly 0..N-1.
		[[nodiscard]] std::optional<hb::shared::game::animation_table> load_animation(cache_catalog_reader& world)
		{
			using columns = action_timing_columns;
			std::vector<action_timing_row> player_rows;
			std::vector<action_timing_row> creature_rows;
			bool kinds_ok = true;
			world.for_each("action_timings", column_list(columns::names), {},
			               [&](const live_row& record)
			{
				const std::int64_t kind = cell_int(record, columns::actor_kind);
				const action_timing_row row{.action = cell_int(record, columns::action),
				                            .period = cell_int(record, columns::frame_period_ms),
				                            .frames = cell_int(record, columns::frames_per_direction),
				                            .loops = cell_int(record, columns::loops)};
				if (kind == actor_kind_player)
				{
					player_rows.push_back(row);
				}
				else if (kind == actor_kind_creature)
				{
					creature_rows.push_back(row);
				}
				else
				{
					log::error("cache: action_timings actor_kind {} is unknown", kind);
					kinds_ok = false;
				}
				return true;
			});
			std::vector<std::int64_t> hair_ids;
			world.for_each("hair_styles", column_list(hair_style_columns::names), {},
			               [&hair_ids](const live_row& record)
			{
				hair_ids.push_back(cell_int(record, hair_style_columns::id));
				return true;
			});
			std::ranges::sort(hair_ids);
			bool hair_ok = !hair_ids.empty() && hair_ids.size() <= std::numeric_limits<std::uint8_t>::max();
			for (std::size_t i = 0; hair_ok && i < hair_ids.size(); ++i)
			{
				hair_ok = hair_ids[i] == static_cast<std::int64_t>(i);
			}
			if (!hair_ok)
			{
				log::error("cache: hair_styles ids are not exactly 0..N-1 ({} rows)", hair_ids.size());
			}
			hb::shared::game::animation_table table;
			table.hair_style_count = static_cast<std::uint8_t>(hair_ok ? hair_ids.size() : 0);
			const bool player_ok = fill_action_timings(player_rows, table.player, "player");
			const bool creature_ok = fill_action_timings(creature_rows, table.creature, "creature");
			if (!kinds_ok || !hair_ok || !player_ok || !creature_ok)
			{
				return std::nullopt;
			}
			return table;
		}

		// The mastery roster with each mastery's rank bonuses (HB-0489), sorted by (sort_order, id); bonuses by
		// (rank, bonus_kind). A row outside the wire's ranges is skipped and logged; the table's CHECKs make that
		// unreachable.
		[[nodiscard]] std::vector<mastery_cache_row> load_masteries(cache_catalog_reader& world)
		{
			using columns = mastery_columns;
			using bonus_columns = mastery_rank_bonus_columns;
			std::vector<mastery_cache_row> rows;
			world.for_each("masteries", column_list(columns::names), {}, [&rows](const live_row& record)
			{
				const std::int64_t id = cell_int(record, columns::id);
				if (id == mastery_not_applicable)
				{
					return true; // not a mastery: never on the wire (HB-0490)
				}
				const std::int64_t sort_order = cell_int(record, columns::sort_order);
				const bool element_ok = record.is_null(columns::element) || fits_u8(cell_int(record, columns::element));
				if (!fits_u8(id) || !fits_u8(cell_int(record, columns::mastery_group)) ||
				    !fits_u8(cell_int(record, columns::gain_type)) || !element_ok ||
				    cell_int(record, columns::start_mastery) < 0 ||
				    cell_int(record, columns::start_mastery) > mastery_max ||
				    sort_order < std::numeric_limits<std::int16_t>::min() ||
				    sort_order > std::numeric_limits<std::int16_t>::max())
				{
					log::warning("cache: mastery id {} is outside the wire's ranges - skipped", id);
					return true;
				}
				mastery_cache_row row;
				row.id = static_cast<std::uint8_t>(id);
				row.internal_name = cell_text(record, columns::internal_name);
				row.mastery_group = static_cast<std::uint8_t>(cell_int(record, columns::mastery_group));
				row.gain_type = static_cast<std::uint8_t>(cell_int(record, columns::gain_type));
				row.element = record.is_null(columns::element)
				                  ? mastery_no_element
				                  : static_cast<std::uint8_t>(cell_int(record, columns::element));
				row.start_mastery = static_cast<std::uint8_t>(cell_int(record, columns::start_mastery));
				row.sort_order = static_cast<std::int16_t>(sort_order);
				rows.push_back(std::move(row));
				return true;
			});
			world.for_each("mastery_rank_bonuses", column_list(bonus_columns::names), {},
			               [&rows](const live_row& record)
			{
				const std::int64_t mastery_id = cell_int(record, bonus_columns::mastery_id);
				const std::int64_t rank = cell_int(record, bonus_columns::rank);
				const std::int64_t bonus_kind = cell_int(record, bonus_columns::bonus_kind);
				if (rank < 1 || rank > mastery_max || bonus_kind < 0 ||
				    bonus_kind > std::numeric_limits<std::uint8_t>::max())
				{
					log::warning("cache: mastery {} rank bonus (rank {}, kind {}) is outside the wire's ranges - skipped",
					             mastery_id, rank, bonus_kind);
					return true;
				}
				const auto owner = std::ranges::find_if(rows, [mastery_id](const mastery_cache_row& row)
				                                        { return row.id == mastery_id; });
				if (owner == rows.end())
				{
					return true; // the foreign key makes an orphan unreachable
				}
				owner->bonuses.push_back(mastery_bonus_cache_row{
					.rank = static_cast<std::uint8_t>(rank), .bonus_kind = static_cast<std::uint8_t>(bonus_kind)});
				return true;
			});
			for (mastery_cache_row& row : rows)
			{
				std::ranges::sort(row.bonuses, [](const mastery_bonus_cache_row& a, const mastery_bonus_cache_row& b)
				                  { return a.rank != b.rank ? a.rank < b.rank : a.bonus_kind < b.bonus_kind; });
			}
			std::ranges::sort(rows, [](const mastery_cache_row& a, const mastery_cache_row& b)
			                  { return a.sort_order != b.sort_order ? a.sort_order < b.sort_order : a.id < b.id; });
			return rows;
		}

		// The archetypes with their starter items and spells (HB-0629), sorted by (sort_order, id); items by item_id and
		// spells by id. A row outside the wire's ranges is skipped with a warning.
		[[nodiscard]] std::vector<archetype_cache_row> load_archetypes(cache_catalog_reader& world)
		{
			using columns = archetype_columns;
			constexpr auto fits_u8 = [](std::int64_t value)
			{ return value > 0 && value <= std::numeric_limits<std::uint8_t>::max(); };
			constexpr auto fits_u16 = [](std::int64_t value)
			{ return value > 0 && value <= std::numeric_limits<std::uint16_t>::max(); };
			std::vector<archetype_cache_row> rows;
			world.for_each("archetypes", column_list(columns::names), {}, [&](const live_row& record)
			{
				const std::int64_t id = cell_int(record, columns::id);
				const std::int64_t sort_order = cell_int(record, columns::sort_order);
				if (!fits_u8(id) || sort_order < 0 || sort_order > std::numeric_limits<std::uint16_t>::max())
				{
					log::warning("cache: archetype id {} is outside the wire's ranges - skipped", id);
					return true;
				}
				archetype_cache_row row;
				row.id = static_cast<std::uint8_t>(id);
				row.internal_name = cell_text(record, columns::internal_name);
				row.sort_order = static_cast<std::uint16_t>(sort_order);
				if (cell_int(record, columns::granted_at_creation) != 0)
				{
					row.flags |= archetype_flag_granted_at_creation;
				}
				rows.push_back(std::move(row));
				return true;
			});
			const auto row_of = [&rows](std::int64_t archetype_id) -> archetype_cache_row*
			{
				const auto found = std::ranges::find_if(rows, [archetype_id](const archetype_cache_row& row)
				                                        { return row.id == archetype_id; });
				return found != rows.end() ? &*found : nullptr;
			};
			using item_columns = starter_item_columns;
			world.for_each("starter_items", column_list(item_columns::names), {}, [&](const live_row& record)
			{
				archetype_cache_row* owner = row_of(cell_int(record, item_columns::archetype_id));
				const std::int64_t item_id = cell_int(record, item_columns::item_id);
				const std::int64_t count = cell_int(record, item_columns::count);
				if (owner == nullptr || !fits_u16(item_id) || !fits_u16(count))
				{
					log::warning("cache: starter item {} x{} of archetype {} is outside the wire's ranges - skipped", item_id,
					             count, cell_int(record, item_columns::archetype_id));
					return true;
				}
				owner->items.push_back({.item_id = static_cast<std::uint16_t>(item_id),
				                        .count = static_cast<std::uint16_t>(count),
				                        .is_equipped = cell_int(record, item_columns::is_equipped) != 0 ? std::uint8_t{1}
				                                                                                        : std::uint8_t{0}});
				return true;
			});
			using spell_columns = starter_spell_columns;
			world.for_each("starter_spells", column_list(spell_columns::names), {}, [&](const live_row& record)
			{
				archetype_cache_row* owner = row_of(cell_int(record, spell_columns::archetype_id));
				const std::int64_t spell_id = cell_int(record, spell_columns::spell_id);
				if (owner == nullptr || !fits_u16(spell_id))
				{
					log::warning("cache: starter spell {} of archetype {} is outside the wire's ranges - skipped", spell_id,
					             cell_int(record, spell_columns::archetype_id));
					return true;
				}
				owner->spell_ids.push_back(static_cast<std::uint16_t>(spell_id));
				return true;
			});
			for (archetype_cache_row& row : rows)
			{
				std::ranges::sort(row.items, {}, &archetype_item_cache_row::item_id);
				std::ranges::sort(row.spell_ids);
			}
			std::ranges::sort(rows, [](const archetype_cache_row& a, const archetype_cache_row& b)
			                  { return a.sort_order != b.sort_order ? a.sort_order < b.sort_order : a.id < b.id; });
			return rows;
		}

		// The profession roster (HB-0645), sorted by id for a stable hash. top_step_cost stays server-only.
		[[nodiscard]] std::vector<profession_cache_row> load_professions(cache_catalog_reader& world)
		{
			using columns = profession_columns;
			std::vector<profession_cache_row> rows;
			world.for_each("professions", column_list(columns::names), {}, [&rows](const live_row& record)
			{
				const std::int64_t id = cell_int(record, columns::id);
				const std::int64_t skill_max = cell_int(record, columns::skill_max);
				const std::int64_t cost = cell_int(record, columns::learn_cost_gold);
				const std::int64_t kind = cell_int(record, columns::kind);
				if (kind < hb::shared::game::profession_kind_first || kind > hb::shared::game::profession_kind_last)
				{
					log::warning("cache: profession id {} has kind {}, outside the roster's kinds - skipped", id, kind);
					return true;
				}
				if (id <= 0 || id > std::numeric_limits<std::uint16_t>::max() || skill_max <= 0 ||
				    skill_max > std::numeric_limits<std::uint16_t>::max() || cost < 0 ||
				    cost > std::numeric_limits<std::uint32_t>::max())
				{
					log::warning("cache: profession id {} is outside the wire's ranges - skipped", id);
					return true;
				}
				profession_cache_row row;
				row.id = static_cast<std::uint16_t>(id);
				row.internal_name = std::string(cell_text(record, columns::internal_name));
				row.skill_max = static_cast<std::uint16_t>(skill_max);
				row.learn_cost_gold = static_cast<std::uint32_t>(cost);
				row.kind = static_cast<std::uint8_t>(kind);
				rows.push_back(std::move(row));
				return true;
			});
			std::ranges::sort(rows, [](const profession_cache_row& a, const profession_cache_row& b) { return a.id < b.id; });
			return rows;
		}

		// The PUBLIC recipes (HB-0661) with their input and output lines, sorted by id. skill_gain_percent stays
		// server-only; a private recipe (learn_mode 2-4, HB-0834) reaches only its owner, in known_recipes.
		[[nodiscard]] std::vector<recipe_cache_row> load_recipes(cache_catalog_reader& world)
		{
			constexpr std::int64_t qty_max = std::numeric_limits<std::uint16_t>::max();
			constexpr std::int64_t public_learn_mode =
				static_cast<std::int64_t>(hb::shared::game::recipe_learn_mode::with_profession);
			std::vector<recipe_cache_row> rows;
			const hb::shared::db::row_set recipes =
				world.select("recipes", {"id", "profession_id", "required_skill", "station_type", "cook_ms"},
			                 {{"learn_mode", public_learn_mode}});
			std::unordered_map<std::int64_t, std::size_t> row_of;
			for (const hb::shared::db::row_set::row_view record : recipes)
			{
				const std::int64_t id = record.int64(0);
				const std::int64_t profession_id = record.int64(1);
				const std::int64_t required_skill = record.int64(2);
				const std::int64_t station = record.int64(3);
				const std::int64_t cook_ms = record.int64(4);
				if (id <= 0 || id > std::numeric_limits<std::uint32_t>::max() || profession_id <= 0 ||
				    profession_id > std::numeric_limits<std::uint16_t>::max() || required_skill <= 0 ||
				    required_skill > std::numeric_limits<std::uint16_t>::max() ||
				    !hb::shared::game::is_valid_station_type(station) || cook_ms <= 0 ||
				    cook_ms > std::numeric_limits<std::uint16_t>::max())
				{
					log::warning("cache: recipe id {} is outside the wire's ranges - skipped", id);
					continue;
				}
				recipe_cache_row row;
				row.id = static_cast<std::uint32_t>(id);
				row.profession_id = static_cast<std::uint16_t>(profession_id);
				row.required_skill = static_cast<std::uint16_t>(required_skill);
				row.station_type = static_cast<std::uint8_t>(station);
				row.cook_ms = static_cast<std::uint16_t>(cook_ms);
				row_of.emplace(id, rows.size());
				rows.push_back(std::move(row));
			}
			const auto add_lines = [&world, &rows, &row_of](const char* table, bool inputs)
			{
				const hb::shared::db::row_set lines = world.select(table, {"recipe_id", "item_id", "qty"}, {});
				for (const hb::shared::db::row_set::row_view record : lines)
				{
					const auto owner = row_of.find(record.int64(0));
					const std::int64_t item_id = record.int64(1);
					const std::int64_t qty = record.int64(2);
					if (owner == row_of.end() || item_id <= 0 || item_id > std::numeric_limits<std::uint32_t>::max() ||
					    qty <= 0 || qty > qty_max)
					{
						continue;
					}
					recipe_cache_row& row = rows[owner->second];
					(inputs ? row.inputs : row.outputs)
						.push_back(recipe_item_cache_row{.item_id = static_cast<std::uint32_t>(item_id),
					                                     .qty = static_cast<std::uint16_t>(qty)});
				}
			};
			add_lines("recipe_inputs", true);
			add_lines("recipe_outputs", false);
			for (recipe_cache_row& row : rows)
			{
				std::ranges::sort(row.inputs, {}, &recipe_item_cache_row::item_id);
				std::ranges::sort(row.outputs, {}, &recipe_item_cache_row::item_id);
			}
			std::ranges::sort(rows, {}, &recipe_cache_row::id);
			return rows;
		}

		// serialize one locale-free STRUCTURE resource to its canonical bytes (each has its own loader + codec).
		// Returns an empty blob for an unknown structure resource (never happens with the registered owned set).
		[[nodiscard]] std::vector<std::uint8_t> serialize_structure(cache_catalog_reader& world, const cache_build_options& options,
		                                                            cache_resource resource)
		{
			switch (resource)
			{
			case cache_resource::archetype_presets:
				return serialize_archetype_blob(load_archetype_presets(world));
			case cache_resource::items:
				return serialize_items_blob(load_items(world, options));
			case cache_resource::creatures:
				return serialize_creatures_blob(load_creatures(world), load_creature_categories(world));
			case cache_resource::npc_dialogue:
				return serialize_npc_dialogue_blob(load_npc_dialogue(world));
			case cache_resource::spells:
				return serialize_spells_blob(load_spells(world));
			case cache_resource::status_effects:
				return serialize_status_effects_blob(load_status_effects(world));
			case cache_resource::object_footprints:
				return serialize_object_footprints_blob(load_object_footprints(world));
			case cache_resource::appearance_colors:
				return serialize_appearance_colors_blob(load_appearance_colors(world));
			case cache_resource::masteries:
				return serialize_masteries_blob(load_masteries(world));
			case cache_resource::archetypes:
				return serialize_archetypes_blob(load_archetypes(world));
			case cache_resource::professions:
				return serialize_professions_blob(load_professions(world));
			case cache_resource::recipes:
				return serialize_recipes_blob(load_recipes(world));
			case cache_resource::map_roster:
				return serialize_map_roster_blob(load_map_roster(world));
			case cache_resource::affixes:
				return serialize_affixes_blob(load_affixes(world));
			case cache_resource::animation:
			{
				// an invalid table serializes as nothing: every boot that parses it refuses (HB-0544)
				const std::optional<hb::shared::game::animation_table> table = load_animation(world);
				return table ? serialize_animation_blob(*table) : std::vector<std::uint8_t>{};
			}
			default:
				return {};
			}
		}

	} // namespace

	cache_service::resource_entry cache_service::make_entry(std::vector<std::uint8_t> bytes)
	{
		resource_entry entry;
		entry.bytes = std::move(bytes);
		entry.hash = util::fnv1a_64(entry.bytes);
		return entry;
	}

	cache_catalog_reader::cache_catalog_reader(hb::shared::db::database& world) : m_world(world)
	{
	}

	hb::shared::db::row_set cache_catalog_reader::select(const std::string& table,
	                                                     const std::vector<std::string>& columns,
	                                                     const hb::shared::db::where& condition)
	{
		++m_statements;
		hb::shared::db::row_set rows = m_world.select_rows(table, columns, condition);
		if (m_world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			m_failed = true;
		}
		return rows;
	}

	void cache_catalog_reader::for_each(const std::string& table, const std::vector<std::string>& columns,
	                                    const hb::shared::db::where& condition,
	                                    const hb::shared::db::row_visitor& visit)
	{
		++m_statements;
		if (m_world.for_each_row(table, columns, condition, visit) < 0)
		{
			m_failed = true;
		}
	}

	bool cache_service::load(hb::shared::db::database& world, std::span<const cache_resource> owned,
	                         std::span<const std::string> locales, const cache_build_options& options)
	{
		m_options = options;
		m_owned.assign(owned.begin(), owned.end());
		m_locales.assign(locales.begin(), locales.end());
		m_entries.clear();
		rebuilt_set loaded = rebuild_all(world, m_owned, m_locales, m_options);
		if (!loaded.trusted)
		{
			log::warning("cache: a catalog read failed while loading (logged above) - serving what was read until "
			             "the next sweep, in {:.0f}s",
			             cache_recheck_interval_seconds);
		}
		for (rebuilt_resource& resource : loaded.resources)
		{
			for (auto& [locale, entry] : resource.entries)
			{
				log::debug("cache: resource {} locale '{}' - {} byte(s), hash {:016x}",
				           static_cast<std::uint16_t>(resource.resource), locale, entry.bytes.size(), entry.hash);
				m_entries.emplace(std::make_pair(resource.resource, locale), std::move(entry));
			}
		}

		log::info("cache: serving {} resource(s) across {} locale(s) - {} entr(y/ies), {} byte(s), read in "
		          "{:.1f} ms ({} statement(s), {} localization row(s))",
		          m_owned.size(), m_locales.size(), m_entries.size(), total_bytes(),
		          loaded.read_seconds * units::milliseconds_per_second, loaded.statements, loaded.localization_rows);
		return true;
	}

	std::size_t cache_service::total_bytes() const
	{
		std::size_t bytes = 0;
		for (const auto& [key, entry] : m_entries)
		{
			bytes += entry.bytes.size();
		}
		return bytes;
	}

	std::span<const std::uint8_t> cache_service::structure_bytes(cache_resource resource) const
	{
		const auto found = m_entries.find({resource, std::string()});
		return found != m_entries.end() ? std::span<const std::uint8_t>(found->second.bytes)
		                                 : std::span<const std::uint8_t>();
	}

	std::string cache_service::served_locale(const std::string& locale) const
	{
		if (std::find(m_locales.begin(), m_locales.end(), locale) != m_locales.end())
		{
			return locale;
		}
		return std::string(cache_default_locale);
	}

	cache_ledger cache_service::ledger(const std::string& locale) const
	{
		cache_ledger out;
		out.locale = served_locale(locale);
		out.resources.reserve(m_entries.size());
		for (const auto& [key, entry] : m_entries)
		{
			if (!key.second.empty() && key.second != out.locale)
			{
				continue;
			}
			cache_ledger::entry item;
			item.resource = static_cast<std::uint16_t>(key.first);
			item.hash = entry.hash;
			out.resources.push_back(item);
		}
		return out;
	}

	cache_sync_response cache_service::handle(const cache_sync_request& request) const
	{
		cache_sync_response response;
		response.resources.reserve(request.resources.size());
		for (const cache_sync_request::entry& requested : request.resources)
		{
			cache_sync_response::entry out;
			out.resource = requested.resource;
			const cache_resource resource = static_cast<cache_resource>(requested.resource);
			// an unknown locale is answered as the fallback the ledger names, so ledger and sync always agree
			const std::string locale = is_localized(resource) ? served_locale(request.locale) : std::string();
			const auto found = m_entries.find({resource, locale});
			if (found != m_entries.end())
			{
				out.server_hash = found->second.hash;
				out.changed = requested.client_hash != found->second.hash;
				if (out.changed)
				{
					out.bytes = found->second.bytes;
				}
			}
			// a resource this service does not own stays changed=false / hash 0: the client keeps its copy and
			// fetches it from the server/phase that is its authority.
			response.resources.push_back(std::move(out));
		}
		return response;
	}

	cache_service::rebuilt_set cache_service::rebuild_all(hb::shared::db::database& world,
	                                                      std::span<const cache_resource> owned,
	                                                      std::span<const std::string> locales,
	                                                      const cache_build_options& options)
	{
		const auto started = std::chrono::steady_clock::now();
		cache_catalog_reader reader(world);
		rebuilt_set rebuilt;

		// every locale's rows, read once, before any loc_* resource is built from them
		std::unordered_map<std::string, localization_by_namespace> localization;
		if (std::any_of(owned.begin(), owned.end(), is_localized))
		{
			for (const std::string& locale : locales)
			{
				localization.emplace(locale, load_localization(reader, locale, rebuilt.localization_rows));
			}
		}

		rebuilt.resources.reserve(owned.size());
		for (const cache_resource resource : owned)
		{
			rebuilt_resource built;
			built.resource = resource;
			if (!is_localized(resource))
			{
				built.entries.emplace_back(std::string(), make_entry(serialize_structure(reader, options, resource)));
				rebuilt.resources.push_back(std::move(built));
				continue;
			}
			// ALL OF A RESOURCE'S LOCALES TOGETHER, so `changed` means its data moved in any of them.
			for (const std::string& locale : locales)
			{
				const localization_by_namespace& grouped = localization[locale];
				built.entries.emplace_back(locale, make_entry(serialize_localization_blob(slice_rows(grouped, resource))));
			}
			rebuilt.resources.push_back(std::move(built));
		}

		rebuilt.trusted = !reader.failed();
		rebuilt.statements = reader.statements();
		rebuilt.read_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
		return rebuilt;
	}

	void cache_service::merge_updates(locale_updates& into, const locale_updates& more)
	{
		for (const auto& [locale, list] : more)
		{
			std::vector<cache_update>& target = into[locale];
			target.insert(target.end(), list.begin(), list.end());
		}
	}

	void cache_service::merge_updates(locale_updates& into, locale_updates&& more)
	{
		for (auto& [locale, list] : more)
		{
			std::vector<cache_update>& target = into[locale];
			std::move(list.begin(), list.end(), std::back_inserter(target));
		}
	}

	cache_service::locale_updates cache_service::apply_rebuild_all(rebuilt_set rebuilt)
	{
		locale_updates updates;
		for (rebuilt_resource& resource : rebuilt.resources)
		{
			apply_rebuild(std::move(resource), updates);
		}
		return updates;
	}

	cache_service::locale_updates cache_service::supply_structure(cache_resource resource,
	                                                              std::vector<std::uint8_t> bytes)
	{
		locale_updates updates;
		if (is_localized(resource) || std::find(m_owned.begin(), m_owned.end(), resource) != m_owned.end())
		{
			log::error("cache: resource {} cannot be supplied - it is localized or read from hb_world by this service",
			           static_cast<std::uint16_t>(resource));
			return updates;
		}
		rebuilt_resource supplied;
		supplied.resource = resource;
		supplied.entries.emplace_back(std::string(), make_entry(std::move(bytes)));
		apply_rebuild(std::move(supplied), updates);
		return updates;
	}

	cache_service::locale_updates cache_service::supply_localized(
		cache_resource resource, std::vector<std::pair<std::string, std::vector<std::uint8_t>>> per_locale)
	{
		locale_updates updates;
		if (!is_localized(resource) || std::find(m_owned.begin(), m_owned.end(), resource) != m_owned.end())
		{
			log::error("cache: resource {} cannot be supplied per locale - it is a structure resource or read from "
			           "hb_world by this service",
			           static_cast<std::uint16_t>(resource));
			return updates;
		}
		rebuilt_resource supplied;
		supplied.resource = resource;
		for (auto& [locale, bytes] : per_locale)
		{
			supplied.entries.emplace_back(std::move(locale), make_entry(std::move(bytes)));
		}
		apply_rebuild(std::move(supplied), updates);
		return updates;
	}

	void cache_service::apply_rebuild(rebuilt_resource rebuilt, locale_updates& updates)
	{
		for (auto& [locale, entry] : rebuilt.entries)
		{
			const auto key = std::make_pair(rebuilt.resource, locale);
			const auto previous = m_entries.find(key);
			const bool moved = previous == m_entries.end() || previous->second.hash != entry.hash;
			resource_entry& stored = m_entries[key];
			stored = std::move(entry);
			if (!moved)
			{
				continue; // the common case: no data edit since this resource's last pass
			}
			cache_update update;
			update.resource = static_cast<std::uint16_t>(rebuilt.resource);
			update.server_hash = stored.hash;
			update.bytes = stored.bytes;
			if (locale.empty())
			{
				// a structure resource reaches every locale's sessions
				// the default locale's list always exists: a session that never asked is served it
				updates[std::string(cache_default_locale)].push_back(update);
				for (const std::string& served : m_locales)
				{
					if (served != cache_default_locale)
					{
						updates[served].push_back(update);
					}
				}
				continue;
			}
			updates[locale].push_back(std::move(update));
		}
	}

#ifdef DEF_CLAUDE_TESTING
	bool cache_service::self_test_ledger_and_pushes()
	{
		hb::shared::util::self_test_checks check;
		cache_service service;
		service.m_locales = {"enUS", "frFR"};
		const std::vector<std::uint8_t> structure_bytes = {1, 2, 3};
		const std::vector<std::uint8_t> english = {10, 11};
		const std::vector<std::uint8_t> french = {20, 21, 22};
		const locale_updates structure = service.supply_structure(cache_resource::appearance_colors, structure_bytes);
		const locale_updates strings = service.supply_localized(cache_resource::loc_archetype,
		                                                        {{"enUS", english}, {"frFR", french}});

		// the ledger: one entry per resource for the served locale, hashes of the bytes a sync returns
		const cache_ledger served_french = service.ledger("frFR");
		const cache_ledger fallback = service.ledger("deDE");
		cache_sync_request ask;
		ask.locale = "frFR";
		for (const cache_ledger::entry& item : served_french.resources)
		{
			ask.resources.push_back({.resource = item.resource, .client_hash = 0});
		}
		const cache_sync_response answer = service.handle(ask);
		bool hashes_match = answer.resources.size() == served_french.resources.size();
		for (std::size_t i = 0; hashes_match && i < served_french.resources.size(); ++i)
		{
			hashes_match = served_french.resources[i].hash ==
			               util::fnv1a_64(std::span<const std::uint8_t>(answer.resources[i].bytes));
		}
		check(served_french.locale == "frFR" && served_french.resources.size() == 2 && hashes_match,
		      "cache ledger: the served locale's entries, each hash the fnv1a of its bytes");
		check(fallback.locale == cache_default_locale && fallback.resources.size() == 2 &&
		          fallback.resources[1].hash != served_french.resources[1].hash,
		      "cache ledger: an unknown locale is served as the default and the reply says so");
		cache_sync_request unknown_ask;
		unknown_ask.locale = "deDE";
		for (const cache_ledger::entry& item : fallback.resources)
		{
			unknown_ask.resources.push_back({.resource = item.resource, .client_hash = 0});
		}
		const cache_sync_response unknown_answer = service.handle(unknown_ask);
		bool unknown_agrees = unknown_answer.resources.size() == fallback.resources.size();
		for (std::size_t i = 0; unknown_agrees && i < fallback.resources.size(); ++i)
		{
			unknown_agrees = unknown_answer.resources[i].changed &&
			                 fallback.resources[i].hash ==
			                     util::fnv1a_64(std::span<const std::uint8_t>(unknown_answer.resources[i].bytes));
		}
		check(unknown_agrees, "cache ledger: a sync in an unknown locale returns the fallback bytes the ledger hashed");
		check(cache_ledger::deserialize(served_french.serialize()).has_value(),
		      "cache ledger: what the service builds passes the reader");

		// the push lists: every locale gets the structure update and its own localized bytes, once per resource
		const auto bytes_of = [](const locale_updates& updates, const std::string& locale, cache_resource resource)
		{
			const auto list = updates.find(locale);
			if (list == updates.end())
			{
				return std::vector<std::uint8_t>{};
			}
			for (const cache_update& update : list->second)
			{
				if (update.resource == static_cast<std::uint16_t>(resource))
				{
					return update.bytes;
				}
			}
			return std::vector<std::uint8_t>{};
		};
		locale_updates merged = structure;
		merge_updates(merged, locale_updates(strings));
		bool once_each = true;
		bool encodes = true;
		for (const auto& [locale, list] : merged)
		{
			std::set<std::uint16_t> seen;
			for (const cache_update& update : list)
			{
				once_each = once_each && seen.insert(update.resource).second;
			}
			try
			{
				cache_update_batch batch;
				batch.updates = list;
				static_cast<void>(batch.serialize());
			}
			catch (const std::exception&)
			{
				encodes = false;
			}
		}
		check(merged.size() == 2 && once_each && encodes &&
		          bytes_of(merged, "enUS", cache_resource::appearance_colors) == structure_bytes &&
		          bytes_of(merged, "frFR", cache_resource::appearance_colors) == structure_bytes &&
		          bytes_of(merged, "enUS", cache_resource::loc_archetype) == english &&
		          bytes_of(merged, "frFR", cache_resource::loc_archetype) == french,
		      "cache push: each locale's list holds the structure bytes and its own localized bytes, never throws");
		check(service.supply_structure(cache_resource::appearance_colors, structure_bytes).empty(),
		      "cache push: supplying the same bytes again moves nothing");
		return check.ok();
	}

	bool cache_service::self_test_loc_other()
	{
		hb::shared::util::self_test_checks check;
		// two locales; each holds a gameobject row, a role row (claimed by loc_chat_command), a mastery_bonus row
		// (claimed by loc_mastery), an item row and a key with no dot (served by no slice)
		const std::array<std::string_view, 2> locales = {"enUS", "frFR"};
		bool exact = true;
		bool disjoint = true;
		for (const std::string_view locale : locales)
		{
			localization_by_namespace grouped;
			group_localization_row(grouped, "gameobject.1038.name", std::string("Campfire ") + std::string(locale));
			group_localization_row(grouped, "gameobject.1039.name", "Forge");
			group_localization_row(grouped, "role.gm.name", "GM");
			group_localization_row(grouped, "mastery_bonus.haste", "Haste");
			group_localization_row(grouped, "item.sword.name", "Sword");
			group_localization_row(grouped, "nodot", "Orphan");
			const std::vector<localization_row> other = slice_rows(grouped, cache_resource::loc_other);
			exact = exact && other.size() == 2 && other[0].key == "gameobject.1038.name" &&
			        other[1].key == "gameobject.1039.name";
			std::map<std::string, int> seen;
			for (const cache_resource resource : claiming_resources)
			{
				for (const localization_row& row : slice_rows(grouped, resource))
				{
					++seen[row.key];
				}
			}
			for (const localization_row& row : other)
			{
				++seen[row.key];
			}
			disjoint = disjoint && seen.size() == 5 && !seen.contains("nodot") &&
			           std::ranges::all_of(seen, [](const auto& entry) { return entry.second == 1; });
		}
		check(exact, "loc_other holds exactly the unclaimed namespaces' rows (gameobject.*), in both locales");
		check(disjoint, "no localization key lands in two slices, and a key with no dot lands in none");
		return check.ok();
	}

	bool cache_service::self_test_status_effect_projection()
	{
		hb::shared::util::self_test_checks check;

		// which row is Magic Protection (legacy world 0112; spells.md 4.73b): pinned in both directions
		{
			namespace game = hb::shared::game;
			const std::unordered_map<int, int> parents_0112 = {
				{static_cast<int>(game::damage_type::magic), static_cast<int>(game::damage_type::elemental)},
				{static_cast<int>(game::damage_type::fire), static_cast<int>(game::damage_type::elemental)},
				{static_cast<int>(game::damage_type::elemental), static_cast<int>(game::damage_type::none)}};
			const std::unordered_map<int, int> parents_0111 = {
				{static_cast<int>(game::damage_type::magic), static_cast<int>(game::damage_type::none)},
				{static_cast<int>(game::damage_type::retired_energy), static_cast<int>(game::damage_type::magic)}};
			check(magic_protection_type(parents_0112) == game::damage_type::elemental,
			      "status projection: on a 0112 forest the tooltip's Magic Protection is the `elemental` row");
			check(magic_protection_type(parents_0111) == game::damage_type::magic,
			      "status projection: below 0112 the tooltip's Magic Protection is still the `magic` row");
			check(magic_protection_type({}) == game::damage_type::magic,
			      "status projection: with no forest at all the tooltip reads the `magic` row, as before 0111");
		}

		// one synthetic status_effects row, as a one-row set; the flags named are set, and a flag left out is
		// NULL, which cell_int reads as 0 - what a column a database had not been migrated to yet used to read.
		const auto seeded = [](std::initializer_list<std::pair<std::string_view, std::int64_t>> flags)
		{
			using columns = status_column;
			row_set table(column_list(columns::names));
			std::vector<hb::shared::db::value> cells(columns::names.size(), nullptr);
			cells[columns::id] = static_cast<std::int64_t>(17);
			cells[columns::internal_name] = std::string("illusion_movement");
			cells[columns::display_id] = std::string("aura_illusion");
			cells[columns::positive] = static_cast<std::int64_t>(0);
			cells[columns::physical_absorb_pct] = static_cast<std::int64_t>(3);
			for (const auto& [name, flag] : flags)
			{
				cells[table.column(name)] = flag;
			}
			table.append(std::move(cells));
			return table;
		};
		constexpr int protection_none = hb::shared::game::protection_pct_none;

		// the unset record: a never-set flag is NULL and must read 0, the neutral "nobody is deceived"
		const status_effect_cache_row unmigrated = project_status_effect_row(seeded({})[0], protection_none, protection_none);
		check(unmigrated.disguises_factions == 0 && unmigrated.inverts_movement == 0 &&
		          unmigrated.masks_identity == 0,
		      "status projection: a record with every illusion flag unset reads 0 (the neutral meaning)");

		// a seeded 1 reaches the row, pinned per flag and in both directions, since the fault was a missing read
		const status_effect_cache_row disguise = project_status_effect_row(
			seeded({{"disguises_factions", 1}, {"inverts_movement", 0}, {"masks_identity", 0}})[0],
			protection_none, protection_none);
		check(disguise.disguises_factions == 1 && disguise.inverts_movement == 0 &&
		          disguise.masks_identity == 0,
		      "status projection: a seeded disguises_factions reaches the cache row, and only it");
		const status_effect_cache_row mirrored = project_status_effect_row(
			seeded({{"disguises_factions", 0}, {"inverts_movement", 1}, {"masks_identity", 0}})[0],
			protection_none, protection_none);
		check(mirrored.inverts_movement == 1 && mirrored.disguises_factions == 0 &&
		          mirrored.masks_identity == 0,
		      "status projection: a seeded inverts_movement reaches the cache row, and only it");
		// legacy world 0106, pinned in isolation like the other two
		const status_effect_cache_row masked = project_status_effect_row(
			seeded({{"disguises_factions", 0}, {"inverts_movement", 0}, {"masks_identity", 1}})[0],
			protection_none, protection_none);
		check(masked.masks_identity == 1 && masked.disguises_factions == 0 && masked.inverts_movement == 0,
		      "status projection: a seeded masks_identity reaches the cache row, and only it");
		// the shape 0106 seeds on `illusion` (16): the two flags must COMPOSE on one row (Illusion supersets Confusion)
		const status_effect_cache_row illusion = project_status_effect_row(
			seeded({{"disguises_factions", 1}, {"inverts_movement", 0}, {"masks_identity", 1}})[0],
			protection_none, protection_none);
		check(illusion.disguises_factions == 1 && illusion.masks_identity == 1,
		      "status projection: illusion's disguises_factions and masks_identity compose on one row");
		const status_effect_cache_row honest = project_status_effect_row(
			seeded({{"disguises_factions", 0}, {"inverts_movement", 0}, {"masks_identity", 0}})[0],
			protection_none, protection_none);
		check(honest.disguises_factions == 0 && honest.inverts_movement == 0 && honest.masks_identity == 0,
		      "status projection: an explicitly 0 illusion column stays 0");

		// A value hb_world's CHECK forbids but an older database can still hold. The wire field is a boolean;
		// anything non-zero must arrive as exactly 1 rather than travelling as itself.
		const status_effect_cache_row odd = project_status_effect_row(
			seeded({{"disguises_factions", 2}, {"inverts_movement", -1}, {"masks_identity", 7}})[0],
			protection_none, protection_none);
		check(odd.disguises_factions == 1 && odd.inverts_movement == 1 && odd.masks_identity == 1,
		      "status projection: a non-zero illusion column normalizes to exactly 1");

		// --- THE SIX FIELDS THAT WERE ALREADY THERE, so appending two did not disturb a neighbour ---
		check(disguise.id == 17 && disguise.internal_name == "illusion_movement" &&
		          disguise.display_id == "aura_illusion" && disguise.positive == 0 &&
		          disguise.physical_absorb_pct == 3,
		      "status projection: the six pre-existing fields still project unchanged");
		const status_effect_cache_row protected_row = project_status_effect_row(seeded({})[0], 250, 250);
		check(protected_row.magic_protection_pct == hb::shared::game::magic_protection_pct_immune,
		      "status projection: magic protection is still clamped to the resolver's range");
		check(protected_row.arrow_protection_pct == hb::shared::game::protection_pct_immune,
		      "status projection: arrow protection is clamped to 0..100 too");
		const status_effect_cache_row arrow_ward = project_status_effect_row(seeded({})[0], protection_none, 35);
		check(arrow_ward.arrow_protection_pct == 35 && arrow_ward.magic_protection_pct == protection_none,
		      "status projection: an arrow value lands on the arrow field only");

		// the last hop: the codec round trip pins the flags and arrow protection at their offsets, and the row's exact byte count is
		// asserted because this row links into the world server (a one-sided widening empties the catalogue).
		status_effect_cache_row both = disguise;
		both.inverts_movement = 1;
		both.masks_identity = 1;
		both.magic_protection_pct = 40;
		both.arrow_protection_pct = 25;
		both.icon_frame_name = "burning";
		both.hp_bar_fill_frame_name = "health_poisoned";
		both.hp_bar_tint = 0xFFFFFFB4u;
		const std::vector<std::uint8_t> blob = serialize_status_effects_blob({both});
		// u16 count + u16 id + two length-prefixed strings + u8 positive + i32 physical absorb + u16 protection +
		// three u8 flags + u16 arrow protection. The strings are what they are seeded as above, so this is an exact number.
		const std::size_t expected_bytes = sizeof(std::uint16_t) + sizeof(std::uint16_t) +
		                                   sizeof(std::uint16_t) + both.internal_name.size() +
		                                   sizeof(std::uint16_t) + both.display_id.size() +
		                                   sizeof(std::uint8_t) + sizeof(std::int32_t) +
		                                   sizeof(std::uint16_t) + 3 * sizeof(std::uint8_t) +
		                                   sizeof(std::uint16_t) + // arrow protection
		                                   sizeof(std::uint16_t) + both.icon_frame_name.size() +
		                                   sizeof(std::uint16_t) + both.hp_bar_fill_frame_name.size() +
		                                   sizeof(std::uint32_t); // trailing HB-0542 visuals
		check(blob.size() == expected_bytes,
		      "status blob: one row is exactly the row byte layout the client must parse");
		const std::vector<status_effect_cache_row> parsed = parse_status_effects_blob(blob);
		check(parsed.size() == 1, "status blob: one row in, one row out");
		if (parsed.size() == 1)
		{
			check(parsed.front().disguises_factions == 1 && parsed.front().inverts_movement == 1 &&
			          parsed.front().masks_identity == 1,
			      "status blob: all three illusion flags survive the round trip to the client's parser");
			check(parsed.front().id == both.id && parsed.front().internal_name == both.internal_name &&
			          parsed.front().display_id == both.display_id &&
			          parsed.front().positive == both.positive &&
			          parsed.front().physical_absorb_pct == both.physical_absorb_pct &&
			          parsed.front().magic_protection_pct == both.magic_protection_pct &&
			          parsed.front().arrow_protection_pct == both.arrow_protection_pct &&
			          parsed.front().icon_frame_name == both.icon_frame_name &&
			          parsed.front().hp_bar_fill_frame_name == both.hp_bar_fill_frame_name &&
			          parsed.front().hp_bar_tint == both.hp_bar_tint,
			      "status blob: every field of the row survives the round trip at its offset");
		}
		// A row that sets ONLY masks_identity, so the flag cannot be riding on a neighbour's byte.
		const std::vector<status_effect_cache_row> parsed_masked =
			parse_status_effects_blob(serialize_status_effects_blob({masked}));
		check(parsed_masked.size() == 1 && parsed_masked.front().masks_identity == 1 &&
		          parsed_masked.front().disguises_factions == 0 &&
		          parsed_masked.front().inverts_movement == 0,
		      "status blob: masks_identity alone survives the round trip, and only it");

		return check.ok();
	}

	bool cache_service::self_test_spell_tooltip_projection()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// the spell row's displayed element (legacy world 0112; spells.md 4.73b): derived from the declared types, so Magic
		// Missile's stale column (2) must not put it under Lightning
		{
			const int elemental = static_cast<int>(game::damage_type::elemental);
			const int root = static_cast<int>(game::damage_type::none);
			const std::unordered_map<int, int> parents_0112 = {
				{static_cast<int>(game::damage_type::earth), elemental},
				{static_cast<int>(game::damage_type::lightning), elemental},
				{static_cast<int>(game::damage_type::fire), elemental},
				{static_cast<int>(game::damage_type::ice), elemental},
				{static_cast<int>(game::damage_type::magic), elemental},
				{static_cast<int>(game::damage_type::physical), root},
				{static_cast<int>(game::damage_type::melee), static_cast<int>(game::damage_type::physical)},
				{elemental, root}};
			const std::unordered_map<int, int> parents_0111 = {
				{static_cast<int>(game::damage_type::lightning), root},
				{static_cast<int>(game::damage_type::retired_electric), static_cast<int>(game::damage_type::lightning)}};
			const auto code = [](game::damage_element element) { return static_cast<std::uint16_t>(element); };
			const auto declares = [](game::damage_type type) { return std::vector<int>{static_cast<int>(type)}; };

			check(project_spell_element(parents_0112, declares(game::damage_type::fire), code(game::damage_element::fire)) ==
			          code(game::damage_element::fire),
			      "spell element: a Fire declaration displays as Fire");
			check(project_spell_element(parents_0112, declares(game::damage_type::lightning),
			                            code(game::damage_element::lightning)) == code(game::damage_element::lightning),
			      "spell element: a Lightning declaration displays as Lightning");
			check(project_spell_element(parents_0112, declares(game::damage_type::magic),
			                            code(game::damage_element::lightning)) == code(game::damage_element::magic),
			      "spell element: a Magic declaration displays as Magic (0) whatever the legacy column still says");
			check(project_spell_element(parents_0112, {}, code(game::damage_element::ice)) == code(game::damage_element::magic),
			      "spell element: a spell declaring nothing is Magic, not its legacy column");
			check(project_spell_element(parents_0112, declares(game::damage_type::melee),
			                            code(game::damage_element::lightning)) == code(game::damage_element::magic),
			      "spell element: a Physical declaration is ignored, exactly as spell_service refuses it");
			check(project_spell_element(parents_0111, declares(game::damage_type::retired_electric),
			                            code(game::damage_element::lightning)) == code(game::damage_element::lightning),
			      "spell element: below 0112 the row keeps its legacy spells.element, byte for byte");
			check(project_spell_element({}, {}, code(game::damage_element::fire)) == code(game::damage_element::fire),
			      "spell element: with no forest at all the row keeps its legacy spells.element");
		}

		// one synthetic spell_outcomes row as its cells, every column 0 unless named, so the outcomes below name
		// only the columns they mean. table_of turns rows into the set a projection reads.
		using outcome_cells = std::vector<hb::shared::db::value>;
		const row_set outcome_layout(column_list(outcome_column::names));
		const auto outcome = [&outcome_layout](int ordinal, game::outcome_kind kind,
		                                       std::initializer_list<std::pair<std::string_view, std::int64_t>> columns)
		{
			outcome_cells record(outcome_column::names.size(), static_cast<std::int64_t>(0));
			record[outcome_column::ordinal] = static_cast<std::int64_t>(ordinal);
			record[outcome_column::kind] = static_cast<std::int64_t>(static_cast<int>(kind));
			for (const auto& [name, value] : columns)
			{
				record[outcome_layout.column(name)] = value;
			}
			return record;
		};
		const auto table_of = [](const std::vector<outcome_cells>& rows)
		{
			row_set table(column_list(outcome_column::names));
			for (const outcome_cells& one : rows)
			{
				table.append(one);
			}
			return table;
		};
		const auto band = [&outcome](int ordinal, game::outcome_kind kind, int min, int max, int bonus)
		{
			return outcome(ordinal, kind,
			               {{"magnitude_min", min}, {"magnitude_max", max}, {"magnitude_bonus", bonus}});
		};
		// THE STATUS CATALOGUE'S TICK INTERVALS AS hb_world AUTHORS THEM for the three statuses the shipped riders
		// land: a chill that never ticks, and a poison and a burn that tick every second.
		constexpr int chill_id = 1;
		constexpr int poison_id = 6;
		constexpr int burn_id = 7;
		constexpr int one_second_ms = 1000;
		const status_tick_lookup shipped_ticks = {{chill_id, 0}, {poison_id, one_second_ms}, {burn_id, one_second_ms}};
		const status_tick_lookup empty_catalogue;
		const auto scan_against = [&table_of](const status_tick_lookup& ticks, const std::vector<outcome_cells>& rows)
		{
			const row_set table = table_of(rows);
			std::vector<row_view> views;
			for (std::size_t at = 0; at < table.size(); ++at)
			{
				views.push_back(table[at]);
			}
			return scan_outcome_set(views, ticks);
		};
		const auto scan = [&scan_against, &shipped_ticks](const std::vector<outcome_cells>& rows)
		{ return scan_against(shipped_ticks, rows); };
		// every set of a forest in one table, its rows grouped back by set id the way load_spells groups them
		const auto project_forest = [&table_of, &shipped_ticks](const std::map<int, std::vector<outcome_cells>>& forest)
		{
			std::vector<outcome_cells> flat;
			std::vector<int> owner;
			for (const auto& [set_id, rows] : forest)
			{
				for (const outcome_cells& one : rows)
				{
					flat.push_back(one);
					owner.push_back(set_id);
				}
			}
			const row_set table = table_of(flat);
			std::map<int, std::vector<row_view>> by_set;
			for (std::size_t at = 0; at < table.size(); ++at)
			{
				by_set[owner[at]].push_back(table[at]);
			}
			return project_spell_tooltips(by_set, shipped_ticks);
		};
		const auto zero_band = [](const game::magnitude_band& quoted)
		{
			return quoted.magnitude_min == 0 && quoted.magnitude_max == 0 && quoted.magnitude_bonus == 0 &&
			       quoted.scale_stat == game::stat_code::none && quoted.scale_floor == 0 &&
			       quoted.scale_percent_per == 0.0;
		};

		// the four magnitude kinds, one per case, so a kind dropping off the list fails on its own
		check(scan({band(1, game::outcome_kind::damage, 3, 9, 0)}).magnitude.magnitude_min == 3,
		      "spell tooltip: a `damage` outcome feeds the headline band (the case that always worked)");
		const spell_tooltip_numbers healed = scan({band(1, game::outcome_kind::heal, 4, 12, 0)});
		check(healed.has_magnitude && healed.magnitude.magnitude_min == 4 && healed.magnitude.magnitude_max == 12,
		      "spell tooltip: a `heal` outcome feeds the headline band (Heal's authored 4-12)");
		const spell_tooltip_numbers restored = scan({band(1, game::outcome_kind::restore_pool, 8, 18, 0)});
		check(restored.has_magnitude && restored.magnitude.magnitude_min == 8 && restored.magnitude.magnitude_max == 18,
		      "spell tooltip: a `restore_pool` outcome feeds the headline band (Stamina Recovery's 8-18)");
		const spell_tooltip_numbers drained = scan({band(1, game::outcome_kind::drain_pool, 8, 18, 0)});
		check(drained.has_magnitude && drained.magnitude.magnitude_min == 8 && drained.magnitude.magnitude_max == 18,
		      "spell tooltip: a `drain_pool` outcome feeds the headline band (Stamina Drain's 8-18)");

		// the band rides as authored (spells.md 4.74): the bonus apart and nothing scaled, since the server adds the
		// bonus after scaling
		const spell_tooltip_numbers bonused = scan({band(1, game::outcome_kind::damage, 3, 9, 2)});
		check(bonused.magnitude.magnitude_min == 3 && bonused.magnitude.magnitude_max == 9 &&
		          bonused.magnitude.magnitude_bonus == 2,
		      "spell tooltip: magnitude_bonus rides apart from the range and is never folded into it");
		// Great Heal as legacy world 0113 authors it: 12-32 on Spirit at 4.04545% per point is 109-291 at Spirit 200
		constexpr double spirit_heal_rate = 4.04545;
		constexpr int great_heal_min = 12;
		constexpr int great_heal_max = 32;
		constexpr int spirit_200 = 200;
		constexpr int great_heal_min_at_spirit_200 = 109;
		constexpr int great_heal_max_at_spirit_200 = 291;
		outcome_cells great_heal = outcome(
			1, game::outcome_kind::heal,
			{{"magnitude_min", great_heal_min},
			 {"magnitude_max", great_heal_max},
			 {"scale_stat", static_cast<std::int64_t>(game::stat_code::spirit)}});
		great_heal[outcome_column::scale_percent_per] = spirit_heal_rate;
		const spell_tooltip_numbers mending = scan({great_heal});
		check(mending.magnitude.scale_stat == game::stat_code::spirit && mending.magnitude.scale_floor == 0 &&
		          mending.magnitude.scale_percent_per == spirit_heal_rate,
		      "spell tooltip: the scaling columns ride through the projection exactly as authored");
		const game::magnitude_range at_spirit_200 = game::scaled_band(mending.magnitude, spirit_200);
		check(at_spirit_200.min == great_heal_min_at_spirit_200 && at_spirit_200.max == great_heal_max_at_spirit_200,
		      "spell tooltip: Great Heal at Spirit 200 reads 109-291, the figure legacy world 0113's table promises");
		const game::magnitude_range at_spirit_0 = game::scaled_band(mending.magnitude, 0);
		check(at_spirit_0.min == great_heal_min && at_spirit_0.max == great_heal_max,
		      "spell tooltip: the same band at Spirit 0 reads exactly as authored, 12-32");

		// the kinds that must not feed it: a place_field row's own magnitude is never applied, so never quoted
		const spell_tooltip_numbers status_only = scan(
			{outcome(1, game::outcome_kind::apply_status, {{"duration_ms", 8000}, {"magnitude_min", 12}})});
		check(!status_only.has_magnitude && zero_band(status_only.magnitude) && status_only.status_ms == 8000,
		      "spell tooltip: an `apply_status` magnitude is not the headline band, but its duration is read");
		const spell_tooltip_numbers placer_only = scan({band(1, game::outcome_kind::place_field, 99, 99, 0)});
		check(!placer_only.has_magnitude && zero_band(placer_only.magnitude),
		      "spell tooltip: a `place_field` row's OWN magnitude is never the headline band");

		// the rider's per-tick band (spells.md 4.74): Poison as authored, each way the gate closes, then a row's own
		// tick_ms opening it
		constexpr int rider_ms = 8000;
		constexpr int venom_magnitude = 12;
		const auto rider = [&outcome](int status_id, int magnitude_max, int tick_ms)
		{
			return outcome(1, game::outcome_kind::apply_status,
			               {{"duration_ms", rider_ms},
			                {"status_effect_id", status_id},
			                {"magnitude_min", magnitude_max},
			                {"magnitude_max", magnitude_max},
			                {"tick_ms", tick_ms},
			                {"scale_stat", static_cast<std::int64_t>(game::stat_code::magic)}});
		};
		const spell_tooltip_numbers venom = scan({rider(poison_id, venom_magnitude, 0)});
		check(venom.status_ms == rider_ms && venom.status_tick.magnitude_max == venom_magnitude &&
		          venom.status_tick.scale_stat == game::stat_code::magic,
		      "spell tooltip: a ticking rider's magnitude rides as its per-tick band, scaling included");
		check(zero_band(scan({rider(chill_id, venom_magnitude, 0)}).status_tick),
		      "spell tooltip: a rider whose status never ticks quotes NO per-tick band, whatever magnitude it carries");
		check(zero_band(scan({rider(poison_id, 0, 0)}).status_tick),
		      "spell tooltip: a ticking rider with no magnitude_max quotes no per-tick band - it lands a magnitude of 0");
		check(zero_band(scan_against(empty_catalogue, {rider(poison_id, venom_magnitude, 0)}).status_tick),
		      "spell tooltip: a rider naming a status the catalogue does not hold quotes no per-tick band");
		check(scan({rider(chill_id, venom_magnitude, one_second_ms)}).status_tick.magnitude_max == venom_magnitude,
		      "spell tooltip: a row's own tick_ms makes its rider periodic over a status that does not tick");
		const game::magnitude_range venom_ticks = game::status_tick_range(venom.status_tick, 0);
		check(venom_ticks.min == game::status_tick_roll_min && venom_ticks.max == venom_magnitude,
		      "spell tooltip: an unscaled venom of 12 ticks for 1 to 12, the tick floor to the magnitude");

		// first-wins by ordinal across kinds, in both directions (else "damage always wins" would also pass)
		const spell_tooltip_numbers heal_first =
			scan({band(1, game::outcome_kind::heal, 4, 12, 0), band(2, game::outcome_kind::damage, 30, 40, 0)});
		check(heal_first.magnitude.magnitude_min == 4 && heal_first.magnitude.magnitude_max == 12,
		      "spell tooltip: a heal at the lower ordinal wins over a damage row below it");
		const spell_tooltip_numbers damage_first =
			scan({band(1, game::outcome_kind::damage, 30, 40, 0), band(2, game::outcome_kind::heal, 4, 12, 0)});
		check(damage_first.magnitude.magnitude_min == 30 && damage_first.magnitude.magnitude_max == 40,
		      "spell tooltip: a damage row at the lower ordinal wins over a heal below it");
		// rows in DESCENDING ordinal: "first" is the table's first, not the caller's
		const spell_tooltip_numbers unordered =
			scan({band(2, game::outcome_kind::heal, 4, 12, 0), band(1, game::outcome_kind::damage, 30, 40, 0)});
		check(unordered.magnitude.magnitude_min == 30,
		      "spell tooltip: the walk orders by `ordinal`, so the caller's row order cannot change it");

		// the one hop, in its two shapes after legacy world 0113: Poison Cloud's payload is only venom, Fire Wall's strikes
		// and burns; every number is checked against the one it could be mistaken for
		constexpr int cloud_spell_set = 37;
		constexpr int cloud_payload_set = 43;
		constexpr int wall_spell_set = 35;
		constexpr int wall_payload_set = 41;
		constexpr int field_lifetime_ms = 30000;
		constexpr int burn_magnitude = 10;
		constexpr int wall_strike_min = 1;
		constexpr int wall_strike_max = 6;
		const auto placer = [&outcome](int payload_set)
		{
			return outcome(1, game::outcome_kind::place_field,
			               {{"duration_ms", field_lifetime_ms},
			                {"tick_ms", one_second_ms},
			                {"field_outcome_set_id", payload_set},
			                {"magnitude_min", 99},
			                {"magnitude_max", 99}});
		};
		outcome_cells wall_burn = rider(burn_id, burn_magnitude, 0);
		wall_burn[outcome_column::ordinal] = static_cast<std::int64_t>(2);
		std::map<int, std::vector<outcome_cells>> authored;
		authored[cloud_spell_set] = {placer(cloud_payload_set)};
		authored[cloud_payload_set] = {rider(poison_id, venom_magnitude, 0)};
		authored[wall_spell_set] = {placer(wall_payload_set)};
		authored[wall_payload_set] = {band(1, game::outcome_kind::damage, wall_strike_min, wall_strike_max, 0),
		                              wall_burn};
		const std::unordered_map<int, spell_tooltip_numbers> projected =
			project_forest(authored);
		const spell_tooltip_numbers& cloud = projected.at(cloud_spell_set);
		check(cloud.has_field && cloud.field_duration_ms == field_lifetime_ms,
		      "spell tooltip: the field's LIFETIME is the place_field row's own duration_ms");
		check(zero_band(cloud.field_magnitude),
		      "spell tooltip: a cloud whose payload only poisons has NO field band, so {field_damage_*} binds nothing");
		check(cloud.field_status_ms == rider_ms && cloud.field_status_tick.magnitude_max == venom_magnitude,
		      "spell tooltip: the cloud's venom travels the hop - its duration and its per-tick band both");
		check(cloud.status_ms == 0 && zero_band(cloud.status_tick),
		      "spell tooltip: the payload's venom is not the placing spell's OWN status, so {status_duration} stays "
		      "unbound on a field spell");
		check(cloud.field_duration_ms != cloud.field_status_ms,
		      "spell tooltip: the 30 s lifetime and the 8 s venom are never the same number");
		check(!cloud.has_magnitude && zero_band(cloud.magnitude),
		      "spell tooltip: a field spell's headline band stays zero, so {damage_min} binds only per-cast");
		const spell_tooltip_numbers& wall = projected.at(wall_spell_set);
		check(wall.field_magnitude.magnitude_min == wall_strike_min && wall.field_magnitude.magnitude_max == wall_strike_max,
		      "spell tooltip: a wall's field band is the PAYLOAD set's strike, not the placing row's own 99");
		check(wall.field_status_ms == rider_ms && wall.field_status_tick.magnitude_max == burn_magnitude,
		      "spell tooltip: a wall that strikes AND burns carries both - its strike band and its burn's tick band");

		// the reference points both ways: a payload with a higher id is walked later, which is why there are two passes
		outcome_cells second_rider = rider(poison_id, venom_magnitude, 0);
		second_rider[outcome_column::ordinal] = static_cast<std::int64_t>(2);
		std::map<int, std::vector<outcome_cells>> backward;
		backward[9] = {outcome(1, game::outcome_kind::place_field,
		                       {{"duration_ms", 12000}, {"field_outcome_set_id", 2}})};
		backward[2] = {band(1, game::outcome_kind::damage, 2, 8, 0), second_rider};
		const std::unordered_map<int, spell_tooltip_numbers> resolved_backward =
			project_forest(backward);
		check(resolved_backward.at(9).field_magnitude.magnitude_min == 2 &&
		          resolved_backward.at(9).field_magnitude.magnitude_max == 8 &&
		          resolved_backward.at(9).field_status_tick.magnitude_max == venom_magnitude,
		      "spell tooltip: a payload set with a LOWER id than its placer resolves, band and rider");
		std::map<int, std::vector<outcome_cells>> forward;
		forward[2] = {outcome(1, game::outcome_kind::place_field,
		                      {{"duration_ms", 12000}, {"field_outcome_set_id", 9}})};
		forward[9] = {band(1, game::outcome_kind::damage, 2, 8, 0), second_rider};
		const std::unordered_map<int, spell_tooltip_numbers> resolved_forward =
			project_forest(forward);
		check(resolved_forward.at(2).field_magnitude.magnitude_min == 2 &&
		          resolved_forward.at(2).field_magnitude.magnitude_max == 8 &&
		          resolved_forward.at(2).field_status_tick.magnitude_max == venom_magnitude,
		      "spell tooltip: a payload set with a HIGHER id than its placer resolves (the two-pass case)");

		// a dangling reference answers no band and no crash, and the row's own lifetime stays honest
		std::map<int, std::vector<outcome_cells>> dangling;
		dangling[1] = {outcome(1, game::outcome_kind::place_field,
		                       {{"duration_ms", 5000}, {"field_outcome_set_id", 404}})};
		const std::unordered_map<int, spell_tooltip_numbers> resolved_dangling =
			project_forest(dangling);
		const spell_tooltip_numbers& orphan = resolved_dangling.at(1);
		check(zero_band(orphan.field_magnitude) && zero_band(orphan.field_status_tick) && orphan.field_status_ms == 0 &&
		          orphan.field_duration_ms == 5000,
		      "spell tooltip: a payload reference to a set that is not there yields no band and no crash");

		// the last hop: every band distinct and at its real offset, the rate bit-exact, and the row's exact byte count
		// asserted (a one-sided widening empties the catalogue)
		const auto distinct_band = [spirit_heal_rate](int seed)
		{
			game::magnitude_band made;
			made.magnitude_min = seed;
			made.magnitude_max = seed + 1;
			made.magnitude_bonus = seed + 2;
			made.scale_stat = game::stat_code::spirit;
			made.scale_floor = seed + 3;
			made.scale_percent_per = spirit_heal_rate + seed;
			return made;
		};
		const auto same_band = [](const game::magnitude_band& a, const game::magnitude_band& b)
		{
			return a.magnitude_min == b.magnitude_min && a.magnitude_max == b.magnitude_max &&
			       a.magnitude_bonus == b.magnitude_bonus && a.scale_stat == b.scale_stat &&
			       a.scale_floor == b.scale_floor && a.scale_percent_per == b.scale_percent_per;
		};
		constexpr int headline_seed = 11;
		constexpr int status_tick_seed = 21;
		constexpr int field_seed = 31;
		constexpr int field_tick_seed = 41;
		spell_cache_row wire;
		wire.id = 37;
		wire.spell_name = "poison_cloud";
		wire.display_id = "fog_green";
		wire.tooltip_magnitude = distinct_band(headline_seed);
		wire.tooltip_status_ms = 4000;
		wire.tooltip_status_tick = distinct_band(status_tick_seed);
		wire.tooltip_field_duration_ms = field_lifetime_ms;
		wire.tooltip_field_magnitude = distinct_band(field_seed);
		wire.tooltip_field_status_ms = rider_ms;
		wire.tooltip_field_status_tick = distinct_band(field_tick_seed);
		wire.circle = 5;
		wire.tick_count = 1;
		constexpr std::uint16_t gating_item_id = 30;
		wire.required_item_id = gating_item_id;
		wire.requires_wand = 1;
		const std::vector<std::uint8_t> blob = serialize_spells_blob({wire});
		// u16 row count, then per row: 23 u16 (the last, required_item_id, after the bands), a closing u8
		// (requires_wand), two length-prefixed strings, 2 i32, 1 u32 (the field lifetime) and 4 bands of 4 i32 + a
		// u16 + a u64
		constexpr std::size_t row_u16_count = 23;
		constexpr std::size_t row_i32_count = 2;
		constexpr std::size_t row_band_count = 4;
		constexpr std::size_t band_i32_count = 4;
		constexpr std::size_t documented_band_bytes = 26;
		constexpr std::size_t band_bytes =
			band_i32_count * sizeof(std::int32_t) + sizeof(std::uint16_t) + sizeof(std::uint64_t);
		check(band_bytes == documented_band_bytes, "spell blob: one magnitude_band is the 26 bytes protocol.h documents");
		const std::size_t expected_bytes = sizeof(std::uint16_t) + row_u16_count * sizeof(std::uint16_t) +
		                                   row_i32_count * sizeof(std::int32_t) + sizeof(std::uint32_t) +
		                                   row_band_count * band_bytes + sizeof(std::uint16_t) + wire.spell_name.size() +
		                                   sizeof(std::uint16_t) + wire.display_id.size() + sizeof(std::uint8_t);
		check(blob.size() == expected_bytes,
		      "spell blob: one row is exactly the byte layout the client must parse");
		const std::vector<spell_cache_row> parsed = parse_spells_blob(blob);
		check(parsed.size() == 1, "spell blob: one row in, one row out");
		if (parsed.size() == 1)
		{
			const spell_cache_row& back = parsed.front();
			check(same_band(back.tooltip_magnitude, wire.tooltip_magnitude) &&
			          same_band(back.tooltip_status_tick, wire.tooltip_status_tick) &&
			          same_band(back.tooltip_field_magnitude, wire.tooltip_field_magnitude) &&
			          same_band(back.tooltip_field_status_tick, wire.tooltip_field_status_tick),
			      "spell blob: all four tooltip bands survive the round trip field for field, the rate bit-exact");
			check(back.tooltip_status_ms == wire.tooltip_status_ms &&
			          back.tooltip_field_duration_ms == wire.tooltip_field_duration_ms &&
			          back.tooltip_field_status_ms == wire.tooltip_field_status_ms,
			      "spell blob: the three durations between the bands keep their places");
			check(back.id == wire.id && back.spell_name == wire.spell_name && back.display_id == wire.display_id &&
			          back.circle == wire.circle && back.tick_count == wire.tick_count,
			      "spell blob: every field ahead of the tooltip bands keeps the offset it had");
			check(back.required_item_id == gating_item_id && back.requires_wand == wire.requires_wand,
			      "spell blob: required_item_id then requires_wand ride last, after the four tooltip bands (HB-0388)");
		}

		return check.ok();
	}
#endif

} // namespace hb::shared::net
