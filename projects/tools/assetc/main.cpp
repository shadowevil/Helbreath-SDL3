#include "map_convert.h"
#include "object_build.h"

#include "shared/game/map_file.h"
#include "shared/game/object_registry.h"
#include "shared/game/pak.h"
#include "shared/game/tile_registry.h"

#include <nlohmann/json.hpp>
#include <stb/stb_image.h>
#include <stb/stb_image_write.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// assetc - the asset compiler. v0 scope: build new-generation UI paks by cropping
// frames out of source pak sprite sheets (PNG payloads) and repacking them into
// semantically named sprites, with a provenance manifest alongside each output pak.
//
// Usage: assetc <recipe.json> [<recipe.json> ...]   (paths in recipes are repo-relative;
// run from the repository root)

namespace
{

constexpr std::string_view usage = R"(assetc - Helbreath asset compiler (v0)

Usage:
  assetc <recipe.json> [<recipe.json> ...]
  assetc map <input.amd> <internal_name> <output.map> [<registry.json>] [<tiles_dir>]
  assetc tiles <registry.json> <output.pak> [<tiles_dir>]
  assetc tiles-variant <registry.json> <orig_pak> <sub_pak> <out.pak> <out.json> [<tiles_dir>]
  assetc objreg <object_registry.json> <maps_dir> [<tiles_dir>]
  assetc objects <object_registry.json> <output.pak> [<tiles_dir>]
  assetc minimap <maps_dir> <sprites_dir> <data_dir> <out_dir> [<map_name>]
  assetc minimap-pak <png_dir> <out_dir> [<map_name>]
  assetc mapdiag <input.amd> [<tiles_dir>]
  assetc pakinfo <input.pak>
  assetc pakextract <input.pak> <out_dir>

The map command converts an original .amd into the compiled .map (HBM1, single tile_id
plane) plus its server-owned sidecars (<stem>.mapobj.json, <stem>.maptele.json) next to
the output, growing the append-only tile registry (default: <output_dir>/tile_registry.json)
and resolving 32x32 tiles against the tile paks in tiles_dir (default: build/png_sprites).
It then verifies the result round-trips against the source. internal_name is lowercase
[a-z0-9_], 1..31 chars.

The tiles command builds the runtime tile art into a single compact pak: exactly the
registered tiles, in tile_id order, each a 32x32 opaque cell (no colorkey - tiles are solid
ground). Tiles are split across sprites of at most 1000 frames, so a tile_id resolves to its
(sprite, frame) cell arithmetically; the client decodes only the cells a map uses into its
per-map atlas. It then verifies every tile_id round-trips to a 32x32, fully opaque, pixel-
identical cell. tiles_dir defaults to build/png_sprites.

The tiles-variant command bakes a sparse re-skin overlay: for every registered tile whose source pak
is orig_pak it reads the same 32x32 cell from sub_pak and writes a small standalone <out.pak> plus a
<out.json> listing those tile_ids, so the client can override just that range (e.g. the warehouse
ground Tile406-421 -> htile406-421 holiday set) without a second full tile set. tiles_dir defaults to
build/png_sprites.

The objreg command grows the append-only object registry - the translation table from raw .amd
object ids to stable display ids. It scans every <name>.mapobj.json in maps_dir, resolves each
(object_id, frame) to its source object sprite via the original load order (shadows excluded),
and records the cell size + pivot; the raw sidecars are left untouched. tiles_dir defaults to
build/png_sprites.

The objects command builds the runtime object art into one compact pak (the objects.pak analog of
tiles.pak): every registered object as a variable-size, pivoted, colorkey->alpha cell in display_id
order, split across sprites of objects_per_sheet so object_sheet_cell_of resolves each. It verifies
every cell round-trips (size + pivot + keyed pixels). tiles_dir defaults to build/png_sprites.

The minimap command CPU-composites each map's ground tiles + objects into one PNG at 16 px/tile
(half the game's 32) and writes <out_dir>/<map>.png for inspection. It reads back the runtime
tiles.pak + objects.pak from sprites_dir (the exact pixels the client blits), resolves object
placements from <data_dir>/<map>.mapobj.json through <data_dir>/object_registry.json, and draws
objects depth-sorted (tile y then x) over the ground - matching the in-game look. No pak/pyramid
yet; this produces inspectable images only.

Recipe format (paths relative to the working directory):
  {
    "output_pak": "assets/client/sprites/ui_screens.pak",
    "manifest": "assets/client/sprites/ui_screens.manifest.json",
    "sprites": [
      { "name": "main_menu",
        "frames": [ { "source_pak": "build/png_sprites/New-Dialog.pak",
                      "sprite": 1, "frame": 0 } ] },
      { "name": "cursor",
        "frames": [ { "source_pak": "build/png_sprites/interface.pak",
                      "sprite": 0, "first": 0, "last": 12 } ] }
    ]
  }
)";

// Maximum sheet row width when packing multiple frames; single-frame sprites use the frame's own size.
// Raised to fit HD / ~2K full-screen UI art (backgrounds baked at full resolution); a frame wider than
// this still packs - the row grows to the widest frame (see target_width below). Padding keeps
// neighboring frames from bleeding under filtering.
constexpr int pack_row_width_limit = 4096;
// 2px between assets so each frame owns a PRIVATE 1px gutter for edge-extrusion. A shared 1px gutter let
// one frame's extrusion clobber a neighbour's edge under LINEAR sampling (the chrome seam); a 2px gap
// gives each side its own column. Still compact (one extra transparent column per frame boundary).
constexpr int pack_padding = 2;

struct rgba_image
{
	int width = 0;
	int height = 0;
	std::vector<std::uint8_t> pixels; // RGBA, width * height * 4
};

struct frame_source
{
	// pak-sourced frame ...
	fs::path source_pak;
	std::size_t sprite_index = 0;
	std::size_t frame_index = 0;
	// ... or a loose image file, optionally cropped (x, y, w, h)
	fs::path source_image;
	std::array<int, 4> crop_rect{};
	bool from_image = false;
	bool has_crop = false;
	// post-crop resample factor from the sprite's "scale" (+ optional "scale_frames" range); 1.0 = native
	float scale = 1.0f;
	// atlas density multiplier (HD bake, from "bake_groups"): atlas pixels = crop * scale * hd_scale, while
	// the on-screen design footprint stays crop * scale. 1.0 = native (design == atlas, legacy frame record).
	float hd_scale = 1.0f;
};

struct cropped_frame
{
	rgba_image image;
	std::int16_t pivot_x = 0;
	std::int16_t pivot_y = 0;
	int design_w = 0; // 0 = unset (design == atlas); set only for HD bakes (hd_scale != 1)
	int design_h = 0;
	frame_source source;
	// first pixel of the SOURCE sheet - the original engine's per-sheet colorkey rule
	std::array<std::uint8_t, 3> sheet_key{};
};

// Wraps an stbi decode result: throws with context + stbi's reason on failure,
// otherwise copies the pixels into an rgba_image and frees the stbi buffer.
rgba_image from_stbi(stbi_uc* decoded, int width, int height, const std::string& failure_context)
{
	if (decoded == nullptr)
	{
		const char* reason = stbi_failure_reason();
		throw std::runtime_error(std::format("{}: {}", failure_context,
		                                     (reason != nullptr) ? reason : "unknown decode error"));
	}
	if (width <= 0 || height <= 0)
	{
		stbi_image_free(decoded);
		throw std::runtime_error(std::format("{}: decoded image has non-positive dimensions {}x{}",
		                                     failure_context, width, height));
	}
	rgba_image image;
	image.width = width;
	image.height = height;
	image.pixels.assign(decoded, decoded + static_cast<std::size_t>(width) * height * 4);
	stbi_image_free(decoded);
	return image;
}

rgba_image decode_image_file(const fs::path& path, const std::string& context)
{
	int width = 0, height = 0, channels = 0;
	stbi_uc* decoded = stbi_load(path.string().c_str(), &width, &height, &channels, 4);
	return from_stbi(decoded, width, height,
	                 std::format("{}: image load failed ({})", context, path.string()));
}

rgba_image decode_sheet(const hb::shared::pak::sprite& source_sprite, const std::string& context)
{
	int width = 0, height = 0, channels = 0;
	stbi_uc* decoded = stbi_load_from_memory(source_sprite.image_data.data(),
	                                         static_cast<int>(source_sprite.image_data.size()),
	                                         &width, &height, &channels, 4);
	return from_stbi(decoded, width, height, std::format("{}: image decode failed", context));
}

rgba_image crop(const rgba_image& sheet, int x, int y, int width, int height, const std::string& context)
{
	if (x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > sheet.width || y + height > sheet.height)
	{
		throw std::runtime_error(std::format("{}: frame rect {}x{} at ({},{}) outside sheet {}x{}",
		                                     context, width, height, x, y, sheet.width, sheet.height));
	}
	rgba_image result;
	result.width = width;
	result.height = height;
	result.pixels.resize(static_cast<std::size_t>(width) * height * 4);
	for (int row = 0; row < height; ++row)
	{
		const std::uint8_t* from = sheet.pixels.data() + (static_cast<std::size_t>(y + row) * sheet.width + x) * 4;
		std::uint8_t* to = result.pixels.data() + static_cast<std::size_t>(row) * width * 4;
		std::memcpy(to, from, static_cast<std::size_t>(width) * 4);
	}
	return result;
}

// The tight content bounding box of `img` - the smallest rect covering every pixel above the alpha
// threshold. Returns false (outputs untouched) for a fully transparent frame. Drives the optional per-frame
// trim so item atlas frames carry no transparent padding (and empty frames are caught, not shipped blank).
constexpr int content_alpha_threshold = 0; // strictly above 0 is real content (colorkey leaves padding at 0)
bool content_bounds(const rgba_image& img, int& out_x, int& out_y, int& out_w, int& out_h)
{
	int min_x = img.width, min_y = img.height, max_x = -1, max_y = -1;
	for (int y = 0; y < img.height; ++y)
	{
		for (int x = 0; x < img.width; ++x)
		{
			if (img.pixels[(static_cast<std::size_t>(y) * img.width + x) * 4 + 3] > content_alpha_threshold)
			{
				min_x = std::min(min_x, x);
				min_y = std::min(min_y, y);
				max_x = std::max(max_x, x);
				max_y = std::max(max_y, y);
			}
		}
	}
	if (max_x < 0) return false;
	out_x = min_x;
	out_y = min_y;
	out_w = max_x - min_x + 1;
	out_h = max_y - min_y + 1;
	return true;
}

// Resamples an rgba image by `scale` (area-average; alpha-weighted so transparent pixels do not bleed
// dark fringes into the edges - the same premultiply trick downscale_half uses). Used by a recipe
// sprite's "scale" to bake its frames at a smaller physical size, so the runtime draws the art at its
// new native size (NEVER render-time scaling - asset rescaling is done on the asset).
rgba_image resize_image(const rgba_image& src, float scale)
{
	const int out_w = std::max(1, static_cast<int>(static_cast<float>(src.width) * scale + 0.5f));
	const int out_h = std::max(1, static_cast<int>(static_cast<float>(src.height) * scale + 0.5f));
	rgba_image out;
	out.width = out_w;
	out.height = out_h;
	out.pixels.assign(static_cast<std::size_t>(out_w) * out_h * 4, 0);
	const float step_x = static_cast<float>(src.width) / static_cast<float>(out_w);
	const float step_y = static_cast<float>(src.height) / static_cast<float>(out_h);
	for (int oy = 0; oy < out_h; ++oy)
	{
		const float sy0 = static_cast<float>(oy) * step_y;
		const float sy1 = static_cast<float>(oy + 1) * step_y;
		const int iy0 = static_cast<int>(sy0);
		const int iy1 = std::min(src.height, static_cast<int>(std::ceil(sy1)));
		for (int ox = 0; ox < out_w; ++ox)
		{
			const float sx0 = static_cast<float>(ox) * step_x;
			const float sx1 = static_cast<float>(ox + 1) * step_x;
			const int ix0 = static_cast<int>(sx0);
			const int ix1 = std::min(src.width, static_cast<int>(std::ceil(sx1)));
			float sum_r = 0.0f, sum_g = 0.0f, sum_b = 0.0f, sum_aw = 0.0f, sum_area = 0.0f;
			for (int sy = iy0; sy < iy1; ++sy)
			{
				const float cov_y =
					std::min(static_cast<float>(sy + 1), sy1) - std::max(static_cast<float>(sy), sy0);
				for (int sx = ix0; sx < ix1; ++sx)
				{
					const float cov_x =
						std::min(static_cast<float>(sx + 1), sx1) - std::max(static_cast<float>(sx), sx0);
					const float w = cov_x * cov_y;
					const std::uint8_t* p = src.pixels.data() + (static_cast<std::size_t>(sy) * src.width + sx) * 4;
					const float pa = static_cast<float>(p[3]);
					sum_r += static_cast<float>(p[0]) * pa * w;
					sum_g += static_cast<float>(p[1]) * pa * w;
					sum_b += static_cast<float>(p[2]) * pa * w;
					sum_aw += pa * w;
					sum_area += w;
				}
			}
			std::uint8_t* o = out.pixels.data() + (static_cast<std::size_t>(oy) * out_w + ox) * 4;
			if (sum_aw > 0.0f)
			{
				o[0] = static_cast<std::uint8_t>(std::clamp(sum_r / sum_aw, 0.0f, 255.0f) + 0.5f);
				o[1] = static_cast<std::uint8_t>(std::clamp(sum_g / sum_aw, 0.0f, 255.0f) + 0.5f);
				o[2] = static_cast<std::uint8_t>(std::clamp(sum_b / sum_aw, 0.0f, 255.0f) + 0.5f);
			}
			o[3] = sum_area > 0.0f ? static_cast<std::uint8_t>(std::clamp(sum_aw / sum_area, 0.0f, 255.0f) + 0.5f)
			                       : std::uint8_t{0};
		}
	}
	return out;
}

// Edge-extrudes a placed frame's border outward into the surrounding transparent packing gutter, so a
// LINEAR-sampled sheet reads the frame's OWN border colour at its edges instead of the alpha-0 gutter -
// otherwise bilinear filtering averages each frame edge toward transparent and paints a faint seam at
// every tiled/sliced boundary (tabs, scrollbar, content-box header middle). Writes ONLY gutter pixels
// (never the frame's own rect, never more than `extrude` <= pack_padding/2 px, so two neighbours never
// touch the same gutter column - each owns a private 1px gutter at pack_padding == 2); frame rects/design
// sizes are unchanged, and NEAREST sheets never sample the gutter so they render byte-identically. The 4
// corners get the frame corner texel so the corner's 2x2 neighbourhood is opaque too.
void extrude_frame_edges(rgba_image& sheet, int px, int py, int w, int h, int extrude)
{
	const auto copy_texel = [&sheet](int sx, int sy, int dx, int dy)
	{
		if (dx < 0 || dy < 0 || dx >= sheet.width || dy >= sheet.height)
		{
			return;
		}
		const std::size_t src = (static_cast<std::size_t>(sy) * sheet.width + sx) * 4;
		const std::size_t dst = (static_cast<std::size_t>(dy) * sheet.width + dx) * 4;
		std::memcpy(sheet.pixels.data() + dst, sheet.pixels.data() + src, 4);
	};
	for (int d = 1; d <= extrude; ++d)
	{
		for (int row = 0; row < h; ++row)
		{
			copy_texel(px, py + row, px - d, py + row);                  // left edge
			copy_texel(px + w - 1, py + row, px + w - 1 + d, py + row);  // right edge
		}
		for (int col = 0; col < w; ++col)
		{
			copy_texel(px + col, py, px + col, py - d);                  // top edge
			copy_texel(px + col, py + h - 1, px + col, py + h - 1 + d);  // bottom edge
		}
	}
	for (int dy = 1; dy <= extrude; ++dy)
	{
		for (int dx = 1; dx <= extrude; ++dx)
		{
			copy_texel(px, py, px - dx, py - dy);                                    // top-left
			copy_texel(px + w - 1, py, px + w - 1 + dx, py - dy);                    // top-right
			copy_texel(px, py + h - 1, px - dx, py + h - 1 + dy);                    // bottom-left
			copy_texel(px + w - 1, py + h - 1, px + w - 1 + dx, py + h - 1 + dy);    // bottom-right
		}
	}
}

// Packs crops into a compact sheet: PLACEMENT runs tallest-first into shelves with
// 1px gaps and a near-square target width, while frame ORDER in the pak stays the
// recipe order (frame indices are meaning - glyphs, button maps - and never move).
// row_group > 0 switches to a grouped grid: exactly row_group frames per row, in
// recipe order - used by animation sheets so each direction reads as one row.
rgba_image pack_sheet(const std::vector<cropped_frame>& crops, int row_group,
                      std::vector<hb::shared::pak::sprite_frame>& out_frames,
                      int extrude_radius = pack_padding / 2)
{
	std::vector<std::pair<int, int>> positions(crops.size());
	int sheet_width = 0;
	int sheet_height = 0;

	if (row_group > 0)
	{
		int cursor_x = 0, cursor_y = 0, row_height = 0;
		for (std::size_t i = 0; i < crops.size(); ++i)
		{
			if (i > 0 && i % static_cast<std::size_t>(row_group) == 0)
			{
				cursor_x = 0;
				cursor_y += row_height + pack_padding;
				row_height = 0;
			}
			const rgba_image& image = crops[i].image;
			positions[i] = {cursor_x, cursor_y};
			row_height = std::max(row_height, image.height);
			cursor_x += image.width + pack_padding;
			sheet_width = std::max(sheet_width, cursor_x - pack_padding);
		}
		sheet_height = cursor_y + row_height;
	}
	else
	{
		std::vector<std::size_t> order(crops.size());
		for (std::size_t i = 0; i < order.size(); ++i)
		{
			order[i] = i;
		}
		std::stable_sort(order.begin(), order.end(), [&crops](std::size_t a, std::size_t b)
		                 {
			                 if (crops[a].image.height != crops[b].image.height)
			                 {
				                 return crops[a].image.height > crops[b].image.height;
			                 }
			                 return crops[a].image.width > crops[b].image.width;
		                 });

		// aim near-square: width from total padded area, never narrower than the
		// widest frame, capped at the row limit
		long long padded_area = 0;
		int widest = 0;
		for (const cropped_frame& current : crops)
		{
			padded_area += static_cast<long long>(current.image.width + pack_padding) *
			               (current.image.height + pack_padding);
			widest = std::max(widest, current.image.width);
		}
		// at least `widest` so the widest frame always fits, and at most the row limit - but if a single
		// frame is wider than the limit (an oversized HD asset), the row grows to it instead of asserting
		// (std::clamp would require lo <= hi; max(widest, min(estimate, limit)) handles widest > limit).
		const int sqrt_estimate = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(padded_area))));
		const int target_width = std::max(widest, std::min(sqrt_estimate, pack_row_width_limit));

		int cursor_x = 0, cursor_y = 0, row_height = 0;
		for (const std::size_t index : order)
		{
			const rgba_image& image = crops[index].image;
			if (cursor_x > 0 && cursor_x + image.width > target_width)
			{
				cursor_x = 0;
				cursor_y += row_height + pack_padding;
				row_height = 0;
			}
			positions[index] = {cursor_x, cursor_y};
			row_height = std::max(row_height, image.height);
			cursor_x += image.width + pack_padding;
			sheet_width = std::max(sheet_width, cursor_x - pack_padding);
		}
		sheet_height = cursor_y + row_height;
	}

	rgba_image sheet;
	sheet.width = sheet_width;
	sheet.height = sheet_height;
	sheet.pixels.assign(static_cast<std::size_t>(sheet_width) * sheet_height * 4, 0);
	for (std::size_t i = 0; i < crops.size(); ++i)
	{
		const auto [px, py] = positions[i];
		const rgba_image& image = crops[i].image;
		for (int row = 0; row < image.height; ++row)
		{
			std::memcpy(sheet.pixels.data() + (static_cast<std::size_t>(py + row) * sheet_width + px) * 4,
			            image.pixels.data() + static_cast<std::size_t>(row) * image.width * 4,
			            static_cast<std::size_t>(image.width) * 4);
		}
		// fill the surrounding transparent gutter with the frame's own edge so LINEAR sampling does not
		// bleed alpha-0 seams at tiled/sliced boundaries (extrude pack_padding/2 so each frame owns its
		// private gutter columns and two neighbours never write the same pixel). extrude_radius == 0
		// disables it: trimmed pixel-perfect sprites (item icons) render NEAREST and never sample the
		// gutter, so an extrude would only smear their hard edge past the frame rect (visible bleed).
		if (extrude_radius > 0)
		{
			extrude_frame_edges(sheet, px, py, image.width, image.height, extrude_radius);
		}
		hb::shared::pak::sprite_frame frame;
		frame.x = static_cast<std::uint16_t>(px);
		frame.y = static_cast<std::uint16_t>(py);
		frame.width = static_cast<std::uint16_t>(image.width);
		frame.height = static_cast<std::uint16_t>(image.height);
		frame.pivot_x = crops[i].pivot_x;
		frame.pivot_y = crops[i].pivot_y;
		// 0 stays 0 (design == atlas, legacy record); an HD bake set these to the smaller design footprint
		frame.design_width = static_cast<std::uint16_t>(crops[i].design_w);
		frame.design_height = static_cast<std::uint16_t>(crops[i].design_h);
		out_frames.push_back(frame);
	}
	return sheet;
}

