#include "schema/models/models.h"
#include "shared/game/appearance.h"
#include "shared/game/chat_command_parse.h"
#include "shared/game/entity.h"
#include "shared/game/gameobject.h"
#include "shared/game/herbalism.h"
#include "shared/game/item.h"
#include "shared/game/map_difficulty.h"
#include "shared/game/profession.h"

#include <format>
#include <string>
#include <string_view>

// world - authored content, the one schema whose rows ship with it (seed: stage/server/db/world/data/); ensured first. A
// map's or spell's id is never reassigned to other content: its key would silently re-point a saved character.

namespace hb::shared::schema::models
{

	// Each model file has its own build(); the anonymous namespace keeps the three apart.
	namespace
	{

		schemata::Model build()
		{
			namespace game = hb::shared::game;
			schemata::Model model;
			declare_collations(model);

			{
				// HB-0840 (design review #2): one 1999 attribute (Sharp, Ancient, ...), what every version of it shares. Its
				// name is localization affix.<internal_name>.name.
				table_builder t("affix_attributes");
				// Identity. Authored ids, written explicitly (key() without rowid() keeps the CHECK, ER 3818); a u16 on the wire.
				t.integer("id").key().check(std::format("id BETWEEN 1 AND {}", static_cast<int>(game::affix_id_max)));
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				// Placement: game::affix_kind (1 prefix, 2 suffix) and the game::affix_item_class bits it may sit on.
				t.integer("affix_kind").check(std::format("affix_kind BETWEEN {} AND {}", static_cast<int>(game::affix_kind_first),
				                                          static_cast<int>(game::affix_kind_last)));
				t.integer("item_classes").check(std::format("item_classes BETWEEN 1 AND {}",
				                                            static_cast<int>(game::affix_item_class_all)));
				// The classes before the boots bit (HB-0846): 1..15.
				t.retire_check("item_classes BETWEEN 1 AND 15");
				// Appearance: the copy's tint, an appearance_colors usage-6 id; 0 = none of its own. Not a key, as items.color_id.
				t.integer("color_id").defaults("0").check("color_id >= 0");
				model.add_table(t.take());
			}

			{
				// HB-0840: one affix = one 1999 attribute at one value (version), its own item_effects rows and price rule
				// (contract G); its name, placement and tint are its attribute's. Each effect's own description is a tooltip
				// line. A copy carries at most one (item_affixes.md). Which kinds and triggers an affix's effect may have, the
				// on-hit weapon rule and "no item type shares the effect" cross tables, so they are server load faults.
				table_builder t("affixes");
				// Identity. Authored ids, written explicitly (key() without rowid() keeps the CHECK, ER 3818).
				// The id travels as a u16 (affix_id_max). internal_name (<attribute>_v<version>) is /createitem's name for it.
				t.integer("id").key().check(std::format("id BETWEEN 1 AND {}", static_cast<int>(game::affix_id_max)));
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				// Attribute and version: one affix per (attribute, 1999 value).
				t.integer("attribute_id");
				t.integer("version").check(std::format("version BETWEEN 1 AND {}", affix_version_max));
				// Placement: NULL = the attribute's item_classes; else a subset of them (a version that fits fewer pieces).
				t.integer("item_classes").null().check(std::format("item_classes BETWEEN 1 AND {}",
				                                                  static_cast<int>(game::affix_item_class_all)));
				// Effects: what the affix does, up to four item_effects rows no other affix shares (G.8), filled from slot 1
				// as items.effect_id1..4. FIXED (user rule, 2026-11-03): a variant is a new affix with its own rows, and
				// editing a row changes every copy at once. effect_id1 is required; NULL = an empty slot. Slots 2-4 are
				// indexed, not UNIQUE: a unique column is never NULL (user rule, 2026-09-16), and an id repeated across slots
				// or affixes is a server load fault either way.
				// Was effect_id: dropped and added, not renamed (R51: Schemata's one-ALTER rename of a keyed, CHECKed column
				// fails 1846 on MySQL; DEV's affixes was empty, user option B, 2026-11-03).
				t.integer("effect_id1").unique().check("effect_id1 >= 1");
				t.integer("effect_id2").null().check("effect_id2 >= 1");
				t.integer("effect_id3").null().check("effect_id3 >= 1");
				t.integer("effect_id4").null().check("effect_id4 >= 1");
				// Uniqueness (HB-0843): the group a copy with this affix joins; NULL = none.
				t.integer("unique_group_id").null().check("unique_group_id >= 1");
				// Price (D11): a copy's value = items.value x price_multiplier_pct / 100 + price_flat.
				t.integer("price_flat").defaults("0").check("price_flat >= 0");
				t.integer("price_multiplier_pct").defaults("100").check("price_multiplier_pct >= 100");
				t.references("attribute_id", "affix_attributes", "id", schemata::ReferentialAction::no_action);
				// Leads with attribute_id, so it also serves that key.
				t.unique_index("UX_affixes_attribute_id_version", {"attribute_id", "version"});
				t.references("effect_id1", "item_effects", "id", schemata::ReferentialAction::no_action);
				t.references("unique_group_id", "unique_groups", "id", schemata::ReferentialAction::no_action);
				t.index("idx_affixes_unique_group_id", {"unique_group_id"});
				for (const std::string_view slot : {"effect_id2", "effect_id3", "effect_id4"})
				{
					t.references(std::string(slot), "item_effects", "id", schemata::ReferentialAction::no_action);
					t.index(std::format("idx_affixes_{}", slot), {std::string(slot)});
				}
				t.table_check("ck_affixes_effect_slot3_after_slot2", "effect_id3 IS NULL OR effect_id2 IS NOT NULL");
				t.table_check("ck_affixes_effect_slot4_after_slot3", "effect_id4 IS NULL OR effect_id3 IS NOT NULL");
				model.add_table(t.take());
			}

			{
				// HB-0843: a named uniqueness group. A copy that reaches it (through its item type, a type effect, its affix or
				// an affix effect) counts toward max_count. scope is a game::unique_scope (shared/game/item.h): 1 owned (bag +
				// worn), 2 equipped (worn). Display name: localization item.unique_group.<internal_name>.name. id is a row id
				// (the wire carries it as a u16, so the server refuses ids above game::unique_group_id_max at load; MySQL
				// refuses a CHECK on an AUTO_INCREMENT column, ER 3818).
				table_builder t("unique_groups");
				t.integer("id").key().rowid();
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				t.integer("scope").check(std::format("scope BETWEEN {} AND {}", static_cast<int>(game::unique_scope_first),
				                                      static_cast<int>(game::unique_scope_last)));
				t.integer("max_count").defaults("1").check(std::format("max_count BETWEEN {} AND {}",
				                                                      game::unique_group_max_count_min,
				                                                      game::unique_group_max_count_max));
				model.add_table(t.take());
			}

			{
				// HB-0856: a named group of creatures an item bonus can target (item_effects.creature_category_id).
				table_builder t("creature_categories");
				t.integer("id").key().check("id >= 1");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				model.add_table(t.take());
			}

			{
				// HB-0856: which creatures are in a category. Removing a category drops its memberships.
				table_builder t("creature_category_members");
				t.integer("category_id").key();
				t.integer("creature_id").key();
				t.references("category_id", "creature_categories", "id", schemata::ReferentialAction::cascade);
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::no_action);
				// creature_id is second in the primary key, so its foreign key needs an index of its own.
				t.index("idx_creature_category_members_creature_id", {"creature_id"});
				model.add_table(t.take());
			}

			{
				// HB-0840: a named list of affixes an item rolls from (items.affix_store_id).
				table_builder t("affix_stores");
				t.integer("id").key().check("id >= 1");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				model.add_table(t.take());
			}

