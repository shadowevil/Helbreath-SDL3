#include "font.h"

#include "asset_archives.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/log.h"

// MUST precede stb_truetype: it redefines stb's vertex type, and every TU that sees stb_truetype has
// to agree on it (see stb_config.h).
#include "stb_config.h"

#include <stb/stb_truetype.h>
#include <colr/colr_truetype.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace hb::client
{
namespace
{

// Base atlas dimensions, good for a bake height up to ~40px over 95 glyphs; bake_truetype grows
// them proportionally for larger device scales, and a bake failure throws regardless.
constexpr int base_atlas_width = 512;
constexpr int base_atlas_height = 256;
constexpr float base_atlas_pixel_height = 40.0f;
constexpr int rgba_bytes = 4; // bytes per RGBA pixel

// Icon-atlas sizing. An icon glyph is about one em square, so the atlas is sized from a grid of
// em-sized cells with slack for the packer's own spacing, then rounded up to a power of two.
constexpr int icon_cell_padding = 2;  // px of slack per cell edge
constexpr int icon_atlas_slack = 2;   // pack loosely rather than fail a tight fit
constexpr int icon_atlas_padding = 1; // stbtt_PackBegin's inter-glyph padding
constexpr int max_icon_atlas_side = 4096;

// Emoji-atlas packing: one px of transparent gutter between glyphs so a NEAREST sample at a glyph's
// edge can never pick up its neighbour.
constexpr int emoji_glyph_gutter = 1;
constexpr std::uint8_t opaque_alpha = 255;

std::vector<std::uint8_t> read_file(const std::filesystem::path& path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file.is_open())
	{
		throw std::runtime_error(std::format("font not found: {}", path.string()));
	}
	const auto size = static_cast<std::size_t>(file.tellg());
	file.seekg(0, std::ios::beg);
	std::vector<std::uint8_t> data(size);
	file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
	if (file.fail())
	{
		throw std::runtime_error(std::format("failed to read font: {}", path.string()));
	}
	return data;
}

} // namespace

font::font(renderer& target, const std::filesystem::path& ttf_path, float pixel_height, float device_scale)
	: m_ttf_data(read_file(ttf_path)), m_ttf_label(ttf_path.filename().string()), m_pixel_height(pixel_height)
{
	bake_truetype(target, pixel_height, device_scale);
}

font::font(renderer& target, std::span<const std::uint8_t> ttf_bytes, std::string_view label,
           float pixel_height, float device_scale)
	: m_ttf_data(ttf_bytes.begin(), ttf_bytes.end()), m_ttf_label(label), m_pixel_height(pixel_height)
{
	if (m_ttf_data.empty())
	{
		throw std::runtime_error(std::format("font has no data: {}", m_ttf_label));
	}
	bake_truetype(target, pixel_height, device_scale);
}

font::font(renderer& target, std::span<const std::uint8_t> ttf_bytes, std::string_view label,
           float pixel_height, float device_scale, std::span<const int> codepoints, sparse_face kind)
	: m_sparse_face(kind), m_ttf_data(ttf_bytes.begin(), ttf_bytes.end()), m_ttf_label(label),
	  m_pixel_height(pixel_height)
{
	if (m_ttf_data.empty())
	{
		throw std::runtime_error(std::format("font has no data: {}", m_ttf_label));
	}
	if (codepoints.empty())
	{
		throw std::runtime_error(std::format("sparse font asked for no glyphs: {}", m_ttf_label));
	}
	// sorted + deduped so find_sparse can binary-search, and so a caller listing the same glyph twice
	// does not bake it twice
	m_sparse_codepoints.assign(codepoints.begin(), codepoints.end());
	std::sort(m_sparse_codepoints.begin(), m_sparse_codepoints.end());
	m_sparse_codepoints.erase(std::unique(m_sparse_codepoints.begin(), m_sparse_codepoints.end()),
	                          m_sparse_codepoints.end());
	if (kind == sparse_face::emoji)
	{
		bake_emoji(target, pixel_height, device_scale);
		return;
	}
	bake_icons(target, pixel_height, device_scale);
}

