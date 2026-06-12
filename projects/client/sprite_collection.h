#pragma once

#include "renderer.h"
#include "sprite.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace hb::client
{

// Indexed sprite container - the remake's answer to the original's m_pSprite[] slots.
//
// - Fast indexing: dense vector, true O(1) array access, cache-friendly.
// - Never crashes: operator[] ALWAYS returns a usable sprite reference. A missing or
//   out-of-range index reports once (per index) and returns the shared empty sprite,
//   whose draws are safe no-ops - a missing asset renders as nothing, with a log
//   trail, never as a fault.
// - load_pak() fills consecutive slots from a pak file (slot order = pak sprite order,
//   which recipes define; see projects/tools/assetc/recipes/).
class sprite_collection
{
public:
	explicit sprite_collection(std::string name);

	sprite_collection(const sprite_collection&) = delete;
	sprite_collection& operator=(const sprite_collection&) = delete;
	sprite_collection(sprite_collection&&) = default;
	sprite_collection& operator=(sprite_collection&&) = default;

	// Always-valid access; missing index -> one-time report + empty fallback sprite.
	[[nodiscard]] sprite& operator[](std::size_t index);

	// Loads every sprite of the pak into consecutive slots starting at first_slot.
	// Returns false (after logging) when the pak cannot be loaded - recoverable.
	[[nodiscard]] bool load_pak(renderer& target, const std::filesystem::path& pak_path,
	                            std::size_t first_slot = 0);

	void set(std::size_t index, std::unique_ptr<sprite> loaded);
	void remove(std::size_t index);
	void clear();

	[[nodiscard]] bool contains(std::size_t index) const;

	[[nodiscard]] std::size_t size() const
	{
		return m_slots.size();
	}

private:
	std::string m_name;
	std::vector<std::unique_ptr<sprite>> m_slots;
	std::unordered_set<std::size_t> m_reported;
};

} // namespace hb::client
