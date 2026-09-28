#pragma once

#include "shared/game/localization.h"
#include "shared/net/protocol.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	// The cache resources fetched in each loading phase (.claude/design/plans/partial/cache-system.md): char-select resources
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
		inline constexpr std::array<hb::shared::net::cache_resource, 12> world_enter = {
			hb::shared::net::cache_resource::items, hb::shared::net::cache_resource::creatures,
			hb::shared::net::cache_resource::npc_dialogue, hb::shared::net::cache_resource::spells,
			hb::shared::net::cache_resource::status_effects, hb::shared::net::cache_resource::loc_item,
			hb::shared::net::cache_resource::loc_effect, hb::shared::net::cache_resource::loc_map,
			hb::shared::net::cache_resource::loc_creature, hb::shared::net::cache_resource::loc_dialogue,
			hb::shared::net::cache_resource::loc_spell, hb::shared::net::cache_resource::loc_status};
		inline constexpr std::array<hb::shared::net::cache_resource, 14> all = {
			hb::shared::net::cache_resource::archetype_presets, hb::shared::net::cache_resource::loc_archetype,
			hb::shared::net::cache_resource::items, hb::shared::net::cache_resource::creatures,
			hb::shared::net::cache_resource::npc_dialogue, hb::shared::net::cache_resource::spells,
			hb::shared::net::cache_resource::status_effects, hb::shared::net::cache_resource::loc_item,
			hb::shared::net::cache_resource::loc_effect, hb::shared::net::cache_resource::loc_map,
			hb::shared::net::cache_resource::loc_creature, hb::shared::net::cache_resource::loc_dialogue,
			hb::shared::net::cache_resource::loc_spell, hb::shared::net::cache_resource::loc_status};
	} // namespace cache_resources

	// A flat key -> text table merged from the cache's loc_* resources (.claude/design/plans/partial/cache-system.md). resolve()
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

	// The client-side, hash-validated cache of server-authored static content (.claude/design/plans/partial/cache-system.md):
	// persists each resource under a cache directory, re-hashes it to build the sync handshake, and applies a
	// refresh/push by rebuilding the derived views. A missing/corrupt resource is purely additive - it yields
	// no localization (raw internal names show) or no presets (built-ins) rather than failing.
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
		// a monotonic counter bumped on every derived-view rebuild (handshake refresh / live push / disk load),
		// so a per-frame consumer (the NPC bar) can re-resolve its strings only after the cache actually changed
		// instead of every frame.
		[[nodiscard]] std::uint64_t generation() const { return m_generation; }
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
		// the cached SPELL definition for a world.db spell id, or nullptr on a miss. Every spell message on the
		// wire carries only the id; the book row, its tooltip numbers, the cast pacing and the display_id the
		// visuals play all resolve from here. A miss means the cache has not been delivered yet - the caller
		// draws nothing rather than guessing.
		[[nodiscard]] const hb::shared::net::spell_cache_row* spell_of(std::uint16_t spell_id) const;
		// The cached STATUS definition for a world.db status_effects id, or nullptr on a miss. This is the only
		// thing that turns entity_status_effects' bare integer into something drawable or readable: the aura art
		// key (display_id, "" = no aura), the internal name the loc_status keys are built from, and the two
		// display numbers a buff moves. A miss means the cache has not been delivered yet, and the caller draws
		// nothing rather than guessing - the same rule spell_of follows.
		[[nodiscard]] const hb::shared::net::status_effect_cache_row* status_effect_of(
			std::uint16_t status_effect_id) const;
		// The count, and a by-name existence check, back the client's boot-time audit of tables KEYED BY
		// STATUS NAME (data/statuses.json, status_icon_bar) - the reverse of every id-based lookup above, and
		// the only way a misspelled key is caught rather than silently inert.
		[[nodiscard]] std::size_t status_effect_count() const { return m_status_effects.size(); }
		[[nodiscard]] bool has_status_named(std::string_view internal_name) const;
		// NPC dialogue views (cache_resource::npc_dialogue): a creature's menu offerings (ordered for display;
		// empty when it has none - the "is this NPC interactable" client signal), one greeting/node by id
		// (nullptr on a miss), and a node's ordered choice buttons. The wire only carries ids
		// (.claude/design/decisions/npc-dialogue.md); everything displayable resolves through these + loc_dialogue. The server
		// ROLLS the greeting and sends its id, so the client only ever looks a greeting up by id.
		[[nodiscard]] const std::vector<hb::shared::net::npc_offering_row>& offerings_of(
			std::uint16_t creature_id) const;
		[[nodiscard]] const hb::shared::net::npc_greeting_row* greeting_of(std::uint32_t greeting_id) const;
		[[nodiscard]] const hb::shared::net::npc_talk_node_row* talk_node(std::uint32_t node_id) const;
		[[nodiscard]] const std::vector<hb::shared::net::npc_talk_choice_row>& choices_of(
			std::uint32_t node_id) const;

	private:
		struct blob
		{
			std::vector<std::uint8_t> bytes;
			std::uint64_t hash = 0; // fnv1a of bytes (recomputed on every store, so it always matches the bytes)
		};

		// --- resource storage ---
		// store one resource's bytes (memory + disk) and record their freshly computed hash
		void store(hb::shared::net::cache_resource resource, std::vector<std::uint8_t> bytes);
		// rebuild the merged localization table + the archetype presets from the current blobs
		void rebuild_derived();
		[[nodiscard]] std::filesystem::path path_of(hb::shared::net::cache_resource resource) const;

		// --- resource identity + disk I/O (no instance state; private to keep them out of the public API) ---
		// resource ids >= localized_resource_id_threshold are the per-locale localization slices (cache_resource, protocol.h)
		[[nodiscard]] static bool is_localized(hb::shared::net::cache_resource resource);
		// a human-readable label for a resource, used ONLY in log lines (the on-disk name is opaque, see file_id)
		[[nodiscard]] static std::string_view resource_label(hb::shared::net::cache_resource resource);
		// the OPAQUE on-disk file name for a resource: a GUID-formatted value derived deterministically from the
		// resource id, so the cache folder never advertises which file holds what (the hash handshake already
		// auto-corrects any edited file; this just makes the file non-obvious to find)
		[[nodiscard]] static std::string file_id(hb::shared::net::cache_resource resource);
		// read a whole binary file; nullopt when it does not exist / cannot be read
		[[nodiscard]] static std::optional<std::vector<std::uint8_t>> read_file(const std::filesystem::path& path);
		// write a whole binary file (overwrite); returns false on any failure (logged by the caller)
		[[nodiscard]] static bool write_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes);

		// --- shared sort predicate (offerings/choices both sort by their authored sort_order) ---
		template <typename row_type>
		[[nodiscard]] static bool by_sort_order(const row_type& a, const row_type& b)
		{
			return a.sort_order < b.sort_order;
		}

		static constexpr std::uint16_t localized_resource_id_threshold = 10;

		std::filesystem::path m_directory;
		std::map<hb::shared::net::cache_resource, blob> m_blobs;
		content_localization m_localization;
		std::vector<hb::shared::net::archetype_preset> m_presets;
		std::unordered_map<std::uint16_t, hb::shared::net::item_cache_row> m_items;        // by item id
		std::unordered_map<std::uint16_t, hb::shared::net::creature_cache_row> m_creatures; // by template id
		std::unordered_map<std::uint16_t, hb::shared::net::spell_cache_row> m_spells;       // by world.db spell id
		// by world.db status_effects id - the resolution table for entity_status_effects' bare integer
		std::unordered_map<std::uint16_t, hb::shared::net::status_effect_cache_row> m_status_effects;
		// NPC dialogue lookups, rebuilt from the npc_dialogue blob: offerings fanned out under their creature
		// template id (sorted by sort_order for display), greetings/nodes by their own id, choices fanned out
		// under their node id (sorted by sort_order).
		std::unordered_map<std::uint16_t, std::vector<hb::shared::net::npc_offering_row>> m_npc_offerings;
		std::unordered_map<std::uint32_t, hb::shared::net::npc_greeting_row> m_npc_greeting_by_id;
		std::unordered_map<std::uint32_t, hb::shared::net::npc_talk_node_row> m_talk_nodes;
		std::unordered_map<std::uint32_t, std::vector<hb::shared::net::npc_talk_choice_row>> m_talk_choices;
		std::uint64_t m_generation = 0; // bumped on each rebuild_derived (see generation())
	};

} // namespace hb::client
