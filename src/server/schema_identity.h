#pragma once

#include <string_view>

namespace hb::server
{

	// This build's hb_schema library hash (64 lowercase hex), checked on the login link. The generated header
	// is included by schema_identity.cpp alone, so a new hash recompiles one file, not the server.
	[[nodiscard]] std::string_view schema_library_hash();

} // namespace hb::server
