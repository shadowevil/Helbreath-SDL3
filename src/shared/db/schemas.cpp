#include "shared/db/schemas.h"

namespace hb::shared::db
{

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
		case schema_kind::logistics:
			return "logistics";
		}
		return "world";
	}

} // namespace hb::shared::db
