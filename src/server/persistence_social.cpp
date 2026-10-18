#include "persistence_social.h"

#include <string>

namespace hb::server
{

	write_op social_row_insert(std::string_view table, std::int64_t character_id, std::int64_t other_character_id,
	                           std::int64_t added_at)
	{
		return write_op{write_kind::insert,
		                hb::shared::db::schema_kind::player,
		                std::string(table),
		                {{"character_id", character_id}, {"other_character_id", other_character_id}, {"added_at", added_at}},
		                {{"character_id", character_id}, {"other_character_id", other_character_id}}};
	}

	write_op social_row_remove(std::string_view table, std::int64_t character_id, std::int64_t other_character_id)
	{
		return write_op{write_kind::remove,
		                hb::shared::db::schema_kind::player,
		                std::string(table),
		                {},
		                {{"character_id", character_id}, {"other_character_id", other_character_id}}};
	}

} // namespace hb::server