std::vector<std::uint8_t> encode_png(const rgba_image& image, const std::string& context)
{
	std::vector<std::uint8_t> bytes;
	const auto append_chunk = [](void* sink, void* data, int size)
	{
		auto* out = static_cast<std::vector<std::uint8_t>*>(sink);
		const auto* begin = static_cast<const std::uint8_t*>(data);
		out->insert(out->end(), begin, begin + size);
	};
	if (stbi_write_png_to_func(append_chunk, &bytes, image.width, image.height, 4,
	                           image.pixels.data(), image.width * 4) == 0)
	{
		throw std::runtime_error(std::format("{}: png encode failed", context));
	}
	return bytes;
}

// Source paks load once per assetc run - batch runs share sources (the item
// recipes pull from the same Msw/Wsw/Msh/Wsh sheets dozens of times).
hb::shared::pak::pak_file& load_source_pak(std::map<std::string, hb::shared::pak::pak_file>& cache,
                                           const fs::path& path)
{
	const std::string key = path.string();
	const auto existing = cache.find(key);
	if (existing != cache.end())
	{
		return existing->second;
	}
	return cache.emplace(key, hb::shared::pak::load(path)).first->second;
}

// A 9-patch SLICE GUIDE is a fully-transparent column or row the source art carries to mark a slice
// boundary (alpha 0 along its whole length). Guides are discarded; the opaque runs between them become
// the slice frames - so the fill pieces never carry the empty guide pixels (which would tile as gaps).
bool column_is_guide(const rgba_image& img, int x)
{
	for (int y = 0; y < img.height; ++y)
	{
		if (img.pixels[(static_cast<std::size_t>(y) * img.width + x) * 4 + 3] != 0)
		{
			return false;
		}
	}
	return true;
}

bool row_is_guide(const rgba_image& img, int y)
{
	for (int x = 0; x < img.width; ++x)
	{
		if (img.pixels[(static_cast<std::size_t>(y) * img.width + x) * 4 + 3] != 0)
		{
			return false;
		}
	}
	return true;
}

