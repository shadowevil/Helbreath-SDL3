#pragma once

#include "shared/db/database.h"
#include "shared/net/protocol.h"

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::shared::net
{

// Server-side authority for the client cache (design/plans/partial/cache-system.md). At load it reads each resource
// it OWNS from world.db, serializes it to canonical bytes, and hashes them (shared/util/hash.h); it answers
// a client's cache_sync_request with UNCHANGED or the fresh bytes, and a periodic recheck() re-reads the
// data and yields a cache_update for every resource whose hash changed (the force-push path). Both the login
// server (char-select resources) and the world server (in-world resources) own an instance, each configured
// with the subset of resources it serves. Serialization lives here only; the client re-hashes the exact
// bytes it stored and never re-serializes, so the two sides cannot disagree on the hashed bytes.
class cache_service
{
public:
	// Loads the OWNED resources from world.db for each locale (enUS today) and hashes them. Structure
	// resources (archetype_presets) are locale-free and loaded once. Returns false only on a hard failure;
	// an empty resource is fine (an empty blob still hashes to a stable value).
	[[nodiscard]] bool load(hb::shared::db::database& world, std::span<const cache_resource> owned,
	                        std::span<const std::string> locales);

	// Builds the answer to a client handshake: for each requested resource this service owns, UNCHANGED when
	// the client's hash matches the current one, else the fresh hash + canonical bytes. A request for a
	// resource this service does not own is answered UNCHANGED/0 (another server/phase is its authority), so
	// the response never silently drops an entry.
	[[nodiscard]] cache_sync_response handle(const cache_sync_request& request) const;

	// Re-reads world.db, re-hashes every owned resource, and returns a ready-to-send cache_update for each
	// resource whose hash CHANGED since the last load/recheck (localized resources use push_locale's bytes).
	// The force-push driver sends each returned update to every connected client.
	[[nodiscard]] std::vector<cache_update> recheck(hb::shared::db::database& world,
	                                                const std::string& push_locale);

private:
	struct resource_entry
	{
		std::vector<std::uint8_t> bytes;
		std::uint64_t hash = 0;
	};
	// entries keyed by (resource, locale); structure resources are stored under the empty locale.
	using entry_map = std::map<std::pair<cache_resource, std::string>, resource_entry>;

	// reads + serializes + hashes every owned resource/locale into a fresh map (shared by load + recheck)
	[[nodiscard]] entry_map build(hb::shared::db::database& world) const;

	entry_map m_entries;
	std::vector<cache_resource> m_owned;
	std::vector<std::string> m_locales;
};

} // namespace hb::shared::net