void font::rebake(renderer& target, float device_scale)
{
	if (m_ttf_data.empty())
	{
		return; // sprite font: fixed-resolution art, magnifies with the world - nothing to re-bake
	}
	if (!m_sparse_codepoints.empty())
	{
		// The atlas is NEAREST-sampled, so a sparse face left at the old density after a display or
		// UI-scale change is resampled at draw time and goes soft. Re-bake it with the same rasterizer
		// that built it.
		if (m_sparse_face == sparse_face::emoji)
		{
			bake_emoji(target, m_pixel_height, device_scale);
			return;
		}
		bake_icons(target, m_pixel_height, device_scale);
		return;
	}
	bake_truetype(target, m_pixel_height, device_scale);
}

const font::glyph* font::find_sparse(int codepoint) const
{
	const auto found = std::lower_bound(m_sparse_codepoints.begin(), m_sparse_codepoints.end(), codepoint);
	if (found == m_sparse_codepoints.end() || *found != codepoint)
	{
		return nullptr;
	}
	return &m_sparse_glyphs[static_cast<std::size_t>(found - m_sparse_codepoints.begin())];
}

int font::measure_icon(int codepoint) const
{
	const glyph* found = find_sparse(codepoint);
	return found == nullptr ? 0 : static_cast<int>(std::lround(found->advance));
}

int font::measure_emoji(int codepoint) const
{
	return measure_icon(codepoint); // same table; only the atlas's pixel content differs
}

void font::draw_icon(renderer& target, int codepoint, int x, int y, const color& icon_color)
{
	const glyph* found = find_sparse(codepoint);
	if (found == nullptr || m_atlas == nullptr || found->source.width <= 0)
	{
		return; // not carried by this face: leave a gap rather than draw the wrong glyph
	}
	// same convention as draw_glyph_run: position in DEVICE pixels off the shared baseline so the icon
	// snaps to the pixel grid, then hand the renderer the logical box it should occupy
	const float baseline = static_cast<float>(y) + m_ascent;
	const float glyph_x = static_cast<float>(x) + found->x_offset;
	const float glyph_y = baseline + found->y_offset;
	const float w = static_cast<float>(found->source.width) / m_atlas_scale;
	const float h = static_cast<float>(found->source.height) / m_atlas_scale;
	target.draw_tinted_scaled(*m_atlas, found->source, glyph_x, glyph_y, w, h, icon_color);
}

void font::draw_emoji(renderer& target, int codepoint, int x, int y, std::uint8_t alpha)
{
	// Placement is identical to draw_icon - only the modulation differs. WHITE at full RGB is an exact
	// identity for the renderer's colour modulation, so the atlas's own painted colours reach the
	// screen untouched; `alpha` is the one thing a caller may vary, for a fade.
	draw_icon(target, codepoint, x, y, color{opaque_alpha, opaque_alpha, opaque_alpha, alpha});
}

