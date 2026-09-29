#include "shared/db/models/models.h"

// gamedata.db - runtime state, regenerable from world.db
//
// SCHEMA ONLY, AND DELIBERATELY NO SEED. Every row in here is produced by a running world:
// live creature instances, the sky, the clock, items on the ground, a shop's buy-back list.
// A fresh gamedata.db is an EMPTY gamedata.db, and the world respawns it from world.db's
// spawn definitions on the next boot.
//
// DISPOSABLE (user rule, 2026-09-16). A change to this model is deployed by deleting the file and
// letting database::open build it fresh, never by migrating it; only world.db's rows must survive.
//
// EVERY REFERENCE OUT OF HERE CROSSES A FILE - into player.db (accounts, characters) or world.db
// (items, creatures, spawns, maps) - so none of them is a foreign key. Every one of them is an
// integer id (MySQL plan phase P1, 2026-09-29; maps were named by internal_name before). They are
// guarded instead: the ids they name are never reused, and the world server sweeps them at boot.

namespace hb::shared::db::models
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
				// character_id first: it backs the MySQL key (character_id, account_id) -> characters (plan
				// sect. 2.3).
				t.index("idx_buyback_history_character", {"character_id", "account_id"});
				model.add_table(t.take());
			}

			{
				table_builder t("ground_items");
				t.integer("ground_instance_id").key().rowid();
				t.integer("item_id");
				// world.db maps(id).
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
				t.index("idx_ground_items_map_id", {"map_id"});
				model.add_table(t.take());
			}

			model.add_table(schema_migrations_table());
			model.add_table(data_migration_checksums_table());

			{
				table_builder t("sky_state");
				// world.db maps(id): one row per map, keyed by it. key() with NO rowid(): the value is always a
				// map's id, written explicitly, never generated here.
				t.integer("map_id").key();
				t.real("clouds");
				t.real("weather");
				t.real("clouds_goal");
				t.real("weather_goal");
				model.add_table(t.take());
			}

			{
				// No map column: an instance is always on its spawn's map (world.db creature_spawns.map_id).
				// The stored copy was redundant on every row and was dropped in P1 (2026-09-29).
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

} // namespace hb::shared::db::models