// The opaque spans [start, start+size) between fully-transparent guide lines along one axis (the runs of
// non-guide columns/rows). Two guide columns yield three horizontal spans (a 3-slice); the guide lines drop out.
std::vector<std::pair<int, int>> guide_spans(const rgba_image& img, bool horizontal)
{
	const int n = horizontal ? img.width : img.height;
	std::vector<std::pair<int, int>> spans;
	int start = -1;
	for (int i = 0; i < n; ++i)
	{
		const bool guide = horizontal ? column_is_guide(img, i) : row_is_guide(img, i);
		if (guide)
		{
			if (start >= 0)
			{
				spans.push_back({start, i - start});
				start = -1;
			}
		}
		else if (start < 0)
		{
			start = i;
		}
	}
	if (start >= 0)
	{
		spans.push_back({start, n - start});
	}
	return spans;
}

// Expands a "slice" frame entry into one crop rect per slice from the art's 9-patch guides. "horizontal"
// splits on guide columns (full-height slices, left..right), "vertical" on guide rows (full-width,
// top..bottom), "grid" on both (row-major: tl,t,tr,l,c,r,bl,b,br for a 3x3). The opaque runs become the
// slices, the guide lines are dropped - so the renderer can tile the fill pieces with no seam.
std::vector<std::array<int, 4>> guided_slice_rects(const rgba_image& img, const std::string& mode,
                                                   const std::string& context)
{
	const std::vector<std::pair<int, int>> cols = guide_spans(img, true);
	const std::vector<std::pair<int, int>> rows = guide_spans(img, false);
	std::vector<std::array<int, 4>> rects;
	if (mode == "horizontal")
	{
		for (const auto& [cx, cw] : cols)
		{
			rects.push_back({cx, 0, cw, img.height});
		}
	}
	else if (mode == "vertical")
	{
		for (const auto& [ry, rh] : rows)
		{
			rects.push_back({0, ry, img.width, rh});
		}
	}
	else if (mode == "grid")
	{
		for (const auto& [ry, rh] : rows)
		{
			for (const auto& [cx, cw] : cols)
			{
				rects.push_back({cx, ry, cw, rh});
			}
		}
	}
	else
	{
		throw std::runtime_error(std::format("{}: unknown slice mode '{}' (want horizontal|vertical|grid)",
		                                     context, mode));
	}
	return rects;
}

