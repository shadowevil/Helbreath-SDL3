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

	// The entity registry: the stable display_id -> pak table the server addresses entities by (0-based, so 0 is a
	// real entity), persisted in stage/client/data/entity_registry.json. Everything else is the pak's own business.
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
		// Loads the registry from an in-memory JSON blob; empty bytes give an empty registry, and only present-but-invalid
		// JSON returns false.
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

	// Constructs the entity for a display_id: its dedicated class where one exists (amphis), else a plain creature
	[[nodiscard]] std::unique_ptr<entity> make_entity(const entity_registry& registry,
	                                                  std::uint16_t display_id);

} // namespace hb::shared::game