void font::bake_icons(renderer& target, float pixel_height, float device_scale)
{
	// bake at the OUTPUT pixel height so glyphs are full-resolution; metrics are kept logical below
	const float bake_height = pixel_height * device_scale;
	const std::vector<std::uint8_t>& ttf = m_ttf_data;

	stbtt_fontinfo info;
	if (stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0)) == 0)
	{
		throw std::runtime_error(std::format("not a valid TrueType font: {}", m_ttf_label));
	}
	const float font_scale = stbtt_ScaleForPixelHeight(&info, bake_height);
	int ascent = 0, descent = 0, line_gap = 0;
	stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);

	// An icon cell is about one em square, so size the atlas to hold them all in a grid with slack for
	// the packer's spacing. Square power-of-two keeps the texture friendly to every backend.
	const int cell = static_cast<int>(std::ceil(bake_height)) + icon_cell_padding;
	const int wanted = cell * cell * static_cast<int>(m_sparse_codepoints.size()) * icon_atlas_slack;
	int atlas_side = 64;
	while (atlas_side * atlas_side < wanted && atlas_side < max_icon_atlas_side)
	{
		atlas_side *= 2;
	}

	std::vector<std::uint8_t> alpha(static_cast<std::size_t>(atlas_side) * atlas_side);
	std::vector<stbtt_packedchar> packed(m_sparse_codepoints.size());
	// PackFontRanges (unlike BakeFontBitmap) takes an explicit codepoint array, which is the whole
	// reason icons use this path - their codepoints are scattered through the Private Use Area.
	stbtt_pack_range range{};
	range.font_size = bake_height;
	range.array_of_unicode_codepoints = m_sparse_codepoints.data();
	range.num_chars = static_cast<int>(m_sparse_codepoints.size());
	range.chardata_for_range = packed.data();

	stbtt_pack_context pack{};
	if (stbtt_PackBegin(&pack, alpha.data(), atlas_side, atlas_side, 0, icon_atlas_padding, nullptr) == 0)
	{
		throw std::runtime_error(std::format("icon atlas begin failed for {}", m_ttf_label));
	}
	const int packed_ok = stbtt_PackFontRanges(&pack, ttf.data(), 0, &range, 1);
	stbtt_PackEnd(&pack);
	if (packed_ok == 0)
	{
		throw std::runtime_error(std::format("icon atlas pack failed for {} at {}px ({} glyph(s))",
		                                     m_ttf_label, bake_height, m_sparse_codepoints.size()));
	}

	// white glyphs + alpha: one atlas serves every tint, exactly like the text atlas
	std::vector<std::uint8_t> rgba(alpha.size() * rgba_bytes);
	for (std::size_t i = 0; i < alpha.size(); ++i)
	{
		rgba[i * rgba_bytes + 0] = 255;
		rgba[i * rgba_bytes + 1] = 255;
		rgba[i * rgba_bytes + 2] = 255;
		rgba[i * rgba_bytes + 3] = alpha[i];
	}
	std::unique_ptr<texture> new_atlas = target.create_texture(rgba.data(), atlas_side, atlas_side);

	// all fallible work done; commit atomically so a failed re-bake leaves the working atlas intact
	m_atlas = std::move(new_atlas);
	m_atlas_bytes = rgba.size();
	m_sparse_glyphs.assign(m_sparse_codepoints.size(), glyph{});
	for (std::size_t i = 0; i < m_sparse_codepoints.size(); ++i)
	{
		const stbtt_packedchar& source = packed[i];
		glyph& destination = m_sparse_glyphs[i];
		destination.source = rect{source.x0, source.y0, source.x1 - source.x0, source.y1 - source.y0};
		destination.x_offset = source.xoff / device_scale;
		destination.y_offset = source.yoff / device_scale;
		destination.advance = source.xadvance / device_scale;
	}
	m_ascent = static_cast<float>(ascent) * font_scale / device_scale;
	m_line_height = static_cast<int>(
		std::ceil(static_cast<float>(ascent - descent + line_gap) * font_scale / device_scale));
	m_atlas_scale = device_scale;

	log::debug("icon font baked: {} at {}px logical ({} glyph(s), {}x{} atlas, x{} scale)", m_ttf_label,
	           pixel_height, m_sparse_codepoints.size(), atlas_side, atlas_side, device_scale);
}