void build_recipe(const fs::path& recipe_path,
                  std::map<std::string, hb::shared::pak::pak_file>& source_cache)
{
	std::ifstream recipe_file(recipe_path);
	if (!recipe_file.is_open())
	{
		throw std::runtime_error(std::format("cannot open recipe: {}", recipe_path.string()));
	}
	const nlohmann::json recipe = nlohmann::json::parse(recipe_file);

	const fs::path output_pak_path = recipe.at("output_pak").get<std::string>();
	// manifest sidecar is optional - the recipe itself (tracked in git) is the
	// authoritative provenance record; assets/ carries only the paks the game loads
	const fs::path manifest_path =
		recipe.contains("manifest") ? fs::path(recipe.at("manifest").get<std::string>()) : fs::path{};

	// "bake_density": the uniform HD factor for the whole pak - every frame is baked this many times denser
	// than its on-screen (logical) footprint (atlas = footprint * bake_density), and the client draws at
	// atlas / bake_density. The pak itself stays resolution-agnostic (no density stored). 1.0 = native.
	// (The per-piece "scale" in bake_groups still sets each footprint; this multiplies all of them equally.)
	const float bake_density = recipe.value("bake_density", 1.0f);

	hb::shared::pak::pak_file output;
	output.source_path = output_pak_path;
	nlohmann::ordered_json manifest;
	manifest["pak"] = output_pak_path.filename().string();
	manifest["generated_by"] = "assetc v0";
	manifest["sprites"] = nlohmann::ordered_json::array();

	for (const auto& sprite_recipe : recipe.at("sprites"))
	{
		const std::string name = sprite_recipe.at("name").get<std::string>();

		// an empty frames array is a deliberate EMPTY SLOT (item paks: actions the
		// item has no art for keep their slot so action indices stay uniform)
		if (sprite_recipe.at("frames").empty())
		{
			hb::shared::pak::sprite empty_sprite;
			std::printf("  [%zu] %s - empty slot\n", output.sprites.size(), name.c_str());
			nlohmann::ordered_json sprite_json;
			sprite_json["index"] = output.sprites.size();
			sprite_json["name"] = name;
			sprite_json["empty"] = true;
			manifest["sprites"].push_back(std::move(sprite_json));
			output.sprites.push_back(std::move(empty_sprite));
			continue;
		}

		// expand frame entries ("frame" or "first".."last" ranges)
		std::vector<frame_source> sources;
		for (const auto& entry : sprite_recipe.at("frames"))
		{
			frame_source base;
			if (entry.contains("source_image"))
			{
				base.from_image = true;
				base.source_image = entry.at("source_image").get<std::string>();
				// "slice": "horizontal"|"vertical"|"grid" -> read the art's 9-patch guides and expand
				// this one entry into a frame per slice (the opaque runs between the transparent guide
				// lines), in left..right / top..bottom / row-major order.
				if (entry.contains("slice"))
				{
					const std::string mode = entry.at("slice").get<std::string>();
					const std::string context =
						std::format("{}:{}", name, base.source_image.filename().string());
					const rgba_image img = decode_image_file(base.source_image, context);
					const std::vector<std::array<int, 4>> rects = guided_slice_rects(img, mode, context);
					std::cout << std::format("    slice {} [{}] -> {} frame(s)\n",
					                         base.source_image.filename().string(), mode, rects.size());
					for (const std::array<int, 4>& slice_rect : rects)
					{
						frame_source slice = base;
						slice.has_crop = true;
						slice.crop_rect = slice_rect;
						sources.push_back(slice);
					}
					continue;
				}
				if (entry.contains("crop"))
				{
					base.has_crop = true;
					for (std::size_t c = 0; c < 4; ++c)
					{
						base.crop_rect[c] = entry.at("crop").at(c).get<int>();
					}
				}
				sources.push_back(base);
				continue;
			}
			base.source_pak = entry.at("source_pak").get<std::string>();
			base.sprite_index = entry.at("sprite").get<std::size_t>();
			if (entry.contains("frame"))
			{
				base.frame_index = entry.at("frame").get<std::size_t>();
				sources.push_back(base);
			}
			else
			{
				const auto first = entry.at("first").get<std::size_t>();
				const auto last = entry.at("last").get<std::size_t>();
				for (std::size_t i = first; i <= last; ++i)
				{
					base.frame_index = i;
					sources.push_back(base);
				}
			}
		}

		// a sprite-level "scale" resamples its frames on the ASSET (the runtime then draws them at their
		// new native size - never render-time scaling). "scale_frames":[first,last] limits it to a frame
		// range (default all) - e.g. the content-box slices inside ui_kit, leaving the buttons full size.
		const float sprite_scale = sprite_recipe.value("scale", 1.0f);
		if (sprite_scale != 1.0f)
		{
			std::size_t scale_first = 0;
			std::size_t scale_last = sources.empty() ? 0 : sources.size() - 1;
			if (sprite_recipe.contains("scale_frames"))
			{
				scale_first = sprite_recipe.at("scale_frames").at(0).get<std::size_t>();
				scale_last = sprite_recipe.at("scale_frames").at(1).get<std::size_t>();
			}
			for (std::size_t i = scale_first; i <= scale_last && i < sources.size(); ++i)
			{
				sources[i].scale = sprite_scale;
			}
		}

		// "bake_groups": per frame-range "scale" = each piece's on-screen (logical) footprint factor (the
		// content-box at 0.75, buttons at 0.49, etc.). The atlas DENSITY is uniform (bake_density, applied
		// below) so the whole sheet is equally dense and the client divides by one constant. Frames outside
		// every group keep footprint scale 1.0 (the art IS its on-screen size).
		if (sprite_recipe.contains("bake_groups"))
		{
			for (const auto& group : sprite_recipe.at("bake_groups"))
			{
				const std::size_t first = group.at("frames").at(0).get<std::size_t>();
				const std::size_t last = group.at("frames").at(1).get<std::size_t>();
				const float group_scale = group.value("scale", 1.0f);
				for (std::size_t i = first; i <= last && i < sources.size(); ++i)
				{
					sources[i].scale = group_scale;
				}
			}
		}
		// every frame bakes at the SAME density: atlas = footprint * bake_density. Pieces with a denser
		// source stay sharp; lower-res ones bake upscaled (soft) - a visible flag to redraw them at HD.
		for (frame_source& source : sources)
		{
			source.hd_scale = bake_density;
		}

		std::vector<cropped_frame> crops;
		crops.reserve(sources.size());
		std::map<std::string, rgba_image> sheet_cache;
		for (const frame_source& source : sources)
		{
			if (source.from_image)
			{
				const std::string context = std::format("{}:{}", name, source.source_image.filename().string());
				const std::string sheet_key = std::format("img|{}", source.source_image.string());
				if (!sheet_cache.contains(sheet_key))
				{
					sheet_cache.emplace(sheet_key, decode_image_file(source.source_image, context));
				}
				const rgba_image& sheet = sheet_cache.at(sheet_key);
				const int crop_x = source.has_crop ? source.crop_rect[0] : 0;
				const int crop_y = source.has_crop ? source.crop_rect[1] : 0;
				const int crop_w = source.has_crop ? source.crop_rect[2] : sheet.width;
				const int crop_h = source.has_crop ? source.crop_rect[3] : sheet.height;

				cropped_frame cropped;
				cropped.image = crop(sheet, crop_x, crop_y, crop_w, crop_h, context);
				// design = on-screen footprint (crop * scale); atlas = denser (crop * scale * hd_scale).
				// Only record a design when hd_scale makes it differ from the atlas, so native frames stay
				// on the legacy 12-byte record.
				if (source.hd_scale != 1.0f)
				{
					cropped.design_w = static_cast<int>(std::lround(crop_w * source.scale));
					cropped.design_h = static_cast<int>(std::lround(crop_h * source.scale));
				}
				const float atlas_scale = source.scale * source.hd_scale;
				if (atlas_scale != 1.0f) cropped.image = resize_image(cropped.image, atlas_scale);
				cropped.source = source;
				cropped.sheet_key = {sheet.pixels[0], sheet.pixels[1], sheet.pixels[2]};
				crops.push_back(std::move(cropped));
				continue;
			}

			const std::string context = std::format("{}:{}[{}].frame[{}]", name,
			                                        source.source_pak.filename().string(),
			                                        source.sprite_index, source.frame_index);
			hb::shared::pak::pak_file& source_pak = load_source_pak(source_cache, source.source_pak);
			if (source.sprite_index >= source_pak.sprites.size())
			{
				throw std::runtime_error(std::format("{}: sprite index out of range", context));
			}
			const hb::shared::pak::sprite& source_sprite = source_pak.sprites[source.sprite_index];
			if (source.frame_index >= source_sprite.frames.size())
			{
				throw std::runtime_error(std::format("{}: frame index out of range", context));
			}

			const std::string sheet_key = std::format("{}|{}", source.source_pak.string(), source.sprite_index);
			if (!sheet_cache.contains(sheet_key))
			{
				sheet_cache.emplace(sheet_key, decode_sheet(source_sprite, context));
			}
			const hb::shared::pak::sprite_frame& frame = source_sprite.frames[source.frame_index];

			cropped_frame cropped;
			const rgba_image& source_sheet = sheet_cache.at(sheet_key);
			cropped.image = crop(source_sheet, frame.x, frame.y, frame.width, frame.height, context);
			cropped.pivot_x = frame.pivot_x;
			cropped.pivot_y = frame.pivot_y;
			if (source.hd_scale != 1.0f)
			{
				cropped.design_w = static_cast<int>(std::lround(frame.width * source.scale));
				cropped.design_h = static_cast<int>(std::lround(frame.height * source.scale));
			}
			// pivots scale by the DESIGN factor (they place the frame in design space); the image resizes by
			// the denser atlas factor (scale * hd_scale).
			if (source.scale != 1.0f)
			{
				cropped.pivot_x = static_cast<std::int16_t>(std::lround(static_cast<float>(frame.pivot_x) * source.scale));
				cropped.pivot_y = static_cast<std::int16_t>(std::lround(static_cast<float>(frame.pivot_y) * source.scale));
			}
			const float atlas_scale = source.scale * source.hd_scale;
			if (atlas_scale != 1.0f) cropped.image = resize_image(cropped.image, atlas_scale);
			cropped.source = source;
			cropped.sheet_key = {source_sheet.pixels[0], source_sheet.pixels[1], source_sheet.pixels[2]};
			crops.push_back(std::move(cropped));
		}

		// optional font-mask transform ("font_mask": true): dark-on-light glyph art
		// becomes a white tintable mask - alpha from darkness (255 - luminance), color
		// forced white. Replaces colorkey for sprite-font sheets; antialiasing survives
		// as partial alpha.
		if (sprite_recipe.value("font_mask", false))
		{
			for (cropped_frame& cropped : crops)
			{
				std::vector<std::uint8_t>& pixels = cropped.image.pixels;
				for (std::size_t p = 0; p + 3 < pixels.size(); p += 4)
				{
					const int luminance = (pixels[p] + pixels[p + 1] + pixels[p + 2]) / 3;
					pixels[p + 3] = static_cast<std::uint8_t>(255 - luminance);
					pixels[p] = 255;
					pixels[p + 1] = 255;
					pixels[p + 2] = 255;
				}
			}
		}

		// optional colorkey -> alpha bake: exact-match key pixels go transparent, RGB
		// preserved underneath (decisions.md asset pipeline). "first_pixel" follows the
		// original engine's rule (key = first pixel of the source sheet); an explicit
		// [r,g,b] overrides. Frames listed in colorkey_exempt_frames are left untouched
		// (e.g. art that is legitimately key-colored, like an all-black cursor frame).
		if (sprite_recipe.contains("colorkey"))
		{
			std::vector<std::size_t> exempt;
			if (sprite_recipe.contains("colorkey_exempt_frames"))
			{
				exempt = sprite_recipe.at("colorkey_exempt_frames").get<std::vector<std::size_t>>();
			}
			const auto& key_setting = sprite_recipe.at("colorkey");
			for (std::size_t i = 0; i < crops.size(); ++i)
			{
				if (std::find(exempt.begin(), exempt.end(), i) != exempt.end())
				{
					continue;
				}
				std::array<std::uint8_t, 3> key = crops[i].sheet_key;
				if (key_setting.is_array())
				{
					key = {key_setting.at(0).get<std::uint8_t>(), key_setting.at(1).get<std::uint8_t>(),
					       key_setting.at(2).get<std::uint8_t>()};
				}
				// "colorkey_tolerance": N also clears pixels within N per channel of
				// the key. "colorkey_neutral_max": N additionally clears NEUTRAL dark
				// pixels (max channel <= N, channel spread <= 4) - removes the black
				// alignment mannequin and its gray anti-aliasing baked into cape and
				// mantle sheets while keeping the tinted fabric (blue/red/gold) intact.
				const int tolerance = sprite_recipe.value("colorkey_tolerance", 0);
				const int neutral_max = sprite_recipe.value("colorkey_neutral_max", 0);
				constexpr int neutral_spread = 4;
				std::vector<std::uint8_t>& pixels = crops[i].image.pixels;
				for (std::size_t p = 0; p + 3 < pixels.size(); p += 4)
				{
					const int red = pixels[p], green = pixels[p + 1], blue = pixels[p + 2];
					const bool keyed = std::abs(red - key[0]) <= tolerance &&
					                   std::abs(green - key[1]) <= tolerance &&
					                   std::abs(blue - key[2]) <= tolerance;
					const int brightest = std::max({red, green, blue});
					const int darkest = std::min({red, green, blue});
					const bool neutral_dark = neutral_max > 0 && brightest <= neutral_max &&
					                          (brightest - darkest) <= neutral_spread;
					if (keyed || neutral_dark)
					{
						pixels[p + 3] = 0;
					}
				}
			}
		}

		// optional grayscale-base transform ("grayscale_base": <reference>): art becomes
		// a brightness mask - gray = max(r,g,b) scaled so <reference> maps to 255 - for
		// layers recolored by draw-time tint (underwear). The reference is measured from
		// the source art and recorded in the recipe so every action sheet normalizes
		// identically.
		if (sprite_recipe.contains("grayscale_base"))
		{
			const int reference = sprite_recipe.at("grayscale_base").get<int>();
			for (cropped_frame& cropped : crops)
			{
				std::vector<std::uint8_t>& pixels = cropped.image.pixels;
				for (std::size_t p = 0; p + 3 < pixels.size(); p += 4)
				{
					const int brightest = std::max({pixels[p], pixels[p + 1], pixels[p + 2]});
					const int gray = std::min(255, (brightest * 255 + reference / 2) / reference);
					pixels[p] = static_cast<std::uint8_t>(gray);
					pixels[p + 1] = static_cast<std::uint8_t>(gray);
					pixels[p + 2] = static_cast<std::uint8_t>(gray);
				}
			}
		}

		// optional luminance->alpha bake for ADDITIVE-class art (e.g. Abaddon): the original drew
		// these with a saturating-additive blend (PutTransSprite) where the black background self-keys
		// to nothing. We approximate that as a normal-alpha sprite by setting each pixel's alpha to its
		// brightness (max channel), so the black background and its dark fringe fade out radially -
		// removing the black aura that a binary colorkey leaves - while the glowing silhouette stays.
		// RGB is preserved. (A true runtime additive blend would be more faithful still; this bake is
		// the user-requested brightest-pixels treatment.)
		if (sprite_recipe.value("alpha_from_luminance", false))
		{
			// Background matte for ADDITIVE-class art (e.g. Abaddon) drawn on black. A plain luminance
			// alpha leaves the creature translucent, and boosting it brings the black background/fringe
			// back. Instead ramp alpha from a luminance FLOOR to a CEIL: at/below the floor (the near-
			// black background) -> fully transparent; at/above the ceil -> fully OPAQUE (the creature
			// stays solid, no black showing through); a soft ramp between feathers the contact edge.
			// floor=0, ceil=255 degrades to a pure luminance alpha. RGB preserved.
			const int floor_lum = sprite_recipe.value("alpha_floor", 0);
			const int ceil_lum = sprite_recipe.value("alpha_ceil", 255);
			const int span = std::max(1, ceil_lum - floor_lum);
			for (cropped_frame& cropped : crops)
			{
				std::vector<std::uint8_t>& pixels = cropped.image.pixels;
				for (std::size_t p = 0; p + 3 < pixels.size(); p += 4)
				{
					const int lum = std::max({pixels[p], pixels[p + 1], pixels[p + 2]});
					int alpha = 255;
					if (lum <= floor_lum)
					{
						alpha = 0;
					}
					else if (lum < ceil_lum)
					{
						alpha = (lum - floor_lum) * 255 / span;
					}
					pixels[p + 3] = static_cast<std::uint8_t>(alpha);
				}
			}
		}

		// optional per-frame alpha trim ("trim_to_content": true): crop each frame to its actual non-
		// transparent content so item icons carry no internal whitespace padding, rolling the removed
		// top-left padding into the pivot so the on-screen anchor (dest = anchor + pivot) is unchanged. A
		// fully transparent frame collapses to a 1x1 transparent cell - the frame is KEPT (item view indices
		// are positional; dropping one would renumber every later view). Runs AFTER the alpha transforms above
		// (so alpha is final) and BEFORE packing. Opt-in per sprite so tiles/9-slice/chrome bakes are untouched.
		if (sprite_recipe.value("trim_to_content", false))
		{
			for (cropped_frame& cropped : crops)
			{
				int bx = 0, by = 0, bw = 0, bh = 0;
				if (!content_bounds(cropped.image, bx, by, bw, bh))
				{
					rgba_image blank;
					blank.width = 1;
					blank.height = 1;
					blank.pixels.assign(4, 0);
					cropped.image = std::move(blank);
					if (cropped.design_w != 0) cropped.design_w = 1;
					if (cropped.design_h != 0) cropped.design_h = 1;
					continue;
				}
				if (bx == 0 && by == 0 && bw == cropped.image.width && bh == cropped.image.height)
				{
					continue; // already content-tight
				}
				cropped.image = crop(cropped.image, bx, by, bw, bh, name);
				// pivots are DESIGN-space, the trim is in ATLAS pixels: design = atlas / hd_scale (1 for items).
				const float hd = cropped.source.hd_scale != 0.0f ? cropped.source.hd_scale : 1.0f;
				cropped.pivot_x = static_cast<std::int16_t>(cropped.pivot_x + std::lround(static_cast<float>(bx) / hd));
				cropped.pivot_y = static_cast<std::int16_t>(cropped.pivot_y + std::lround(static_cast<float>(by) / hd));
				if (cropped.design_w != 0) cropped.design_w = std::max(1, static_cast<int>(std::lround(static_cast<float>(bw) / hd)));
				if (cropped.design_h != 0) cropped.design_h = std::max(1, static_cast<int>(std::lround(static_cast<float>(bh) / hd)));
			}
		}

		hb::shared::pak::sprite output_sprite;
		// trimmed sprites are hard-edged pixel art rendered NEAREST: disable the gutter extrude so their
		// edge is never smeared past the frame rect. Non-trimmed chrome/tiles keep the LINEAR-seam guard.
		const int extrude_radius = sprite_recipe.value("trim_to_content", false) ? 0 : pack_padding / 2;
		const rgba_image sheet = pack_sheet(crops, sprite_recipe.value("row_group", 0),
		                                    output_sprite.frames, extrude_radius);
		output_sprite.image_data = encode_png(sheet, name);

		nlohmann::ordered_json sprite_json;
		sprite_json["index"] = output.sprites.size();
		sprite_json["name"] = name;
		sprite_json["sheet_width"] = sheet.width;
		sprite_json["sheet_height"] = sheet.height;
		if (sprite_recipe.contains("colorkey"))
		{
			sprite_json["colorkey"] = sprite_recipe.at("colorkey");
			if (sprite_recipe.contains("colorkey_exempt_frames"))
			{
				sprite_json["colorkey_exempt_frames"] = sprite_recipe.at("colorkey_exempt_frames");
			}
		}
		if (sprite_recipe.contains("notes"))
		{
			sprite_json["notes"] = sprite_recipe.at("notes");
		}
		sprite_json["frames"] = nlohmann::ordered_json::array();
		for (std::size_t i = 0; i < output_sprite.frames.size(); ++i)
		{
			const hb::shared::pak::sprite_frame& frame = output_sprite.frames[i];
			nlohmann::ordered_json source_json;
			if (crops[i].source.from_image)
			{
				source_json = {{"image", crops[i].source.source_image.filename().string()}};
				if (crops[i].source.has_crop)
				{
					source_json["crop"] = crops[i].source.crop_rect;
				}
			}
			else
			{
				source_json = {{"pak", crops[i].source.source_pak.filename().string()},
				               {"sprite", crops[i].source.sprite_index},
				               {"frame", crops[i].source.frame_index}};
			}
			sprite_json["frames"].push_back({
				{"x", frame.x}, {"y", frame.y}, {"width", frame.width}, {"height", frame.height},
				{"pivot_x", frame.pivot_x}, {"pivot_y", frame.pivot_y},
				{"source", std::move(source_json)}});
		}
		manifest["sprites"].push_back(std::move(sprite_json));
		output.sprites.push_back(std::move(output_sprite));

		std::cout << std::format("  [{}] {} - {} frame(s), sheet {}x{}\n", output.sprites.size() - 1,
		                         name, output.sprites.back().frames.size(), sheet.width, sheet.height);
	}

	fs::create_directories(output_pak_path.parent_path());
	hb::shared::pak::save(output, output_pak_path);
	if (!manifest_path.empty())
	{
		std::ofstream manifest_file(manifest_path);
		manifest_file << manifest.dump(2) << '\n';
		if (manifest_file.fail())
		{
			throw std::runtime_error(std::format("failed to write manifest: {}", manifest_path.string()));
		}
	}
	std::cout << std::format("{} -> {} sprites\n", output_pak_path.string(), output.sprites.size());
}

