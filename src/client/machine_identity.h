#pragma once

#include "shared/net/machine_profile.h"

// HB-0886: this machine's fingerprint for login_request (.claude/scratch/server/hb0886/contract.md sect. 1). The client
// reads eight hardware parts, drops placeholders and keeps only their one-way digests; raw values never leave the
// readers (no session, bridge state or log sees one).
namespace hb::client::machine_identity
{

	// The parts as digests, read on the first call and kept for the life of the process. Safe from any thread.
	[[nodiscard]] const hb::shared::net::machine_profile& read_parts();

} // namespace hb::client::machine_identity
