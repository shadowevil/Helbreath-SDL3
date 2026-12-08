#include "schema/models/models.h"
#include "shared/game/entity.h"

#include <format>

// gamedata - runtime state a running world produces: schema, plus a seed only for rows that must exist from the start
// (town_treasuries); rebuilt by dropping it. Every reference out of
// it is a cross-schema key by integer id; ensured LAST (.claude/design/plans/completed/mysql_transition.md sect. 2.6).

namespace hb::shared::schema::models
{

	// Each model file has its own build(); the anonymous namespace keeps the three apart.
	namespace
	{

		schemata::Model build()
		{
			schemata::Model model;
			declare_collations(model);

			{
				table_builder t("buyback_history");
				t.integer("id").key().rowid();
				// HB-0885: a whole item's identity row (player item_provenance.id), kept from the bag through the sale; NULL = a
				// stackable, which has none. HB-0898: was item_uid, values kept.
				t.integer("item_provenance_id").null().renamed_from("item_uid");
				t.integer("account_id");
				t.integer("character_id");
				// world shops(id): the shop the item was sold to; its buy-back list is per shop (HB-0538).
				t.integer("shop_id");
				t.integer("item_id");
				// The item's appearance_colors usage-6 (item) id, as player_items.color_id; 0 = the item type's colour (HB-0603).
				t.integer("color_id").defaults("0").check("color_id >= 0");
				// HB-0840: the sold copy's affix, so a bought-back item is the item sold (models.h).
				affix_copy_columns(t, "buyback_history");
				t.integer("quantity").defaults("1");
				// NULL = never initialised, which reads as full. Was -1 standing in for that.
				t.integer("current_durability").null();
				// The sold instance's player_items.is_soulbound, restored on buy-back (HB-0502).
				t.integer("is_soulbound").defaults("0").flag();
				t.integer("sale_value");
				// Unix seconds.
				t.integer("sold_at");
				// Removing the character, account, item or shop removes the sale (X4-X6, X15); the composite key ties the redundant
				// account_id to the character's.
				t.references_composite_in({"character_id", "account_id"}, "player", "characters",
				                          {"id", "account_id"}, schemata::ReferentialAction::cascade);
				t.references_in("account_id", "player", "accounts", "id", schemata::ReferentialAction::cascade);
				t.references_in("item_id", "world", "items", "id", schemata::ReferentialAction::cascade);
				t.references_in("shop_id", "world", "shops", "id", schemata::ReferentialAction::cascade);
				// NO ACTION: a whole copy cannot exist without its provenance row (HB-0885).
				t.references_in("item_provenance_id", "player", "item_provenance", "id",
				                schemata::ReferentialAction::no_action);
				t.index("idx_buyback_history_item_provenance_id", {"item_provenance_id"});
				// character_id first: it backs the composite key above; shop_id serves a character's list at one shop.
				t.index("idx_buyback_history_character", {"character_id", "account_id", "shop_id"});
				t.index("idx_buyback_history_shop_id", {"shop_id"});
				t.index("idx_buyback_history_account_id", {"account_id"});
				t.index("idx_buyback_history_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("special_ability_timers");
				// HB-0868: a character's special-ability window and cooldown, kept across logout and equip swaps. One row per character
				// that has ever activated; no row = ready. Unix milliseconds, 0 = not running.
				t.integer("character_id").key();
				t.integer("active_until_unix_ms").defaults("0").check("active_until_unix_ms >= 0");
				t.integer("ready_at_unix_ms").defaults("0").check("ready_at_unix_ms >= 0");
				// Removing the character removes the row (as buyback_history).
				t.references_in("character_id", "player", "characters", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				table_builder t("ground_items");
				t.integer("ground_instance_id").key().rowid();
				// HB-0885: a whole item's identity row (player item_provenance.id), kept from the bag to the ground and back;
				// NULL = a stackable, which has none. Not unique: one live copy is held by provenance's holder_kind. HB-0898: was
				// item_uid, values kept.
				t.integer("item_provenance_id").null().renamed_from("item_uid");
				// world items(id) and maps(id): CASCADE, a ground item goes with its item or its map (X7, X8).
				t.integer("item_id");
				t.integer("map_id");
				t.integer("x");
				t.integer("y");
				t.integer("z").defaults("0");
				// The item's appearance_colors usage-6 (item) id, as player_items.color_id; 0 = the item type's colour (HB-0603).
				t.integer("color_id").defaults("0").check("color_id >= 0");
				// HB-0840: the dropped copy's affix; a drop mints a new ground_instance_id, so it is copied here (models.h).
				affix_copy_columns(t, "ground_items");
				t.integer("quantity").defaults("1");
				t.integer("usage_count").defaults("0");
				// NULL = never initialised, which reads as full. Was -1 standing in for that.
				t.integer("current_durability").null();
				// The character whose drop this is and who alone may pick it up until owner_protect_until, or
				// NULL for an item anyone may take. Replaces owner_id, where 0 stood in for "nobody".
				t.integer("owner_character_id").null();
				// Unix seconds, as are the two below. NULL exactly when there is no owner.
				t.integer("owner_protect_until").null();
				// HB-0887: the character who put the pile down; NULL = placed by the game (creature, resource, spell) or by a
				// since-deleted character.
				t.integer("placed_by_character_id").null();
				t.integer("dropped_at");
				t.integer("despawn_at");
				t.table_check("ck_ground_items_owner_has_protection",
				              "(owner_character_id IS NULL) = (owner_protect_until IS NULL)");
				t.references_in("item_id", "world", "items", "id", schemata::ReferentialAction::cascade);
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::cascade);
				// NO ACTION, not SET NULL: SET NULL would break the owner CHECK (ER 3823); the server clears the owner
				// when it deletes a character (X9).
				t.references_in("owner_character_id", "player", "characters", "id",
				                schemata::ReferentialAction::no_action);
				t.index("idx_ground_items_map_id", {"map_id"});
				t.index("idx_ground_items_item_id", {"item_id"});
				t.index("idx_ground_items_owner_character_id", {"owner_character_id"});
				// SET NULL is safe here: no CHECK names the column.
				t.references_in("placed_by_character_id", "player", "characters", "id",
				                schemata::ReferentialAction::set_null);
				t.index("idx_ground_items_placed_by_character_id", {"placed_by_character_id"});
				// NO ACTION: a whole copy cannot exist without its provenance row (HB-0885).
				t.references_in("item_provenance_id", "player", "item_provenance", "id",
				                schemata::ReferentialAction::no_action);
				t.index("idx_ground_items_item_provenance_id", {"item_provenance_id"});
				model.add_table(t.take());
			}

			model.retire_table(retired_history_table);
			model.add_table(database_environment_table());

			{
				table_builder t("sky_state");
				// world maps(id): one row per map, keyed by it, and gone with its map (X13). key() with NO
				// rowid(): the value is always a map's id, written explicitly, never generated here.
				t.integer("map_id").key();
				t.real("clouds");
				t.real("weather");
				t.real("clouds_goal");
				t.real("weather_goal");
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// No map column: an instance is on its spawn's map, and goes with its spawn and its creature (X10, X11).
				table_builder t("spawned_creatures");
				t.integer("ucid").key().rowid().renamed_from("guid");
				t.integer("spawn_id");
				t.integer("creature_id");
				t.integer("x");
				t.integer("y");
				t.integer("direction");
				t.integer("max_hp");
				t.integer("current_hp");
				t.integer("max_mp").defaults("0");
				t.integer("current_mp").defaults("0");
				t.integer("dodge").defaults("0").renamed_from("defense");
				t.references_in("spawn_id", "world", "creature_spawns", "id", schemata::ReferentialAction::cascade);
				t.references_in("creature_id", "world", "creatures", "id", schemata::ReferentialAction::cascade);
				t.index("idx_spawned_creatures_spawn_id", {"spawn_id"});
				t.index("idx_spawned_creatures_creature_id", {"creature_id"});
				model.add_table(t.take());
			}

			{
				// HB-0905: each map's snow depth (0..1), so snow survives a world restart. One row per map, gone with its
				// map. snowing_since is unix seconds (NULL = not snowing): a storm in progress resumes. updated_at is unix seconds.
				table_builder t("season_map_state");
				t.integer("id").key().rowid();
				t.integer("map_id").unique();
				t.real("snow_depth").check("snow_depth BETWEEN 0 AND 1");
				t.integer("snowing_since").null();
				t.integer("updated_at");
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// HB-0676: a tile that held a rock, barred from holding another until available_at (unix seconds). Persists
				// across reboots; world maps(id): gone with its map.
				table_builder t("rock_tile_cooldowns");
				t.integer("map_id").key();
				t.integer("x").key().check(std::format("x BETWEEN 0 AND {}", gameobject_tile_max));
				t.integer("y").key().check(std::format("y BETWEEN 0 AND {}", gameobject_tile_max));
				t.integer("available_at");
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// HB-0676: a cluster of rocks and its remaining chance of drawing the next rock near it (permille).
				table_builder t("rock_clusters");
				t.integer("map_id").key();
				t.integer("cluster_id").key();
				t.integer("chance_permille").check(std::format("chance_permille BETWEEN 0 AND {}", rock_weight_permille_max));
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::cascade);
				model.add_table(t.take());
			}

			{
				// HB-0676: a live rock. Goes with its map, its type and its cluster; spawned_at is unix seconds.
				table_builder t("rock_nodes");
				t.integer("map_id").key();
				t.integer("x").key().check(std::format("x BETWEEN 0 AND {}", gameobject_tile_max));
				t.integer("y").key().check(std::format("y BETWEEN 0 AND {}", gameobject_tile_max));
				t.integer("gameobject_id");
				t.integer("cluster_id");
				t.integer("spawned_at");
				t.references_composite({"map_id", "cluster_id"}, "rock_clusters", {"map_id", "cluster_id"},
				                       schemata::ReferentialAction::cascade);
				t.references_in("gameobject_id", "world", "gameobjects", "id", schemata::ReferentialAction::cascade);
				t.index("idx_rock_nodes_cluster", {"map_id", "cluster_id"});
				t.index("idx_rock_nodes_gameobject_id", {"gameobject_id"});
				model.add_table(t.take());
			}

			{
				// HB-0676: a mined rock's slot, due to respawn at due_at (unix seconds).
				table_builder t("rock_respawns");
				t.integer("id").key().rowid();
				t.integer("map_id");
				t.integer("due_at");
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::cascade);
				t.index("idx_rock_respawns_map_id", {"map_id"});
				model.add_table(t.take());
			}

			{
				// HB-0516: each town's city-tax treasury. One row per town, keyed by its game::faction (aresden 3, elvine 4),
				// seeded at 0 by data migration 0001; a sale adds its tax with UPDATE ... WHERE faction = ?.
				namespace game = hb::shared::game;
				table_builder t("town_treasuries");
				t.integer("faction").key().check(std::format("faction IN ({}, {})", static_cast<int>(game::faction::aresden),
				                                              static_cast<int>(game::faction::elvine)));
				t.integer("gold").defaults("0").check("gold >= 0");
				// The uncollected fraction of a gold, in hundredths, carried to the next sale (HB-0516).
				t.integer("tax_remainder").defaults("0").check("tax_remainder BETWEEN 0 AND 99");
				model.add_table(t.take());
			}

			{
				table_builder t("world_clock_state");
				// One row, ever, written as 1: key() and no rowid(), so MySQL takes the CHECK (ER 3818 refuses
				// one on an AUTO_INCREMENT column).
				t.integer("id").key().check("id = 1");
				t.real("time01");
				model.add_table(t.take());
			}

			return model;
		}

	} // namespace

	const schemata::Model& gamedata_model()
	{
		static const schemata::Model model = build();
		return model;
	}

} // namespace hb::shared::schema::models