// Forces every pixel of an rgba image opaque (alpha = 255). Ground tiles are solid: the
// original engine blits them with no transparency, so the runtime tile art carries no
// colorkey and no alpha - this normalizes any stray transparency out of the source art.
void force_opaque(rgba_image& image)
{
	for (std::size_t p = 3; p < image.pixels.size(); p += 4)
	{
		image.pixels[p] = 255;
	}
}

// Side length, in pixels, of a ground tile (the shared assetc constant). Anything not exactly this is not a
// tile (it is a building/object part) and is never registered, so the registry only ever points at 32x32 cells.
using hb::tools::assetc::tile_pixels;

static_assert(hb::shared::game::tiles_per_sheet <= hb::shared::pak::max_frames,
              "tiles_per_sheet must fit under the pak frame cap");

// Reads the 32x32 source cell a registry entry points at, as an opaque crop. Throws if the source
// cell is missing or not 32x32 (the registry should never hold such an entry).
cropped_frame read_tile_cell(const hb::shared::game::tile_entry& entry, const fs::path& tiles_dir,
                             std::map<std::string, hb::shared::pak::pak_file>& source_cache,
                             std::map<std::string, rgba_image>& sheet_cache)
{
	const std::string context = std::format("tile {}[{}].{}", entry.pak, entry.sprite, entry.frame);
	hb::shared::pak::pak_file& source_pak =
		load_source_pak(source_cache, tiles_dir / (entry.pak + ".pak"));
	if (entry.sprite >= source_pak.sprites.size())
	{
		throw std::runtime_error(std::format("{}: sprite index out of range", context));
	}
	const hb::shared::pak::sprite& source_sprite = source_pak.sprites[entry.sprite];
	if (entry.frame >= source_sprite.frames.size())
	{
		throw std::runtime_error(std::format("{}: frame index out of range", context));
	}
	const hb::shared::pak::sprite_frame& frame = source_sprite.frames[entry.frame];
	if (frame.width != tile_pixels || frame.height != tile_pixels)
	{
		throw std::runtime_error(std::format("{}: source cell is {}x{}, not {}x{}", context, frame.width,
		                                     frame.height, tile_pixels, tile_pixels));
	}

	const std::string sheet_key = std::format("{}|{}", entry.pak, entry.sprite);
	if (!sheet_cache.contains(sheet_key))
	{
		sheet_cache.emplace(sheet_key, decode_sheet(source_sprite, context));
	}
	cropped_frame cell;
	cell.image = crop(sheet_cache.at(sheet_key), frame.x, frame.y, tile_pixels, tile_pixels, context);
	force_opaque(cell.image);
	return cell;
}

// Builds the runtime tile art from the tile registry into a single compact pak: exactly the
// registered tiles, in tile_id order, each a 32x32 opaque cell - nothing else (no non-tile cells,
// no unused frames). Tiles are split across sprites of tiles_per_sheet, each one packed sheet, so a
// tile_id resolves to its (sprite, frame) cell arithmetically (tile_sheet_cell_of). The client's
// per-map atlas (built at runtime) reads only the cells a map uses straight from here. After
// writing, verifies every tile_id round-trips to a 32x32, fully opaque, pixel-identical cell.
void build_tiles(const fs::path& registry_path, const fs::path& out_pak_path, const fs::path& tiles_dir)
{
	hb::shared::game::tile_registry registry;
	if (!registry.load(registry_path))
	{
		throw std::runtime_error(std::format("cannot load tile registry: {}", registry_path.string()));
	}
	if (registry.size() == 0)
	{
		throw std::runtime_error("tile registry is empty - run 'assetc map' first to register tiles");
	}

	// collect every registered tile's 32x32 opaque cell, in tile_id order
	std::map<std::string, hb::shared::pak::pak_file> source_cache;
	std::map<std::string, rgba_image> sheet_cache;
	std::vector<cropped_frame> tiles;
	tiles.reserve(registry.size());
	for (std::uint16_t id = 1; id <= registry.size(); ++id)
	{
		const hb::shared::game::tile_entry* entry = registry.entry_of(id);
		if (entry == nullptr)
		{
			throw std::runtime_error(std::format("registry gap at tile_id {}", id));
		}
		tiles.push_back(read_tile_cell(*entry, tiles_dir, source_cache, sheet_cache));
	}

	// pack into sprites of at most tiles_per_sheet, in tile_id order (frame order == tile order)
	hb::shared::pak::pak_file output;
	output.source_path = out_pak_path;
	for (std::size_t base = 0; base < tiles.size(); base += hb::shared::game::tiles_per_sheet)
	{
		const std::size_t end = std::min(base + hb::shared::game::tiles_per_sheet, tiles.size());
		std::vector<cropped_frame> chunk(tiles.begin() + static_cast<std::ptrdiff_t>(base),
		                                 tiles.begin() + static_cast<std::ptrdiff_t>(end));
		hb::shared::pak::sprite out_sprite;
		const rgba_image sheet = pack_sheet(chunk, 0, out_sprite.frames);
		out_sprite.image_data = encode_png(sheet, std::format("tiles[{}]", output.sprites.size()));
		std::cout << std::format("  sheet {} - {} tiles, {}x{}\n", output.sprites.size(),
		                         out_sprite.frames.size(), sheet.width, sheet.height);
		output.sprites.push_back(std::move(out_sprite));
	}

	fs::create_directories(out_pak_path.parent_path());
	// tiles.pak is large (>100 MB) - split into size-capped parts (tiles1.pak, tiles2.pak, ...) so each
	// stays well under common host file-size limits; the runtime + the verify below concatenate the
	// parts via load_split (global sprite/tile_id indices are preserved across the split).
	constexpr std::size_t tiles_part_cap = 90ull * 1024 * 1024;
	const std::size_t tile_parts = hb::shared::pak::save_split(output, out_pak_path, tiles_part_cap);

	// verify: every tile_id resolves to a 32x32, fully opaque cell that is pixel-identical to its
	// source tile (alpha forced to 255). The runtime parts are reloaded so the on-disk bytes are checked.
	const hb::shared::pak::pak_file reloaded = hb::shared::pak::load_split(out_pak_path);
	std::vector<rgba_image> reloaded_sheets;
	reloaded_sheets.reserve(reloaded.sprites.size());
	for (std::size_t s = 0; s < reloaded.sprites.size(); ++s)
	{
		reloaded_sheets.push_back(decode_sheet(reloaded.sprites[s], std::format("verify sheet {}", s)));
	}
	for (std::uint16_t id = 1; id <= registry.size(); ++id)
	{
		const hb::shared::game::tile_sheet_cell cell = hb::shared::game::tile_sheet_cell_of(id);
		if (cell.sprite >= reloaded.sprites.size() ||
		    cell.frame >= reloaded.sprites[cell.sprite].frames.size())
		{
			throw std::runtime_error(std::format("verify: tile_id {} has no cell in the output", id));
		}
		const hb::shared::pak::sprite_frame& frame = reloaded.sprites[cell.sprite].frames[cell.frame];
		if (frame.width != tile_pixels || frame.height != tile_pixels)
		{
			throw std::runtime_error(std::format("verify: tile_id {} cell is {}x{}, not {}x{}", id,
			                                     frame.width, frame.height, tile_pixels, tile_pixels));
		}
		const rgba_image& sheet = reloaded_sheets[cell.sprite];
		const std::vector<std::uint8_t>& want = tiles[id - 1].image.pixels;
		for (int row = 0; row < tile_pixels; ++row)
		{
			const std::size_t to = (static_cast<std::size_t>(frame.y + row) * sheet.width + frame.x) * 4;
			const std::size_t from = static_cast<std::size_t>(row) * tile_pixels * 4;
			if (std::memcmp(sheet.pixels.data() + to, want.data() + from,
			                static_cast<std::size_t>(tile_pixels) * 4) != 0)
			{
				throw std::runtime_error(std::format("verify: tile_id {} does not match its source cell", id));
			}
		}
	}
	std::uintmax_t total_bytes = 0;
	for (std::size_t part = 1; part <= tile_parts; ++part)
	{
		total_bytes += fs::file_size(out_pak_path.parent_path() /
		                             (out_pak_path.stem().string() + std::to_string(part) +
		                              out_pak_path.extension().string()));
	}
	std::cout << std::format(
		"tiles: {} tiles in {} sheet(s) across {} part(s) ({} B total), all verified 32x32 + opaque\n",
		registry.size(), output.sprites.size(), tile_parts, total_bytes);
}

