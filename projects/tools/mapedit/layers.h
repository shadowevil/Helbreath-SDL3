#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace hb::tools::mapedit
{

// One overridden cell on a layer. A layer overrides the tile and/or the attributes of the
// cell beneath it - the two are independent, so a brush stroke (tile only) and a blocker
// stroke (attributes only) can coexist on the same cell.
struct layer_cell
{
	bool has_tile = false;
	std::uint16_t tile = 0;
	bool has_attribute = false;
	std::uint8_t attribute = 0;

	[[nodiscard]] bool empty() const { return !has_tile && !has_attribute; }
};

// An editable overlay above the locked background map. Sparse: only painted cells exist,
// keyed by the background cell index (y * width + x), so layers are irregular by nature.
struct map_layer
{
	std::string name;
	bool visible = true;
	bool locked = false;
	std::unordered_map<std::size_t, layer_cell> cells;
};

// One cell of a reusable stamp, offset from the pattern's top-left corner.
struct pattern_cell
{
	int dx = 0;
	int dy = 0;
	bool has_tile = false;
	std::uint16_t tile = 0;
	bool has_attribute = false;
	std::uint8_t attribute = 0;
};

// A reusable, possibly-irregular stamp. The live capture from a selection and every saved
// library pattern share this shape; width/height bound its footprint for preview/anchoring.
struct tile_pattern
{
	std::string name;
	int width = 0;
	int height = 0;
	std::vector<pattern_cell> cells;

	[[nodiscard]] bool valid() const { return !cells.empty(); }

	void clear()
	{
		name.clear();
		width = 0;
		height = 0;
		cells.clear();
	}
};

} // namespace hb::tools::mapedit
