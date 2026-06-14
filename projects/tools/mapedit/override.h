#pragma once

#include "pattern_db.h"
#include "tile_art.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hb::tools::mapedit
{

// Axis-aligned rectangle in world tile coordinates.
struct tile_rect
{
	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;

	bool empty() const { return width <= 0 || height <= 0; }
	bool contains(int tile_x, int tile_y) const
	{
		return tile_x >= x && tile_x < x + width && tile_y >= y && tile_y < y + height;
	}
	std::size_t index(int tile_x, int tile_y) const
	{
		return static_cast<std::size_t>(tile_y - y) * width + (tile_x - x);
	}

	static tile_rect expand(const tile_rect& rect, int amount)
	{
		return {rect.x - amount, rect.y - amount, rect.width + amount * 2, rect.height + amount * 2};
	}
	static tile_rect intersect(const tile_rect& a, const tile_rect& b);
};

namespace override_source
{
	enum type : std::uint8_t
	{
		fill,      // click flood-fill of a terrain family
		rect_fill, // marquee: canonical generation for empty space inside a rectangle
		seam,      // automatic pair-zone derivation
		brush,     // reserved: brush strokes live in their own layer above regions
	};
}

namespace region_state
{
	enum type : std::uint8_t
	{
		pending,
		solved,
		failed,
	};
}

// One derived rectangle of synthesized tiles. The override layer is the editor's ONLY
// writable surface (decisions.md): placed originals are immutable, seams and fills
// land here, and everything here is regenerable from (layout, rules, seed).
struct override_region
{
	tile_rect zone;
	override_source::type source = override_source::seam;
	region_state::type state = region_state::pending;
	std::string pair_a; // seam: the two placement names it derives from
	std::string pair_b;
	std::uint16_t fill_floor_id = 0; // fill: the terrain family
	int fill_block_x = 0;            // fill: flood seed point, world block coordinates
	int fill_block_y = 0;
	std::uint32_t seed = 0;
	std::string failure_reason;
	int novel_pairs = 0;
	int novel_quads = 0; // 2x2 block arrangements the originals never used
	bool connected = false;
	std::uint32_t solve_milliseconds = 0;

	std::vector<std::uint32_t> tiles; // dense zone.width*height of pattern_db indices; no_tile = hole
	std::vector<pattern_db::tile_key> display_keys; // same cells as packed (id,frame) for rendering
	std::vector<std::uint8_t> attributes;

	SDL_Texture* overview = nullptr;  // 1 px per tile, holes transparent (far zoom)
	SDL_Texture* highlight = nullptr; // yellow override mask / red failure tint
};

// Owns the regions and their textures. Lookup order: later regions win (fills are
// added first, seams after, so seams override fill where they overlap).
class override_store
{
public:
	~override_store();

	override_store() = default;
	override_store(const override_store&) = delete;
	override_store& operator=(const override_store&) = delete;

	struct tile_view
	{
		std::uint32_t tile = pattern_db::no_tile;
		std::uint8_t attributes = 0;
		const override_region* region = nullptr;
	};

	std::vector<override_region>& regions() { return m_regions; }
	const std::vector<override_region>& regions() const { return m_regions; }

	std::optional<tile_view> at(int world_x, int world_y) const;

	void clear();

	// (Re)creates the overview + highlight textures for one region from its tiles.
	static void build_textures(override_region& region, SDL_Renderer& renderer, tile_art& art);
	static void destroy_textures(override_region& region);

private:
	std::vector<override_region> m_regions;
};

} // namespace hb::tools::mapedit