// Builds a sparse tile VARIANT overlay: for every registered tile whose source pak is orig_pak, it
// bakes the matching 32x32 cell from sub_pak (the SAME sprite/frame) into one small standalone pak,
// in tile_id order, plus a sidecar JSON listing exactly those tile_ids. At runtime the client
// overrides just these tile_ids when the variant is active - e.g. the warehouse's Tile406-421 ground
// re-skinned to htile406-421 (the holiday set) - so a seasonal swap costs one tiny pak, not a second
// full ~120 MB tile set. The overlay's k-th cell (0-based) sits at tile_sheet_cell_of(k+1), so the
// client resolves a covered tile_id's cell arithmetically from its position in the sidecar list, with
// no per-cell table. Verifies every cell round-trips to a 32x32 opaque, pixel-identical crop.
void build_tile_variant(const fs::path& registry_path, const std::string& orig_pak, const std::string& sub_pak,
                        const fs::path& out_pak_path, const fs::path& out_json_path, const fs::path& tiles_dir)
{
	hb::shared::game::tile_registry registry;
	if (!registry.load(registry_path))
	{
		throw std::runtime_error(std::format("cannot load tile registry: {}", registry_path.string()));
	}
	if (registry.size() == 0)
	{
		throw std::runtime_error("tile registry is empty - run 'assetc map' first to register tiles");
	}

	// Collect the cell of every tile sourced from orig_pak, read instead from sub_pak at the same
	// (sprite, frame), in tile_id order. Substituting the pak name reuses read_tile_cell's 32x32 +
	// opaque guarantees, so the variant pak only ever holds ground-tile cells.
	std::map<std::string, hb::shared::pak::pak_file> source_cache;
	std::map<std::string, rgba_image> sheet_cache;
	std::vector<cropped_frame> cells;
	std::vector<std::uint16_t> covered_ids;
	for (std::uint16_t id = 1; id <= registry.size(); ++id)
	{
		const hb::shared::game::tile_entry* entry = registry.entry_of(id);
		if (entry == nullptr)
		{
			throw std::runtime_error(std::format("registry gap at tile_id {}", id));
		}
		if (entry->pak != orig_pak)
		{
			continue;
		}
		hb::shared::game::tile_entry substituted = *entry;
		substituted.pak = sub_pak; // read the same slot from the variant pak
		cells.push_back(read_tile_cell(substituted, tiles_dir, source_cache, sheet_cache));
		covered_ids.push_back(id);
	}
	if (cells.empty())
	{
		throw std::runtime_error(std::format("no registered tiles use source pak '{}'", orig_pak));
	}

	// Pack into sprites of at most tiles_per_sheet, in covered order (frame order == covered order), the
	// same layout build_tiles uses so tile_sheet_cell_of resolves the k-th covered tile.
	hb::shared::pak::pak_file output;
	output.source_path = out_pak_path;
	for (std::size_t base = 0; base < cells.size(); base += hb::shared::game::tiles_per_sheet)
	{
		const std::size_t end = std::min(base + hb::shared::game::tiles_per_sheet, cells.size());
		std::vector<cropped_frame> chunk(cells.begin() + static_cast<std::ptrdiff_t>(base),
		                                 cells.begin() + static_cast<std::ptrdiff_t>(end));
		hb::shared::pak::sprite out_sprite;
		const rgba_image sheet = pack_sheet(chunk, 0, out_sprite.frames);
		out_sprite.image_data = encode_png(sheet, std::format("variant[{}]", output.sprites.size()));
		output.sprites.push_back(std::move(out_sprite));
	}

	fs::create_directories(out_pak_path.parent_path());
	hb::shared::pak::save(output, out_pak_path); // small overlay - one pak, no split needed

	// Sidecar: the covered tile_ids in pack order. The client maps the k-th covered tile_id to cell
	// tile_sheet_cell_of(k+1) in this pak and substitutes it for that tile_id when the variant is on.
	nlohmann::ordered_json doc;
	doc["orig_pak"] = orig_pak;
	doc["sub_pak"] = sub_pak;
	doc["tiles_per_sheet"] = hb::shared::game::tiles_per_sheet;
	doc["tile_ids"] = covered_ids;
	fs::create_directories(out_json_path.parent_path());
	std::ofstream json_file(out_json_path, std::ios::trunc);
	json_file << doc.dump(2) << '\n';
	if (json_file.fail())
	{
		throw std::runtime_error(std::format("failed to write variant sidecar: {}", out_json_path.string()));
	}

	// Verify: every covered cell round-trips to a 32x32 opaque cell, pixel-identical to its sub_pak
	// source. The pak is reloaded so the on-disk bytes are checked.
	const hb::shared::pak::pak_file reloaded = hb::shared::pak::load(out_pak_path);
	std::vector<rgba_image> reloaded_sheets;
	reloaded_sheets.reserve(reloaded.sprites.size());
	for (std::size_t s = 0; s < reloaded.sprites.size(); ++s)
	{
		reloaded_sheets.push_back(decode_sheet(reloaded.sprites[s], std::format("verify variant sheet {}", s)));
	}
	for (std::size_t k = 0; k < covered_ids.size(); ++k)
	{
		const hb::shared::game::tile_sheet_cell cell =
			hb::shared::game::tile_sheet_cell_of(static_cast<std::uint16_t>(k + 1));
		if (cell.sprite >= reloaded.sprites.size() || cell.frame >= reloaded.sprites[cell.sprite].frames.size())
		{
			throw std::runtime_error(std::format("verify: variant index {} has no cell in the output", k));
		}
		const hb::shared::pak::sprite_frame& frame = reloaded.sprites[cell.sprite].frames[cell.frame];
		if (frame.width != tile_pixels || frame.height != tile_pixels)
		{
			throw std::runtime_error(std::format("verify: variant index {} cell is {}x{}, not {}x{}", k,
			                                     frame.width, frame.height, tile_pixels, tile_pixels));
		}
		const rgba_image& sheet = reloaded_sheets[cell.sprite];
		const std::vector<std::uint8_t>& want = cells[k].image.pixels;
		for (int row = 0; row < tile_pixels; ++row)
		{
			const std::size_t to = (static_cast<std::size_t>(frame.y + row) * sheet.width + frame.x) * 4;
			const std::size_t from = static_cast<std::size_t>(row) * tile_pixels * 4;
			if (std::memcmp(sheet.pixels.data() + to, want.data() + from,
			                static_cast<std::size_t>(tile_pixels) * 4) != 0)
			{
				throw std::runtime_error(
					std::format("verify: variant index {} does not match its source cell", k));
			}
		}
	}

	std::cout << std::format("tile variant {} -> {}: {} tiles in {} sheet(s) -> {} ({} B) + {}, all verified\n",
	                         orig_pak, sub_pak, covered_ids.size(), output.sprites.size(), out_pak_path.string(),
	                         fs::file_size(out_pak_path), out_json_path.filename().string());
}

// Reads the variable-size source cell a registered object points at and bakes its per-sheet
// colorkey (the sheet's first pixel - the original engine's rule, Sprite.cpp:80) to alpha 0 with
// RGB preserved underneath: the 'keyed' processing class (map objects are transparent, unlike the
// opaque ground tiles). Carries the source per-frame pivot so the renderer anchors the object
// exactly. Throws if the source cell is missing.
cropped_frame read_object_cell(const hb::shared::game::object_entry& entry, const fs::path& tiles_dir,
                               std::map<std::string, hb::shared::pak::pak_file>& source_cache,
                               std::map<std::string, rgba_image>& sheet_cache)
{
	const std::string context = std::format("object {}[{}].{}", entry.pak, entry.sprite, entry.frame);
	hb::shared::pak::pak_file& source_pak =
		load_source_pak(source_cache, tiles_dir / (entry.pak + ".pak"));
	if (entry.sprite >= source_pak.sprites.size())
	{
		throw std::runtime_error(std::format("{}: sprite index out of range", context));
	}
	const hb::shared::pak::sprite& source_sprite = source_pak.sprites[entry.sprite];
	if (entry.frame >= source_sprite.frames.size())
	{
		throw std::runtime_error(std::format("{}: frame index out of range", context));
	}
	const hb::shared::pak::sprite_frame& frame = source_sprite.frames[entry.frame];

	const std::string sheet_key = std::format("{}|{}", entry.pak, entry.sprite);
	if (!sheet_cache.contains(sheet_key))
	{
		sheet_cache.emplace(sheet_key, decode_sheet(source_sprite, context));
	}
	const rgba_image& sheet = sheet_cache.at(sheet_key);

	cropped_frame cell;
	cell.image = crop(sheet, frame.x, frame.y, frame.width, frame.height, context);
	cell.pivot_x = frame.pivot_x;
	cell.pivot_y = frame.pivot_y;

	// Exact-match colorkey -> alpha 0 (the sheet's first pixel), every other pixel opaque. This is
	// the original's per-sheet PutSpriteFast transparency rule; RGB is kept under the cleared pixels.
	const std::array<std::uint8_t, 3> key = {sheet.pixels[0], sheet.pixels[1], sheet.pixels[2]};
	std::vector<std::uint8_t>& pixels = cell.image.pixels;
	for (std::size_t p = 0; p + 3 < pixels.size(); p += 4)
	{
		const bool keyed = pixels[p] == key[0] && pixels[p + 1] == key[1] && pixels[p + 2] == key[2];
		pixels[p + 3] = keyed ? std::uint8_t{0} : std::uint8_t{255};
	}
	return cell;
}

// Builds the runtime object art from the object registry into one compact pak: every registered
// object (in display_id order) as a keyed (colorkey->alpha) cell with its pivot, the analog of
// build_tiles. Unlike tiles, cells are VARIABLE-size, so they shelf-pack (pack_sheet) and carry a
// rect + pivot in the pak frame table; split across sprites of objects_per_sheet so a display_id
// resolves to its (sprite, frame) cell arithmetically (object_sheet_cell_of). After writing, every
// display_id is verified to round-trip to a cell of the right size + pivot + pixel-identical bake.
void build_objects(const fs::path& registry_path, const fs::path& out_pak_path, const fs::path& tiles_dir)
{
	hb::shared::game::object_registry registry;
	if (!registry.load(registry_path))
	{
		throw std::runtime_error(std::format("cannot load object registry: {}", registry_path.string()));
	}
	if (registry.size() == 0)
	{
		throw std::runtime_error("object registry is empty - run 'assetc objreg' first to register objects");
	}

	std::map<std::string, hb::shared::pak::pak_file> source_cache;
	std::map<std::string, rgba_image> sheet_cache;
	std::vector<cropped_frame> objects;
	objects.reserve(registry.size());
	for (std::uint16_t id = 1; id <= registry.size(); ++id)
	{
		const hb::shared::game::object_entry* entry = registry.entry_of(id);
		if (entry == nullptr)
		{
			throw std::runtime_error(std::format("registry gap at display_id {}", id));
		}
		objects.push_back(read_object_cell(*entry, tiles_dir, source_cache, sheet_cache));
	}

	// Pack into sprites of at most objects_per_sheet, in display_id order (frame order == id order).
	hb::shared::pak::pak_file output;
	output.source_path = out_pak_path;
	for (std::size_t base = 0; base < objects.size(); base += hb::shared::game::objects_per_sheet)
	{
		const std::size_t end = std::min(base + hb::shared::game::objects_per_sheet, objects.size());
		std::vector<cropped_frame> chunk(objects.begin() + static_cast<std::ptrdiff_t>(base),
		                                 objects.begin() + static_cast<std::ptrdiff_t>(end));
		hb::shared::pak::sprite out_sprite;
		const rgba_image sheet = pack_sheet(chunk, 0, out_sprite.frames);
		out_sprite.image_data = encode_png(sheet, std::format("objects[{}]", output.sprites.size()));
		std::cout << std::format("  sheet {} - {} objects, {}x{}\n", output.sprites.size(),
		                         out_sprite.frames.size(), sheet.width, sheet.height);
		output.sprites.push_back(std::move(out_sprite));
	}

	fs::create_directories(out_pak_path.parent_path());
	hb::shared::pak::save(output, out_pak_path);

	// Verify: every display_id resolves to a cell whose size + pivot match the source and whose
	// pixels are identical to the baked (keyed) crop. The runtime pak is reloaded so on-disk bytes
	// are checked.
	const hb::shared::pak::pak_file reloaded = hb::shared::pak::load(out_pak_path);
	std::vector<rgba_image> reloaded_sheets;
	reloaded_sheets.reserve(reloaded.sprites.size());
	for (std::size_t s = 0; s < reloaded.sprites.size(); ++s)
	{
		reloaded_sheets.push_back(decode_sheet(reloaded.sprites[s], std::format("verify sheet {}", s)));
	}
	for (std::uint16_t id = 1; id <= registry.size(); ++id)
	{
		const hb::shared::game::object_sheet_cell cell = hb::shared::game::object_sheet_cell_of(id);
		if (cell.sprite >= reloaded.sprites.size() ||
		    cell.frame >= reloaded.sprites[cell.sprite].frames.size())
		{
			throw std::runtime_error(std::format("verify: display_id {} has no cell in the output", id));
		}
		const hb::shared::pak::sprite_frame& frame = reloaded.sprites[cell.sprite].frames[cell.frame];
		const cropped_frame& want = objects[id - 1];
		if (frame.width != want.image.width || frame.height != want.image.height)
		{
			throw std::runtime_error(std::format("verify: display_id {} cell is {}x{}, expected {}x{}", id,
			                                     frame.width, frame.height, want.image.width,
			                                     want.image.height));
		}
		if (frame.pivot_x != want.pivot_x || frame.pivot_y != want.pivot_y)
		{
			throw std::runtime_error(std::format("verify: display_id {} pivot mismatch", id));
		}
		const rgba_image& sheet = reloaded_sheets[cell.sprite];
		for (int row = 0; row < want.image.height; ++row)
		{
			const std::size_t to = (static_cast<std::size_t>(frame.y + row) * sheet.width + frame.x) * 4;
			const std::size_t from = static_cast<std::size_t>(row) * want.image.width * 4;
			if (std::memcmp(sheet.pixels.data() + to, want.image.pixels.data() + from,
			                static_cast<std::size_t>(want.image.width) * 4) != 0)
			{
				throw std::runtime_error(
					std::format("verify: display_id {} does not match its source cell", id));
			}
		}
	}
	std::cout << std::format("objects: {} objects in {} sheet(s) -> {} ({} B), all verified "
	                         "(size + pivot + keyed pixels)\n",
	                         registry.size(), output.sprites.size(), out_pak_path.string(),
	                         fs::file_size(out_pak_path));
}

