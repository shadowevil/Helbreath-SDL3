#include "loginserver/schema_identity.h"
#include "server/schema_identity.h"

#include "shared/net/protocol.h"

#include <string>

// Stands in for src/server/schema_identity.cpp and src/loginserver/schema_identity.cpp (HB-0568): the demo's world
// and its login link share one exe and one snapshot, so both read the same fixed hash and the link's check agrees.
namespace hb::demo::db
{

	namespace
	{
		constexpr char snapshot_hash_digit = '0';

		[[nodiscard]] std::string_view snapshot_schema_hash()
		{
			static const std::string hash(hb::shared::net::schema_library_hash_size, snapshot_hash_digit);
			return hash;
		}
	}

} // namespace hb::demo::db

namespace hb::server
{

	std::string_view schema_library_hash()
	{
		return hb::demo::db::snapshot_schema_hash();
	}

} // namespace hb::server

namespace hb::server::login
{

	std::string_view schema_library_hash()
	{
		return hb::demo::db::snapshot_schema_hash();
	}

} // namespace hb::server::login
