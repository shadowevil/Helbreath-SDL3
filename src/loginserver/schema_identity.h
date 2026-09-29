#pragma once

#include <string_view>

namespace hb::server::login
{

	// This build's hb_schema library hash (64 lowercase hex), sent as the world link's first message. The
	// generated header is included by schema_identity.cpp alone, so a new hash recompiles one file.
	[[nodiscard]] std::string_view schema_library_hash();

} // namespace hb::server::login