void font::bake_emoji(renderer& target, float pixel_height, float device_scale)
{
	// Bake at the OUTPUT pixel height, exactly like every other face here. The atlas is NEAREST-
	// sampled, so a glyph is only crisp when its bake density equals the density it is drawn at
	// (font_to_window == m_atlas_scale); baking logical-sized and letting the presentation magnify
	// would be a visible resample. Metrics below are kept logical so layout stays scale-independent.
	const float bake_height = pixel_height * device_scale;
	const std::vector<std::uint8_t>& ttf = m_ttf_data;

	stbtt_fontinfo info;
	if (stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0)) == 0)
	{
		throw std::runtime_error(std::format("not a valid TrueType font: {}", m_ttf_label));
	}
	// colr_InitFont reports whether the face actually carries COLR + CPAL. Without them every glyph
	// would rasterize to nothing, which as a silent empty atlas is far harder to diagnose than this.
	colr_fontinfo colr_info{};
	if (colr_InitFont(&colr_info, &info) == 0)
	{
		throw std::runtime_error(std::format("not a COLR colour font: {}", m_ttf_label));
	}
	const float font_scale = stbtt_ScaleForPixelHeight(&info, bake_height);
	int ascent = 0, descent = 0, line_gap = 0;
	stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);

	// One rasterized colour glyph, held until the whole set is known: the atlas cannot be sized (nor
	// the members committed) until every bitmap's real dimensions are in hand.
	struct rasterized
	{
		std::vector<std::uint8_t> rgba; // straight (NOT premultiplied) RGBA, tightly packed
		int width = 0;
		int height = 0;
		int x_offset = 0; // left edge relative to the pen, in atlas px
		int y_offset = 0; // top edge relative to the BASELINE, y down, in atlas px (stb's convention)
		float advance = 0.0f;
	};
	std::vector<rasterized> glyphs(m_sparse_codepoints.size());

	for (std::size_t i = 0; i < m_sparse_codepoints.size(); ++i)
	{
		rasterized& entry = glyphs[i];
		const int glyph_index = stbtt_FindGlyphIndex(&info, m_sparse_codepoints[i]);
		int advance_width = 0, left_bearing = 0;
		stbtt_GetGlyphHMetrics(&info, glyph_index, &advance_width, &left_bearing);
		entry.advance = static_cast<float>(advance_width) * font_scale;
		if (glyph_index == 0)
		{
			// not in this face's cmap: leave a zero-size glyph so draw_emoji shows a gap
			log::warning("emoji font {} does not carry codepoint {:#x}", m_ttf_label,
			             m_sparse_codepoints[i]);
			continue;
		}
		int width = 0, height = 0, x_offset = 0, y_offset = 0;
		unsigned char* bitmap = colr_GetGlyphBitmapSubpixel(&colr_info, font_scale, font_scale, 0.0f,
		                                                    0.0f, glyph_index, &width, &height,
		                                                    &x_offset, &y_offset);
		if (bitmap == nullptr || width <= 0 || height <= 0)
		{
			stbtt_FreeBitmap(bitmap, info.userdata);
			continue; // a glyph with no colour layers (or an empty box) simply contributes nothing
		}
		entry.width = width;
		entry.height = height;
		entry.x_offset = x_offset;
		entry.y_offset = y_offset;
		// colr hands back PREMULTIPLIED RGBA, one byte each in r,g,b,a order, stride width*4. Every
		// texture in this client is straight alpha (the renderer blends SRC_ALPHA/1-SRC_ALPHA), so
		// un-premultiply here rather than teaching the renderer a second blend mode for one font.
		entry.rgba.resize(static_cast<std::size_t>(width) * height * rgba_bytes);
		for (std::size_t pixel = 0; pixel < entry.rgba.size(); pixel += rgba_bytes)
		{
			const unsigned int pixel_alpha = bitmap[pixel + 3];
			entry.rgba[pixel + 3] = static_cast<std::uint8_t>(pixel_alpha);
			for (std::size_t channel = 0; channel < 3; ++channel)
			{
				const unsigned int value =
					pixel_alpha == 0 ? 0u : (bitmap[pixel + channel] * 255u + pixel_alpha / 2u) / pixel_alpha;
				entry.rgba[pixel + channel] = static_cast<std::uint8_t>(std::min(value, 255u));
			}
		}
		stbtt_FreeBitmap(bitmap, info.userdata);
	}

	// Size the atlas from the glyphs we actually have, not from an em-square estimate: a colour glyph's
	// box comes from its COLR clip list and is routinely larger than the em. Grow a square power of two
	// until the shelf pack below fits, so the texture stays backend-friendly.
	int atlas_side = 64;
	int atlas_pixels_needed = 0;
	for (const rasterized& entry : glyphs)
	{
		atlas_pixels_needed += (entry.width + emoji_glyph_gutter) * (entry.height + emoji_glyph_gutter);
	}
	std::vector<int> placed_x(glyphs.size(), 0);
	std::vector<int> placed_y(glyphs.size(), 0);
	bool packed = false;
	while (!packed && atlas_side <= max_icon_atlas_side)
	{
		if (atlas_side * atlas_side < atlas_pixels_needed)
		{
			atlas_side *= 2;
			continue;
		}
		// Shelf pack: fill a row left to right, drop to a new row when the next glyph will not fit.
		// The set is a handful of similarly-sized glyphs, so the wasted strip is negligible and the
		// simplicity is worth more than a tighter packer here.
		int pen_x = 0, shelf_y = 0, shelf_height = 0;
		packed = true;
		for (std::size_t i = 0; i < glyphs.size() && packed; ++i)
		{
			if (glyphs[i].width <= 0)
			{
				continue;
			}
			if (pen_x + glyphs[i].width > atlas_side)
			{
				pen_x = 0;
				shelf_y += shelf_height + emoji_glyph_gutter;
				shelf_height = 0;
			}
			if (shelf_y + glyphs[i].height > atlas_side)
			{
				packed = false; // this side cannot hold the set; try the next power of two
				break;
			}
			placed_x[i] = pen_x;
			placed_y[i] = shelf_y;
			pen_x += glyphs[i].width + emoji_glyph_gutter;
			shelf_height = std::max(shelf_height, glyphs[i].height);
		}
		if (!packed)
		{
			atlas_side *= 2;
		}
	}
	if (!packed)
	{
		throw std::runtime_error(std::format("emoji atlas pack failed for {} at {}px ({} glyph(s))",
		                                     m_ttf_label, bake_height, m_sparse_codepoints.size()));
	}

	// Blit each glyph into the (transparent) atlas. Unlike the text and icon atlases this one keeps the
	// glyph's OWN colours - it is never tinted, so there is no white-plus-alpha step here.
	std::vector<std::uint8_t> atlas_rgba(static_cast<std::size_t>(atlas_side) * atlas_side * rgba_bytes, 0);
	for (std::size_t i = 0; i < glyphs.size(); ++i)
	{
		const rasterized& entry = glyphs[i];
		for (int row = 0; row < entry.height; ++row)
		{
			const std::size_t source_row = static_cast<std::size_t>(row) * entry.width * rgba_bytes;
			const std::size_t dest_row =
				(static_cast<std::size_t>(placed_y[i] + row) * atlas_side + placed_x[i]) * rgba_bytes;
			std::copy_n(entry.rgba.begin() + static_cast<std::ptrdiff_t>(source_row),
			            static_cast<std::size_t>(entry.width) * rgba_bytes,
			            atlas_rgba.begin() + static_cast<std::ptrdiff_t>(dest_row));
		}
	}
	std::unique_ptr<texture> new_atlas = target.create_texture(atlas_rgba.data(), atlas_side, atlas_side);

	// all fallible work done; commit atomically so a failed re-bake leaves the working atlas intact
	m_atlas = std::move(new_atlas);
	m_atlas_bytes = atlas_rgba.size();
	m_sparse_glyphs.assign(m_sparse_codepoints.size(), glyph{});
	for (std::size_t i = 0; i < m_sparse_codepoints.size(); ++i)
	{
		const rasterized& entry = glyphs[i];
		glyph& destination = m_sparse_glyphs[i];
		// source rect is ATLAS pixels; offsets/advance are LOGICAL (atlas value / device_scale)
		destination.source = rect{placed_x[i], placed_y[i], entry.width, entry.height};
		destination.x_offset = static_cast<float>(entry.x_offset) / device_scale;
		destination.y_offset = static_cast<float>(entry.y_offset) / device_scale;
		destination.advance = entry.advance / device_scale;
	}
	m_ascent = static_cast<float>(ascent) * font_scale / device_scale;
	m_line_height = static_cast<int>(
		std::ceil(static_cast<float>(ascent - descent + line_gap) * font_scale / device_scale));
	m_atlas_scale = device_scale;

	log::debug("emoji font baked: {} at {}px logical ({} glyph(s), {}x{} colour atlas, x{} scale)",
	           m_ttf_label, pixel_height, m_sparse_codepoints.size(), atlas_side, atlas_side,
	           device_scale);
}

