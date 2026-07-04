#pragma once

#include "shared/game/localization.h"
#include "shared/net/protocol.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

// The cache resources fetched in each loading phase (docs/plans/cache-system.md): char-select resources
// from the LOGIN server, world-enter resources from the WORLD server. Kept in one place so the two send
// sites and the startup disk-load all agree on which resources belong to which phase.
namespace cache_resources
{
inline constexpr std::array<hb::shared::net::cache_resource, 3> char_select = {
	hb::shared::net::cache_resource::archetype_presets, hb::shared::net::cache_resource::loc_archetype,
	// loc_map too: the character-select cards resolve each character's map to its localized name, so the map-name
	// strings must be delivered in the LOGIN phase (not only at world-enter). It stays in world_enter below as
	// well, so a direct-to-world debug path still gets it (an UNCHANGED handshake when already cached at login).
	hb::shared::net::cache_resource::loc_map};
inline constexpr std::array<hb::shared::net::cache_resource, 6> world_enter = {
	hb::shared::net::cache_resource::items, hb::shared::net::cache_resource::creatures,
	hb::shared::net::cache_resource::loc_item, hb::shared::net::cache_resource::loc_effect,
	hb::shared::net::cache_resource::loc_map, hb::shared::net::cache_resource::loc_creature};
inline constexpr std::array<hb::shared::net::cache_resource, 8> all = {
	hb::shared::net::cache_resource::archetype_presets, hb::shared::net::cache_resource::loc_archetype,
	hb::shared::net::cache_resource::items, hb::shared::net::cache_resource::creatures,
	hb::shared::net::cache_resource::loc_item, hb::shared::net::cache_resource::loc_effect,
	hb::shared::net::cache_resource::loc_map, hb::shared::net::cache_resource::loc_creature};
} // namespace cache_resources

// A flat key -> text table merged from the cache's loc_* resources (docs/plans/cache-system.md). resolve()
// returns the localized text for a namespaced key ('item.dagger.name', 'map.aresden.name', ...) or the
// supplied fallback (the raw internal name) when the key is not cached - so un-localized server content
// stays visibly raw instead of blank.
class content_localization
{
public:
	// replace the whole table from the merged rows of every loc_* resource
	void reset(std::vector<hb::shared::net::localization_row> rows);

	[[nodiscard]] std::string resolve(const std::string& key, std::string_view fallback) const;
	// convenience: build the key '<identifier>.<entity>.<field>' (shared/game/localization.h) and resolve it,
	// falling back to `fallback` (the raw internal name) when it is not cached - the common render-site shape.
	[[nodiscard]] std::string resolve(std::string_view identifier, std::string_view entity,
	                                  std::string_view field, std::string_view fallback) const
	{
		return resolve(hb::shared::game::localization::key(identifier, entity, field), fallback);
	}
	[[nodiscard]] bool has(const std::string& key) const;
	[[nodiscard]] std::size_t size() const { return m_text.size(); }

private:
	std::unordered_map<std::string, std::string> m_text;
};

// The client-side, hash-validated cache of server-authored static content (docs/plans/cache-system.md). It
// persists each resource's canonical bytes under a cache directory, re-hashes the stored bytes to build the
// sync handshake (so disk corruption is detected as a mismatch), and applies the server's refresh (or a live
// push) by storing the new bytes and rebuilding the derived views: the merged localization table and the
// archetype presets. A missing/corrupt resource simply yields no localization (the client shows raw internal
// names) or no presets (the creation screen falls back to its built-ins) - the cache is purely additive.
class content_cache
{
public:
	explicit content_cache(std::filesystem::path directory);

	// read any persisted blobs for these resources from disk into memory + rebuild the derived views. Called
	// once at startup so a returning client already holds last session's content before it even connects.
	void load(std::span<const hb::shared::net::cache_resource> resources);

	// the handshake offer: each resource paired with the hash of the bytes currently held (0 = none cached),
	// for one locale. Sent to whichever server owns these resources (login for char-select, world in-game).
	[[nodiscard]] hb::shared::net::cache_sync_request build_request(
		std::string locale, std::span<const hb::shared::net::cache_resource> resources) const;

	// apply a handshake answer: store every CHANGED resource's fresh bytes (disk + memory) and rebuild the
	// derived views. Unchanged resources are left as-is. Returns true if anything changed.
	bool apply(const hb::shared::net::cache_sync_response& response);
	// apply a server push of one resource's fresh bytes (the force-push path). Returns true if it changed.
	bool apply(const hb::shared::net::cache_update& update);

	[[nodiscard]] const content_localization& localization() const { return m_localization; }
	[[nodiscard]] const std::vector<hb::shared::net::archetype_preset>& archetype_presets() const
	{
		return m_presets;
	}
	// the cached item DEFINITION for an item_id (display + enum codes + effect + raw names), or nullptr when
	// the cache does not hold it (a miss -> the client renders a placeholder). The gameplay messages carry
	// only the item_id; the client resolves the rest here.
	[[nodiscard]] const hb::shared::net::item_cache_row* item_of(std::uint16_t item_id) const;
	// the cached creature TEMPLATE for a template id (art display_id + internal name), or nullptr on a miss.
	[[nodiscard]] const hb::shared::net::creature_cache_row* creature_of(std::uint16_t creature_id) const;

private:
	struct blob
	{
		std::vector<std::uint8_t> bytes;
		std::uint64_t hash = 0; // fnv1a of bytes (recomputed on every store, so it always matches the bytes)
	};

	// store one resource's bytes (memory + disk) and record their freshly computed hash
	void store(hb::shared::net::cache_resource resource, std::vector<std::uint8_t> bytes);
	// rebuild the merged localization table + the archetype presets from the current blobs
	void rebuild_derived();
	[[nodiscard]] std::filesystem::path path_of(hb::shared::net::cache_resource resource) const;

	std::filesystem::path m_directory;
	std::map<hb::shared::net::cache_resource, blob> m_blobs;
	content_localization m_localization;
	std::vector<hb::shared::net::archetype_preset> m_presets;
	std::unordered_map<std::uint16_t, hb::shared::net::item_cache_row> m_items;        // by item id
	std::unordered_map<std::uint16_t, hb::shared::net::creature_cache_row> m_creatures; // by template id
};

} // namespace hb::client
