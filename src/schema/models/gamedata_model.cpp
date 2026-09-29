#include "schema/models/models.h"

// gamedata - runtime state, regenerable from world
//
// SCHEMA ONLY, AND DELIBERATELY NO SEED. Every row in here is produced by a running world:
// live creature instances, the sky, the clock, items on the ground, a shop's buy-back list.
// A fresh gamedata schema is an EMPTY one, and the world respawns it from world's spawn
// definitions on the next boot.
//
// DISPOSABLE (user rule, 2026-09-16). A change to this model may be deployed by dropping the schema
// and letting the world server build it fresh, never by migrating it; only world's rows must survive.
//
// EVERY REFERENCE OUT OF HERE CROSSES A SCHEMA - into player (accounts, characters) or world (items,
// creatures, spawns, maps) - and since P4 every one is a real cross-schema foreign key, by integer id.
// This schema is ensured LAST, by the world server once the login server has built player.

namespace hb::shared::schema::models
{

	namespace
	{

		schemata::Model build()
		{
			schemata::Model model;
			declare_collations(model);

			{
				table_builder t("buyback_history");
				t.integer("id").key().rowid();
				t.integer("account_id");
				t.integer("character_id");
				t.integer("item_id");
				t.integer("quantity").defaults("1");
				t.integer("sale_value");
				// NULL = never initialised, which reads as full. Was -1 standing in for that.
				t.integer("current_durability").null();
				// Unix seconds.
				t.integer("sold_at");
				// A sale belongs to its character and account: removing either removes it (X4, X5); an item
				// removed from the world takes its buy-back rows with it (X6). The composite key ties the
				// redundant account_id to the character's (`.claude/agents/sql.md`, Binding rules).
				t.references_composite_in({"character_id", "account_id"}, "player", "characters",
				                          {"id", "account_id"}, schemata::ReferentialAction::cascade);
				t.references_in("account_id", "player", "accounts", "id", schemata::ReferentialAction::cascade);
				t.references_in("item_id", "world", "items", "id", schemata::ReferentialAction::cascade);
				// character_id first: it backs the composite key above.
				t.index("idx_buyback_history_character", {"character_id", "account_id"});
				t.index("idx_buyback_history_account_id", {"account_id"});
				t.index("idx_buyback_history_item_id", {"item_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("ground_items");
				t.integer("ground_instance_id").key().rowid();
				// world items(id) and maps(id): CASCADE, a ground item goes with its item or its map (X7, X8).
				t.integer("item_id");
				t.integer("map_id");
				t.integer("x");
				t.integer("y");
				t.integer("z").defaults("0");
				t.integer("quantity").defaults("1");
				// The character whose drop this is and who alone may pick it up until owner_protect_until, or
				// NULL for an item anyone may take. Replaces owner_id, where 0 stood in for "nobody".
				t.integer("owner_character_id").null();
				// Unix seconds, all three. owner_protect_until is NULL exactly when there is no owner.
				t.integer("dropped_at");
				t.integer("despawn_at");
				t.integer("owner_protect_until").null();
				t.integer("usage_count").defaults("0");
				// NULL = never initialised, which reads as full. Was -1 standing in for that.
				t.integer("current_durability").null();
				t.table_check("ck_ground_items_owner_has_protection",
				              "(owner_character_id IS NULL) = (owner_protect_until IS NULL)");
				t.references_in("item_id", "world", "items", "id", schemata::ReferentialAction::cascade);
				t.references_in("map_id", "world", "maps", "id", schemata::ReferentialAction::cascade);
				// NO ACTION, not SET NULL: SET NULL would break the owner/protection CHECK above (and MySQL
				// refuses a CHECK on a SET NULL key's column, ER 3823). The server clears the owner in the
				// same transaction that deletes a character (X9).
				t.references_in("owner_character_id", "player", "characters", "id",
				                schemata::ReferentialAction::no_action);
				t.index("idx_ground_items_map_id", {"map_id"});
				t.index("idx_ground_items_item_id", {"item_id"});
				t.index("idx_ground_items_owner_character_id", {"owner_character_id"});
				model.add_table(t.take());
			}

			model.add_table(schema_migrations_table());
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
				// No map column: an instance is always on its spawn's map (world creature_spawns.map_id). The
				// stored copy was redundant on every row and was dropped in P1 (2026-09-29). An instance goes
				// with its spawn and with its creature (X10, X11).
				table_builder t("spawned_creatures");
				t.integer("guid").key().rowid();
				t.integer("spawn_id");
				t.integer("creature_id");
				t.integer("x");
				t.integer("y");
				t.integer("direction");
				t.integer("max_hp");
				t.integer("current_hp");
				t.integer("max_mp").defaults("0");
				t.integer("current_mp").defaults("0");
				t.integer("defense").defaults("0");
				t.integer("dead").defaults("0").flag();
				t.references_in("spawn_id", "world", "creature_spawns", "id", schemata::ReferentialAction::cascade);
				t.references_in("creature_id", "world", "creatures", "id", schemata::ReferentialAction::cascade);
				t.index("idx_spawned_creatures_spawn_id", {"spawn_id"});
				t.index("idx_spawned_creatures_creature_id", {"creature_id"});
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