void font::bake_truetype(renderer& target, float pixel_height, float device_scale)
{
	// bake at the OUTPUT pixel height so glyphs are full-resolution; metrics are kept logical below
	const float bake_height = pixel_height * device_scale;
	const std::vector<std::uint8_t>& ttf = m_ttf_data; // TrueType source, kept resident for re-bakes

	stbtt_fontinfo info;
	if (stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0)) == 0)
	{
		throw std::runtime_error(std::format("not a valid TrueType font: {}", m_ttf_label));
	}
	const float font_scale = stbtt_ScaleForPixelHeight(&info, bake_height);
	int ascent = 0, descent = 0, line_gap = 0;
	stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);

	// grow the atlas with the bake size so larger scales do not overflow
	const int scale_factor = std::max(1, static_cast<int>(std::ceil(bake_height / base_atlas_pixel_height)));
	const int atlas_w = base_atlas_width * scale_factor;
	const int atlas_h = base_atlas_height * scale_factor;

	std::vector<std::uint8_t> alpha(static_cast<std::size_t>(atlas_w) * atlas_h);
	std::vector<stbtt_bakedchar> baked(glyph_count);
	const int bake_result = stbtt_BakeFontBitmap(ttf.data(), 0, bake_height, alpha.data(),
	                                             atlas_w, atlas_h, first_glyph, glyph_count,
	                                             baked.data());
	if (bake_result <= 0)
	{
		throw std::runtime_error(std::format("glyph atlas bake failed for {} at {}px",
		                                     m_ttf_label, bake_height));
	}

	// white glyphs + alpha: one atlas serves every text color via tinting
	std::vector<std::uint8_t> rgba(alpha.size() * rgba_bytes);
	for (std::size_t i = 0; i < alpha.size(); ++i)
	{
		rgba[i * rgba_bytes + 0] = 255;
		rgba[i * rgba_bytes + 1] = 255;
		rgba[i * rgba_bytes + 2] = 255;
		rgba[i * rgba_bytes + 3] = alpha[i];
	}
	std::unique_ptr<texture> new_atlas = target.create_texture(rgba.data(), atlas_w, atlas_h);

	// All fallible work is done; commit to members atomically below so a failed re-bake (atlas
	// overflow / texture creation) leaves the previously-working atlas and its matching scale intact.
	m_atlas = std::move(new_atlas);
	m_atlas_bytes = rgba.size();
	for (int i = 0; i < glyph_count; ++i)
	{
		const stbtt_bakedchar& source = baked[static_cast<std::size_t>(i)];
		glyph& destination = m_glyphs[static_cast<std::size_t>(i)];
		// source rect is ATLAS pixels; offsets/advance are LOGICAL (native value / device_scale)
		destination.source = rect{source.x0, source.y0, source.x1 - source.x0, source.y1 - source.y0};
		destination.x_offset = source.xoff / device_scale;
		destination.y_offset = source.yoff / device_scale;
		destination.advance = source.xadvance / device_scale;
	}
	// layout/metrics stay in LOGICAL units (atlas value / device_scale) so callers are scale-agnostic;
	// m_atlas_scale is committed LAST so it always matches the atlas the glyph sources describe
	m_ascent = static_cast<float>(ascent) * font_scale / device_scale;
	m_line_height = static_cast<int>(
		std::ceil(static_cast<float>(ascent - descent + line_gap) * font_scale / device_scale));
	m_atlas_scale = device_scale;

	log::debug("font baked: {} at {}px logical (x{} scale, line height {})",
	           m_ttf_label, pixel_height, device_scale, m_line_height);
}

