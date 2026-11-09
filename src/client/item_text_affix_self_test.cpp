// HB-0840: the client's item affix checks (item_text.h affix_self_test), over a content cache built in memory.

#include "item_text.h"

#include "appearance_colors.h"
#include "content_cache.h"
#include "inventory_panel.h" // panel_item, worn_effect_total
#include "item_art.h"
#include "rich_text.h"
#include "ui_colors.h"
#include "ui_math.h" // pale_toward_white

#include "shared/game/affix.h"
#include "shared/game/localization.h"
#include "shared/net/protocol.h"
#include "shared/util/hash.h"
#include "shared/util/self_test.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::client::item_text
{
	namespace
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		namespace loc = hb::shared::game::localization;

		// the fixture's ids, chosen apart so a mix-up between them shows
		constexpr std::uint16_t sword_id = 7;
		constexpr std::uint16_t tinted_sword_id = 8;
		constexpr std::uint16_t gold_id = 1;
		constexpr std::uint16_t chestplate_id = 9;
		constexpr std::uint16_t shield_id = 10;
		constexpr std::uint16_t bow_id = 11;
		// HB-0840 G: a one-die dagger and a two-dice blade, Sharp (dice sides), Ancient (two effects), Absorption
		constexpr std::uint16_t dagger_id = 12;
		constexpr std::uint16_t two_dice_blade_id = 13;
		constexpr std::uint16_t dagger_min = 1;
		constexpr std::uint16_t dagger_max = 4;
		constexpr std::uint16_t blade_min = 2;
		constexpr std::uint16_t blade_max = 12;
		constexpr std::uint8_t two_dice = 2;
		constexpr std::uint16_t dice_sharp_id = 12;
		constexpr std::uint16_t ancient_id = 13;
		constexpr std::uint16_t absorption_id = 14;
		constexpr std::uint16_t sharp_dice_effect_id = 105;
		constexpr std::uint16_t ancient_dice_effect_id = 106;
		constexpr std::uint16_t ancient_durability_effect_id = 107;
		constexpr std::uint16_t absorption_effect_id = 108;
		constexpr std::int32_t sharp_dice_sides = 1;
		constexpr std::int32_t ancient_dice_sides = 2;
		constexpr std::int32_t ancient_durability_pct = 7;
		constexpr std::int32_t absorption_value = 9;
		// decision #2: the attributes the versions belong to, and the versions the fixture names
		constexpr std::uint16_t sharp_attribute_id = 1;
		constexpr std::uint16_t poisonous_attribute_id = 2;
		constexpr std::uint16_t mana_save_attribute_id = 3;
		constexpr std::uint16_t agile_attribute_id = 4;
		constexpr std::uint16_t strong_attribute_id = 5;
		constexpr std::uint16_t ancient_attribute_id = 6;
		constexpr std::uint16_t absorption_attribute_id = 7;
		constexpr std::uint8_t first_version = 1;
		constexpr std::uint8_t sharp_flat_version = 2;
		constexpr std::uint8_t absorption_version = 3;
		constexpr std::uint16_t chestplate_color = 14;
		constexpr std::uint16_t strong_id = 5;
		constexpr std::uint16_t strong_color = 38; // the first of 0193's 1999 weapon colours (usage 6, 38-47)
		constexpr std::uint16_t sword_color = 0;
		constexpr std::uint16_t tinted_sword_color = 12;
		constexpr std::uint16_t sharp_effect_id = 101;
		constexpr std::uint16_t poison_effect_id = 102;
		constexpr std::uint16_t mana_effect_id = 103;
		constexpr std::uint16_t sharp_id = 1;
		constexpr std::uint16_t poisonous_id = 2;
		constexpr std::uint16_t mana_save_id = 3;
		constexpr std::uint16_t unknown_affix_id = 99;
		constexpr std::uint16_t poisonous_color = 9;
		constexpr std::uint16_t dye_color = 4;
		constexpr std::uint16_t poison_status_id = 5;
		// the fixture's own Poisonous (not 0190's seed, which is 13%, 7 s, 1-3): 13% (0.1300 in ten-thousandths),
		// 8 seconds, 2-4 a tick
		constexpr std::uint16_t poison_proc_chance = 1300;
		constexpr std::uint16_t half_percent_chance = 1250; // shows as 12.5%
		constexpr std::uint16_t agile_effect_id = 104;
		constexpr std::uint16_t agile_id = 4;
		constexpr std::int32_t agile_haste_pct = 10;
		// HB-0846: Mana Converting (prefix) and the three recovery suffixes, at the versions the tooltips name
		constexpr std::uint16_t helmet_id = 14;
		constexpr std::uint16_t boots_id = 15;
		constexpr std::uint16_t mana_converting_id = 15;
		constexpr std::uint16_t health_recovery_id = 16;
		constexpr std::uint16_t mana_recovery_id = 17;
		constexpr std::uint16_t stamina_recovery_id = 18;
		constexpr std::uint16_t mana_converting_attribute_id = 10;
		constexpr std::uint16_t health_recovery_attribute_id = 11;
		constexpr std::uint16_t mana_recovery_attribute_id = 12;
		constexpr std::uint16_t stamina_recovery_attribute_id = 13;
		constexpr std::uint16_t mana_converting_effect_id = 109;
		constexpr std::uint16_t health_recovery_effect_id = 110;
		constexpr std::uint16_t mana_recovery_effect_id = 111;
		constexpr std::uint16_t stamina_recovery_effect_id = 112;
		constexpr std::uint8_t mana_converting_version = 7;
		constexpr std::uint8_t health_recovery_version = 3;
		constexpr std::uint8_t mana_recovery_version = 2;
		constexpr std::uint8_t stamina_recovery_version = 1;
		constexpr std::int32_t mana_converting_pct = 7;
		constexpr std::int32_t health_recovery_pct = 21;
		constexpr std::int32_t mana_recovery_pct = 14;
		constexpr std::int32_t stamina_recovery_pct = 7;
		constexpr int single_stack = 1; // a boot stacks to one, the only stack an affix may sit on
		constexpr int worn_durability = 100;
		constexpr std::int32_t poison_seconds = 8;
		constexpr int poison_tick_ms = 12000; // the world's default tick (combat.weapon_poison_tick_ms)
		constexpr std::int32_t poison_tick_min = 2;
		constexpr std::int32_t poison_tick_max = 4;
		constexpr std::int32_t sharp_damage = 3;
		constexpr std::int32_t mana_save_pct = 5;
		constexpr std::int32_t unit_value = 777;
		constexpr std::uint64_t copy_row_id = 4242;
		// the wire sizes the contract fixes (item_affixes_contracts.md F.4, W.6; HB-0898 appends the 4-byte uiid)
		constexpr std::size_t contract_inventory_row_bytes = 41;
		constexpr std::size_t contract_effect_row_bytes = net::item_effect_cache_row_bytes; // 26 since HB-0857

		void push(content_cache& cache, net::cache_resource resource, std::vector<std::uint8_t> bytes)
		{
			net::cache_update update;
			update.resource = static_cast<std::uint16_t>(resource);
			update.server_hash = hb::shared::util::fnv1a_64(bytes);
			update.bytes = std::move(bytes);
			static_cast<void>(cache.apply(update));
		}

		net::item_effect_cache_row effect_row(std::uint16_t id, game::item_effect kind, game::effect_trigger trigger,
		                                      std::int32_t value_min, std::int32_t value_max)
		{
			net::item_effect_cache_row row;
			row.id = id;
			row.kind = static_cast<std::uint8_t>(kind);
			row.trigger = static_cast<std::uint8_t>(trigger);
			row.value_min = value_min;
			row.value_max = value_max;
			return row;
		}

		net::item_cache_row item_def_row(std::uint16_t id, std::string name, std::uint16_t color_id,
		                                 game::item_type type)
		{
			net::item_cache_row row;
			row.id = id;
			row.item_name = std::move(name);
			row.color_id = color_id;
			row.item_type = static_cast<std::uint16_t>(type);
			return row;
		}

		// decision #2: an attribute holds the name key, kind and tint every version of it shares
		net::affix_attribute_cache_row attribute_row(std::uint16_t id, std::string name, game::affix_kind kind,
		                                             std::uint16_t color_id)
		{
			net::affix_attribute_cache_row row;
			row.id = id;
			row.internal_name = std::move(name);
			row.affix_kind = static_cast<std::uint8_t>(kind);
			row.color_id = color_id;
			return row;
		}

		// one version of an attribute: its own internal name (sharp_v1), version and effect rows
		net::affix_cache_row affix_row(std::uint16_t id, std::string name, std::uint16_t attribute_id,
		                               std::uint8_t version, std::uint16_t effect_id,
		                               std::uint16_t second_effect_id = 0)
		{
			net::affix_cache_row row;
			row.id = id;
			row.internal_name = std::move(name);
			row.attribute_id = attribute_id;
			row.version = version;
			row.effect_ids[0] = effect_id;
			row.effect_ids[1] = second_effect_id;
			return row;
		}

		// a weapon type with its range and 1999 dice count
		net::item_cache_row weapon_row(std::uint16_t id, std::string name, std::uint16_t damage_min,
		                               std::uint16_t damage_max, std::uint8_t damage_dice)
		{
			net::item_cache_row row = item_def_row(id, std::move(name), 0, game::item_type::weapon);
			row.damage_min = damage_min;
			row.damage_max = damage_max;
			row.damage_dice = damage_dice;
			return row;
		}

		// the fixture: two swords (one with a type tint), a chestplate and a shield, the affixes over their effects
		// (Strong tinted), a poison status, and the strings each resolves through
		std::unique_ptr<content_cache> fixture_cache()
		{
			std::unique_ptr<content_cache> cache = content_cache::in_memory_for_test();
			net::item_catalog_cache catalog;
			catalog.effects.push_back(effect_row(sharp_effect_id, game::item_effect::weapon_damage_bonus,
			                                     game::effect_trigger::on_equip, sharp_damage, sharp_damage));
			net::item_effect_cache_row poison = effect_row(poison_effect_id, game::item_effect::poison_on_hit,
			                                               game::effect_trigger::on_attack, poison_tick_min,
			                                               poison_tick_max);
			poison.proc_chance = poison_proc_chance;
			poison.lifetime_seconds = poison_seconds;
			poison.status_effect_id = poison_status_id;
			catalog.effects.push_back(poison);
			catalog.effects.push_back(effect_row(mana_effect_id, game::item_effect::mana_save,
			                                     game::effect_trigger::on_cast, mana_save_pct, mana_save_pct));
			catalog.effects.push_back(effect_row(agile_effect_id, game::item_effect::attack_speed_percent,
			                                     game::effect_trigger::on_equip, agile_haste_pct, agile_haste_pct));
			catalog.items.push_back(item_def_row(sword_id, "long_sword", sword_color, game::item_type::weapon));
			catalog.items.push_back(
				item_def_row(tinted_sword_id, "tinted_sword", tinted_sword_color, game::item_type::weapon));
			net::item_cache_row chestplate =
				item_def_row(chestplate_id, "chestplate", chestplate_color, game::item_type::armor);
			chestplate.equip_position = static_cast<std::uint16_t>(game::equip_position::body);
			catalog.items.push_back(chestplate);
			net::item_cache_row shield = item_def_row(shield_id, "shield", 0, game::item_type::armor);
			shield.item_sub_type = static_cast<std::uint16_t>(game::item_sub_type::shield);
			catalog.items.push_back(shield);
			// a bow: a weapon that names the ammunition it fires, so ranged
			net::item_cache_row bow = item_def_row(bow_id, "bow", 0, game::item_type::weapon);
			bow.ammo_sub_type = static_cast<std::uint8_t>(game::item_sub_type::arrow);
			catalog.items.push_back(bow);
			catalog.items.push_back(weapon_row(dagger_id, "dagger", dagger_min, dagger_max, game::single_damage_die));
			catalog.items.push_back(weapon_row(two_dice_blade_id, "two_dice_blade", blade_min, blade_max, two_dice));
			catalog.effects.push_back(effect_row(sharp_dice_effect_id, game::item_effect::weapon_damage_dice_sides,
			                                     game::effect_trigger::on_equip, sharp_dice_sides, sharp_dice_sides));
			catalog.effects.push_back(effect_row(ancient_dice_effect_id, game::item_effect::weapon_damage_dice_sides,
			                                     game::effect_trigger::on_equip, ancient_dice_sides,
			                                     ancient_dice_sides));
			catalog.effects.push_back(effect_row(ancient_durability_effect_id, game::item_effect::durability_percent,
			                                     game::effect_trigger::on_equip, ancient_durability_pct,
			                                     ancient_durability_pct));
			catalog.effects.push_back(effect_row(absorption_effect_id, game::item_effect::physical_absorb_location,
			                                     game::effect_trigger::on_equip, absorption_value, absorption_value));
			// the one gold row every items cache must hold, so the fixture logs no missing-gold error
			net::item_cache_row gold = item_def_row(gold_id, "gold", 0, game::item_type::currency);
			gold.item_sub_type = static_cast<std::uint16_t>(game::item_sub_type::gold);
			catalog.items.push_back(gold);
			// HB-0846: the helmet and boots the new affixes name, and the four effect rows (kinds 43..46, on equip)
			net::item_cache_row helmet = item_def_row(helmet_id, "helmet", 0, game::item_type::armor);
			helmet.item_sub_type = static_cast<std::uint16_t>(game::item_sub_type::helmet);
			helmet.equip_position = static_cast<std::uint16_t>(game::equip_position::head);
			catalog.items.push_back(helmet);
			net::item_cache_row boots = item_def_row(boots_id, "boots", 0, game::item_type::armor);
			boots.item_sub_type = static_cast<std::uint16_t>(game::item_sub_type::boots);
			boots.equip_position = static_cast<std::uint16_t>(game::equip_position::feet);
			catalog.items.push_back(boots);
			catalog.effects.push_back(effect_row(mana_converting_effect_id, game::item_effect::damage_to_mana,
			                                     game::effect_trigger::on_equip, mana_converting_pct,
			                                     mana_converting_pct));
			catalog.effects.push_back(effect_row(health_recovery_effect_id, game::item_effect::health_recovery_percent,
			                                     game::effect_trigger::on_equip, health_recovery_pct,
			                                     health_recovery_pct));
			catalog.effects.push_back(effect_row(mana_recovery_effect_id, game::item_effect::mana_recovery_percent,
			                                     game::effect_trigger::on_equip, mana_recovery_pct, mana_recovery_pct));
			catalog.effects.push_back(effect_row(stamina_recovery_effect_id,
			                                     game::item_effect::stamina_recovery_percent,
			                                     game::effect_trigger::on_equip, stamina_recovery_pct,
			                                     stamina_recovery_pct));
			push(*cache, net::cache_resource::items, net::serialize_items_blob(catalog));
			net::affix_catalog_cache affixes;
			affixes.attributes = {
				attribute_row(sharp_attribute_id, "sharp", game::affix_kind::prefix, 0),
				attribute_row(poisonous_attribute_id, "poisonous", game::affix_kind::prefix, poisonous_color),
				attribute_row(mana_save_attribute_id, "mana_save", game::affix_kind::suffix, 0),
				attribute_row(agile_attribute_id, "agile", game::affix_kind::prefix, 0),
				attribute_row(strong_attribute_id, "strong", game::affix_kind::prefix, strong_color),
				attribute_row(ancient_attribute_id, "ancient", game::affix_kind::prefix, 0),
				attribute_row(absorption_attribute_id, "absorption", game::affix_kind::prefix, 0),
				attribute_row(mana_converting_attribute_id, "mana_converting", game::affix_kind::prefix, 0),
				attribute_row(health_recovery_attribute_id, "health_recovery", game::affix_kind::suffix, 0),
				attribute_row(mana_recovery_attribute_id, "mana_recovery", game::affix_kind::suffix, 0),
				attribute_row(stamina_recovery_attribute_id, "stamina_recovery", game::affix_kind::suffix, 0)};
			affixes.affixes = {
				affix_row(sharp_id, "sharp_v2", sharp_attribute_id, sharp_flat_version, sharp_effect_id),
				affix_row(poisonous_id, "poisonous_v4", poisonous_attribute_id, first_version, poison_effect_id),
				affix_row(mana_save_id, "mana_save_v1", mana_save_attribute_id, first_version, mana_effect_id),
				affix_row(agile_id, "agile_v1", agile_attribute_id, first_version, agile_effect_id),
				affix_row(strong_id, "strong_v2", strong_attribute_id, first_version, sharp_effect_id),
				affix_row(dice_sharp_id, "sharp_v1", sharp_attribute_id, first_version, sharp_dice_effect_id),
				affix_row(ancient_id, "ancient_v1", ancient_attribute_id, first_version, ancient_dice_effect_id,
				          ancient_durability_effect_id),
				affix_row(absorption_id, "absorption_v3", absorption_attribute_id, absorption_version,
				          absorption_effect_id),
				affix_row(mana_converting_id, "mana_converting_v7", mana_converting_attribute_id,
				          mana_converting_version, mana_converting_effect_id),
				affix_row(health_recovery_id, "health_recovery_v3", health_recovery_attribute_id,
				          health_recovery_version, health_recovery_effect_id),
				affix_row(mana_recovery_id, "mana_recovery_v2", mana_recovery_attribute_id, mana_recovery_version,
				          mana_recovery_effect_id),
				affix_row(stamina_recovery_id, "stamina_recovery_v1", stamina_recovery_attribute_id,
				          stamina_recovery_version, stamina_recovery_effect_id)};
			push(*cache, net::cache_resource::affixes, net::serialize_affixes_blob(affixes));
			net::status_effect_cache_row status;
			status.id = poison_status_id;
			status.internal_name = "poison";
			push(*cache, net::cache_resource::status_effects, net::serialize_status_effects_blob({status}));
			// loc_affix names only (F.9); the item, effect and status strings ride their own slices
			push(*cache, net::cache_resource::loc_affix,
			     net::serialize_localization_blob(
					 {{loc::key(loc::ns_affix, "mana_save", loc::field_name), "of Mana Save"},
			          {loc::key(loc::ns_affix, "poisonous", loc::field_name), "Poisonous"},
			          {loc::key(loc::ns_affix, "sharp", loc::field_name), "Sharp"},
			          {loc::key(loc::ns_affix, "mana_converting", loc::field_name), "Mana Converting"},
			          {loc::key(loc::ns_affix, "health_recovery", loc::field_name), "of Health Recovery"},
			          {loc::key(loc::ns_affix, "mana_recovery", loc::field_name), "of Mana Recovery"},
			          {loc::key(loc::ns_affix, "stamina_recovery", loc::field_name), "of Stamina Recovery"}}));
			push(*cache, net::cache_resource::loc_item,
			     net::serialize_localization_blob(
					 {{loc::key(loc::ns_item, "long_sword", loc::field_name), "Long Sword"},
			          {loc::key(loc::ns_item, "chestplate", loc::field_name), "Chestplate"},
			          {loc::key(loc::ns_item, "helmet", loc::field_name), "Helmet"},
			          {loc::key(loc::ns_item, "boots", loc::field_name), "Boots"}}));
			push(*cache, net::cache_resource::loc_effect,
			     net::serialize_localization_blob(
					 {{loc::key(loc::ns_effect, "poison_on_hit", loc::field_description),
			           "{inflicts} {status} {duration}, dealing {value_min}-{value_max} damage {tick_interval}."},
			          {loc::key(loc::ns_effect, "weapon_damage_bonus", loc::field_description),
			           "Adds {value_min} damage."},
			          {loc::key(loc::ns_effect, "weapon_damage_dice_sides", loc::field_description),
			           "Maximum damage {max_damage_gain}."},
			          {loc::key(loc::ns_effect, "durability_percent", loc::field_description),
			           "+{value_min}% durability."},
			          {loc::key(loc::ns_effect, "physical_absorb_location", loc::field_description),
			           "Absorbs {value_min} more physical damage {location}."},
			          {loc::key(loc::ns_effect, "damage_to_mana", loc::field_description),
			           "Converts {value_min}% of damage taken into mana."},
			          {loc::key(loc::ns_effect, "health_recovery_percent", loc::field_description),
			           "Health recovery +{value_min}%."},
			          {loc::key(loc::ns_effect, "mana_recovery_percent", loc::field_description),
			           "Mana recovery +{value_min}%."},
			          {loc::key(loc::ns_effect, "stamina_recovery_percent", loc::field_description),
			           "Stamina recovery +{value_min}%."}}));
			push(*cache, net::cache_resource::loc_status,
			     net::serialize_localization_blob(
					 {{loc::key(loc::ns_status_effect, "poison", loc::field_name), "Poisoned"}}));
			return cache;
		}

		std::string plain_of(const std::string& markup)
		{
			return rich_text::plain_text(rich_text::parse(markup, {}, rich_text::all_syntax));
		}

		void check_names(hb::shared::util::self_test_checks& check, const content_cache& content)
		{
			check(instance_name(content, "long_sword", game::no_affix) == "Long Sword",
			      "item affix: no affix keeps the bare name");
			check(instance_name(content, "long_sword", sharp_id) == "Sharp Long Sword",
			      "item affix: a prefix goes before the name (item.name.with_prefix)");
			check(instance_name(content, "long_sword", mana_save_id) == "Long Sword of Mana Save",
			      "item affix: a suffix goes after the name (item.name.with_suffix)");
			check(instance_name(content, "long_sword", unknown_affix_id) == "Long Sword",
			      "item affix: an uncached affix id shows the bare name, never an error");
			check(instance_name(content, "unlocalized_axe", sharp_id) == "Sharp unlocalized_axe",
			      "item affix: an unlocalized item keeps its raw name inside the composed one");
			// G.10: every version reads its attribute's one name; an unnamed one shows its raw internal name
			check(instance_name(content, "long_sword", dice_sharp_id) == "Sharp Long Sword" &&
			          instance_name(content, "long_sword", ancient_id) == "ancient Long Sword",
			      "item affix: a version takes its attribute's shared name, its raw internal name until delivered");
			const net::affix_cache_row* absorption = content.affix_of(absorption_id);
			const net::affix_attribute_cache_row* attribute =
				absorption != nullptr ? content.affix_attribute_of(*absorption) : nullptr;
			check(absorption != nullptr && absorption->version == absorption_version && attribute != nullptr &&
			          attribute->internal_name == "absorption",
			      "item affix: an affix version carries its version and finds its attribute (decision #2)");
		}

		void check_tints(hb::shared::util::self_test_checks& check, const content_cache& content)
		{
			check(item_art::color_of_copy(content, tinted_sword_id, dye_color, poisonous_id).id == dye_color,
			      "item affix: color_of_copy - the dye wins over the affix and the type");
			check(item_art::color_of_copy(content, tinted_sword_id, 0, poisonous_id).id == poisonous_color,
			      "item affix: color_of_copy - the affix tint wins over the type colour");
			check(item_art::color_of_copy(content, tinted_sword_id, 0, sharp_id).id == tinted_sword_color,
			      "item affix: color_of_copy - an affix with no tint falls back to the type colour");
			check(item_art::color_of_copy(content, sword_id, 0, game::no_affix).id == 0,
			      "item affix: color_of_copy - nothing tinted stays untinted");
			check(item_art::color_of_copy(content, sword_id, 0, unknown_affix_id).id == 0,
			      "item affix: color_of_copy - an uncached affix adds no tint");
			// an affix tints weapons only (user ruling, 2026-11-03): armour and shields keep their own colour, a dye
			// still wins on them, and the pale name ink follows the same tint
			constexpr color plain{11, 22, 33, 255};
			check(item_art::color_of_copy(content, sword_id, 0, strong_id).id == strong_color &&
			          copy_name_ink(content, sword_id, 0, strong_id, plain) != plain,
			      "item affix: a Strong sword takes the affix tint, name ink included");
			const net::item_cache_row* bow = content.item_of(bow_id);
			check(bow != nullptr &&
			          game::affix_item_class_of(bow->item_type, bow->item_sub_type, bow->equip_position, bow->max_stack,
			                                    bow->ammo_sub_type) == game::affix_item_class::ranged &&
			          item_art::color_of_copy(content, bow_id, 0, strong_id).id == strong_color,
			      "item affix: a Strong bow (ranged) takes the affix tint");
			check(item_art::color_of_copy(content, chestplate_id, 0, strong_id).id == chestplate_color &&
			          item_art::color_of_copy(content, shield_id, 0, strong_id).id == 0 &&
			          copy_name_ink(content, shield_id, 0, strong_id, plain) == plain,
			      "item affix: a Strong chestplate or shield takes no affix tint, name ink included");
			check(item_art::color_of_copy(content, chestplate_id, dye_color, strong_id).id == dye_color,
			      "item affix: a dyed affixed chestplate follows its dye");
		}

		void check_name_ink(hb::shared::util::self_test_checks& check)
		{
			constexpr color plain{11, 22, 33, 255};
			constexpr color red{255, 0, 0, 255};
			constexpr color white{255, 255, 255, 255};
			check(name_ink(appearance::item_color{}, 1, plain) == plain, "item affix: an untinted name keeps its own ink");
			const appearance::item_color tinted{1, hb::shared::game::appearance_usage::item};
			check(name_ink(tinted, hb::shared::game::no_affix, plain) == plain &&
			          !tint_name_ink(tinted, hb::shared::game::no_affix).has_value(),
			      "item affix: an unaffixed tinted name keeps its own ink (HB-0849)");
			check(name_ink(tinted, 1, plain) != plain, "item affix: an affixed tinted name takes the pale ink");
			check(pale_toward_white(red, 0.0f) == red, "item affix: a pale shift of 0 changes nothing");
			check(pale_toward_white(red, 1.0f) == white, "item affix: a pale shift of 1 is white");
			const color pale = pale_toward_white(red, ui_colors::item_name_pale_factor);
			check(pale.r == red.r && pale.g == pale.b && pale.g > 0 && pale.g < white.g,
			      "item affix: the name ink keeps the hue, full brightness, saturation cut");
			constexpr std::uint8_t half_alpha = 128;
			check(pale_toward_white(color{0, 0, 0, half_alpha}, 1.0f).a == half_alpha,
			      "item affix: the pale shift keeps alpha");
			// an add row's offsets over mid grey (128): +50 red, -30 green, 0 blue
			constexpr std::int16_t add_red = 50;
			constexpr std::int16_t add_green = -30;
			constexpr color expected_add_swatch{178, 98, 128, 255};
			const color add_swatch =
				appearance::swatch_of(appearance::palette_tint{game::tint_blend::add, add_red, add_green, 0});
			check(add_swatch == expected_add_swatch, "item affix: an add tint's swatch is its offset over mid grey");
		}

		void check_affix_line(hb::shared::util::self_test_checks& check, const content_cache& content)
		{
			const net::affix_cache_row* poisonous = content.affix_of(poisonous_id);
			check(poisonous != nullptr && poisonous->effect_ids[0] == poison_effect_id,
			      "item affix: the affixes cache holds its rows");
			if (poisonous == nullptr)
			{
				return;
			}
			// decision #6: the tick interval from world_rules; none sent drops the phrase cleanly
			const effect_context ticking{nullptr, poison_tick_ms};
			const std::vector<std::string> poison_lines = affix_lines(content, *poisonous, ticking);
			const std::vector<std::string> untimed_lines = affix_lines(content, *poisonous);
			check(poison_lines.size() == 1 &&
			          plain_of(poison_lines[0]) ==
			              "On hit: 13% chance to inflict Poisoned for 8 seconds, dealing 2-4 damage every 12 seconds.",
			      "item affix: Poisonous fills {inflicts} {status} {duration} {tick_interval}, led by On hit");
			check(untimed_lines.size() == 1 &&
			          plain_of(untimed_lines[0]) ==
			              "On hit: 13% chance to inflict Poisoned for 8 seconds, dealing 2-4 damage.",
			      "item affix: with no poison tick sent the interval phrase drops with its space");
			const net::affix_cache_row* sharp = content.affix_of(sharp_id);
			const std::vector<std::string> sharp_lines =
				sharp != nullptr ? affix_lines(content, *sharp) : std::vector<std::string>{};
			check(sharp_lines.size() == 1 && plain_of(sharp_lines[0]) == "Adds 3 damage.",
			      "item affix: an on_equip affix line is its effect's description, with no lead (F.9)");
			const net::item_effect_cache_row* poison = content.item_effect_of(poison_effect_id);
			if (poison == nullptr)
			{
				return;
			}
			net::item_effect_cache_row half = *poison;
			half.proc_chance = half_percent_chance;
			check(plain_of(effect_markup(content, half)).starts_with("On hit: 12.5% chance"),
			      "item affix: {inflicts} shows a part percent to two decimals at most (12.5%)");
			// G.5: 1999 poison lands on every hit and has no lifetime
			net::item_effect_cache_row always = *poison;
			always.proc_chance = game::affix_roll_chance_scale;
			always.lifetime_seconds = 0;
			check(plain_of(effect_markup(content, always, ticking)) ==
			          "On hit: inflicts Poisoned until resisted, dealing 2-4 damage every 12 seconds.",
			      "item affix: a sure poison with no lifetime reads 'inflicts ... until resisted'");
			net::item_effect_cache_row unknown_status = *poison;
			unknown_status.status_effect_id = unknown_affix_id;
			check(plain_of(effect_markup(content, unknown_status)).find("{status}") != std::string::npos,
			      "item affix: {status} stays raw until its status row is delivered");
			check(affix_value_of(content, sharp_id, game::item_effect::weapon_damage_bonus) == sharp_damage &&
			          affix_value_of(content, sharp_id, game::item_effect::mana_save) == 0,
			      "item affix: affix_value_of reads only its own kind");
		}

		// HB-0840 G: Ancient's two lines, the dice range, and Absorption's location
		void check_fidelity(hb::shared::util::self_test_checks& check, const content_cache& content)
		{
			const net::affix_cache_row* ancient = content.affix_of(ancient_id);
			const std::vector<std::string> ancient_lines =
				ancient != nullptr ? affix_lines(content, *ancient) : std::vector<std::string>{};
			check(ancient_lines.size() == 2 && plain_of(ancient_lines[0]) == "Maximum damage +2 per damage die." &&
			          plain_of(ancient_lines[1]) == "+7% durability.",
			      "item affix: Ancient writes one line per effect, dice (per die, no weapon) then durability (G.8)");
			// decision #4: on a known weapon the dice line is the real gain, sides x its damage_dice
			const net::affix_cache_row* dice_sharp = content.affix_of(dice_sharp_id);
			const auto gain_line = [&content, dice_sharp](std::uint16_t item_id)
			{
				const std::vector<std::string> lines =
					dice_sharp != nullptr ? affix_lines(content, *dice_sharp, {content.item_of(item_id)})
					                      : std::vector<std::string>{};
				return lines.size() == 1 ? plain_of(lines[0]) : std::string{};
			};
			check(gain_line(dagger_id) == "Maximum damage +1." && gain_line(two_dice_blade_id) == "Maximum damage +2.",
			      "item affix: Sharp's line reads its real gain - +1 on a one-die dagger, +2 on a two-dice blade");
			check(affix_value_of(content, ancient_id, game::item_effect::durability_percent) ==
			              ancient_durability_pct &&
			          affix_value_of(content, ancient_id, game::item_effect::weapon_damage_dice_sides) ==
			              ancient_dice_sides,
			      "item affix: affix_value_of reads every effect slot");
			// the tooltip's range: flat bonus on both ends, dice sides on the max once per die (G.6)
			const auto range_of = [&content](std::uint16_t item_id)
			{
				const net::item_cache_row* def = content.item_of(item_id);
				return def == nullptr
					       ? game::affix_damage_range{}
					       : game::affixed_damage_range(
							     def->damage_min, def->damage_max,
							     affix_value_of(content, dice_sharp_id, game::item_effect::weapon_damage_bonus),
							     affix_value_of(content, dice_sharp_id, game::item_effect::weapon_damage_dice_sides),
							     def->damage_dice);
			};
			const game::affix_damage_range dagger = range_of(dagger_id);
			const game::affix_damage_range blade = range_of(two_dice_blade_id);
			check(dagger.min == dagger_min && dagger.max == dagger_max + sharp_dice_sides &&
			          blade.min == blade_min && blade.max == blade_max + sharp_dice_sides * two_dice,
			      "item affix: Sharp adds one side per die - a one-die dagger 1-5, a two-dice blade 2-14");
			const net::affix_cache_row* absorption = content.affix_of(absorption_id);
			if (absorption == nullptr)
			{
				check(false, "item affix: the Absorption row is cached");
				return;
			}
			const std::vector<std::string> on_body =
				affix_lines(content, *absorption, {content.item_of(chestplate_id)});
			const std::vector<std::string> unknown_piece = affix_lines(content, *absorption);
			check(on_body.size() == 1 && plain_of(on_body[0]) == "Absorbs 9 more physical damage on the body." &&
			          unknown_piece.size() == 1 &&
			          plain_of(unknown_piece[0]) == "Absorbs 9 more physical damage on this piece.",
			      "item affix: Absorption names the piece's hit location, else 'on this piece' (G.7)");
			// every slot's phrase, where the server applies it: a suit at all four, a cape nowhere
			const auto absorbs_at = [&content, absorption](game::equip_position position)
			{
				net::item_cache_row piece;
				piece.equip_position = static_cast<std::uint16_t>(position);
				const std::vector<std::string> lines = affix_lines(content, *absorption, {&piece});
				return lines.size() == 1 ? plain_of(lines[0]) : std::string{};
			};
			check(absorbs_at(game::equip_position::pants) == "Absorbs 9 more physical damage on the legs." &&
			          absorbs_at(game::equip_position::under_armor) == "Absorbs 9 more physical damage on the arms." &&
			          absorbs_at(game::equip_position::head) == "Absorbs 9 more physical damage on the head." &&
			          absorbs_at(game::equip_position::full_body) ==
			              "Absorbs 9 more physical damage at every hit location." &&
			          absorbs_at(game::equip_position::back) == "Absorbs 9 more physical damage on no hit location.",
			      "item affix: {location} reads legs, arms, head, a suit's every location and a cape's none");
			// server parity (copy_effects): a type's own dice-sides slot adds to its affix's
			effect_slots type_slots{};
			type_slots[0] = sharp_dice_effect_id;
			check(copy_effect_value(content, type_slots, ancient_id, game::item_effect::weapon_damage_dice_sides) ==
			          sharp_dice_sides + ancient_dice_sides,
			      "item affix: copy_effect_value sums the type's slots and the affix's");
		}

		// HB-0846: Mana Converting and the recovery suffixes - names, tooltip lines, effect keys and the boots class
		void check_recovery_affixes(hb::shared::util::self_test_checks& check, const content_cache& content)
		{
			check(instance_name(content, "chestplate", mana_converting_id) == "Mana Converting Chestplate",
			      "item affix: Mana Converting is a prefix before the piece's name");
			check(instance_name(content, "helmet", mana_recovery_id) == "Helmet of Mana Recovery",
			      "item affix: Mana Recovery is a suffix after the helmet's name");
			check(instance_name(content, "boots", stamina_recovery_id) == "Boots of Stamina Recovery",
			      "item affix: Stamina Recovery is a suffix after the boots' name");
			check(instance_name(content, "boots", mana_converting_id) == "Mana Converting Boots",
			      "item affix: Mana Converting reads on boots too");
			const auto line_of = [&content](std::uint16_t affix_id)
			{
				const net::affix_cache_row* row = content.affix_of(affix_id);
				const std::vector<std::string> lines =
					row != nullptr ? affix_lines(content, *row) : std::vector<std::string>{};
				return lines.size() == 1 ? plain_of(lines[0]) : std::string{};
			};
			check(line_of(mana_converting_id) == "Converts 7% of damage taken into mana.",
			      "item affix: Mana Converting's line reads its percent");
			check(line_of(health_recovery_id) == "Health recovery +21%.",
			      "item affix: Health Recovery's line reads its percent");
			check(line_of(mana_recovery_id) == "Mana recovery +14%.",
			      "item affix: Mana Recovery's line reads its percent");
			check(line_of(stamina_recovery_id) == "Stamina recovery +7%.",
			      "item affix: Stamina Recovery's line reads its percent");
			check(!game::item_effect_key(game::item_effect::damage_to_mana).empty() &&
			          !game::item_effect_key(game::item_effect::health_recovery_percent).empty() &&
			          !game::item_effect_key(game::item_effect::mana_recovery_percent).empty() &&
			          !game::item_effect_key(game::item_effect::stamina_recovery_percent).empty(),
			      "item affix: kinds 43..46 each have an item_effect_key");
			check(game::affix_item_class_of(static_cast<int>(game::item_type::armor),
			                                static_cast<int>(game::item_sub_type::boots),
			                                static_cast<int>(game::equip_position::feet), single_stack, 0) ==
			          game::affix_item_class::boots,
			      "item affix: sub-type boots (31) classes as boots");
		}

		void check_worn_total(hb::shared::util::self_test_checks& check, const content_cache& content)
		{
			// two worn Agile swords, one broken: only the whole one hastes (the server's profile skips broken gear)
			panel_item whole;
			whole.affix_id = agile_id;
			whole.max_durability = worn_durability;
			whole.current_durability = worn_durability;
			panel_item broken = whole;
			broken.current_durability = 0;
			const std::array<panel_item, 2> worn{whole, broken};
			check(worn_effect_total(content, worn, game::item_effect::attack_speed_percent) == agile_haste_pct,
			      "item affix: worn_effect_total skips a broken piece's Agile");
			check(worn_effect_total(content, worn, game::item_effect::weapon_damage_bonus) == 0,
			      "item affix: worn_effect_total sums only the asked kind");
		}

		void check_wire(hb::shared::util::self_test_checks& check)
		{
			net::inventory_update empty;
			net::inventory_update one;
			net::inventory_item row;
			row.id = copy_row_id;
			row.item_id = sword_id;
			row.color_id = dye_color;
			row.affix.affix_id = poisonous_id;
			row.unit_value = unit_value;
			one.items.push_back(row);
			const net::message sent = one.serialize();
			check(sent.payload.size() - empty.serialize().payload.size() == contract_inventory_row_bytes,
			      "item affix: an inventory row is 41 bytes");
			const std::optional<net::inventory_update> read = net::inventory_update::deserialize(sent);
			check(read.has_value() && read->items.size() == 1 && read->items[0].affix.affix_id == poisonous_id &&
			          read->items[0].unit_value == unit_value && read->items[0].color_id == dye_color,
			      "item affix: an inventory row reads back its affix_id, unit_value and dye");
			net::item_catalog_cache none;
			net::item_catalog_cache with_effect;
			net::item_effect_cache_row effect =
				effect_row(poison_effect_id, game::item_effect::poison_on_hit, game::effect_trigger::on_attack,
				           poison_tick_min, poison_tick_max);
			effect.proc_chance = poison_proc_chance;
			effect.lifetime_seconds = poison_seconds;
			effect.status_effect_id = poison_status_id;
			with_effect.effects.push_back(effect);
			const std::vector<std::uint8_t> bytes = net::serialize_items_blob(with_effect);
			check(bytes.size() - net::serialize_items_blob(none).size() == contract_effect_row_bytes,
			      "item affix: an item effect row is 20 bytes");
			const net::item_catalog_cache parsed = net::parse_items_blob(bytes);
			check(parsed.effects.size() == 1 && parsed.effects[0].proc_chance == poison_proc_chance &&
			          parsed.effects[0].lifetime_seconds == poison_seconds &&
			          parsed.effects[0].status_effect_id == poison_status_id,
			      "item affix: an effect row reads back proc_chance, lifetime_seconds and status_effect_id");
		}
	} // namespace

	bool affix_self_test()
	{
		static bool s_ran = false; // once per process, however many screens are built
		if (s_ran)
		{
			return true;
		}
		s_ran = true;
		hb::shared::util::self_test_checks check;
		const std::unique_ptr<content_cache> cache = fixture_cache();
		check_names(check, *cache);
		check_tints(check, *cache);
		check_name_ink(check);
		check_affix_line(check, *cache);
		check_fidelity(check, *cache);
			check_recovery_affixes(check, *cache);
		check_worn_total(check, *cache);
		check_wire(check);
		return check.ok();
	}

} // namespace hb::client::item_text

#endif