// Decodes a pak sprite to a full RGBA sheet once, caching by sprite index (a map references only a
// small subset of sprites, so this avoids re-decoding the same sheet for every tile/object on it).
const rgba_image& cached_sheet(const hb::shared::pak::pak_file& source, std::map<std::size_t, rgba_image>& cache,
                               std::size_t sprite_index, const std::string& context)
{
	const auto found = cache.find(sprite_index);
	if (found != cache.end())
	{
		return found->second;
	}
	const auto [inserted, ok] = cache.emplace(sprite_index, decode_sheet(source.sprites[sprite_index], context));
	static_cast<void>(ok);
	return inserted->second;
}

// Alpha-weighted 2x2 box downscale (half size). RGB is premultiplied by alpha before averaging so a
// keyed cell's transparent-black border does not bleed dark fringes into the object's edges. Odd
// dimensions clamp the sample box to the source bounds.
rgba_image downscale_half(const rgba_image& src)
{
	rgba_image out;
	out.width = std::max(1, (src.width + 1) / 2);
	out.height = std::max(1, (src.height + 1) / 2);
	out.pixels.assign(static_cast<std::size_t>(out.width) * out.height * 4, 0);
	for (int oy = 0; oy < out.height; ++oy)
	{
		for (int ox = 0; ox < out.width; ++ox)
		{
			std::uint32_t sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0;
			int samples = 0;
			for (int dy = 0; dy < 2; ++dy)
			{
				const int sy = oy * 2 + dy;
				if (sy >= src.height) continue;
				for (int dx = 0; dx < 2; ++dx)
				{
					const int sx = ox * 2 + dx;
					if (sx >= src.width) continue;
					const std::uint8_t* p = src.pixels.data() + (static_cast<std::size_t>(sy) * src.width + sx) * 4;
					const std::uint32_t a = p[3];
					sum_r += p[0] * a;
					sum_g += p[1] * a;
					sum_b += p[2] * a;
					sum_a += a;
					++samples;
				}
			}
			std::uint8_t* o = out.pixels.data() + (static_cast<std::size_t>(oy) * out.width + ox) * 4;
			if (sum_a > 0)
			{
				o[0] = static_cast<std::uint8_t>(sum_r / sum_a);
				o[1] = static_cast<std::uint8_t>(sum_g / sum_a);
				o[2] = static_cast<std::uint8_t>(sum_b / sum_a);
			}
			o[3] = static_cast<std::uint8_t>(samples > 0 ? sum_a / static_cast<std::uint32_t>(samples) : 0);
		}
	}
	return out;
}

// General area-average resample to an explicit target size, up or down. Each destination pixel
// averages the fractional source area it covers, RGB premultiplied by alpha (same rule as
// downscale_half) so transparent borders do not bleed. When the target is LARGER than the source (a
// few maps sit just under the full-view cap) the same math degrades to nearest-neighbour, which is
// fine for the small (~10%) stretch. Used to fit a map's base exactly to a target larger-side.
rgba_image resample_to(const rgba_image& src, int dst_w, int dst_h)
{
	rgba_image out;
	out.width = dst_w;
	out.height = dst_h;
	out.pixels.assign(static_cast<std::size_t>(dst_w) * dst_h * 4, 0);
	for (int oy = 0; oy < dst_h; ++oy)
	{
		const double sy0 = static_cast<double>(oy) * src.height / dst_h;
		const double sy1 = static_cast<double>(oy + 1) * src.height / dst_h;
		for (int ox = 0; ox < dst_w; ++ox)
		{
			const double sx0 = static_cast<double>(ox) * src.width / dst_w;
			const double sx1 = static_cast<double>(ox + 1) * src.width / dst_w;
			double sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0, cover = 0;
			for (int sy = static_cast<int>(sy0); sy < src.height && sy < sy1; ++sy)
			{
				const double cy = std::min(sy1, static_cast<double>(sy + 1)) - std::max(sy0, static_cast<double>(sy));
				for (int sx = static_cast<int>(sx0); sx < src.width && sx < sx1; ++sx)
				{
					const double cx = std::min(sx1, static_cast<double>(sx + 1)) - std::max(sx0, static_cast<double>(sx));
					const double w = cx * cy;
					const std::uint8_t* p = src.pixels.data() + (static_cast<std::size_t>(sy) * src.width + sx) * 4;
					const double a = p[3];
					sum_r += p[0] * a * w;
					sum_g += p[1] * a * w;
					sum_b += p[2] * a * w;
					sum_a += a * w;
					cover += w;
				}
			}
			std::uint8_t* o = out.pixels.data() + (static_cast<std::size_t>(oy) * dst_w + ox) * 4;
			if (sum_a > 0)
			{
				o[0] = static_cast<std::uint8_t>(std::lround(sum_r / sum_a));
				o[1] = static_cast<std::uint8_t>(std::lround(sum_g / sum_a));
				o[2] = static_cast<std::uint8_t>(std::lround(sum_b / sum_a));
			}
			o[3] = static_cast<std::uint8_t>(cover > 0 ? std::lround(sum_a / cover) : 0);
		}
	}
	return out;
}

// Alpha-over composite of src onto dest at (dest_x, dest_y), clipped to dest (objects can overhang the
// map edge). Opaque source pixels copy; partial alpha blends; fully transparent pixels are skipped.
void composite_over(rgba_image& dest, int dest_x, int dest_y, const rgba_image& src)
{
	for (int sy = 0; sy < src.height; ++sy)
	{
		const int ty = dest_y + sy;
		if (ty < 0 || ty >= dest.height) continue;
		for (int sx = 0; sx < src.width; ++sx)
		{
			const int tx = dest_x + sx;
			if (tx < 0 || tx >= dest.width) continue;
			const std::uint8_t* s = src.pixels.data() + (static_cast<std::size_t>(sy) * src.width + sx) * 4;
			const std::uint32_t a = s[3];
			if (a == 0) continue;
			std::uint8_t* d = dest.pixels.data() + (static_cast<std::size_t>(ty) * dest.width + tx) * 4;
			if (a == 255)
			{
				d[0] = s[0];
				d[1] = s[1];
				d[2] = s[2];
				d[3] = 255;
			}
			else
			{
				const std::uint32_t ia = 255 - a;
				d[0] = static_cast<std::uint8_t>((s[0] * a + d[0] * ia) / 255);
				d[1] = static_cast<std::uint8_t>((s[1] * a + d[1] * ia) / 255);
				d[2] = static_cast<std::uint8_t>((s[2] * a + d[2] * ia) / 255);
				d[3] = static_cast<std::uint8_t>(a + (d[3] * ia) / 255);
			}
		}
	}
}

// Crops a (sprite, frame) cell out of a runtime pak and downscales it to half size.
rgba_image half_cell(const hb::shared::pak::pak_file& source, std::map<std::size_t, rgba_image>& cache,
                     std::uint16_t sprite_index, std::uint16_t frame_index, const std::string& context)
{
	const rgba_image& sheet = cached_sheet(source, cache, sprite_index, context);
	const hb::shared::pak::sprite_frame& f = source.sprites[sprite_index].frames[frame_index];
	return downscale_half(crop(sheet, f.x, f.y, f.width, f.height, context));
}

// Bakes one inspectable PNG per map: the ground tiles + objects CPU-composited at 16 px/tile (half the
// game's 32), matching the in-game look (depth-sorted objects with pivots over the ground). Reads back
// the runtime tiles.pak/objects.pak (the exact shipped pixels) and resolves placements through the
// object registry. Inspection step only - no pyramid, no minimaps.pak, no runtime wiring.
void build_minimaps(const fs::path& maps_dir, const fs::path& sprites_dir, const fs::path& data_dir,
                    const fs::path& out_dir, const std::string& map_filter)
{
	constexpr int bake_tile = 16; // half the game's 32 px/tile

	const hb::shared::pak::pak_file tiles = hb::shared::pak::load_split(sprites_dir / "tiles.pak");
	const hb::shared::pak::pak_file objects_art = hb::shared::pak::load(sprites_dir / "objects.pak");
	hb::shared::game::object_registry registry;
	const bool have_objects = registry.load(data_dir / "object_registry.json");
	if (!have_objects)
	{
		std::cout << "minimap: object registry unavailable - baking ground only\n";
	}
	fs::create_directories(out_dir);

	struct placed_object
	{
		int x = 0;
		int y = 0;
		std::uint16_t display_id = 0;
	};

	std::size_t map_count = 0;
	for (const auto& dir_entry : fs::directory_iterator(maps_dir))
	{
		if (dir_entry.path().extension() != ".map") continue;
		const std::string map_name = dir_entry.path().stem().string();
		if (!map_filter.empty() && map_name != map_filter) continue;
		const hb::shared::game::map_data map = hb::shared::game::load_map(dir_entry.path());

		// the composite, cleared to the in-game opaque-black void (cells with no tile stay void)
		rgba_image canvas;
		canvas.width = map.width * bake_tile;
		canvas.height = map.height * bake_tile;
		canvas.pixels.assign(static_cast<std::size_t>(canvas.width) * canvas.height * 4, 0);
		for (std::size_t i = 3; i < canvas.pixels.size(); i += 4)
		{
			canvas.pixels[i] = 255;
		}

		std::map<std::size_t, rgba_image> tile_sheets;
		std::map<std::size_t, rgba_image> object_sheets;

		// ground pass: one opaque 32x32 tile cell per non-empty tile, downscaled to 16x16. Diagnostic
		// counters distinguish a void cell (tile_id 0 - no 32x32 tile) from an out-of-range tile_id (a
		// tiles.pak that does not hold that cell) - the two causes of a missing tile in the composite.
		std::size_t ground_drawn = 0;
		std::size_t void_cells = 0;
		std::size_t oob_cells = 0;
		std::uint16_t max_tile_id = 0;
		for (int ty = 0; ty < map.height; ++ty)
		{
			for (int tx = 0; tx < map.width; ++tx)
			{
				const std::uint16_t id = map.tile_id[map.index(tx, ty)];
				if (id == hb::shared::game::tile_registry::none)
				{
					++void_cells;
					continue;
				}
				max_tile_id = std::max(max_tile_id, id);
				const hb::shared::game::tile_sheet_cell cell = hb::shared::game::tile_sheet_cell_of(id);
				if (cell.sprite >= tiles.sprites.size() ||
				    cell.frame >= tiles.sprites[cell.sprite].frames.size())
				{
					++oob_cells;
					continue;
				}
				composite_over(canvas, tx * bake_tile, ty * bake_tile,
				               half_cell(tiles, tile_sheets, cell.sprite, cell.frame, "tile"));
				++ground_drawn;
			}
		}

		// object pass: resolve placements, sort by tile y then x (the in-game depth order), composite
		std::size_t object_drawn = 0;
		const fs::path sidecar = data_dir / (map_name + ".mapobj.json");
		if (have_objects && fs::exists(sidecar))
		{
			std::ifstream file(sidecar);
			const nlohmann::json doc = nlohmann::json::parse(file);
			std::vector<placed_object> items;
			for (const auto& placement : doc.at("objects"))
			{
				const auto display = registry.find(placement.at("object_id").get<std::uint16_t>(),
				                                    placement.at("frame").get<std::uint16_t>());
				if (!display.has_value()) continue; // shadow / degenerate / unresolved - drawn as nothing
				items.push_back({placement.at("x").get<int>(), placement.at("y").get<int>(), *display});
			}
			std::ranges::sort(items, [](const placed_object& a, const placed_object& b)
			{
				if (a.y != b.y) return a.y < b.y;
				return a.x < b.x;
			});
			for (const placed_object& item : items)
			{
				const hb::shared::game::object_sheet_cell cell =
					hb::shared::game::object_sheet_cell_of(item.display_id);
				if (cell.sprite >= objects_art.sprites.size() ||
				    cell.frame >= objects_art.sprites[cell.sprite].frames.size())
				{
					continue;
				}
				const hb::shared::pak::sprite_frame& f = objects_art.sprites[cell.sprite].frames[cell.frame];
				// object cell top-left = tile + the sprite's own pivot, all at half scale
				const int px = item.x * bake_tile + static_cast<int>(std::lround(f.pivot_x / 2.0));
				const int py = item.y * bake_tile + static_cast<int>(std::lround(f.pivot_y / 2.0));
				composite_over(canvas, px, py,
				               half_cell(objects_art, object_sheets, cell.sprite, cell.frame, "object"));
				++object_drawn;
			}
		}

		const std::vector<std::uint8_t> png = encode_png(canvas, map_name);
		const fs::path out_path = out_dir / (map_name + ".png");
		std::ofstream out(out_path, std::ios::binary);
		out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
		std::cout << std::format(
			"{}: {}x{} px, {} ground, {} object(s), {} void, {} out-of-range (max tile_id {}) -> {}\n",
			map_name, canvas.width, canvas.height, ground_drawn, object_drawn, void_cells, oob_cells,
			max_tile_id, out_path.string());
		++map_count;
	}
	std::cout << std::format("baked {} minimap(s) into {}\n", map_count, out_dir.string());
}