font::font(renderer& target, const asset_archives& archives, std::string_view prefix,
           std::size_t sprite_index, int first_char, std::span<const std::uint8_t> advances,
           int default_advance)
{
	const std::vector<loaded_sprite> bank = archives.load_group(prefix);
	if (sprite_index >= bank.size() || bank[sprite_index].empty())
	{
		throw std::runtime_error(std::format("sprite font: group '{}' has no sprite {}",
		                                     std::string(prefix), sprite_index));
	}
	const loaded_sprite& sheet = bank[sprite_index];
	// the archive hands back an already-decoded RGBA sheet, so upload it directly - no PNG decode
	init_sprite_font(target, sheet.rgba.data(), sheet.width, sheet.height, sheet.frames, first_char,
	                 advances, default_advance, std::string(prefix));
}

void font::init_sprite_font(renderer& target, const std::uint8_t* rgba, int width, int height,
                            std::span<const hb::shared::sprite_sheet::sprite_frame> frames, int first_char,
                            std::span<const std::uint8_t> advances, int default_advance,
                            std::string_view source_label)
{
	m_atlas = target.create_texture(rgba, width, height);
	m_atlas_bytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * rgba_bytes;

	// sprite fonts draw from the glyph's top-left: no baseline shift
	m_ascent = 0.0f;

	// characters without a frame (space, anything past the bank) advance by the
	// original's fixed default
	for (glyph& entry : m_glyphs)
	{
		entry.advance = static_cast<float>(default_advance);
	}

	int tallest = 0;
	for (std::size_t i = 0; i < frames.size(); ++i)
	{
		glyph* destination = find_glyph(first_char + static_cast<int>(i));
		if (destination == nullptr)
		{
			continue;
		}
		const hb::shared::sprite_sheet::sprite_frame& frame = frames[i];
		destination->source = rect{frame.x, frame.y, frame.width, frame.height};
		destination->x_offset = 0.0f;
		destination->y_offset = 0.0f;
		destination->advance = (i < advances.size()) ? static_cast<float>(advances[i])
		                                             : static_cast<float>(frame.width + 1);
		tallest = std::max(tallest, static_cast<int>(frame.height));
	}
	m_line_height = tallest;

	log::debug("sprite font loaded: {} ({} glyph(s), line height {})", source_label, frames.size(),
	           m_line_height);
}

