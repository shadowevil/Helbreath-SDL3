#pragma once

#include "shared/game/entity.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::shared::game
{

	// The entity registry: the stable translation table the server uses to address an entity on the
	// wire ("show entity <display_id> doing action <action_id>"), the direct analog of the tile and
	// object registries. Each entity kind gets a dense, stable display_id (0-based - display_id 0 is a
	// real entity, not a "none" sentinel); the client resolves a display_id to its art
	// (sprites/entities/<internal_name>.pak) and the action id is the canonical creature_action.
	//
	// Persisted as JSON (stage/client/data/entity_registry.json) and stable: display_ids never move, so the
	// server may reference them durably. The registry's ONLY job is the display_id -> pak mapping; from a
	// display_id the renderer loads that pak and follows the uniform draw path. Everything else an entity
	// needs (its action/sheet count, frame counts, pivots) is the pak's own business, read at load - not
	// duplicated here. (Provenance - which 1999 mob the art came from - lives in the assetc recipe, not
	// at runtime.)
	struct entity_entry
	{
		std::uint16_t display_id = 0; // dense stable id (0-based); the server's wire handle
		std::string internal_name;    // -> stage/client/sprites/entities/<internal_name>.pak
	};

	class entity_registry
	{
	public:
		// Loads a registry file. A missing file yields an empty registry (not an error). Returns false
		// only on a present-but-unreadable/invalid file.
		[[nodiscard]] bool load(const std::filesystem::path& path);
		// Loads the registry from an in-memory JSON blob (e.g. read from the client archive set). Empty
		// bytes yield an empty registry (not an error), mirroring a missing file. Returns false only on
		// present-but-invalid JSON.
		[[nodiscard]] bool load_from_bytes(std::span<const std::uint8_t> bytes);
		[[nodiscard]] bool save(const std::filesystem::path& path) const;

		// Resolves a display_id to its entry, or nullptr for an unknown id.
		[[nodiscard]] const entity_entry* entry_of(std::uint16_t display_id) const;

		// Finds the display_id for an internal name, if registered.
		[[nodiscard]] std::optional<std::uint16_t> find_by_name(std::string_view internal_name) const;

		[[nodiscard]] std::size_t size() const { return m_entries.size(); }
		[[nodiscard]] const std::vector<entity_entry>& entries() const { return m_entries; }

	private:
		// Transparent hasher so find() can take a string_view directly, without allocating a std::string key.
		struct string_hash
		{
			using is_transparent = void;
			[[nodiscard]] std::size_t operator()(std::string_view text) const
			{
				return std::hash<std::string_view>{}(text);
			}
		};

		// The shared parse both load paths funnel through: clears then fills the tables from JSON text.
		// Empty text yields an empty registry (non-error); invalid JSON returns false.
		[[nodiscard]] bool parse_json(std::string_view text);

		std::vector<entity_entry> m_entries; // index == display_id (0-based)
		std::unordered_map<std::string, std::uint16_t, string_hash, std::equal_to<>> m_by_name;
	};

	// Constructs the concrete entity subclass for a display_id: a dedicated class where one exists
	// (e.g. amphis), otherwise a default creature carrying the display_id. This is where per-entity
	// classes are wired in as they gain custom logic.
	[[nodiscard]] std::unique_ptr<entity> make_entity(const entity_registry& registry,
	                                                  std::uint16_t display_id);

} // namespace hb::shared::game
