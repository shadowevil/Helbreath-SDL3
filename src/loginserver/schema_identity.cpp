#include "schema_identity.h"

#include "hb_schema/hb_schema_hash.h"
#include "shared/net/protocol.h"

namespace hb::server::login
{

	static_assert(hb::shared::schema::library_hash.size() == hb::shared::net::schema_library_hash_size,
	              "the generated hb_schema hash must fill the inter-server hello's fixed field");

	std::string_view schema_library_hash()
	{
		return hb::shared::schema::library_hash;
	}

} // namespace hb::server::login