void font::draw_glyph_run(renderer& target, std::string_view text, float x, float y, float scale,
                          const color& text_color, bool additive)
{
	// Snap glyphs to whole pixels in the FINAL PRESENTED space - which includes any active dialog push-scale
	// (push_scale_about) - so every glyph shares one baseline and lands on a real window pixel (crisp). The
	// font draws in logical coords that apply_ui_scale then smooth-scales by the dialog factor; if we aligned
	// to our own grid only (logical * presentation), that smooth re-scale would knock each glyph off the grid
	// by a different fraction -> the per-character jitter / fuzz. So we work in WINDOW px and back-compute the
	// logical dest that reproduces it. Additionally, WHILE a UI-scale scope is active, we round the font's
	// resulting pixel SIZE to the nearest half/whole window pixel so scaled UI text never renders at a fuzzy
	// fractional size (animated world text is drawn unscaled, ui == 1, so its smooth pop is left alone).
	const float ui = target.active_ui_scale() > 0.0f ? target.active_ui_scale() : 1.0f; // dialog scale (1 = none)
	const float present = target.logical_scale();    // window px per logical px (the presentation)
	const float pivot_x = target.active_ui_pivot_x();
	const float pivot_y = target.active_ui_pivot_y();
	const float to_window = present * ui;            // window px per LOGICAL (UI) px
	const float inverse_atlas_scale = 1.0f / m_atlas_scale;

	// the text top-left in window px (the caller's logical origin through the dialog scale + presentation)
	const float origin_window_x = (pivot_x + (x - pivot_x) * ui) * present;
	const float origin_window_y = (pivot_y + (y - pivot_y) * ui) * present;
	// window px per logical FONT unit. While a UI scale is active, round the font's pixel HEIGHT to the nearest
	// half/whole window pixel and scale the whole run to match, so the rendered size is a clean value.
	float font_to_window = scale * to_window;
	if (ui != 1.0f && m_pixel_height > 0.0f)
	{
		const float natural_height = m_pixel_height * font_to_window; // the font's height in window px
		if (natural_height > 0.0f)
		{
			const float snapped_height = std::round(natural_height * 2.0f) / 2.0f; // nearest half/whole window px
			font_to_window *= snapped_height / natural_height;
		}
	}
	// inverse maps: window -> the logical dest apply_ui_scale turns back into that exact window position/size
	const auto logical_x = [&](float wx) { return pivot_x + (wx / present - pivot_x) / ui; };
	const auto logical_y = [&](float wy) { return pivot_y + (wy / present - pivot_y) / ui; };

	const float baseline_window = std::round(origin_window_y + m_ascent * font_to_window); // one shared baseline
	float pen_window = origin_window_x;
	for (const char character : text)
	{
		const glyph* current = find_glyph(character);
		if (current == nullptr)
		{
			continue;
		}
		if (current->source.width > 0)
		{
			// per-glyph WINDOW position (shared baseline + the glyph's snapped offsets) and size, all on whole
			// window pixels; then mapped back to the logical dest apply_ui_scale will turn into exactly this.
			const float glyph_window_x = std::round(pen_window + current->x_offset * font_to_window);
			// NOT rounded per glyph. When the bake density matches the draw density this product is
			// already a whole number (y_offset is the atlas's integer offset over m_atlas_scale), so the
			// round was a no-op there anyway. At any OTHER scale - the action bar's live size slider,
			// popping damage numbers - it quantised each glyph's offset independently, so two letters
			// whose atlas offsets differ slightly landed a whole pixel apart and the line read as a
			// staircase. The shared rounded baseline is what keeps the line on the pixel grid.
			const float glyph_window_y = baseline_window + current->y_offset * font_to_window;
			const float glyph_window_w =
				std::round(static_cast<float>(current->source.width) * inverse_atlas_scale * font_to_window);
			const float glyph_window_h =
				std::round(static_cast<float>(current->source.height) * inverse_atlas_scale * font_to_window);
			const float dest_x = logical_x(glyph_window_x);
			const float dest_y = logical_y(glyph_window_y);
			const float dest_w = glyph_window_w / to_window;
			const float dest_h = glyph_window_h / to_window;
			if (additive)
			{
				target.draw_tinted_scaled_additive(*m_atlas, current->source, dest_x, dest_y, dest_w, dest_h,
				                                   text_color);
			}
			else
			{
				target.draw_tinted_scaled(*m_atlas, current->source, dest_x, dest_y, dest_w, dest_h,
				                          text_color);
			}
		}
		pen_window += current->advance * font_to_window;
	}
}

