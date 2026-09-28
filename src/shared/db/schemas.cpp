#include "shared/db/schemas.h"

namespace hb::shared::db
{

	namespace
	{
		// Subdirectory under the assets root that holds the per-database migration folders.
		constexpr std::string_view db_subdir = "db";

		// The subdirectory beside the retired .sql chain that holds the migrations which still run. See
		// the note on migrations_dir in the header for why the chain itself is left where it is.
		constexpr std::string_view data_subdir = "data";

		// The last legacy schema version each database reached before the chain was retired. Frozen.
		constexpr int world_baseline = 118;
		constexpr int gamedata_baseline = 8;
		constexpr int player_baseline = 13;
	} // namespace

	std::string_view database_key(schema_kind kind)
	{
		switch (kind)
		{
		case schema_kind::world:
			return "world";
		case schema_kind::gamedata:
			return "gamedata";
		case schema_kind::player:
			return "player";
		}
		return "world";
	}

	std::filesystem::path migrations_dir(const std::filesystem::path& assets_dir,
	                                     std::string_view database_key)
	{
		return assets_dir / db_subdir / database_key / data_subdir;
	}

	int legacy_schema_baseline(schema_kind kind)
	{
		switch (kind)
		{
		case schema_kind::world:
			return world_baseline;
		case schema_kind::gamedata:
			return gamedata_baseline;
		case schema_kind::player:
			return player_baseline;
		}
		return 0;
	}

} // namespace hb::shared::db