			{
				// HB-0840: one affix a store can roll. Rolled rarest first, the first success wins, no sum limit (plan sect. 5).
				table_builder t("affix_store_entries");
				// Identity. Both CASCADE: removing an affix also takes it out of every store, never blocked (contract F.8).
				t.integer("store_id").key();
				t.integer("affix_id").key();
				// Roll: a fraction, 1.0 = always, 0 = parked.
				t.decimal("roll_chance", chance_precision, chance_scale).check("roll_chance BETWEEN 0 AND 1");
				t.references("store_id", "affix_stores", "id", schemata::ReferentialAction::cascade);
				t.references("affix_id", "affixes", "id", schemata::ReferentialAction::cascade);
				// affix_id is second in the primary key, so its foreign key needs an index of its own.
				t.index("idx_affix_store_entries_affix_id", {"affix_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("archetype_presets");
				t.integer("id").key().rowid();
				t.text("code").unique().max_length(authored_name_max_length);
				// HB-0644: creation points ALLOCATED above net::character_stat_base, which the server adds and is never
				// stored; each stat takes 0..character_creation_stat_points_max and a row spends all the points.
				namespace net = hb::shared::net;
				const std::string points_range = std::format(" BETWEEN 0 AND {}", net::character_creation_stat_points_max);
				for (const std::string_view stat : {"strength", "vitality", "dexterity", "intelligence", "magic", "spirit", "agility"})
				{
					t.integer(std::string(stat)).check(std::string(stat) + points_range);
				}
				t.table_check("ck_archetype_presets_points_spent",
				              std::format("strength + vitality + dexterity + intelligence + magic + spirit + agility = {}",
				                          net::character_creation_points));
				model.add_table(t.take());
			}

			{
				// HB-0629: a character's path - the creation set and the sets the path NPC offers. player
				// characters.archetype_id points here by a real key: an id is never reassigned.
				table_builder t("archetypes");
				// Identity. Authored ids, written explicitly (no rowid), so id > 0 holds; fits a u8 on the wire.
				t.integer("id").key().check("id > 0");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				// Text: localization key of the name (archetype.<internal_name>.name).
				t.text("name_key").max_length(localization_key_max_length);
				// The path dialog's button order.
				t.integer("sort_order").defaults("0").check("sort_order >= 0");
				// 1 = granted by character creation and never offered by the NPC.
				t.integer("granted_at_creation").defaults("0").flag();
				// RETIRED, ignored (user 2026-10-18: a path grants its starter_spells list, 0107). Kept only because 0102
				// writes it; drop at the next world baseline re-cut.
				t.integer("grants_qualifying_spells").defaults("0").flag();
				model.add_table(t.take());
			}

			{
				table_builder t("aspects");
				// Ids are authored and always written explicitly: key() and no rowid(), so MySQL takes the
				// id > 0 CHECK and the self-parent rule (ER 3818 refuses a CHECK on an AUTO_INCREMENT column).
				t.integer("id").key().check("id > 0");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				t.integer("parent_id").null();
				t.references("parent_id", "aspects", "id", schemata::ReferentialAction::no_action);
				t.index("idx_aspects_parent_id", {"parent_id"});
				// Stored on the parent_id column, but it names id as well, so it is a row rule.
				t.table_check("ck_aspects_not_own_parent", "parent_id IS NULL OR parent_id <> id");
				model.add_table(t.take());
			}

			{
				// HB-0478: one row per chat command; the server maps the id to its class (chat_command_id).
				table_builder t("chat_commands");
				// Identity. Authored ids, never reused: the server's chat_command_id enum holds them.
				t.integer("id").key().check("id > 0");
				// The word typed after '/', lower case.
				t.text("invoker").unique().max_length(chat_command_invoker_max_length).check("invoker = lower(invoker)");
				// Gate: the lowest role level that may run it (roles.role_level).
				t.integer("role_level");
				// Text: localization key of the description.
				t.text("description_key").max_length(chat_command_description_key_max_length);
				// The help list's group, chat_command_category: 0 general, 1 admin, 2 movement, 3 items, 4 social (HB-0529).
				t.integer("category").defaults("0").check("category IN (0, 1, 2, 3, 4)");
				t.references("role_level", "roles", "role_level", schemata::ReferentialAction::no_action);
				t.index("idx_chat_commands_role_level", {"role_level"});
				model.add_table(t.take());
			}

			{
				// HB-0478: a command's parameters, in typed order.
				table_builder t("chat_command_parameters");
				// Identity.
				t.integer("command_id").key();
				t.integer("position").key().check("position >= 0");
				// Shape. value_kind: 1 int, 2 uint, 3 text_word, 4 text_rest, 5 player_name, 6 item_ref, 7 creature_ref,
				// 8 map_ref, 9 bool, 10 held_item_ref, 11 affix_ref (hb::shared::game::chat_value_kind).
				t.integer("value_kind")
					.check(std::format("value_kind BETWEEN {} AND {}", static_cast<int>(game::first_chat_value_kind),
				                       static_cast<int>(game::last_chat_value_kind)));
				// The range before affix_ref (HB-0840).
				t.retire_check(std::format("value_kind BETWEEN {} AND {}", static_cast<int>(game::first_chat_value_kind),
				                           static_cast<int>(game::chat_value_kind::held_item_ref)));
				t.integer("is_optional").defaults("0").flag();
				// HB-0840: 1 = `--<name>` may stand without its value word; 1 = bound only as `--<name>`, never by a plain word.
				t.integer("is_value_optional").defaults("0").flag();
				t.integer("is_flag_only").defaults("0").flag();
				// Gate: the lowest role level that may supply this parameter; 0 = anyone who may run the command.
				t.integer("role_level").defaults("0");
				// Text: localization keys.
				t.text("name_key").max_length(chat_command_name_key_max_length);
				t.text("description_key").max_length(chat_command_description_key_max_length);
				t.references("command_id", "chat_commands", "id", schemata::ReferentialAction::cascade);
				t.references("role_level", "roles", "role_level", schemata::ReferentialAction::no_action);
				t.index("idx_chat_command_parameters_role_level", {"role_level"});
				model.add_table(t.take());
			}

			{
				table_builder t("creature_spawns");
				t.integer("id").key().rowid();
				t.integer("creature_id");
				t.integer("map_id");
				t.integer("point_x");
				t.integer("point_y");
				t.integer("range_x").defaults("0");
				t.integer("range_y").defaults("0");
				t.integer("range_width").defaults("0");
				t.integer("range_height").defaults("0");
				t.integer("spawn_limit").defaults("1");
				t.integer("respawn_delay_ms").defaults("5000");
				// 0-7 clockwise from north, or -1: RANDOM per instance. -1 is a real, authored state (a
				// monster group should not all stare one way), not an unset value, so it stays NOT NULL.
				t.integer("facing").defaults("-1");
				t.integer("active").defaults("1").flag();
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::cascade);
				t.index("idx_creature_spawns_map_id", {"map_id"});
				t.index("idx_creature_spawns_creature_id", {"creature_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("creatures");
				t.integer("id").key().rowid();
				t.integer("display_id");
				t.text("internal_name");
				t.integer("hp_min");
				t.integer("hp_max");
				t.integer("mp_min").defaults("0");
				t.integer("mp_max").defaults("0");
				t.integer("damage_min").defaults("0");
				t.integer("damage_max").defaults("0");
				// The 1999 NPC.cfg HR: what a blow of this creature rolls against the target's dodge (HB-0770).
				t.integer("hit_ratio").defaults("0").check("hit_ratio >= 0");
				// What the 1999 DR was: the dodge a blow rolls against, rolled per instance in [min, max] (HB-0770, was defense_*).
				t.integer("dodge_min").defaults("0").renamed_from("defense_min");
				t.integer("dodge_max").defaults("0").renamed_from("defense_max");
				// A flat cut on every landed blow; 0 on every row (HB-0770).
				t.integer("defense").defaults("0").check("defense >= 0");
				t.integer("experience_min").defaults("0");
				t.integer("experience_max").defaults("0");
				// Retired, unread since HB-0875 (gold_drop_min / max replace them). Kept because the append-only baselines
				// 0110, 0120, 0162 and 0201 still write them on a fresh schema.
				t.integer("gold_min").defaults("0");
				t.integer("gold_max").defaults("0");
				// HB-0875 drops. The two item lists a kill rolls (NULL = no roll), how many passes, the gold roll, and the
				// opt-out.
				t.integer("primary_drop_list_id").null();
				t.integer("secondary_drop_list_id").null();
				t.integer("drop_passes_min").defaults("1").check("drop_passes_min >= 1");
				t.integer("drop_passes_max").defaults("1");
				// Chance of a gold drop per pass, 0..1; the amount is gold_drop_min..max (0 = none).
				t.decimal("gold_drop_chance", chance_precision, chance_scale).defaults("0").check("gold_drop_chance BETWEEN 0 AND 1");
				t.integer("gold_drop_min").defaults("0").check("gold_drop_min >= 0");
				t.integer("gold_drop_max").defaults("0");
				// 1 = this creature never drops anything (dummies, guards, crops).
				t.integer("drops_nothing").defaults("0").flag();
				t.integer("sight_range").defaults("6");
				t.integer("attack_range").defaults("1");
				t.integer("chase_distance").defaults("12");
				t.integer("wander_distance").defaults("5");
				t.integer("is_aggressive").defaults("0").flag();
				t.integer("faction").defaults("1");
				t.integer("invulnerable").defaults("0").flag();
				t.integer("interactable").defaults("0").flag();
				// HB-0395: chance (percent) a spawn of this type rolls for an entity modifier; 0 = never modified.
				t.integer("modifier_chance_percent").defaults("0").check("modifier_chance_percent BETWEEN 0 AND 100");
				t.integer("move_delay_ms").defaults("500");
				// HB-0394: one walk step (one tile) in ms, from the 1999 client's move animation; 0 = the shared default.
				t.integer("walk_ms").defaults("0").check("walk_ms >= 0");
				t.integer("attack_delay_ms").defaults("1000");
				t.integer("regen_time").defaults("5000");
				t.real("regen_percent").defaults("0.01");
				t.integer("regen_tick").defaults("1000");
				t.references("primary_drop_list_id", "drop_lists", "id", schemata::ReferentialAction::no_action);
				t.references("secondary_drop_list_id", "drop_lists", "id", schemata::ReferentialAction::no_action);
				t.index("idx_creatures_primary_drop_list_id", {"primary_drop_list_id"});
				t.index("idx_creatures_secondary_drop_list_id", {"secondary_drop_list_id"});
				t.table_check("ck_creatures_drop_passes_range", "drop_passes_max >= drop_passes_min");
				t.table_check("ck_creatures_gold_drop_range", "gold_drop_max >= gold_drop_min");
				model.add_table(t.take());
			}

			{
				// HB-0875: a named list of item candidates a creature rolls on a kill (creatures.primary_drop_list_id /
				// secondary_drop_list_id). Distinct from drop_tables, which feed harvesting.
				table_builder t("drop_lists");
				t.integer("id").key().rowid();
				t.text("name").unique().max_length(authored_name_max_length);
				model.add_table(t.take());
			}

			{
				// HB-0875: one candidate of a drop list, rolled on its own chance (rarest first); qty_min..qty_max when it hits.
				table_builder t("drop_list_entries");
				t.integer("id").key().rowid();
				t.integer("drop_list_id");
				t.integer("item_id");
				t.decimal("chance", chance_precision, chance_scale).check("chance > 0 AND chance <= 1");
				t.integer("qty_min").check("qty_min >= 1");
				t.integer("qty_max");
				t.references("drop_list_id", "drop_lists", "id", schemata::ReferentialAction::cascade);
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.unique_index("UX_drop_list_entries_drop_list_id_item_id", {"drop_list_id", "item_id"});
				t.index("idx_drop_list_entries_item_id", {"item_id"});
				t.table_check("ck_drop_list_entries_qty_range", "qty_max >= qty_min");
				model.add_table(t.take());
			}

			{
				// The window a usable object type opens (HB-0326). Keyed on its use rules, so the database refuses a
				// dialog for a type that cannot be used. dialog_id is gameobject_dialog_kind (src/shared/game/gameobject.h).
				table_builder t("gameobject_dialog");
				t.integer("gameobject_id").key();
				t.integer("dialog_id").check(std::format("dialog_id BETWEEN {} AND {}", game::gameobject_dialog_kind_first,
				                                         game::gameobject_dialog_kind_last));
				t.references("gameobject_id", "gameobject_use_rules", "gameobject_id",
				             schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// Who may use an object type, and from how far (HB-0326); a type with no row is not usable. Range is
				// Chebyshev tiles to the anchor, within gameobject_use_range_min..max (src/shared/game/gameobject.h).
				table_builder t("gameobject_use_rules");
				t.integer("gameobject_id").key();
				t.integer("use_range").check(std::format("use_range BETWEEN {} AND {}", game::gameobject_use_range_min,
				                                         game::gameobject_use_range_max));
				t.integer("cooldown_seconds").defaults("0").check("cooldown_seconds >= 0");
				t.integer("min_level").defaults("1").check("min_level >= 1");
				// The player faction allowed to use it (traveler, aresden, elvine), or NULL for any.
				t.integer("faction").null().check(
					std::format("faction IN ({}, {}, {})", static_cast<int>(game::faction::traveler),
				                static_cast<int>(game::faction::aresden), static_cast<int>(game::faction::elvine)));
				// An item the player must carry, or NULL for none.
				t.integer("required_item_id").null();
				t.references("gameobject_id", "gameobjects", "id", schemata::ReferentialAction::cascade);
				t.references("required_item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.index("idx_gameobject_use_rules_required_item_id", {"required_item_id"});
				model.add_table(t.take());
			}

			{
				// The blocked tiles of an object type, as offsets from its placement tile (HB-0321); a reviewed type
				// with no rows blocks nothing.
				table_builder t("gameobject_footprints");
				const std::string offset_bounds = std::format("BETWEEN -{0} AND {0}", gameobject_footprint_offset_limit);
				t.integer("gameobject_id").key();
				t.integer("dx").key().check("dx " + offset_bounds);
				t.integer("dy").key().check("dy " + offset_bounds);
				t.references("gameobject_id", "gameobjects", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// HB-0659: a named, shared drop table. A roll picks one entry, rarest first (HB-0841). Rocks, trees
				// and fishing use one through gameobject_resource_rules.
				table_builder t("drop_tables");
				t.integer("id").key().rowid();
				t.text("name").unique().max_length(authored_name_max_length);
				// Retired (HB-0841), unread: the append-only baselines 0162 / 0201 still write it. Dropped with the next baseline.
				t.integer("rolls").defaults("1");
				model.add_table(t.take());
			}

			{
				// HB-0659: one item a drop table can grant, rolled on its own chance, rarest first (HB-0841).
				table_builder t("drop_table_entries");
				// Identity and keys.
				t.integer("id").key().rowid();
				t.integer("drop_table_id");
				t.integer("item_id");
				// How it is picked. chance is nullable only until the next baseline (the baselines before it do not state
				// it; 0219 fills every row). always_drops and weight are retired (HB-0841) and unread, kept because the
				// append-only baselines still write them; dropped with that baseline.
				t.decimal("chance", chance_precision, chance_scale).null().check("chance > 0 AND chance <= 1");
				t.integer("always_drops").defaults("0").flag();
				t.integer("weight").check("weight >= 1");
				// How many.
				t.integer("qty_min").check("qty_min >= 1");
				t.integer("qty_max");
				t.references("drop_table_id", "drop_tables", "id", schemata::ReferentialAction::cascade);
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.unique_index("UX_drop_table_entries_drop_table_id_item_id", {"drop_table_id", "item_id"});
				t.index("idx_drop_table_entries_item_id", {"item_id"});
				t.table_check("ck_drop_table_entries_qty_order", "qty_max >= qty_min");
				model.add_table(t.take());
			}

			{
				// HB-0645: how a resource object type (resource or tree) is harvested; a type with no row is not
				// harvestable. A strike needs an equipped item of required_item_type / required_item_sub_type and the
				// profession at required_skill or above; the object is depleted after hits_to_deplete landed strikes.
				// On a tree, hits_to_deplete is the most logs (floor 3) and the drop-chance columns are ignored.
				table_builder t("gameobject_resource_rules");
				// Identity.
				t.integer("gameobject_id").key();
				// The gate: profession, tool and skill.
				t.integer("profession_id");
				t.integer("required_item_type").check("required_item_type >= 0");
				t.integer("required_item_sub_type").check("required_item_sub_type >= 0");
				t.integer("required_skill")
					.check(std::format("required_skill BETWEEN {} AND {}", game::profession_required_skill_min,
				                       game::profession_required_skill_max));
				// Depletion.
				t.integer("hits_to_deplete").check("hits_to_deplete >= 1");
				// What a depleted object yields (HB-0659); NULL yields nothing.
				t.integer("drop_table_id").null();
				// HB-0662: the chance (permille) a landed strike rolls the drop table once; climbs linearly from
				// required_skill (at_requirement) to the skill cap (at_max). 0 = never rolls (a real state).
				t.integer("drop_chance_at_requirement_permille")
					.defaults("0")
					.check(std::format("drop_chance_at_requirement_permille BETWEEN 0 AND {}", drop_chance_permille_max));
				t.integer("drop_chance_at_max_permille")
					.defaults("0")
					.check(std::format("drop_chance_at_max_permille BETWEEN 0 AND {}", drop_chance_permille_max));
				t.table_check("ck_gameobject_resource_rules_drop_chance_order",
				              "drop_chance_at_max_permille >= drop_chance_at_requirement_permille");
				t.references("gameobject_id", "gameobjects", "id", schemata::ReferentialAction::cascade);
				t.references("drop_table_id", "drop_tables", "id", schemata::ReferentialAction::no_action);
				t.references("profession_id", "professions", "id", schemata::ReferentialAction::no_action);
				t.index("idx_gameobject_resource_rules_profession_id", {"profession_id"});
				t.index("idx_gameobject_resource_rules_drop_table_id", {"drop_table_id"});
				model.add_table(t.take());
			}

			{
				// HB-0660: a gameobject type that is a crafting station (category station); a type with no row is not one.
				// Keyed on its use rules, so the database refuses a station nobody can use (its range lives there).
				// station_type is game::station_type (src/shared/game/gameobject.h).
				table_builder t("gameobject_stations");
				// Identity.
				t.integer("gameobject_id").key();
				// What it crafts. Cooking only: the alchemy bowl is an item, never a gameobject (HB-0834).
				t.integer("station_type").check(std::format("station_type BETWEEN {} AND {}", game::station_type_first,
				                                            game::gameobject_station_type_last));
				t.references("gameobject_id", "gameobject_use_rules", "gameobject_id",
				             schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// HB-0661: a craft a profession performs at a station. The cost is its recipe_inputs, the result its
				// recipe_outputs (fixed, no weights: a craft succeeds or fails).
				table_builder t("recipes");
				// Identity. Authored ids, written explicitly.
				t.integer("id").key().check("id > 0");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				// The gate: profession, skill and station.
				t.integer("profession_id");
				t.integer("required_skill")
					.check(std::format("required_skill BETWEEN {} AND {}", game::profession_required_skill_min,
				                       game::profession_required_skill_max));
				t.integer("station_type").check(std::format("station_type BETWEEN {} AND {}", game::station_type_first,
				                                            game::station_type_last));
				// HB-0834: how a player comes to know the recipe (game::recipe_learn_mode).
				t.integer("learn_mode")
					.defaults(std::to_string(static_cast<int>(game::recipe_learn_mode::with_profession)))
					.check(std::format("learn_mode BETWEEN {} AND {}", game::recipe_learn_mode_first,
				                       game::recipe_learn_mode_last));
				// Timing and standing: the wait per craft, and the share of a strike's skill gain a craft earns.
				t.integer("cook_ms")
					.defaults(std::to_string(game::recipe_cook_ms_default))
					.check(std::format("cook_ms BETWEEN {} AND {}", game::recipe_cook_ms_min, game::recipe_cook_ms_max));
				t.integer("skill_gain_percent")
					.defaults(std::to_string(game::recipe_skill_gain_percent_max))
					.check(std::format("skill_gain_percent BETWEEN 0 AND {}", game::recipe_skill_gain_percent_max));
				t.references("profession_id", "professions", "id", schemata::ReferentialAction::no_action);
				t.index("idx_recipes_profession_id", {"profession_id"});
				model.add_table(t.take());
			}

			{
				// HB-0661: what one craft of a recipe consumes.
				table_builder t("recipe_inputs");
				t.integer("recipe_id").key();
				t.integer("item_id").key();
				t.integer("qty").check(std::format("qty BETWEEN 1 AND {}", recipe_item_qty_max));
				t.references("recipe_id", "recipes", "id", schemata::ReferentialAction::cascade);
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				// item_id is second in the primary key, so its foreign key needs an index of its own.
				t.index("idx_recipe_inputs_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				// HB-0661: what one successful craft of a recipe grants.
				table_builder t("recipe_outputs");
				t.integer("recipe_id").key();
				t.integer("item_id").key();
				t.integer("qty").check(std::format("qty BETWEEN 1 AND {}", recipe_item_qty_max));
				t.references("recipe_id", "recipes", "id", schemata::ReferentialAction::cascade);
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.index("idx_recipe_outputs_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				// HB-0645: a rectangle on a map that keeps up to spawn_limit objects drawn from its members, each
				// replaced respawn_delay_ms after it is depleted (creature_spawns' rect model).
				table_builder t("gameobject_spawn_areas");
				const std::string tile_bounds = std::format("BETWEEN 0 AND {}", gameobject_tile_max);
				const std::string extent_bounds = std::format("BETWEEN 1 AND {}", gameobject_tile_max);
				t.integer("id").key().rowid();
				t.integer("map_id");
				// The rectangle, in tiles.
				t.integer("range_x").check("range_x " + tile_bounds);
				t.integer("range_y").check("range_y " + tile_bounds);
				t.integer("range_width").check("range_width " + extent_bounds);
				t.integer("range_height").check("range_height " + extent_bounds);
				// Population.
				t.integer("spawn_limit").check("spawn_limit >= 1");
				t.integer("respawn_delay_ms").check("respawn_delay_ms >= 0");
				t.integer("active").defaults("1").flag();
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.index("idx_gameobject_spawn_areas_map_id", {"map_id"});
				model.add_table(t.take());
			}

			{
				// HB-0645: the object types a spawn area draws from, by weight. A type still a member cannot be deleted.
				table_builder t("gameobject_spawn_area_members");
				t.integer("id").key().rowid();
				t.integer("area_id");
				t.integer("gameobject_id");
				t.integer("weight").defaults("1").check("weight >= 1");
				t.references("area_id", "gameobject_spawn_areas", "id", schemata::ReferentialAction::cascade);
				t.references("gameobject_id", "gameobjects", "id", schemata::ReferentialAction::no_action);
				t.unique_index("UX_gameobject_spawn_area_members_area_id_gameobject_id", {"area_id", "gameobject_id"});
				t.index("idx_gameobject_spawn_area_members_gameobject_id", {"gameobject_id"});
				model.add_table(t.take());
			}

			{
				// Where each object type is placed. A type still placed cannot be deleted (NO ACTION).
				table_builder t("gameobject_spawns");
				const std::string tile_bounds = std::format("BETWEEN 0 AND {}", gameobject_tile_max);
				t.integer("id").key().rowid();
				t.integer("gameobject_id");
				t.integer("map_id");
				t.integer("x_pos").check("x_pos " + tile_bounds);
				t.integer("y_pos").check("y_pos " + tile_bounds);
				t.references("gameobject_id", "gameobjects", "id", schemata::ReferentialAction::no_action);
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.index("idx_gameobject_spawns_gameobject_id", {"gameobject_id"});
				t.index("idx_gameobject_spawns_map_id", {"map_id"});
				model.add_table(t.take());
			}

			{
				// The static map object catalog, one row per type. display_id is the client art id the server
				// streams verbatim; NOT unique - variants share art and differ in footprint or category. category is
				// gameobject_category (src/shared/game/gameobject.h). Whether a type has a footprint is a query on
				// gameobject_footprints, not a column; review state lives in the authoring JSON.
				table_builder t("gameobjects");
				t.integer("id").key().rowid();
				t.integer("display_id")
					.check(std::format("display_id BETWEEN {} AND {}", game::gameobject_display_id_first,
				                       game::gameobject_display_id_last));
				// HB-0662: a tint on the shared art, an appearance_colors usage-7 (object) id; NULL or 0 = untinted. Not a key:
				// that table's key is (usage, id). Appearance group: sits with display_id.
				t.integer("color_id").null().check("color_id >= 0");
				// HB-0655: 1 = the player never fades behind this object (the see-through bubble skips it); for art too
				// small to hide a player, such as the minable rocks. Draw group: sits with display_id.
				t.integer("no_see_through").defaults("0").flag();
				t.integer("category").check(std::format("category BETWEEN {} AND {}", game::gameobject_category_first,
				                                        game::gameobject_category_last));
				// The range before resource (5, HB-0645), retired so a live schema drops it.
				t.retire_check("category BETWEEN 1 AND 4");
				// The range before station (6, HB-0660).
				t.retire_check("category BETWEEN 1 AND 5");
				t.index("idx_gameobjects_display_id", {"display_id"});
				model.add_table(t.take());
			}

			{
				// One row = one fully configured effect (HB-0388): what it does (kind), when it fires (trigger_type) and its
				// value range; an item points at up to four. A fixed value has value_min = value_max.
				table_builder t("item_effects");
				// Ids start at 1: items.effect_id1..4 = 0 is the real state "empty slot", so they are no foreign key.
				// key() without rowid() lets the CHECK stand (ER 3818).
				t.integer("id").key().check("id >= 1");
				t.text("effect_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("effect_name = lower(effect_name)");
				// game::item_effect and game::effect_trigger (shared/game/item.h); widen the range when one is appended,
				// retiring the old range so the database drops it.
				t.integer("kind").check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                                    static_cast<int>(game::item_effect_last)));
				// The range before the element absorb and stat bonus kinds 47..58 (HB-0488, HB-0776).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::stamina_recovery_percent)));
				// The range before the mana and recovery kinds 43..46 (HB-0846).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::melee_reach_tiles)));
				// The range before the special-item kinds 34..42 (HB-0856).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::physical_absorb_location)));
				// The range before weapon_damage_dice_sides and physical_absorb_location (HB-0840 G.6, G.7).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::durability_percent)));
				// The range before the affix kinds weapon_damage_bonus .. durability_percent (HB-0840).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::opens_alchemy)));
				// The range before rejuvenate, remove_status, learn_recipe and opens_alchemy (HB-0834).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::block_chance_percent_bonus)));
				// The range before the eight combat-stat kinds (HB-0770).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::places_gameobject)));
				// The 0017 range, before magic_damage_penalty (HB-0388), and the one before summon_pet (HB-0436).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::mana_save)));
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::magic_damage_penalty)));
				// The range before restore_mana / restore_stamina (HB-0450).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::summon_pet)));
				// The range before cure_poison (HB-0466).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::restore_stamina)));
				// The range before cast_on_self (HB-0524).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::cure_poison)));
				// The range before dye_item (HB-0597).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::cast_on_self)));
				// The range before cast_on_attack (HB-0630).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::dye_item)));
				// The range before grants_spell_while_equipped (HB-0643).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::cast_on_attack)));
				// The range before places_gameobject (HB-0660).
				t.retire_check(std::format("kind BETWEEN {} AND {}", static_cast<int>(game::item_effect::heal),
				                           static_cast<int>(game::item_effect::grants_spell_while_equipped)));
				// `trigger` is a MySQL reserved word.
				t.integer("trigger_type")
					.check(std::format("trigger_type BETWEEN {} AND {}",
				                       static_cast<int>(game::effect_trigger::on_item_use),
				                       static_cast<int>(game::effect_trigger::on_attack)));
				// The range before on_attack (HB-0630).
				t.retire_check(std::format("trigger_type BETWEEN {} AND {}",
				                           static_cast<int>(game::effect_trigger::on_item_use),
				                           static_cast<int>(game::effect_trigger::on_equip)));
				// The range before on_equip (HB-0436).
				t.retire_check(std::format("trigger_type BETWEEN {} AND {}",
				                           static_cast<int>(game::effect_trigger::on_item_use),
				                           static_cast<int>(game::effect_trigger::on_equipped_use)));
				// Named parameters (HB-0665): the kind decides which one is set (and required); each is NULL for every other kind.
				// Spell cast or granted: cast_on_self, cast_on_attack, grants_spell_while_equipped.
				t.integer("spell_id").null().check("spell_id >= 1");
				t.references("spell_id", "spells", "id", schemata::ReferentialAction::no_action);
				t.index("idx_item_effects_spell_id", {"spell_id"});
				// summon_pet: the pets_registry id (code, not a table, so no key) and its tier.
				t.integer("pet_id").null().check("pet_id >= 0");
				t.integer("pet_tier").null().check("pet_tier BETWEEN 0 AND 4");
				// dye_item: an appearance_colors usage-6 id, 0 = normal. Not a key: that table's key is (usage, id) and 0 has no row.
				t.integer("color_id").null().check("color_id >= 0");
				// places_gameobject: the object placed and how long it stays; poison_on_hit: how long the poison lasts (HB-0840).
				t.integer("gameobject_id").null().check("gameobject_id >= 1");
				t.references("gameobject_id", "gameobjects", "id", schemata::ReferentialAction::no_action);
				t.index("idx_item_effects_gameobject_id", {"gameobject_id"});
				t.integer("lifetime_seconds")
					.null()
					.check(std::format("lifetime_seconds BETWEEN 1 AND {}", game::placed_gameobject_lifetime_max_s));
				// remove_status: the status removed (HB-0834); poison_on_hit: the status applied (HB-0840). learn_recipe: the recipe
				// taught.
				t.integer("status_effect_id").null().check("status_effect_id >= 1");
				t.references("status_effect_id", "status_effects", "id", schemata::ReferentialAction::no_action);
				t.index("idx_item_effects_status_effect_id", {"status_effect_id"});
				t.integer("recipe_id").null().check("recipe_id >= 1");
				t.references("recipe_id", "recipes", "id", schemata::ReferentialAction::no_action);
				t.index("idx_item_effects_recipe_id", {"recipe_id"});
				// damage_percent_vs_category: the creature category the bonus applies to (HB-0856).
				t.integer("creature_category_id").null().check("creature_category_id >= 1");
				t.references("creature_category_id", "creature_categories", "id", schemata::ReferentialAction::no_action);
				t.index("idx_item_effects_creature_category_id", {"creature_category_id"});
				// HB-0843: the uniqueness group a copy with this effect joins; NULL = none.
				t.integer("unique_group_id").null().check("unique_group_id >= 1");
				t.references("unique_group_id", "unique_groups", "id", schemata::ReferentialAction::no_action);
				t.index("idx_item_effects_unique_group_id", {"unique_group_id"});
				// A real range for the kinds that have one; the kinds above keep it 0.
				t.integer("value_min").defaults("0");
				t.integer("value_max").defaults("0");
				// HB-0840 (contract F.9): the chance an on_attack effect fires per landed hit, a 0..1 fraction (the rarest-first
				// chance form); 1 = always, the value of every other row.
				t.decimal("proc_chance", chance_precision, chance_scale)
					.defaults("1.0000")
					.check("proc_chance BETWEEN 0 AND 1");
				t.table_check("ck_item_effects_proc_chance_on_attack",
				              std::format("proc_chance = 1 OR trigger_type = {}", static_cast<int>(game::effect_trigger::on_attack)));
				// Also the wait after a special ability ends (trigger on_equipped_use, HB-0856).
				t.integer("cooldown_ms").defaults("0").check("cooldown_ms >= 0");
				// Mana a cast_on_attack proc spends; 0 is free, and no other kind spends any (HB-0630).
				t.integer("mana_cost").defaults("0").check("mana_cost >= 0");
				t.table_check("ck_item_effects_mana_cost_cast_on_attack",
				              std::format("mana_cost = 0 OR kind = {}", static_cast<int>(game::item_effect::cast_on_attack)));
				// The overloaded-value exemptions, retired by name (HB-0436, HB-0660) for the named columns (HB-0665).
				t.retire_check("ck_item_effects_value_range");
				t.retire_check("ck_item_effects_value_range_or_pet");
				t.retire_check("ck_item_effects_value_range_or_paired");
				t.retire_check("ck_item_effects_places_gameobject");
				// Retired by name for poison_on_hit, which names a status AND a lifetime AND has a real range (HB-0840).
				t.retire_check("ck_item_effects_value_range_by_parameter");
				t.retire_check("ck_item_effects_place_kind");
				t.retire_check("ck_item_effects_status_kind");
				// A row with a named parameter keeps no range (0, 0); every other row has a real one (max >= min); poison_on_hit
				// names its status and still rolls value_min..value_max per tick, from at least 1.
				// Restated under a new name for the special-item kinds (HB-0856): the category joins the named columns, and
				// ability_status_on_hit and damage_percent_vs_category carry one fixed value beside theirs.
				t.retire_check("ck_item_effects_value_range_named");
				t.table_check("ck_item_effects_value_range_by_kind",
				              std::format("(spell_id IS NULL AND pet_id IS NULL AND color_id IS NULL AND gameobject_id IS NULL"
				                          " AND status_effect_id IS NULL AND recipe_id IS NULL AND creature_category_id IS NULL"
				                          " AND value_max >= value_min AND kind NOT IN ({1}, {2}))"
				                          " OR (value_min = 0 AND value_max = 0 AND kind NOT IN ({1}, {2}))"
				                          " OR (kind = {0} AND value_min >= 1 AND value_max >= value_min)"
				                          " OR (kind IN ({1}, {2}) AND value_min = value_max AND value_min >= 1)",
				                          static_cast<int>(game::item_effect::poison_on_hit),
				                          static_cast<int>(game::item_effect::ability_status_on_hit),
				                          static_cast<int>(game::item_effect::damage_percent_vs_category)));
				// cast_on_self, cast_on_attack, grants_spell_while_equipped
				t.table_check("ck_item_effects_spell_kinds",
				              std::format("(spell_id IS NOT NULL) = (kind IN ({}, {}, {}))",
				                          static_cast<int>(game::item_effect::cast_on_self),
				                          static_cast<int>(game::item_effect::cast_on_attack),
				                          static_cast<int>(game::item_effect::grants_spell_while_equipped)));
				t.table_check("ck_item_effects_pet_kind",
				              std::format("((pet_id IS NOT NULL) = (kind = {0})) AND ((pet_tier IS NOT NULL) = (kind = {0}))",
				                          static_cast<int>(game::item_effect::summon_pet)));
				t.table_check("ck_item_effects_dye_kind",
				              std::format("(color_id IS NOT NULL) = (kind = {})", static_cast<int>(game::item_effect::dye_item)));
				// places_gameobject: the object and how long it stays. poison_on_hit: how long the poison lasts.
				t.table_check("ck_item_effects_gameobject_kind",
				              std::format("(gameobject_id IS NOT NULL) = (kind = {})",
				                          static_cast<int>(game::item_effect::places_gameobject)));
				// places_gameobject always has a lifetime; poison_on_hit may, NULL = until resisted (1999, HB-0840 G.5); no
				// other kind has one.
				t.retire_check("ck_item_effects_lifetime_kinds");
				t.table_check("ck_item_effects_lifetime_required",
				              std::format("kind <> {} OR lifetime_seconds IS NOT NULL",
				                          static_cast<int>(game::item_effect::places_gameobject)));
				// The four special abilities state how long they stay on (HB-0856).
				t.table_check("ck_item_effects_lifetime_allowed",
				              std::format("lifetime_seconds IS NULL OR kind IN ({}, {}) OR kind BETWEEN {} AND {}",
				                          static_cast<int>(game::item_effect::places_gameobject),
				                          static_cast<int>(game::item_effect::poison_on_hit),
				                          static_cast<int>(game::item_effect::ability_half_health_strike),
				                          static_cast<int>(game::item_effect::ability_untouchable)));
				// remove_status: the status removed. poison_on_hit and ability_status_on_hit: the status applied.
				t.table_check("ck_item_effects_status_kinds",
				              std::format("(status_effect_id IS NOT NULL) = (kind IN ({}, {}, {}))",
				                          static_cast<int>(game::item_effect::remove_status),
				                          static_cast<int>(game::item_effect::poison_on_hit),
				                          static_cast<int>(game::item_effect::ability_status_on_hit)));
				t.table_check("ck_item_effects_category_kind",
				              std::format("(creature_category_id IS NOT NULL) = (kind = {})",
				                          static_cast<int>(game::item_effect::damage_percent_vs_category)));
				// The abilities (kinds 34..37) are the on_equipped_use rows, and every on_equipped_use row states its timing.
				t.table_check("ck_item_effects_ability_trigger",
				              std::format("(kind BETWEEN {} AND {}) = (trigger_type = {})",
				                          static_cast<int>(game::item_effect::ability_half_health_strike),
				                          static_cast<int>(game::item_effect::ability_untouchable),
				                          static_cast<int>(game::effect_trigger::on_equipped_use)));
				t.table_check("ck_item_effects_ability_timing",
				              std::format("trigger_type <> {} OR (lifetime_seconds IS NOT NULL AND cooldown_ms >= 1)",
				                          static_cast<int>(game::effect_trigger::on_equipped_use)));
				// The always-on special kinds (38..42): on_equip, one fixed value, bounded per kind.
				t.table_check("ck_item_effects_equip_values",
				              std::format("kind NOT BETWEEN {0} AND {1} OR (trigger_type = {2} AND value_min = value_max"
				                          " AND value_min >= 1 AND (kind <> {0} OR value_min <= {3})"
				                          " AND (kind <> {1} OR value_min BETWEEN {4} AND {5}))",
				                          static_cast<int>(game::item_effect::max_hp_penalty_percent),
				                          static_cast<int>(game::item_effect::melee_reach_tiles),
				                          static_cast<int>(game::effect_trigger::on_equip),
				                          game::max_hp_penalty_percent_max, game::melee_reach_tiles_min,
				                          game::melee_reach_tiles_max));
				t.table_check("ck_item_effects_recipe_kind",
				              std::format("(recipe_id IS NOT NULL) = (kind = {})",
				                          static_cast<int>(game::item_effect::learn_recipe)));
				// The combat-stat kinds carry one fixed value of at least 1 (HB-0770). They end at the block percent bonus: the
				// kinds appended after it (HB-0834) are not combat stats.
				t.table_check("ck_item_effects_fixed_stat_bonus",
				              std::format("kind NOT BETWEEN {} AND {} OR (value_min = value_max AND value_min >= 1)",
				                          static_cast<int>(game::item_effect::hit_ratio_bonus),
				                          static_cast<int>(game::item_effect::block_chance_percent_bonus)));
				// rejuvenate restores one fixed percent of max HP and MP (HB-0834).
				t.table_check("ck_item_effects_rejuvenate_percent",
				              std::format("kind <> {} OR (value_min = value_max AND value_min BETWEEN 1 AND 100)",
				                          static_cast<int>(game::item_effect::rejuvenate)));
				model.add_table(t.take());
			}

			{
				// HB-0544: the per-action animation timing, one row per (actor_kind, action); was the constexpr tables
				// in shared/game/entity_action.h and creature.h.
				table_builder t("action_timings");
				// Identity. Authored ids, written explicitly (key() without rowid() keeps the CHECK, ER 3818).
				t.integer("id").key().check("id > 0");
				// actor_kind: 1 player (entity_action), 2 creature default (creature_action).
				t.integer("actor_kind").check("actor_kind IN (1, 2)");
				t.integer("action").check("action >= 0");
				t.text("internal_name").max_length(authored_name_max_length).check("internal_name = lower(internal_name)");
				// Timing.
				t.integer("frame_period_ms").check("frame_period_ms > 0");
				t.integer("frames_per_direction").check("frames_per_direction BETWEEN 1 AND 255");
				t.integer("loops").flag();
				t.unique_index("UX_action_timings_actor_kind_action", {"actor_kind", "action"});
				model.add_table(t.take());
			}

			{
				// HB-0544: the hair style roster; ids are the appearance hair_style values, contiguous from 0.
				table_builder t("hair_styles");
				t.integer("id").key().check("id >= 0");
				t.text("internal_name").max_length(authored_name_max_length).check("internal_name = lower(internal_name)");
				model.add_table(t.take());
			}

			{
				// Every authored colour, per usage (HB-0442). id 0 is never a row: a stored 0 means "default, no tint".
				// blend_mode (HB-0569): 0 = signed add/subtract offsets (the 1999 item colours; usages 4 and 5, and
				// 6 rows that opt in), 1 = luminance recolour with channels 0..255 (usages 1-3 and authored tints).
				// DEFAULT 0; every seeded row states its mode (world baseline 0079).
				table_builder t("appearance_colors");
				t.integer("usage").key().check(std::format("`usage` BETWEEN {} AND {}",
				                                            static_cast<int>(game::appearance_usage_first),
				                                            static_cast<int>(game::appearance_usage_last)));
				t.integer("id").key().check("id > 0");
				t.integer("blend_mode").defaults("0").check("blend_mode IN (0, 1)");
				t.integer("red");
				t.integer("green");
				t.integer("blue");
				// The 0..255 channel checks, before offsets (HB-0569).
				t.retire_check("red BETWEEN 0 AND 255");
				t.retire_check("green BETWEEN 0 AND 255");
				t.retire_check("blue BETWEEN 0 AND 255");
				t.table_check("ck_appearance_colors_red", "(blend_mode = 1 AND red BETWEEN 0 AND 255) OR (blend_mode = 0 AND red BETWEEN -255 AND 255)");
				t.table_check("ck_appearance_colors_green", "(blend_mode = 1 AND green BETWEEN 0 AND 255) OR (blend_mode = 0 AND green BETWEEN -255 AND 255)");
				t.table_check("ck_appearance_colors_blue", "(blend_mode = 1 AND blue BETWEEN 0 AND 255) OR (blend_mode = 0 AND blue BETWEEN -255 AND 255)");
				// Skin, hair and underwear are always recolours.
				t.table_check("ck_appearance_colors_character_mode", "`usage` NOT IN (1, 2, 3) OR blend_mode = 1");
				model.add_table(t.take());
			}

			{
				// An item set (HB-0465): wearing pieces_required of its members grants bonus_kind, a game::item_set_bonus
				// (shared/game/item.h). Display name: localization item.set.<set_name>.name.
				table_builder t("item_set_definitions");
				t.integer("id").key();
				t.text("set_name").unique().max_length(authored_name_max_length);
				t.integer("pieces_required").check("pieces_required >= 1");
				// Percent added to the wearer's physical (melee + bow) / spell damage while the set is complete (10 = x1.10).
				t.integer("physical_damage_bonus_pct").defaults("0").check("physical_damage_bonus_pct BETWEEN 0 AND 100");
				t.integer("magic_damage_bonus_pct").defaults("0").check("magic_damage_bonus_pct BETWEEN 0 AND 100");
				t.integer("bonus_kind").check(std::format("bonus_kind BETWEEN {} AND {}",
				                                          static_cast<int>(game::item_set_bonus::none),
				                                          static_cast<int>(game::item_set_bonus::dark_knight_shadow)));
				// The range before dark_knight_shadow (2026-10-12).
				t.retire_check(std::format("bonus_kind BETWEEN {} AND {}",
				                           static_cast<int>(game::item_set_bonus::none),
				                           static_cast<int>(game::item_set_bonus::hero_item_flameburst)));
				model.add_table(t.take());
			}

			{
				// Set membership, by item id; an item may belong to several sets (HB-0465).
				table_builder t("item_sets");
				t.integer("set_id").key();
				t.integer("item_id").key();
				t.references("set_id", "item_set_definitions", "id", schemata::ReferentialAction::cascade);
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.index("idx_item_sets_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("items");
				t.integer("id").key().rowid();
				t.text("item_name");
				t.integer("display_id");
				// 1 = a player may dye this piece with a Dye (player_items.color_id); HB-0442, HB-0597. Was recolor.
				t.integer("is_dyable").defaults("0").flag().renamed_from("recolor");
				// The item's own fixed tint: an appearance_colors id of usage `item`; 0 = the art as drawn (HB-0450). Not a
				// foreign key: 0 is a real state no row can hold, and the usage is implied. The server refuses boot on a bad id.
				t.integer("color_id").defaults("0").check("color_id >= 0");
				// The worn piece's world-sprite pulse: a glow id defined by the client's item_glows.json (1 red, 2 green,
				// 3 blue today); 0 none (HB-0856). The CHECK bounds only the u8 wire width, not the meaning.
				t.small_unsigned("glow").defaults("0").check(std::format("glow BETWEEN 0 AND {}", static_cast<int>(game::item_glow_id_max)));
				t.integer("equip_position").defaults("0");
				t.integer("material_type").defaults("0");
				t.integer("item_type").defaults("0");
				t.integer("item_sub_type").defaults("0");
				// On a ranged weapon, the item_sub_type of the ammunition it fires (any item_type ammunition item of that
				// sub-type); 0 = not a ranged weapon, a real state (HB-0464).
				t.integer("ammo_sub_type").defaults("0").check("ammo_sub_type >= 0");
				// The professions.id this item is the tool of (HB-0645; pick axe = mining); NULL = no profession's tool.
				t.integer("profession_id").null();
				t.integer("is_equippable").defaults("0").flag();
				// -1 = UNLIMITED (gold), a real state; otherwise 1..32767, the client cache's int16 (HB-0282).
				t.integer("max_stack").defaults("1").check("max_stack = -1 OR max_stack BETWEEN 1 AND 32767");
				// Up to four item_effects.id, or 0 for an empty slot - a real state, so NOT NULL and not a foreign key.
				// Slots fill from 1 upward (the three ck_items_effect_slot checks).
				t.integer("effect_id1").defaults("0").check("effect_id1 >= 0");
				t.integer("effect_id2").defaults("0").check("effect_id2 >= 0");
				t.integer("effect_id3").defaults("0").check("effect_id3 >= 0");
				t.integer("effect_id4").defaults("0").check("effect_id4 >= 0");
				// HB-0840: the affix store a copy rolls from at drop or creation; NULL = this item never rolls an affix.
				t.integer("affix_store_id").null();
				t.integer("max_usage").defaults("0");
				t.integer("max_durability").defaults("0");
				// A weapon's 1999 dice count (XdY+Z), so an affix's added die sides raise its maximum by value x dice (HB-0840
				// G.6); 1 on every other item.
				t.small_unsigned("damage_dice").defaults("1").check("damage_dice >= 1");
				t.integer("damage_min").defaults("0");
				t.integer("damage_max").defaults("0");
				t.integer("defense").defaults("0");
				// A shield's own block chance in percent at Shield mastery 0 (mastery and bonuses raise it); only a shield uses it (HB-0770).
				t.integer("block_chance").defaults("0").check("block_chance BETWEEN 0 AND 100");
				// The masteries.id this item trains when used (HB-0489); 0 = Hand to hand, -1 = not applicable (HB-0490), both real rows.
				t.integer("mastery_id").defaults("-1").check("mastery_id >= -1");
				t.integer("sex_restriction").defaults("0");
				// The only game::faction that may obtain or equip it (aresden, elvine); 0 = any faction (HB-0463).
				t.integer("faction_restriction")
					.defaults("0")
					.check(std::format("faction_restriction IN (0, {}, {})", static_cast<int>(game::faction::aresden),
				                       static_cast<int>(game::faction::elvine)));
				// What a character needs to equip it; 0 = no requirement. Level is capped at experience.max_level (160), each stat at the
				// per-stat cap (200); a value at or below net::character_stat_base never applies (HB-0775).
				t.integer("required_level").defaults("0").check(std::format("required_level BETWEEN 0 AND {}", item_required_level_max));
				t.integer("required_str").defaults("0").check(std::format("required_str BETWEEN 0 AND {}", item_required_stat_max));
				t.integer("required_vit").defaults("0").check(std::format("required_vit BETWEEN 0 AND {}", item_required_stat_max));
				t.integer("required_dex").defaults("0").check(std::format("required_dex BETWEEN 0 AND {}", item_required_stat_max));
				t.integer("required_int").defaults("0").check(std::format("required_int BETWEEN 0 AND {}", item_required_stat_max));
				t.integer("required_mag").defaults("0").check(std::format("required_mag BETWEEN 0 AND {}", item_required_stat_max));
				t.integer("required_spi").defaults("0").check(std::format("required_spi BETWEEN 0 AND {}", item_required_stat_max));
				t.integer("required_agi").defaults("0").check(std::format("required_agi BETWEEN 0 AND {}", item_required_stat_max));
				// Possession and binding. unique_equipped_limit and is_unique are retired (HB-0843: unique_group_id replaces
				// them), unread and all 0: the append-only baselines 0162 / 0201 still write them. Dropped with the next
				// baseline. bind_type: 0 none, 1 soulbound_on_pickup, 2 soulbound_on_equip, 3 account_bound.
				// unique_group_id: the uniqueness group a copy of this type joins; NULL = none.
				t.integer("unique_equipped_limit").defaults("0").check("unique_equipped_limit >= 0");
				t.integer("is_unique").defaults("0").flag();
				t.integer("bind_type").defaults("0").check("bind_type BETWEEN 0 AND 3");
				t.integer("unique_group_id").null().check("unique_group_id >= 1");
				t.references("unique_group_id", "unique_groups", "id", schemata::ReferentialAction::no_action);
				t.index("idx_items_unique_group_id", {"unique_group_id"});
				// Price (HB-0521). value: what a shop pays for it, scaled by shops.buy_rate; was sell_price.
				t.integer("value").defaults("100").renamed_from("sell_price");
				// 0 = no shop buys it (currency, hero gear, worthless items).
				t.integer("is_sellable").defaults("1").flag();
				// What a shop CHARGES is its listing's shop_item_costs rows (gold is the currency item, item_sub_type 33); buy_price was dropped (HB-0526).
				t.references("mastery_id", "masteries", "id", schemata::ReferentialAction::no_action);
				t.index("idx_items_mastery_id", {"mastery_id"});
				t.references("profession_id", "professions", "id", schemata::ReferentialAction::no_action);
				t.index("idx_items_profession_id", {"profession_id"});
				t.references("affix_store_id", "affix_stores", "id", schemata::ReferentialAction::no_action);
				t.index("idx_items_affix_store_id", {"affix_store_id"});
				// HB-0840 (D7, user 2026-11-03): a store sits only on a weapon or an armor piece (shields included) that
				// does not stack; a neck piece of item_type armor (the angelic pendants) is jewellery, not armor.
				t.table_check("ck_items_affix_store_class",
				              std::format("affix_store_id IS NULL OR (item_type IN ({}, {}) AND max_stack = 1 AND "
				                          "equip_position <> {})",
				                          static_cast<int>(game::item_type::weapon), static_cast<int>(game::item_type::armor),
				                          static_cast<int>(game::equip_position::neck)));
				t.table_check("ck_items_ammo_on_weapons_only",
				              std::format("ammo_sub_type = 0 OR item_type = {}", static_cast<int>(game::item_type::weapon)));
				t.table_check("ck_items_effect_slot2_after_slot1", "effect_id2 = 0 OR effect_id1 <> 0");
				t.table_check("ck_items_effect_slot3_after_slot2", "effect_id3 = 0 OR effect_id2 <> 0");
				t.table_check("ck_items_effect_slot4_after_slot3", "effect_id4 = 0 OR effect_id3 <> 0");
				model.add_table(t.take());
			}

			{
				table_builder t("localization");
				t.text("key").key().max_length(localization_key_max_length);
				t.text("locale").key().max_length(localization_locale_max_length);
				t.text("text");
				model.add_table(t.take());
			}

			{
				// A map's creature ceiling (HB-0416): every non-player creature on the map counts toward it - fixed,
				// random, followers, summons, scripted - and a spawn that would pass it is refused. No row, the server's
				// default ceiling.
				table_builder t("map_creature_limits");
				t.integer("map_id").key();
				t.integer("creature_limit").check("creature_limit >= 1");
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// A map's random spawns (HB-0391): a map with a row spawns from its members anywhere walkable, up to
				// spawn_limit living at once, never closer than min_player_distance_tiles to a player. No row, none.
				table_builder t("map_random_spawn_rules");
				t.integer("map_id").key();
				t.integer("spawn_limit").check("spawn_limit >= 1");
				t.integer("respawn_delay_ms").defaults("2000").check("respawn_delay_ms >= 0");
				t.integer("min_player_distance_tiles").defaults("7").check("min_player_distance_tiles >= 0");
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// One creature a map's random spawn rolls by weight, leading followers_min..followers_max of its own kind.
				table_builder t("map_random_spawn_members");
				t.integer("id").key().rowid();
				t.integer("map_id");
				t.integer("creature_id");
				t.integer("weight").defaults("1").check("weight >= 1");
				t.integer("followers_min").defaults("0").check("followers_min >= 0");
				t.integer("followers_max").defaults("0");
				t.references("map_id", "map_random_spawn_rules", "map_id", schemata::ReferentialAction::cascade);
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::cascade);
				t.unique_index("UX_map_random_spawn_members_map_id_creature_id", {"map_id", "creature_id"});
				t.index("idx_map_random_spawn_members_creature_id", {"creature_id"});
				t.table_check("ck_map_random_spawn_members_followers", "followers_max >= followers_min");
				model.add_table(t.take());
			}

			{
				table_builder t("map_spawn_points");
				t.integer("id").key().rowid();
				t.integer("map_id");
				t.integer("point_index");
				t.integer("x");
				t.integer("y");
				t.integer("direction");
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.index("idx_map_spawn_points_map", {"map_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("map_teleports");
				t.integer("id").key().rowid();
				t.integer("source_map_id");
				t.integer("source_x");
				t.integer("source_y");
				t.integer("dest_map_id");
				t.integer("dest_x");
				t.integer("dest_y");
				// CASCADE on both ends: deleting a map also removes the teleports INTO it from other maps.
				t.references("source_map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.references("dest_map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.index("idx_map_teleports_source_map_id", {"source_map_id"});
				t.index("idx_map_teleports_dest_map_id", {"dest_map_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("maps");
				// Pointed at from the player and gamedata schemas by real keys: never reassigned (header).
				t.integer("id").key().rowid();
				// The key to the map.<internal_name> localization and, when layout_map_id is NULL, to the .map file, so
				// unique - but no row anywhere stores it any more.
				t.text("internal_name").nocase().unique().max_length(map_internal_name_max_length);
				// HB-0752: the map whose .map file this map's tiles are read from; NULL = the map's own file. Maps that
				// share a layout differ in everything else (id, teleports, spawns, objects). A layout map must itself
				// have NULL here (no chains): the loader refuses a chain, a row rule cannot see another row.
				t.integer("layout_map_id").null();
				t.references("layout_map_id", "maps", "id", schemata::ReferentialAction::no_action);
				t.index("idx_maps_layout_map_id", {"layout_map_id"});
				t.integer("active").defaults("1").flag();
				t.integer("damage_allowed").defaults("1").flag();
				// HB-0781: the highest character level allowed in (the barracks); 0 = no cap.
				t.integer("max_level").defaults("0").check(std::format("max_level BETWEEN 0 AND {}", character_level_max));
				// HB-0834: the map's difficulty (game::map_difficulty_tier); 0 = unrated. Computed by a script from threat and
				// density, then hand-edited (alchemy.md sect. 6).
				t.integer("difficulty_tier")
					.defaults("0")
					.check(std::format("difficulty_tier BETWEEN 0 AND {}", game::map_difficulty_tier_max));
				// HB-0676: the dungeon rock spawner. density 0 = no rocks; tier 0 = none, else the top of the cumulative
				// tier roll (rock_tier_weights).
				t.integer("rock_density").defaults("0").check(std::format("rock_density BETWEEN 0 AND {}", rock_density_max));
				t.integer("rock_tier").defaults("0").check(std::format("rock_tier BETWEEN 0 AND {}", rock_tier_max));
				// HB-0815: the herb spawner. density 0 = no herbs; the cap is herbalism_contracts.md C.5.
				t.integer("herb_density").defaults("0").check(std::format("herb_density BETWEEN 0 AND {}", herb_density_max));
				// HB-0834: 0 = herbs regrow on the clock; N = regrowth runs at min(players, N) / N of the clock, and stops on an
				// empty map (alchemy_contracts.md C.9).
				t.integer("herb_regrow_players")
					.defaults("0")
					.check(std::format("herb_regrow_players BETWEEN 0 AND {}", herb_regrow_players_max));
				model.add_table(t.take());
			}

			{
				// HB-0676: the cumulative rock tier roll. A map of map_tier rolls each new cluster's rock tier from the
				// rows with its map_tier; the weights of one map_tier sum to 1000.
				table_builder t("rock_tier_weights");
				t.integer("map_tier").key().check(std::format("map_tier BETWEEN 1 AND {}", rock_tier_max));
				t.integer("rock_tier").key().check(std::format("rock_tier BETWEEN 1 AND {}", rock_tier_max));
				t.integer("weight_permille").check(std::format("weight_permille BETWEEN 1 AND {}", rock_weight_permille_max));
				t.table_check("ck_rock_tier_weights_tier_within_map_tier", "rock_tier <= map_tier");
				model.add_table(t.take());
			}

			{
				// HB-0676: the rock types a tier draws from, by weight. A type still listed cannot be deleted.
				table_builder t("rock_tier_gameobjects");
				t.integer("rock_tier").key().check(std::format("rock_tier BETWEEN 1 AND {}", rock_tier_max));
				t.integer("gameobject_id").key();
				t.integer("weight").defaults("1").check("weight >= 1");
				t.references("gameobject_id", "gameobjects", "id", schemata::ReferentialAction::no_action);
				t.index("idx_rock_tier_gameobjects_gameobject_id", {"gameobject_id"});
				model.add_table(t.take());
			}

			{
				// HB-0815: one row per herb (Herbalism, profession 5). Authored ids. The rank is not stored: required_skill
				// holds the skill step (1, 50, 100, 175, 250, 325).
				table_builder t("herbs");
				// Identity.
				t.integer("id").key().check("id > 0");
				t.text("internal_name").unique().max_length(authored_name_max_length).check("internal_name = lower(internal_name)");
				// What it is: the placement group (herb_group in shared/game/herbalism.h), the item it yields and how many.
				t.integer("herb_group").check(std::format("herb_group BETWEEN {} AND {}", game::herb_group_first, game::herb_group_last));
				t.integer("item_id");
				t.integer("yield_qty").defaults("1").check(std::format("yield_qty BETWEEN 1 AND {}", game::herb_yield_qty_max));
				// The gate.
				t.integer("required_skill")
					.check(std::format("required_skill BETWEEN {} AND {}", game::profession_required_skill_min,
				                       game::profession_required_skill_max));
				// Population: the herb's weight in its group's pick.
				t.integer("spawn_weight").defaults("1").check("spawn_weight >= 1");
				// HB-0834: the easiest map tier this herb grows on (C.8).
				t.integer("min_map_tier")
					.defaults("1")
					.check(std::format("min_map_tier BETWEEN 1 AND {}", game::map_difficulty_tier_max));
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.index("idx_herbs_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				// HB-0815: one row per world variant of a herb. The gameobject is category 5 (the loader refuses another);
				// display_id is per gameobject, so each variant is its own gameobject.
				table_builder t("gameobject_herbs");
				t.integer("gameobject_id").key();
				t.integer("herb_id");
				t.references("gameobject_id", "gameobjects", "id", schemata::ReferentialAction::cascade);
				t.references("herb_id", "herbs", "id", schemata::ReferentialAction::no_action);
				t.index("idx_gameobject_herbs_herb_id", {"herb_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("npc_greetings");
				t.integer("id").key().rowid();
				t.integer("creature_id");
				t.text("internal_name").unique().max_length(authored_name_max_length);
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::cascade);
				t.index("idx_npc_greetings_creature_id", {"creature_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("npc_offerings");
				t.integer("id").key().rowid();
				t.integer("creature_id");
				// offering_kind (shared/game/dialogue.h): 1 talk, 2 shop, 3 quest, 4 repair, 5 spell_shop, 6 citizenship,
				// 7 engagement (the civilian / combatant switch), 8 path_choice (HB-0629), 9 profession_trainer (HB-0645),
				// 10 warehouse (HB-0896; no typed reference: the tabs are the player's own).
				t.integer("kind").check("kind BETWEEN 1 AND 10");
				// Each widening retires the old range so a live schema drops it: 1..5 (HB-0515), 1..6 (HB-0519),
				// 1..7 (HB-0629), 1..8 (HB-0645), 1..9 (HB-0896).
				t.retire_check("kind BETWEEN 1 AND 5");
				t.retire_check("kind BETWEEN 1 AND 6");
				t.retire_check("kind BETWEEN 1 AND 7");
				t.retire_check("kind BETWEEN 1 AND 8");
				t.retire_check("kind BETWEEN 1 AND 9");
				// One typed reference per kind, set on its own kind's rows and NULL on every other (the six CHECKs
				// below).
				t.integer("talk_node_id").null();
				t.integer("shop_id").null();
				t.integer("spell_shop_id").null();
				t.integer("profession_id").null();
				t.integer("sort_order").defaults("0");
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::cascade);
				t.references("talk_node_id", "npc_talk_nodes", "id", schemata::ReferentialAction::no_action);
				t.references("shop_id", "shops", "id", schemata::ReferentialAction::no_action);
				t.references("spell_shop_id", "spell_shops", "id", schemata::ReferentialAction::no_action);
				t.index("idx_npc_offerings_creature_id", {"creature_id"});
				t.index("idx_npc_offerings_talk_node_id", {"talk_node_id"});
				t.index("idx_npc_offerings_shop_id", {"shop_id"});
				t.references("profession_id", "professions", "id", schemata::ReferentialAction::no_action);
				t.index("idx_npc_offerings_spell_shop_id", {"spell_shop_id"});
				t.index("idx_npc_offerings_profession_id", {"profession_id"});
				t.table_check("ck_npc_offerings_talk_node_only_on_talk", "talk_node_id IS NULL OR kind = 1");
				t.table_check("ck_npc_offerings_shop_only_on_shop", "shop_id IS NULL OR kind = 2");
				t.table_check("ck_npc_offerings_spell_shop_only_on_spell_shop",
				              "spell_shop_id IS NULL OR kind = 5");
				t.table_check("ck_npc_offerings_profession_only_on_trainer", "profession_id IS NULL OR kind = 9");
				// ...and the key that matches the kind is set: quest (3), repair (4), citizenship (6),
				// engagement (7) and path_choice (8) carry none.
				t.table_check("ck_npc_offerings_talk_node_on_talk", "kind <> 1 OR talk_node_id IS NOT NULL");
				t.table_check("ck_npc_offerings_shop_on_shop", "kind <> 2 OR shop_id IS NOT NULL");
				t.table_check("ck_npc_offerings_spell_shop_on_spell_shop", "kind <> 5 OR spell_shop_id IS NOT NULL");
				t.table_check("ck_npc_offerings_profession_on_trainer", "kind <> 9 OR profession_id IS NOT NULL");
				model.add_table(t.take());
			}

			{
				// HB-0896: the warehouse's capacity ladder. Per tab, stage 0 is the base size (no cost); each later stage is
				// bought in order and adds `slots` rows to the tab. The stages of a tab are contiguous from 0 (the server
				// refuses a gap at boot).
				table_builder t("warehouse_stages");
				t.integer("id").key().rowid();
				// warehouse_tab: 1 character, 2 shared.
				t.integer("tab").check("tab BETWEEN 1 AND 2");
				t.integer("stage").check("stage BETWEEN 0 AND 32");
				// The slots this stage adds (stage 0: the base size); a tab's capacity is the sum up to its bought stage.
				t.integer("slots").check("slots > 0");
				// What stepping up to this stage costs: `cost_quantity` of the item. NULL exactly on stage 0.
				t.integer("cost_item_id").null();
				t.integer("cost_quantity").null().check("cost_quantity IS NULL OR cost_quantity > 0");
				t.references("cost_item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.unique_index("UX_warehouse_stages_tab_stage", {"tab", "stage"});
				t.index("idx_warehouse_stages_cost_item_id", {"cost_item_id"});
				t.table_check("ck_warehouse_stages_cost_off_base",
				              "(stage = 0) = (cost_item_id IS NULL AND cost_quantity IS NULL) AND "
				              "(cost_item_id IS NULL) = (cost_quantity IS NULL)");
				model.add_table(t.take());
			}

			{
				table_builder t("npc_talk_choices");
				t.integer("id").key().rowid();
				t.integer("node_id");
				t.text("internal_name").unique().max_length(authored_name_max_length);
				t.integer("action").defaults("0");
				t.integer("next_node_id").null();
				t.integer("sort_order").defaults("0");
				t.references("next_node_id", "npc_talk_nodes", "id", schemata::ReferentialAction::set_null);
				t.references("node_id", "npc_talk_nodes", "id", schemata::ReferentialAction::cascade);
				t.index("idx_npc_talk_choices_node_id", {"node_id"});
				t.index("idx_npc_talk_choices_next_node_id", {"next_node_id"});
				model.add_table(t.take());
			}

			{
				// HB-0489: the mastery roster (weapon arts, magic, shield, resistances). Name and description: localization
				// mastery.<internal_name>.name / .description.
				table_builder t("masteries");
				// Identity. Authored ids from 0 (Hand to hand), never reassigned: player character_masteries points here.
				// key() without rowid(): id 0 is a real row, and -1 not_applicable (HB-0490) the inert row non-weapons name.
				t.integer("id").key().check("id >= -1");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				// How it trains. mastery_group: 0 melee, 1 ranged, 2 magic, 3 defense. gain_type: 0 attack, 1 block,
				// 2 magic cast, 3 element resist, 4 poison-tick resist. element: the spells.element code a gain_type 3
				// mastery resists (0 magic, 1 earth, 2 lightning, 3 fire, 4 ice); NULL for every other gain type.
				t.integer("mastery_group").check("mastery_group BETWEEN 0 AND 3");
				t.integer("gain_type").check("gain_type BETWEEN 0 AND 4");
				t.integer("element").null().check("element BETWEEN 0 AND 4");
				// HB-0490: units the step from 99 to 100 costs; step n -> n+1 costs max(5, ceil(top * ((n + 1) / 100)^3)).
				// Seeded per gain type (skills plan sect. 7.8); the default only fills a row before its seed runs.
				t.integer("top_step_cost").defaults("10000").check("top_step_cost > 0");
				// Starting value: what a new character is given (resistances 5).
				t.integer("start_mastery").defaults("0").check("start_mastery BETWEEN 0 AND 100");
				// Display.
				t.integer("sort_order").defaults("0");
				t.table_check("ck_masteries_element_only_on_resist", "(gain_type = 3) = (element IS NOT NULL)");
				model.add_table(t.take());
			}

			{
				// HB-0489: what a mastery grants at a rank. bonus_kind: 1 critical strikes enabled; its label is
				// localization mastery_bonus.<bonus_kind>.label.
				table_builder t("mastery_rank_bonuses");
				t.integer("mastery_id").key();
				t.integer("rank").key().check("`rank` BETWEEN 1 AND 100");
				// A new bonus kind widens this range (retiring the old one with retire_check, as item_effects.kind).
				t.integer("bonus_kind").key().check("bonus_kind BETWEEN 1 AND 1");
				t.references("mastery_id", "masteries", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				table_builder t("npc_talk_nodes");
				t.integer("id").key().rowid();
				t.text("internal_name").unique().max_length(authored_name_max_length);
				model.add_table(t.take());
			}

			model.retire_table(retired_history_table);
			// HB-0391: multi-creature spawns became map_random_spawn_rules / map_random_spawn_members.
			model.retire_table("creature_spawn_members");
			// HB-0659: per-object yields became shared drop_tables / drop_table_entries.
			model.retire_table("gameobject_resource_yields");
			model.add_table(database_environment_table());

			{
				// HB-0645: the profession roster (Mining first). Authored ids, never reassigned: player
				// character_professions, items and npc_offerings point here.
				table_builder t("professions");
				// Identity.
				t.integer("id").key().check("id > 0");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				// game::profession_kind: 1 primary (mining), 2 secondary (cooking); 1 on every existing row (HB-0661).
				t.integer("kind")
					.defaults(std::to_string(static_cast<int>(game::profession_kind::primary)))
					.check(std::format("kind BETWEEN {} AND {}", game::profession_kind_first, game::profession_kind_last));
				// The skill curve: the top skill and the cost of its last step (the floor is the code's).
				t.integer("skill_max").check(std::format("skill_max BETWEEN {} AND {}", game::profession_skill_start,
				                                         game::profession_skill_max));
				t.integer("top_step_cost").check("top_step_cost >= 1");
				// Learning: the gold a trainer charges.
				t.integer("learn_cost_gold").check("learn_cost_gold >= 0");
				model.add_table(t.take());
			}

			{
				// HB-0478: the chat-command roles. A role is a numeric level; a command and a parameter name the lowest level
				// that may use them. Granted only by editing player.character_roles in the database, never by a command.
				table_builder t("roles");
				// Authored ids, written explicitly.
				t.integer("id").key().check("id > 0");
				// 0 = player, 100 = admin; the gap leaves room for levels between. Unique: it is what the two tables below point at.
				t.integer("role_level").unique().check("role_level >= 0");
				// Localization key of the role's name (role.player.name, role.admin.name).
				t.text("name_key").max_length(role_name_key_max_length);
				model.add_table(t.take());
			}

			{
				// HB-0757: the kinds of server-owned tile flag. Authored ids, never reassigned: 1 no_damage (no combat
				// damage on the tile), 2 farm (farmland; no gameplay yet). The .map file keeps only blocked and water.
				table_builder t("tile_flag_kinds");
				t.integer("id").key().check("id > 0");
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				model.add_table(t.take());
			}

			{
				// HB-0757: the tiles that carry a flag, per map (the map's OWN id, so shared-layout instances flag
				// independently). One row per (tile, flag).
				table_builder t("map_tile_flags");
				t.integer("map_id").key();
				t.integer("x").key().check("x >= 0");
				t.integer("y").key().check("y >= 0");
				t.integer("flag_id").key();
				t.references("map_id", "maps", "id", schemata::ReferentialAction::cascade);
				t.references("flag_id", "tile_flag_kinds", "id", schemata::ReferentialAction::no_action);
				// flag_id is last in the key, so its foreign key needs an index of its own.
				t.index("idx_map_tile_flags_flag_id", {"flag_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("shop_items");
				t.integer("id").key().rowid();
				t.integer("shop_id");
				t.integer("item_id");
				// The listing's price is its shop_item_costs rows, gold among them; gold_price was dropped (HB-0526).
				t.integer("sort_order").defaults("0");
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.references("shop_id", "shops", "id", schemata::ReferentialAction::cascade);
				t.index("idx_shop_items_shop_id", {"shop_id"});
				t.index("idx_shop_items_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				// HB-0506: what a listing costs - `amount` of each currency item, every row paid together. Gold is currency
				// 1 like any other (HB-0521); the old CHECK keeping it out is retired.
				table_builder t("shop_item_costs");
				t.integer("shop_item_id").key();
				t.integer("currency_item_id").key();
				t.retire_check("currency_item_id <> 1");
				t.integer("amount").check("amount > 0");
				t.references("shop_item_id", "shop_items", "id", schemata::ReferentialAction::cascade);
				t.references("currency_item_id", "items", "id", schemata::ReferentialAction::no_action);
				// currency_item_id is second in the key, so its foreign key needs an index of its own.
				t.index("idx_shop_item_costs_currency_item_id", {"currency_item_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("shops");
				t.integer("id").key().rowid();
				t.text("internal_name");
				t.integer("can_buy").defaults("1").flag();
				t.integer("can_sell").defaults("1").flag();
				t.integer("can_repair").defaults("0").flag();
				// The only game::faction that may trade here (aresden, elvine); 0 = anyone, as items.faction_restriction (HB-0527).
				t.integer("faction_restriction")
					.defaults("0")
					.check(std::format("faction_restriction IN (0, {}, {})", static_cast<int>(game::faction::aresden),
				                       static_cast<int>(game::faction::elvine)));
				// What the shop pays for an item, per mille of items.value; 1000 = full value (HB-0521).
				t.integer("buy_rate").defaults("1000").check("buy_rate >= 0");
				model.add_table(t.take());
			}

			{
				table_builder t("spell_aspects");
				t.integer("spell_id").key();
				t.integer("aspect_id").key();
				t.references("aspect_id", "aspects", "id", schemata::ReferentialAction::no_action);
				t.references("spell_id", "spells", "id", schemata::ReferentialAction::cascade);
				// spell_id leads the primary key; aspect_id needs an index of its own.
				t.index("idx_spell_aspects_aspect_id", {"aspect_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("spell_outcome_sets");
				t.integer("id").key().rowid();
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				model.add_table(t.take());
			}

			{
				table_builder t("spell_outcomes");
				t.integer("id").key().rowid();
				t.integer("set_id");
				t.integer("ordinal").check("ordinal >= 1");
				t.integer("kind");
				t.integer("target");
				t.integer("radius").defaults("0").check("radius >= 0");
				t.integer("chance_pct").defaults("100").check("chance_pct BETWEEN 0 AND 100");
				t.integer("roll_group").defaults("0").check("roll_group >= 0");
				t.integer("roll_weight").defaults("1").check("roll_weight >= 0");
				t.integer("magnitude_min").defaults("0").check("magnitude_min >= 0");
				t.integer("magnitude_max").defaults("0").check("magnitude_max >= 0");
				t.integer("magnitude_bonus").defaults("0").check("magnitude_bonus >= 0");
				t.integer("scale_stat").defaults("0");
				t.integer("scale_floor").defaults("0").check("scale_floor >= 0");
				t.real("scale_percent_per").defaults("0.0").check("scale_percent_per >= 0.0");
				t.integer("duration_ms").defaults("0").check("duration_ms >= 0");
				t.integer("tick_ms").defaults("0").check("tick_ms >= 0");
				t.integer("item_id").null();
				t.integer("status_effect_id").null();
				t.integer("creature_id").null();
				t.integer("quantity").defaults("1").check("quantity >= 1");
				t.integer("grants_experience").defaults("0").flag();
				t.integer("pool").defaults("0").check("pool >= 0");
				t.integer("emits_beats").defaults("1").check("emits_beats >= 0");
				t.integer("strike_count").defaults("1").check("strike_count >= 1");
				t.integer("scatter_radius").defaults("0").check("scatter_radius >= 0");
				t.integer("strike_step_ms").defaults("0").check("strike_step_ms >= 0");
				t.integer("splash_damage_pct").defaults("50").check("splash_damage_pct BETWEEN 0 AND 100");
				t.integer("field_shape").defaults("0").check("field_shape >= 0");
				t.integer("field_width").defaults("0").check("field_width >= 0");
				t.integer("field_height").defaults("0").check("field_height >= 0");
				t.integer("field_group").defaults("0").check("field_group >= 0");
				t.integer("field_outcome_set_id").null();
				t.integer("required_skill_level").defaults("0").check("required_skill_level >= 0");
				t.table_check("ck_spell_outcomes_magnitude_range", "magnitude_max >= magnitude_min");
				t.table_check("ck_spell_outcomes_tick_needs_duration", "tick_ms = 0 OR duration_ms > 0");
				// Each reference belongs to the outcome kinds that read it (outcome_kind, shared/game/spell.h: 8
				// create_item, 6/7 status, 9 summon, 12 place_field); one direction only, as npc_offerings.
				t.table_check("ck_spell_outcomes_item_only_on_create_item", "item_id IS NULL OR kind = 8");
				t.table_check("ck_spell_outcomes_status_only_on_status_kinds",
				              "status_effect_id IS NULL OR kind IN (6, 7)");
				t.table_check("ck_spell_outcomes_creature_only_on_summon", "creature_id IS NULL OR kind = 9");
				t.table_check("ck_spell_outcomes_field_set_only_on_place_field",
				              "field_outcome_set_id IS NULL OR kind = 12");
				t.references("field_outcome_set_id", "spell_outcome_sets", "id",
				             schemata::ReferentialAction::no_action);
				t.references("creature_id", "creatures", "id", schemata::ReferentialAction::no_action);
				t.references("status_effect_id", "status_effects", "id", schemata::ReferentialAction::no_action);
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.references("set_id", "spell_outcome_sets", "id", schemata::ReferentialAction::cascade);
				t.index("idx_spell_outcomes_set_id", {"set_id"});
				t.index("idx_spell_outcomes_item_id", {"item_id"});
				t.index("idx_spell_outcomes_status_effect_id", {"status_effect_id"});
				t.index("idx_spell_outcomes_creature_id", {"creature_id"});
				t.index("idx_spell_outcomes_field_outcome_set_id", {"field_outcome_set_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("spell_shop_spells");
				t.integer("id").key().rowid();
				t.integer("spell_shop_id");
				t.integer("spell_id");
				t.integer("sort_order").defaults("0");
				t.references("spell_id", "spells", "id", schemata::ReferentialAction::no_action);
				t.references("spell_shop_id", "spell_shops", "id", schemata::ReferentialAction::cascade);
				// spell_shop_id leads the unique key, which serves its foreign key too; the chain's
				// idx_spell_shop_spells_shop only duplicated that, and is gone.
				t.unique_index("UX_spell_shop_spells_spell_shop_id_spell_id", {"spell_shop_id", "spell_id"});
				t.index("idx_spell_shop_spells_spell_id", {"spell_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("spell_shops");
				t.integer("id").key().rowid();
				t.text("internal_name");
				model.add_table(t.take());
			}

			{
				table_builder t("spells");
				// player character_spells.spell_id points here by a real key: never reassigned (header).
				t.integer("id").key().rowid();
				// How a person or a dev script names a spell; no other table stores it.
				t.text("spell_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("spell_name = lower(spell_name)");
				t.text("display_id");
				t.integer("outcome_set_id").null();
				t.integer("behaviour");
				t.integer("target_kind");
				t.integer("area_shape").defaults("0");
				t.integer("element").defaults("0");
				t.integer("category").defaults("1").check("category BETWEEN 0 AND 2");
				t.integer("required_int").defaults("0").check("required_int >= 0");
				t.integer("required_level").defaults("0").check("required_level >= 0");
				t.integer("required_spirit").defaults("0").check("required_spirit >= 0");
				// HB-0388: an item that must be EQUIPPED to cast it, or NULL for none (as gameobject_use_rules).
				t.integer("required_item_id").null();
				t.integer("mana_cost").defaults("0").check("mana_cost >= 0");
				t.integer("circle").defaults("0").check("circle BETWEEN 0 AND 9");
				t.integer("learnable").defaults("1").flag();
				t.integer("buyable").defaults("0").flag();
				t.integer("learn_cost").defaults("0").check("learn_cost >= 0");
				t.integer("cast_ms").defaults("1280").check("cast_ms >= 0");
				t.integer("cooldown_ms").defaults("0").check("cooldown_ms >= 0");
				t.integer("duration_ms").defaults("0").check("duration_ms >= 0");
				// HB-0548: the radius of an area spell, in tiles; unused for now (was cast_range_tiles, retired by HB-0415).
				t.integer("area_radius_tiles")
					.defaults("0")
					.check("area_radius_tiles >= 0")
					.renamed_from("cast_range_tiles");
				t.integer("area_x_tiles").defaults("0").check("area_x_tiles >= 0");
				t.integer("area_y_tiles").defaults("0").check("area_y_tiles >= 0");
				t.integer("line_start_tiles").defaults("0").check("line_start_tiles >= 0");
				t.integer("line_length_tiles").defaults("0").check("line_length_tiles >= 0");
				t.integer("line_width_tiles").defaults("0").check("line_width_tiles >= 0");
				t.integer("tick_count").defaults("1").check("tick_count >= 1");
				t.integer("tick_interval_ms").defaults("0").check("tick_interval_ms >= 0");
				t.integer("hits_per_tick").defaults("1").check("hits_per_tick >= 1");
				t.integer("max_hits_per_target_per_tick")
					.defaults("0")
					.check("max_hits_per_target_per_tick >= 0");
				t.integer("max_hits_per_target_total").defaults("0").check("max_hits_per_target_total >= 0");
				t.integer("max_hits_per_target_per_strike")
					.defaults("0")
					.check("max_hits_per_target_per_strike >= 0");
				t.integer("beat_step_ms").defaults("40").check("beat_step_ms >= 0");
				t.integer("impact_lead_ms").defaults("0").check("impact_lead_ms >= 0");
				t.integer("retarget_each_tick").defaults("1").flag();
				t.integer("can_target_self").defaults("0").flag();
				t.integer("can_target_friendly").defaults("0").flag();
				t.integer("can_target_enemy").defaults("1").flag();
				t.integer("requires_wand").defaults("1").flag();
				t.integer("castable_in_no_damage_zone").defaults("0").flag();
				t.references("outcome_set_id", "spell_outcome_sets", "id", schemata::ReferentialAction::no_action);
				t.references("required_item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.index("idx_spells_outcome_set_id", {"outcome_set_id"});
				t.index("idx_spells_required_item_id", {"required_item_id"});
				t.table_check("ck_spells_buyable_needs_learnable", "buyable = 0 OR learnable = 1");
				model.add_table(t.take());
			}

			{
				// HB-0629: the items an archetype grants. A count over the item's max_stack splits into stacks at grant time.
				table_builder t("starter_items");
				// Identity.
				t.integer("archetype_id").key();
				t.integer("item_id").key();
				// What is granted.
				t.integer("count").defaults("1").check("count > 0");
				// 1 = try to wear it (the engine picks the slot; a refusal lands it in the bag).
				t.integer("is_equipped").defaults("0").flag();
				t.references("archetype_id", "archetypes", "id", schemata::ReferentialAction::cascade);
				t.references("item_id", "items", "id", schemata::ReferentialAction::no_action);
				t.index("idx_starter_items_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				// HB-0629: the spells a path starts with, every one granted free at confirm (user data, 0107).
				table_builder t("starter_spells");
				t.integer("archetype_id").key();
				t.integer("spell_id").key();
				t.references("archetype_id", "archetypes", "id", schemata::ReferentialAction::cascade);
				t.references("spell_id", "spells", "id", schemata::ReferentialAction::no_action);
				t.index("idx_starter_spells_spell_id", {"spell_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("status_effect_damage_modifiers");
				t.integer("status_effect_id").key();
				t.integer("damage_type").key().check("damage_type > 0");
				t.integer("protection_pct").defaults("0").check("protection_pct BETWEEN 0 AND 100");
				t.real("damage_modifier_factor").defaults("1.0").check("damage_modifier_factor >= 0");
				t.references("status_effect_id", "status_effects", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				table_builder t("status_effects");
				t.integer("id").key().rowid();
				t.text("internal_name")
					.unique()
					.max_length(authored_name_max_length)
					.check("internal_name = lower(internal_name)");
				// The client display catalog's look for the status, or NULL for none - never '' standing in for it.
				t.text("display_id").null().check("display_id <> ''");
				// HB-0542: the status icon's frame in the client's status_icons sheet, NULL = plate draws alone.
				t.text("icon_frame_name")
					.null()
					.max_length(authored_name_max_length)
					.check("icon_frame_name <> '' AND icon_frame_name = lower(icon_frame_name)");
				// The health-bar fill art frame the status swaps in, NULL = the default fill.
				t.text("hp_bar_fill_frame_name")
					.null()
					.max_length(authored_name_max_length)
					.check("hp_bar_fill_frame_name <> '' AND hp_bar_fill_frame_name = lower(hp_bar_fill_frame_name)");
				// The health-bar overlay colour, RGBA 0xRRGGBBAA, NULL = no overlay.
				t.unsigned32("hp_bar_tint").null();
				t.integer("positive").defaults("0").flag();
				t.integer("exclusive_group").defaults("0");
				t.integer("max_stacks").defaults("1").check("max_stacks >= 1");
				t.integer("reapply_policy").defaults("0").check("reapply_policy BETWEEN 0 AND 4");
				t.integer("default_tick_ms").defaults("0").check("default_tick_ms >= 0");
				t.integer("persists_through_death").defaults("0").flag();
				t.integer("blocks_move").defaults("0").flag();
				t.integer("blocks_attack").defaults("0").flag();
				t.integer("blocks_cast").defaults("0").flag();
				t.integer("blocks_pickup").defaults("0").flag();
				t.integer("breaks_on_damage").defaults("0").flag();
				t.integer("breaks_on_cast").defaults("0").flag();
				t.integer("breaks_on_attack").defaults("0").flag();
				t.integer("speed_scale_pct").defaults("100").check("speed_scale_pct > 0");
				t.real("speed_modifier_factor").defaults("1.0").check("speed_modifier_factor > 0");
				t.integer("damage_floor_hp").defaults("0").check("damage_floor_hp >= 0");
				// The percent of a landed physical blow the status absorbs (HB-0770, was defense_bonus).
				t.integer("physical_absorb_pct").defaults("0").check("physical_absorb_pct BETWEEN 0 AND 100").renamed_from("defense_bonus");
				t.integer("magic_damage_pct").defaults("100").check("magic_damage_pct >= 0");
				t.integer("cast_success_modifier_pct").defaults("0");
				t.integer("jumbles_chat").defaults("0").flag();
				t.integer("hides_from_enemies").defaults("0").flag();
				t.integer("inverts_movement").defaults("0").flag();
				t.integer("disguises_factions").defaults("0").flag();
				t.integer("masks_identity").defaults("0").flag();
				model.add_table(t.take());
			}

			return model;
		}

	} // namespace

	const schemata::Model& world_model()
	{
		static const schemata::Model model = build();
		return model;
	}

} // namespace hb::shared::schema::models