void font::draw_text(renderer& target, std::string_view text, int x, int y, const color& text_color)
{
	draw_glyph_run(target, text, static_cast<float>(x), static_cast<float>(y), 1.0f, text_color, false);
}

void font::draw_text_scaled(renderer& target, std::string_view text, float x, float y, float scale,
                            const color& text_color)
{
	draw_glyph_run(target, text, x, y, scale, text_color, false);
}

void font::draw_text_scaled_additive(renderer& target, std::string_view text, float x, float y, float scale,
                                     const color& text_color)
{
	draw_glyph_run(target, text, x, y, scale, text_color, true);
}

void font::draw_text_shadowed(renderer& target, std::string_view text, int x, int y,
                              const color& text_color, const color& shadow_color)
{
	// the original's exact three passes (Game.cpp::PutString, cBGtype 1)
	draw_text(target, text, x, y + 1, shadow_color);
	draw_text(target, text, x + 1, y + 1, shadow_color);
	draw_text(target, text, x + 1, y, shadow_color);
	draw_text(target, text, x, y, text_color);
}

void font::draw_text_embossed(renderer& target, std::string_view text, int x, int y,
                              const color& text_color, const color& emboss_color)
{
	// the original sprite-font under-pass at (+1, 0) (Game.cpp::PutString_SprFont)
	draw_text(target, text, x + 1, y, emboss_color);
	draw_text(target, text, x, y, text_color);
}

std::vector<std::string> font::wrap_text(std::string_view text, int max_width) const
{
	std::vector<std::string> lines;
	std::string current;

	std::size_t position = 0;
	while (position < text.size())
	{
		// take the next word (or run of spaces collapses to the break)
		std::size_t word_end = text.find(' ', position);
		if (word_end == std::string_view::npos)
		{
			word_end = text.size();
		}
		const std::string_view word = text.substr(position, word_end - position);
		position = (word_end < text.size()) ? word_end + 1 : word_end;

		std::string candidate = current.empty() ? std::string(word)
		                                        : current + " " + std::string(word);
		if (measure_text(candidate) <= max_width || current.empty())
		{
			// force-break a single word that is wider than the whole line
			while (measure_text(candidate) > max_width && candidate.size() > 1)
			{
				std::size_t cut = candidate.size() - 1;
				while (cut > 1 && measure_text(std::string_view(candidate).substr(0, cut)) > max_width)
				{
					--cut;
				}
				lines.push_back(candidate.substr(0, cut));
				candidate = candidate.substr(cut);
			}
			current = std::move(candidate);
		}
		else
		{
			lines.push_back(std::move(current));
			current = word;
		}
	}
	lines.push_back(std::move(current));
	return lines;
}

int font::measure_text(std::string_view text) const
{
	float width = 0.0f;
	for (const char character : text)
	{
		if (const glyph* current = find_glyph(character))
		{
			width += current->advance;
		}
	}
	return static_cast<int>(std::ceil(width));
}

void font::draw_text_centered(renderer& target, std::string_view text, int left, int width, int y,
                              const color& text_color)
{
	draw_text(target, text, left + (width - measure_text(text)) / 2, y, text_color);
}

void font::draw_wrapped_centered(renderer& target, std::string_view text, int left, int width,
                                 int top, int line_height, const color& text_color)
{
	int line_y = top;
	for (const std::string& line : wrap_text(text, width))
	{
		draw_text_centered(target, line, left, width, line_y, text_color);
		line_y += line_height;
	}
}

} // namespace hb::client