// One LOD-pyramid pak per map for the runtime corner minimap AND the full-view map. Sprite index IS
// the LOD level, finest (sprite 0) to coarsest. The finest level is capped by DIMENSION, not by
// px/tile: a base larger than minimap_max_dim is downscaled to fit it EXACTLY (default 2720 -> 2096,
// middleland 8384 -> 2096), while a small map whose base already fits keeps full detail, never
// upscaled - capping the dimension keeps small maps usably large without blowing them up. We halve
// from the finest for the middle zoom levels, then force the COARSEST level to the whole map at
// minimap_widget_dim (170px) so it fills the corner minimap widget 1:1 on every map (required). Each
// sprite holds the whole level as one image with a single covering frame; the runtime derives px/tile from
// level_width / map_width, so no manifest is needed. (No chunk grid: chunking only helps a pan/zoom
// view if tiles are separate images, which the pak's caps cannot hold for the big maps - deferred to
// when the full pan/zoom view is built.)
constexpr int minimap_max_dim = 2096;    // finest level (full-view detail): every map's base fitted here
constexpr int minimap_widget_dim = 170;  // coarsest level: whole map at the corner minimap widget size
constexpr int minimap_lod_count = 4;     // full-view + zoom-in + mid + whole-map(widget)

void build_one_minimap_pak(const fs::path& png_path, const fs::path& out_pak, const std::string& map_name)
{
	rgba_image base = decode_image_file(png_path, map_name);
	const int base_dim = std::max(base.width, base.height); // the base composite is 16 px/tile
	// Fit the whole base so its larger side is exactly target_long (aspect preserved). base is kept
	// intact for reuse (the coarsest level resamples it again).
	const auto fit = [&](int target_long)
	{
		const double scale = static_cast<double>(target_long) / base_dim;
		return resample_to(base, std::max(1, static_cast<int>(std::lround(base.width * scale))),
		                   std::max(1, static_cast<int>(std::lround(base.height * scale))));
	};
	std::vector<rgba_image> levels;
	// Finest level (full-view) = base fitted to the cap, uniform across maps (almost always a
	// downscale; the few maps just under the cap stretch up a few percent).
	levels.push_back(fit(minimap_max_dim));
	// Middle zoom levels: halve from the finest until one short of the count.
	while (static_cast<int>(levels.size()) < minimap_lod_count - 1 &&
	       std::min(levels.back().width, levels.back().height) > 1)
	{
		levels.push_back(downscale_half(levels.back()));
	}
	// Coarsest level (minimap full zoom-out): the whole map at the widget size, on every map.
	levels.push_back(fit(minimap_widget_dim));

	hb::shared::pak::pak_file out;
	out.source_path = out_pak;
	for (std::size_t level = 0; level < levels.size(); ++level)
	{
		const rgba_image& level_image = levels[level];
		hb::shared::pak::sprite s;
		hb::shared::pak::sprite_frame whole;
		whole.width = static_cast<std::uint16_t>(level_image.width);
		whole.height = static_cast<std::uint16_t>(level_image.height);
		s.frames.push_back(whole);
		s.image_data = encode_png(level_image, std::format("{} LOD {}", map_name, level));
		out.sprites.push_back(std::move(s));
	}
	hb::shared::pak::save(out, out_pak);

	const rgba_image& finest = levels.front();
	const rgba_image& top = levels.back();
	const double finest_px_per_tile = 16.0 * std::max(finest.width, finest.height) / base_dim;
	std::cout << std::format(
		"{}: base {} px -> finest {}x{} ({:g} px/tile), {} level(s), top {}x{}, {} B -> {}\n", map_name,
		base_dim, finest.width, finest.height, finest_px_per_tile, levels.size(), top.width, top.height,
		fs::file_size(out_pak), out_pak.string());
}

// Builds a per-map LOD-pyramid pak for every <map>.png in png_dir (or just map_filter when given).
void build_minimap_paks(const fs::path& png_dir, const fs::path& out_dir, const std::string& map_filter)
{
	fs::create_directories(out_dir);
	int count = 0;
	for (const auto& entry : fs::directory_iterator(png_dir))
	{
		if (!entry.is_regular_file() || entry.path().extension() != ".png") continue;
		const std::string map_name = entry.path().stem().string();
		if (!map_filter.empty() && map_name != map_filter) continue;
		build_one_minimap_pak(entry.path(), out_dir / (map_name + ".pak"), map_name);
		++count;
	}
	std::cout << std::format("built {} minimap pak(s) into {}\n", count, out_dir.string());
}

} // namespace

int main(int argc, char* argv[])
{
	if (argc < 2)
	{
		std::cout << usage;
		return 1;
	}
	try
	{
		if (std::string_view(argv[1]) == "map")
		{
			if (argc < 5 || argc > 7)
			{
				std::cout << usage;
				return 1;
			}
			const std::filesystem::path input_amd = argv[2];
			const std::string internal_name = argv[3];
			const std::filesystem::path output_map = argv[4];
			const std::filesystem::path registry_path =
				argc >= 6 ? std::filesystem::path(argv[5])
				          : output_map.parent_path() / "tile_registry.json";
			const std::filesystem::path tiles_dir =
				argc >= 7 ? std::filesystem::path(argv[6]) : std::filesystem::path("build/png_sprites");
			hb::tools::assetc::convert_amd_to_map(input_amd, internal_name, output_map, registry_path,
			                                      tiles_dir);
			return hb::tools::assetc::verify_round_trip(input_amd, internal_name, output_map, registry_path)
			           ? 0
			           : 1;
		}

		if (std::string_view(argv[1]) == "tiles")
		{
			if (argc < 4 || argc > 5)
			{
				std::cout << usage;
				return 1;
			}
			const fs::path registry_path = argv[2];
			const fs::path out_pak = argv[3];
			const fs::path tiles_dir = argc >= 5 ? fs::path(argv[4]) : fs::path("build/png_sprites");
			build_tiles(registry_path, out_pak, tiles_dir);
			return 0;
		}

		if (std::string_view(argv[1]) == "tiles-variant")
		{
			if (argc < 7 || argc > 8)
			{
				std::cout << usage;
				return 1;
			}
			const fs::path registry_path = argv[2];
			const std::string orig_pak = argv[3];
			const std::string sub_pak = argv[4];
			const fs::path out_pak = argv[5];
			const fs::path out_json = argv[6];
			const fs::path tiles_dir = argc >= 8 ? fs::path(argv[7]) : fs::path("build/png_sprites");
			build_tile_variant(registry_path, orig_pak, sub_pak, out_pak, out_json, tiles_dir);
			return 0;
		}

		if (std::string_view(argv[1]) == "objreg")
		{
			if (argc < 4 || argc > 5)
			{
				std::cout << usage;
				return 1;
			}
			const fs::path registry_path = argv[2];
			const fs::path maps_dir = argv[3];
			const fs::path tiles_dir = argc >= 5 ? fs::path(argv[4]) : fs::path("build/png_sprites");
			hb::tools::assetc::build_object_registry(registry_path, maps_dir, tiles_dir);
			return 0;
		}

		if (std::string_view(argv[1]) == "objects")
		{
			if (argc < 4 || argc > 5)
			{
				std::cout << usage;
				return 1;
			}
			const fs::path registry_path = argv[2];
			const fs::path out_pak = argv[3];
			const fs::path tiles_dir = argc >= 5 ? fs::path(argv[4]) : fs::path("build/png_sprites");
			build_objects(registry_path, out_pak, tiles_dir);
			return 0;
		}

		if (std::string_view(argv[1]) == "minimap")
		{
			if (argc < 6 || argc > 7)
			{
				std::cout << usage;
				return 1;
			}
			const fs::path maps_dir = argv[2];
			const fs::path sprites_dir = argv[3];
			const fs::path data_dir = argv[4];
			const fs::path out_dir = argv[5];
			const std::string map_filter = argc >= 7 ? argv[6] : std::string{};
			build_minimaps(maps_dir, sprites_dir, data_dir, out_dir, map_filter);
			return 0;
		}

		if (std::string_view(argv[1]) == "minimap-pak")
		{
			if (argc < 4 || argc > 5)
			{
				std::cout << usage;
				return 1;
			}
			const fs::path png_dir = argv[2];
			const fs::path out_dir = argv[3];
			const std::string map_filter = argc >= 5 ? argv[4] : std::string{};
			build_minimap_paks(png_dir, out_dir, map_filter);
			return 0;
		}

		if (std::string_view(argv[1]) == "mapdiag")
		{
			if (argc < 3 || argc > 4)
			{
				std::cout << usage;
				return 1;
			}
			const fs::path tiles_dir = argc >= 4 ? fs::path(argv[3]) : fs::path("build/png_sprites");
			hb::tools::assetc::diagnose_unresolved_floors(argv[2], tiles_dir);
			return 0;
		}

		if (std::string_view(argv[1]) == "pakinfo")
		{
			if (argc != 3)
			{
				std::cout << usage;
				return 1;
			}
			const hb::shared::pak::pak_file pf = hb::shared::pak::load(argv[2]);
			std::cout << std::format("{}: {} sprite(s)\n", argv[2], pf.sprites.size());
			for (std::size_t s = 0; s < pf.sprites.size(); ++s)
			{
				const hb::shared::pak::sprite& spr = pf.sprites[s];
				if (spr.frames.empty())
				{
					std::cout << std::format("  sprite {:>3}: 0 frames\n", s);
					continue;
				}
				const hb::shared::pak::sprite_frame& f0 = spr.frames.front();
				std::cout << std::format("  sprite {:>3}: {:>4} frames, frame0 {}x{}\n", s,
				                         spr.frames.size(), f0.width, f0.height);
			}
			return 0;
		}

		if (std::string_view(argv[1]) == "pakextract")
		{
			if (argc != 4)
			{
				std::cout << usage;
				return 1;
			}
			const fs::path pak_path = argv[2];
			const fs::path out_dir = argv[3];
			fs::create_directories(out_dir);
			const hb::shared::pak::pak_file pf = hb::shared::pak::load(pak_path);
			const std::string stem = pak_path.stem().string();
			for (std::size_t i = 0; i < pf.sprites.size(); ++i)
			{
				const hb::shared::pak::sprite& s = pf.sprites[i];
				const fs::path out = out_dir / std::format("{}_L{}{}", stem, i, s.get_image_extension());
				std::ofstream f(out, std::ios::binary);
				f.write(reinterpret_cast<const char*>(s.image_data.data()),
				        static_cast<std::streamsize>(s.image_data.size()));
				std::cout << std::format("  sprite {} -> {} ({} B)\n", i, out.string(), s.image_data.size());
			}
			return 0;
		}

		std::map<std::string, hb::shared::pak::pak_file> source_cache;
		for (int i = 1; i < argc; ++i)
		{
			std::cout << std::format("building {}\n", argv[i]);
			build_recipe(argv[i], source_cache);
		}
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << std::format("Error: {}\n", error.what());
		return 1;
	}
}
