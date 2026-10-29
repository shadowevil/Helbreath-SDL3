#include "font.h"

#include "shared/util/log.h"

#include "stb_config.h" // must precede stb_truetype: every TU has to agree on its vertex type

#include <stb/stb_truetype.h>
#include <colr/colr_truetype.h>

#include <algorithm>
#include <chrono>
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
		// every glyph run's quads, cleared per run: the render loop is single-threaded and the scratch keeps its
		// capacity, so a warm run never allocates
		std::vector<text_quad>& run_scratch()
		{
			static thread_local std::vector<text_quad> quads;
			return quads;
		}
	} // namespace

	std::vector<std::uint8_t> font::read_file(const std::filesystem::path& path)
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

	std::vector<std::uint8_t> font::white_rgba_from_alpha(const std::vector<std::uint8_t>& alpha)
	{
		std::vector<std::uint8_t> rgba(alpha.size() * rgba_bytes_per_pixel);
		for (std::size_t i = 0; i < alpha.size(); ++i)
		{
			rgba[i * rgba_bytes_per_pixel + 0] = channel_max;
			rgba[i * rgba_bytes_per_pixel + 1] = channel_max;
			rgba[i * rgba_bytes_per_pixel + 2] = channel_max;
			rgba[i * rgba_bytes_per_pixel + alpha_channel] = alpha[i];
		}
		return rgba;
	}

	void font::commit_line_metrics(int ascent, int descent, int line_gap, float font_scale, float device_scale) const
	{
		m_ascent = static_cast<float>(ascent) * font_scale / device_scale;
		m_line_height = static_cast<int>(
			std::ceil(static_cast<float>(ascent - descent + line_gap) * font_scale / device_scale));
		m_atlas_scale = device_scale;
	}

	font::font(renderer& target, const std::filesystem::path& ttf_path, float pixel_height, float device_scale)
		: m_ttf_data(read_file(ttf_path)), m_ttf_label(ttf_path.filename().string()), m_pixel_height(pixel_height)
	{
		bake_truetype(target, pixel_height, device_scale);
	}

	font::font(renderer& target, std::span<const std::uint8_t> ttf_bytes, std::string_view label,
	           float pixel_height, float device_scale, bake_mode mode)
		: m_ttf_data(ttf_bytes.begin(), ttf_bytes.end()), m_ttf_label(label), m_pixel_height(pixel_height)
	{
		if (m_ttf_data.empty())
		{
			throw std::runtime_error(std::format("font has no data: {}", m_ttf_label));
		}
		if (mode == bake_mode::on_first_use)
		{
			validate_face();
			rebake_on_use(target, device_scale);
			return;
		}
		bake_truetype(target, pixel_height, device_scale);
	}

	font::font(renderer& target, std::span<const std::uint8_t> ttf_bytes, std::string_view label,
	           float pixel_height, float device_scale, std::span<const int> codepoints, sparse_face kind,
	           bake_mode mode)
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
		// sorted + deduped, so find_sparse can binary-search
		m_sparse_codepoints.assign(codepoints.begin(), codepoints.end());
		std::sort(m_sparse_codepoints.begin(), m_sparse_codepoints.end());
		m_sparse_codepoints.erase(std::unique(m_sparse_codepoints.begin(), m_sparse_codepoints.end()),
		                          m_sparse_codepoints.end());
		if (mode == bake_mode::on_first_use)
		{
			validate_face();
			rebake_on_use(target, device_scale);
			return;
		}
		if (kind == sparse_face::emoji)
		{
			bake_emoji(target, pixel_height, device_scale);
			return;
		}
		bake_icons(target, pixel_height, device_scale);
	}

	void font::validate_face() const
	{
		// the same table parse the bake starts with, without rasterizing: corrupt bytes are fatal here, not per frame
		stbtt_fontinfo info{};
		if (stbtt_InitFont(&info, m_ttf_data.data(), stbtt_GetFontOffsetForIndex(m_ttf_data.data(), ttf_face_index)) == 0)
		{
			throw std::runtime_error(std::format("not a valid TrueType font: {}", m_ttf_label));
		}
		if (m_sparse_face == sparse_face::emoji && !m_sparse_codepoints.empty())
		{
			// a face without COLR + CPAL would bake a silent empty atlas
			colr_fontinfo colr_info{};
			if (colr_InitFont(&colr_info, &info) == 0)
			{
				throw std::runtime_error(std::format("not a COLR colour font: {}", m_ttf_label));
			}
		}
	}

	std::uint64_t font::next_generation()
	{
		static std::uint64_t counter = 0; // the UI thread alone mints and bakes fonts
		return ++counter;
	}

	void font::rebake_on_use(renderer& target, float device_scale)
	{
		m_generation = next_generation();
		m_bake_target = &target;
		m_pending_scale = device_scale;
		m_bake_pending = true;
	}

	void font::set_bake_observer(std::function<void(bool, double)> observer)
	{
		m_bake_observer = std::move(observer);
	}

	void font::bake_pending() const
	{
		m_bake_pending = false; // cleared first: a failed bake is not retried every frame
		const auto started = std::chrono::steady_clock::now();
		bool baked = true;
		try
		{
			rebake(*m_bake_target, m_pending_scale);
		}
		catch (const std::exception& error)
		{
			baked = false;
			if (m_atlas == nullptr)
			{
				// a first bake that fails leaves the font blank: it draws nothing and measures zero
				log::error("font first bake failed for {}, the font stays blank: {}", m_ttf_label, error.what());
			}
			else
			{
				log::warning("font re-bake failed for {}, keeping the current atlas: {}", m_ttf_label, error.what());
			}
		}
		if (m_bake_observer)
		{
			m_bake_observer(
				baked, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
		}
	}

	void font::rebake(renderer& target, float device_scale) const
	{
		m_generation = next_generation();
		m_bake_pending = false; // an immediate bake supersedes any owed one
		if (m_ttf_data.empty())
		{
			return; // no face bytes held (a font that failed to load): nothing to re-bake
		}
		if (!m_sparse_codepoints.empty())
		{
			// re-bake a sparse face with the rasterizer that built it, or it goes soft at the new density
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
		bake_if_pending();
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
		draw_icon_scaled(target, codepoint, static_cast<float>(x), static_cast<float>(y), 1.0f, icon_color);
	}

	void font::draw_icon_scaled(renderer& target, int codepoint, float x, float y, float scale,
	                            const color& icon_color)
	{
		bake_if_pending();
		const glyph* found = find_sparse(codepoint);
		if (found == nullptr || m_atlas == nullptr || found->source.width <= 0)
		{
			return; // not carried by this face: leave a gap rather than draw the wrong glyph
		}
		// placed off the shared baseline like append_glyph_run, every term riding `scale`
		const float baseline = y + m_ascent * scale;
		const float glyph_x = x + found->x_offset * scale;
		const float glyph_y = baseline + found->y_offset * scale;
		const float w = static_cast<float>(found->source.width) / m_atlas_scale * scale;
		const float h = static_cast<float>(found->source.height) / m_atlas_scale * scale;
		target.draw_tinted_scaled(*m_atlas, found->source, glyph_x, glyph_y, w, h, icon_color);
	}

	void font::draw_emoji(renderer& target, int codepoint, int x, int y, std::uint8_t alpha)
	{
		// white is the identity modulation, so the painted colours reach the screen; only alpha varies
		draw_icon(target, codepoint, x, y, color{channel_max, channel_max, channel_max, alpha});
	}

	void font::draw_emoji_scaled(renderer& target, int codepoint, float x, float y, float scale,
	                             std::uint8_t alpha)
	{
		draw_icon_scaled(target, codepoint, x, y, scale, color{channel_max, channel_max, channel_max, alpha});
	}

	void font::bake_icons(renderer& target, float pixel_height, float device_scale) const
	{
		// bake at the OUTPUT pixel height so glyphs are full-resolution; metrics are kept logical below
		const float bake_height = pixel_height * device_scale;
		const std::vector<std::uint8_t>& ttf = m_ttf_data;

		stbtt_fontinfo info{};
		if (stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), ttf_face_index)) == 0)
		{
			throw std::runtime_error(std::format("not a valid TrueType font: {}", m_ttf_label));
		}
		const float font_scale = stbtt_ScaleForPixelHeight(&info, bake_height);
		int ascent = 0, descent = 0, line_gap = 0;
		stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);

		// a grid of em-square cells with slack, in a square power of two
		const int cell = static_cast<int>(std::ceil(bake_height)) + icon_cell_padding;
		const int wanted = cell * cell * static_cast<int>(m_sparse_codepoints.size()) * icon_atlas_slack;
		int atlas_side = min_sparse_atlas_side;
		while (atlas_side * atlas_side < wanted && atlas_side < max_icon_atlas_side)
		{
			atlas_side *= 2;
		}

		std::vector<std::uint8_t> alpha(static_cast<std::size_t>(atlas_side) * atlas_side);
		std::vector<stbtt_packedchar> packed(m_sparse_codepoints.size());
		// PackFontRanges takes an explicit codepoint array; icons are scattered through the Private Use Area
		stbtt_pack_range range{};
		range.font_size = bake_height;
		std::vector<int> codepoints = m_sparse_codepoints; // stb takes a mutable array; bake_icons is const
		range.array_of_unicode_codepoints = codepoints.data();
		range.num_chars = static_cast<int>(m_sparse_codepoints.size());
		range.chardata_for_range = packed.data();

		stbtt_pack_context pack{};
		if (stbtt_PackBegin(&pack, alpha.data(), atlas_side, atlas_side, 0, icon_atlas_padding, nullptr) == 0)
		{
			throw std::runtime_error(std::format("icon atlas begin failed for {}", m_ttf_label));
		}
		const int packed_ok = stbtt_PackFontRanges(&pack, ttf.data(), ttf_face_index, &range, icon_pack_ranges);
		stbtt_PackEnd(&pack);
		if (packed_ok == 0)
		{
			throw std::runtime_error(std::format("icon atlas pack failed for {} at {}px ({} glyph(s))",
			                                     m_ttf_label, bake_height, m_sparse_codepoints.size()));
		}

		const std::vector<std::uint8_t> rgba = white_rgba_from_alpha(alpha);
		std::unique_ptr<texture> new_atlas =
			target.create_texture(rgba.data(), atlas_side, atlas_side, atlas_sampled_linear, ui_smoothing::allowed);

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
		commit_line_metrics(ascent, descent, line_gap, font_scale, device_scale);
	}

	void font::bake_emoji(renderer& target, float pixel_height, float device_scale) const
	{
		// bake at the OUTPUT pixel height: the atlas is NEAREST-sampled, so only a matching density is crisp
		const float bake_height = pixel_height * device_scale;
		const std::vector<std::uint8_t>& ttf = m_ttf_data;

		stbtt_fontinfo info{};
		if (stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), ttf_face_index)) == 0)
		{
			throw std::runtime_error(std::format("not a valid TrueType font: {}", m_ttf_label));
		}
		// a face without COLR + CPAL would bake a silent empty atlas
		colr_fontinfo colr_info{};
		if (colr_InitFont(&colr_info, &info) == 0)
		{
			throw std::runtime_error(std::format("not a COLR colour font: {}", m_ttf_label));
		}
		const float font_scale = stbtt_ScaleForPixelHeight(&info, bake_height);
		int ascent = 0, descent = 0, line_gap = 0;
		stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);

		std::vector<rasterized_glyph> glyphs(m_sparse_codepoints.size());

		for (std::size_t i = 0; i < m_sparse_codepoints.size(); ++i)
		{
			rasterized_glyph& entry = glyphs[i];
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
			// colr returns PREMULTIPLIED RGBA; every texture here is straight alpha, so un-premultiply
			constexpr std::uint32_t channel_max_u = channel_max;
			entry.rgba.resize(static_cast<std::size_t>(width) * height * rgba_bytes_per_pixel);
			for (std::size_t pixel = 0; pixel < entry.rgba.size(); pixel += rgba_bytes_per_pixel)
			{
				const std::uint32_t pixel_alpha = bitmap[pixel + alpha_channel];
				entry.rgba[pixel + alpha_channel] = static_cast<std::uint8_t>(pixel_alpha);
				for (std::size_t channel = 0; channel < colour_channels; ++channel)
				{
					const std::uint32_t value =
						pixel_alpha == 0
							? 0u
							: (bitmap[pixel + channel] * channel_max_u + pixel_alpha / 2u) / pixel_alpha;
					entry.rgba[pixel + channel] = static_cast<std::uint8_t>(std::min(value, channel_max_u));
				}
			}
			stbtt_FreeBitmap(bitmap, info.userdata);
		}

		// sized from the real glyph boxes (a COLR clip box often exceeds the em), a square power of two
		int atlas_side = min_sparse_atlas_side;
		int atlas_pixels_needed = 0;
		for (const rasterized_glyph& entry : glyphs)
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
			// shelf pack: rows left to right; the set is small and similarly sized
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

		// blit each glyph with its OWN colours - this atlas is never tinted
		std::vector<std::uint8_t> atlas_rgba(
			static_cast<std::size_t>(atlas_side) * atlas_side * rgba_bytes_per_pixel, 0);
		for (std::size_t i = 0; i < glyphs.size(); ++i)
		{
			const rasterized_glyph& entry = glyphs[i];
			for (int row = 0; row < entry.height; ++row)
			{
				const std::size_t source_row = static_cast<std::size_t>(row) * entry.width * rgba_bytes_per_pixel;
				const std::size_t dest_row =
					(static_cast<std::size_t>(placed_y[i] + row) * atlas_side + placed_x[i]) * rgba_bytes_per_pixel;
				std::copy_n(entry.rgba.begin() + static_cast<std::ptrdiff_t>(source_row),
				            static_cast<std::size_t>(entry.width) * rgba_bytes_per_pixel,
				            atlas_rgba.begin() + static_cast<std::ptrdiff_t>(dest_row));
			}
		}
		std::unique_ptr<texture> new_atlas = target.create_texture(atlas_rgba.data(), atlas_side, atlas_side,
		                                                            atlas_sampled_linear, ui_smoothing::allowed);

		// all fallible work done; commit atomically so a failed re-bake leaves the working atlas intact
		m_atlas = std::move(new_atlas);
		m_atlas_bytes = atlas_rgba.size();
		m_sparse_glyphs.assign(m_sparse_codepoints.size(), glyph{});
		for (std::size_t i = 0; i < m_sparse_codepoints.size(); ++i)
		{
			const rasterized_glyph& entry = glyphs[i];
			glyph& destination = m_sparse_glyphs[i];
			// source rect is ATLAS pixels; offsets/advance are LOGICAL (atlas value / device_scale)
			destination.source = rect{placed_x[i], placed_y[i], entry.width, entry.height};
			destination.x_offset = static_cast<float>(entry.x_offset) / device_scale;
			destination.y_offset = static_cast<float>(entry.y_offset) / device_scale;
			destination.advance = entry.advance / device_scale;
		}
		commit_line_metrics(ascent, descent, line_gap, font_scale, device_scale);
	}

	void font::bake_truetype(renderer& target, float pixel_height, float device_scale) const
	{
		// bake at the OUTPUT pixel height so glyphs are full-resolution; metrics are kept logical below
		const float bake_height = pixel_height * device_scale;
		const std::vector<std::uint8_t>& ttf = m_ttf_data; // TrueType source, kept resident for re-bakes

		stbtt_fontinfo info{};
		if (stbtt_InitFont(&info, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), ttf_face_index)) == 0)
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
		const int bake_result = stbtt_BakeFontBitmap(ttf.data(), ttf_face_index, bake_height, alpha.data(),
		                                             atlas_w, atlas_h, first_glyph, glyph_count,
		                                             baked.data());
		if (bake_result <= 0)
		{
			throw std::runtime_error(std::format("glyph atlas bake failed for {} at {}px",
			                                     m_ttf_label, bake_height));
		}

		// the solid block for rules, in the first rows the bake left unused (bake_result)
		rect solid_source{};
		if (bake_result + solid_block_side <= atlas_h)
		{
			for (int row = bake_result; row < bake_result + solid_block_side; ++row)
			{
				std::fill_n(alpha.begin() + static_cast<std::ptrdiff_t>(row) * atlas_w, solid_block_side, channel_max);
			}
			solid_source = rect{solid_block_side / 2, bake_result + solid_block_side / 2, 1, 1};
		}
		int x_left = 0, x_bottom = 0, x_right = 0, x_top = 0;
		const bool has_x = stbtt_GetCodepointBox(&info, 'x', &x_left, &x_bottom, &x_right, &x_top) != 0;

		const std::vector<std::uint8_t> rgba = white_rgba_from_alpha(alpha);
		std::unique_ptr<texture> new_atlas =
			target.create_texture(rgba.data(), atlas_w, atlas_h, atlas_sampled_linear, ui_smoothing::allowed);

		// all fallible work done; commit atomically so a failed re-bake leaves the working atlas intact
		m_atlas = std::move(new_atlas);
		m_atlas_bytes = rgba.size();
		m_solid_source = solid_source;
		for (std::unique_ptr<glyph_set>& style : m_styles)
		{
			style.reset(); // baked at the old density: the next styled draw re-bakes it
		}
		m_style_slants = {};
		m_x_height = has_x ? static_cast<float>(x_top) * font_scale / device_scale : 0.0f;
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
		commit_line_metrics(ascent, descent, line_gap, font_scale, device_scale);
	}

	float font::run_font_to_window(const renderer& target, float scale) const
	{
		const float ui = target.active_ui_scale() > 0.0f ? target.active_ui_scale() : 1.0f; // dialog scale (1 = none)
		// window px per logical FONT unit. While a UI scale is active, round the font's pixel HEIGHT to the nearest
		// half/whole window pixel and scale the whole run to match, so the rendered size is a clean value.
		float font_to_window = scale * target.logical_scale() * ui;
		if (ui != 1.0f && m_pixel_height > 0.0f)
		{
			const float natural_height = m_pixel_height * font_to_window; // the font's height in window px
			if (natural_height > 0.0f)
			{
				const float snapped_height = std::round(natural_height * 2.0f) / 2.0f; // nearest half/whole window px
				font_to_window *= snapped_height / natural_height;
			}
		}
		return font_to_window;
	}

	void font::append_glyph_run(renderer& target, std::string_view text, float x, float y, float scale,
	                            const color& text_color, const glyph_set* style, std::vector<text_quad>& out)
	{
		// Snap in the FINAL presented space (dialog push-scale included) and back-compute the logical dest, so
		// every glyph lands on a window pixel off one baseline. Inside a UI-scale scope the size also snaps.
		const float ui = target.active_ui_scale() > 0.0f ? target.active_ui_scale() : 1.0f; // dialog scale (1 = none)
		const float present = target.logical_scale();    // window px per logical px (the presentation)
		const float pivot_x = target.active_ui_pivot_x();
		const float pivot_y = target.active_ui_pivot_y();
		const float to_window = present * ui;            // window px per LOGICAL (UI) px
		const float inverse_atlas_scale = 1.0f / m_atlas_scale;

		// the text top-left in window px (the caller's logical origin through the dialog scale + presentation)
		const float origin_window_x = (pivot_x + (x - pivot_x) * ui) * present;
		const float origin_window_y = (pivot_y + (y - pivot_y) * ui) * present;
		const float font_to_window = run_font_to_window(target, scale);
		// inverse map: window -> the logical dest apply_ui_scale turns back into that exact window position
		const auto to_logical = [&](float window_position, float pivot)
		{
			return pivot + (window_position / present - pivot) / ui;
		};

		const float baseline_window = std::round(origin_window_y + m_ascent * font_to_window); // one shared baseline
		float pen_window = origin_window_x;
		for (const char character : text)
		{
			const glyph* current = find_glyph(character);
			if (current != nullptr && style != nullptr)
			{
				current = &style->glyphs[static_cast<std::size_t>(character - first_glyph)];
			}
			if (current == nullptr)
			{
				continue;
			}
			if (current->source.width > 0)
			{
				// per-glyph window position and size, then mapped back to the logical dest
				const float glyph_window_x = std::round(pen_window + current->x_offset * font_to_window);
				// not rounded per glyph: that quantised each offset separately into a staircase
				const float glyph_window_y = baseline_window + current->y_offset * font_to_window;
				const float glyph_window_w =
					std::round(static_cast<float>(current->source.width) * inverse_atlas_scale * font_to_window);
				const float glyph_window_h =
					std::round(static_cast<float>(current->source.height) * inverse_atlas_scale * font_to_window);
				const float dest_x = to_logical(glyph_window_x, pivot_x);
				const float dest_y = to_logical(glyph_window_y, pivot_y);
				const float dest_w = glyph_window_w / to_window;
				const float dest_h = glyph_window_h / to_window;
				out.push_back(text_quad{current->source, dest_x, dest_y, dest_w, dest_h, text_color});
			}
			pen_window += current->advance * font_to_window;
		}
	}

	void font::append_shadow_passes(renderer& target, std::string_view text, float x, float y, float scale,
	                                const color& shadow_color, const glyph_set* style, std::vector<text_quad>& out)
	{
		append_glyph_run(target, text, x, y + shadow_offset_pixels, scale, shadow_color, style, out);
		append_glyph_run(target, text, x + shadow_offset_pixels, y + shadow_offset_pixels, scale, shadow_color, style,
		                 out);
		append_glyph_run(target, text, x + shadow_offset_pixels, y, scale, shadow_color, style, out);
	}

	void font::draw_run(renderer& target, std::string_view text, float x, float y, float scale, const color& text_color,
	                    const color* shadow_color, bool additive, const glyph_set* style)
	{
		bake_if_pending();
		if (m_atlas == nullptr || (style != nullptr && style->atlas == nullptr))
		{
			return; // a blank font (its first bake failed) draws nothing
		}
		const texture& atlas = style != nullptr ? *style->atlas : *m_atlas;
		std::vector<text_quad>& quads = run_scratch();
		quads.clear();
		if (shadow_color != nullptr)
		{
			append_shadow_passes(target, text, x, y, scale, *shadow_color, style, quads);
		}
		append_glyph_run(target, text, x, y, scale, text_color, style, quads);
		target.draw_text_quads(atlas, quads, additive);
	}

	void font::append_pixel_run(std::string_view text, int x, int y, const color& text_color,
	                            std::vector<text_quad>& out) const
	{
		// atlas pixels per logical font unit: offsets and advances are logical, sources are atlas pixels
		const float to_pixels = m_atlas_scale;
		const float baseline = static_cast<float>(y) + std::round(m_ascent * to_pixels);
		float pen = static_cast<float>(x);
		for (const char character : text)
		{
			const glyph* current = find_glyph(character);
			if (current == nullptr)
			{
				continue;
			}
			if (current->source.width > 0)
			{
				const float glyph_x = std::round(pen + current->x_offset * to_pixels);
				const float glyph_y = std::round(baseline + current->y_offset * to_pixels);
				out.push_back(text_quad{current->source, glyph_x, glyph_y, static_cast<float>(current->source.width),
				                        static_cast<float>(current->source.height), text_color});
			}
			pen += current->advance * to_pixels;
		}
	}

	void font::draw_text_pixels(renderer& target, std::string_view text, int x, int y, const color& text_color)
	{
		bake_if_pending();
		if (m_atlas == nullptr)
		{
			return;
		}
		std::vector<text_quad>& quads = run_scratch();
		quads.clear();
		append_pixel_run(text, x, y, text_color, quads);
		target.draw_text_quads(*m_atlas, quads, false);
	}

	void font::draw_text_pixels_shadowed(renderer& target, std::string_view text, int x, int y,
	                                     const color& text_color, const color& shadow_color, int shadow_step)
	{
		bake_if_pending();
		if (m_atlas == nullptr)
		{
			return;
		}
		std::vector<text_quad>& quads = run_scratch();
		quads.clear();
		// the same three passes, in the same order, as append_shadow_passes
		append_pixel_run(text, x, y + shadow_step, shadow_color, quads);
		append_pixel_run(text, x + shadow_step, y + shadow_step, shadow_color, quads);
		append_pixel_run(text, x + shadow_step, y, shadow_color, quads);
		append_pixel_run(text, x, y, text_color, quads);
		target.draw_text_quads(*m_atlas, quads, false);
	}

	int font::line_height_pixels() const
	{
		bake_if_pending();
		return static_cast<int>(std::lround(static_cast<float>(m_line_height) * m_atlas_scale));
	}

	void font::draw_text(renderer& target, std::string_view text, int x, int y, const color& text_color)
	{
		draw_run(target, text, static_cast<float>(x), static_cast<float>(y), 1.0f, text_color, nullptr, false);
	}

	void font::draw_text_scaled(renderer& target, std::string_view text, float x, float y, float scale,
	                            const color& text_color)
	{
		draw_run(target, text, x, y, scale, text_color, nullptr, false);
	}

	void font::draw_text_scaled_additive(renderer& target, std::string_view text, float x, float y, float scale,
	                                     const color& text_color)
	{
		draw_run(target, text, x, y, scale, text_color, nullptr, true);
	}

	void font::draw_text_shadowed(renderer& target, std::string_view text, int x, int y,
	                              const color& text_color, const color& shadow_color)
	{
		draw_text_scaled_shadowed(target, text, static_cast<float>(x), static_cast<float>(y), 1.0f,
		                          text_color, shadow_color);
	}

	void font::draw_text_scaled_shadowed(renderer& target, std::string_view text, float x, float y,
	                                     float scale, const color& text_color, const color& shadow_color)
	{
		draw_run(target, text, x, y, scale, text_color, &shadow_color, false);
	}

	void font::draw_text_styled(renderer& target, std::string_view text, float x, float y, float scale,
	                            const color& text_color, const color& shadow_color, synthetic_style style)
	{
		const glyph_set* set = style_set(target, style);
		draw_run(target, text, x, y, scale, text_color, &shadow_color, false, set);
	}

	const font::glyph_set* font::style_set(renderer& target, synthetic_style style)
	{
		bake_if_pending();
		if ((!style.embolden && style.slant == 0.0f) || m_atlas == nullptr || m_ttf_data.empty() ||
		    !m_sparse_codepoints.empty())
		{
			return nullptr;
		}
		const std::size_t slot = (style.embolden ? 1u : 0u) + (style.slant != 0.0f ? 2u : 0u) - 1u;
		if (!m_style_slants[slot].has_value() || *m_style_slants[slot] != style.slant)
		{
			const auto started = std::chrono::steady_clock::now();
			try
			{
				m_styles[slot] = bake_style(target, style.embolden, style.slant);
			}
			catch (const std::exception& error)
			{
				hb::log::error("font: {} style bake failed: {} - drawing it regular", m_ttf_label, error.what());
				m_styles[slot].reset();
			}
			m_style_slants[slot] = style.slant;
			const double elapsed_ms =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
			if (elapsed_ms > costly_style_bake_ms)
			{
				hb::log::info("font: {} {}px {}{} style bake took {:.1f} ms", m_ttf_label, m_pixel_height,
				              style.embolden ? "bold" : "", style.slant != 0.0f ? "italic" : "", elapsed_ms);
			}
		}
		return m_styles[slot].get();
	}

	std::unique_ptr<font::glyph_set> font::bake_style(renderer& target, bool bold, float slant) const
	{
		stbtt_fontinfo info{};
		if (stbtt_InitFont(&info, m_ttf_data.data(), stbtt_GetFontOffsetForIndex(m_ttf_data.data(), ttf_face_index)) ==
		    0)
		{
			throw std::runtime_error("not a valid TrueType font");
		}
		const float device_scale = m_atlas_scale;
		const float outline_scale = stbtt_ScaleForPixelHeight(&info, m_pixel_height * device_scale);
		int ascent = 0, descent = 0, line_gap = 0;
		stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);
		const float pivot = static_cast<float>(ascent) * slant_pivot_share;
		const int widen = bold ? stroke_atlas() : 0;

		// every glyph rasterized from its sheared outline, then widened by `widen` px for bold
		struct cell
		{
			std::vector<std::uint8_t> alpha;
			int width = 0;
			int height = 0;
			int left = 0; // atlas px off the pen
			int top = 0;  // atlas px off the baseline, y down
			float advance = 0.0f;
		};
		std::vector<cell> cells(glyph_count);
		for (int index = 0; index < glyph_count; ++index)
		{
			cell& made = cells[static_cast<std::size_t>(index)];
			int advance = 0;
			int bearing = 0;
			stbtt_GetCodepointHMetrics(&info, first_glyph + index, &advance, &bearing);
			made.advance = static_cast<float>(advance) * outline_scale + static_cast<float>(widen);
			stbtt_vertex* vertices = nullptr;
			const int count = stbtt_GetCodepointShape(&info, first_glyph + index, &vertices);
			if (count <= 0 || vertices == nullptr)
			{
				continue;
			}
			float min_x = 0.0f;
			float max_x = 0.0f;
			float min_y = 0.0f;
			float max_y = 0.0f;
			bool first = true;
			const auto cover = [&](float point_x, float point_y)
			{
				min_x = first ? point_x : std::min(min_x, point_x);
				max_x = first ? point_x : std::max(max_x, point_x);
				min_y = first ? point_y : std::min(min_y, point_y);
				max_y = first ? point_y : std::max(max_y, point_y);
				first = false;
			};
			for (int at = 0; at < count; ++at)
			{
				stbtt_vertex& point = vertices[at];
				point.x += (point.y - pivot) * slant;
				point.cx += (point.cy - pivot) * slant;
				point.cx1 += (point.cy1 - pivot) * slant;
				cover(point.x, point.y);
				if (point.type == STBTT_vcurve || point.type == STBTT_vcubic)
				{
					cover(point.cx, point.cy);
				}
				if (point.type == STBTT_vcubic)
				{
					cover(point.cx1, point.cy1);
				}
			}
			made.left = static_cast<int>(std::floor(min_x * outline_scale));
			made.top = static_cast<int>(std::floor(-max_y * outline_scale));
			const int outline_width = static_cast<int>(std::ceil(max_x * outline_scale)) - made.left;
			made.height = static_cast<int>(std::ceil(-min_y * outline_scale)) - made.top;
			if (outline_width > 0 && made.height > 0)
			{
				std::vector<std::uint8_t> outline(static_cast<std::size_t>(outline_width) * made.height);
				stbtt__bitmap bitmap{outline_width, made.height, outline_width, outline.data()};
				stbtt_Rasterize(&bitmap, outline_flatness_pixels, vertices, count, outline_scale, outline_scale, 0.0f,
				                0.0f, made.left, made.top, 1, info.userdata);
				made.width = outline_width + widen;
				made.alpha.assign(static_cast<std::size_t>(made.width) * made.height, 0);
				for (int row = 0; row < made.height; ++row)
				{
					for (int column = 0; column < outline_width; ++column)
					{
						const std::uint8_t coverage = outline[static_cast<std::size_t>(row) * outline_width + column];
						for (int shift = 0; shift <= widen; ++shift)
						{
							std::uint8_t& texel = made.alpha[static_cast<std::size_t>(row) * made.width + column + shift];
							texel = std::max(texel, coverage);
						}
					}
				}
			}
			stbtt_FreeShape(&info, vertices);
		}

		// shelf-packed at the regular atlas's width, the solid rule block first; the height is what it takes
		const int atlas_width = base_atlas_width *
		    std::max(1, static_cast<int>(std::ceil(m_pixel_height * device_scale / base_atlas_pixel_height)));
		std::vector<std::pair<int, int>> placed(cells.size());
		int pen_x = solid_block_side + style_glyph_gutter;
		int shelf_y = 0;
		int shelf_height = solid_block_side;
		for (std::size_t index = 0; index < cells.size(); ++index)
		{
			if (cells[index].width <= 0)
			{
				continue;
			}
			if (pen_x + cells[index].width > atlas_width)
			{
				pen_x = 0;
				shelf_y += shelf_height + style_glyph_gutter;
				shelf_height = 0;
			}
			placed[index] = {pen_x, shelf_y};
			pen_x += cells[index].width + style_glyph_gutter;
			shelf_height = std::max(shelf_height, cells[index].height);
		}
		const int atlas_height = shelf_y + shelf_height;
		std::vector<std::uint8_t> alpha(static_cast<std::size_t>(atlas_width) * atlas_height, 0);
		for (int row = 0; row < solid_block_side; ++row)
		{
			std::fill_n(alpha.begin() + static_cast<std::ptrdiff_t>(row) * atlas_width, solid_block_side, channel_max);
		}
		auto made = std::make_unique<glyph_set>();
		made->solid_source = rect{solid_block_side / 2, solid_block_side / 2, 1, 1};
		for (std::size_t index = 0; index < cells.size(); ++index)
		{
			const cell& source = cells[index];
			glyph& destination = made->glyphs[index];
			destination.advance = source.advance / device_scale;
			if (source.width <= 0)
			{
				continue;
			}
			const auto [column, row] = placed[index];
			for (int line = 0; line < source.height; ++line)
			{
				std::copy_n(source.alpha.begin() + static_cast<std::ptrdiff_t>(line) * source.width, source.width,
				            alpha.begin() + static_cast<std::ptrdiff_t>(row + line) * atlas_width + column);
			}
			destination.source = rect{column, row, source.width, source.height};
			destination.x_offset = static_cast<float>(source.left) / device_scale;
			destination.y_offset = static_cast<float>(source.top) / device_scale;
		}
		const std::vector<std::uint8_t> rgba = white_rgba_from_alpha(alpha);
		made->atlas = target.create_texture(rgba.data(), atlas_width, atlas_height, atlas_sampled_linear,
		                                    ui_smoothing::allowed);
		return made;
	}

	float font::stroke_window(float font_to_window) const
	{
		return std::max(min_stroke_pixels, std::round(m_pixel_height * font_to_window * stroke_height_share));
	}

	int font::stroke_atlas() const
	{
		bake_if_pending();
		return static_cast<int>(
			std::max(min_stroke_pixels, std::round(m_pixel_height * m_atlas_scale * stroke_height_share)));
	}

	void font::draw_rule(renderer& target, rule_kind kind, float x, float y, float width, float scale,
	                     const color& rule_color, float slant)
	{
		bake_if_pending();
		if (m_atlas == nullptr || m_solid_source.width <= 0 || width <= 0.0f)
		{
			return;
		}
		// the glyph walk's own window snapping (append_glyph_run), so a rule lands on the glyphs' pixels
		const float ui = target.active_ui_scale() > 0.0f ? target.active_ui_scale() : 1.0f;
		const float present = target.logical_scale();
		const float pivot_x = target.active_ui_pivot_x();
		const float pivot_y = target.active_ui_pivot_y();
		const float to_window = present * ui;
		const float font_to_window = run_font_to_window(target, scale);
		const auto to_logical = [&](float window_position, float pivot)
		{
			return pivot + (window_position / present - pivot) / ui;
		};
		const float origin_window_x = (pivot_x + (x - pivot_x) * ui) * present;
		const float origin_window_y = (pivot_y + (y - pivot_y) * ui) * present;
		const float baseline_window = std::round(origin_window_y + m_ascent * font_to_window);
		const float thickness = stroke_window(font_to_window);
		const float top_window = kind == rule_kind::underline
		    ? baseline_window + thickness
		    : std::round(baseline_window - m_x_height * font_to_window / 2.0f - thickness / 2.0f);
		// sheared like the glyphs: the whole rule shifts by the slant at its height above the shear pivot
		const float pivot_window = baseline_window - m_ascent * font_to_window * slant_pivot_share;
		const float lean_window = std::round(slant * (pivot_window - (top_window + thickness / 2.0f)));
		const float left_window = std::round(origin_window_x) + lean_window;
		const float right_window = std::round(origin_window_x + width * to_window) + lean_window;
		target.draw_tinted_scaled(*m_atlas, m_solid_source, to_logical(left_window, pivot_x),
		                          to_logical(top_window, pivot_y), (right_window - left_window) / to_window,
		                          thickness / to_window, rule_color);
	}

	int font::measure_text_styled(std::string_view text, synthetic_style style) const
	{
		bake_if_pending();
		if (!style.embolden)
		{
			return measure_text(text);
		}
		// a bold glyph advances one baked stroke further (bake_style)
		const float widen = static_cast<float>(stroke_atlas()) / m_atlas_scale;
		const auto drawn = static_cast<float>(
			std::count_if(text.begin(), text.end(), [this](char character) { return find_glyph(character) != nullptr; }));
		return static_cast<int>(std::ceil(run_advance(text) + widen * drawn));
	}

	std::vector<std::string> font::wrap_text(std::string_view text, int max_width) const
	{
		return wrap_text_hanging(text, max_width, max_width);
	}

	std::vector<std::string> font::wrap_text_hanging(std::string_view text, int first_width,
	                                                 int continuation_width) const
	{
		// the shared algorithm (font.h), measured through this face
		return wrap_text_measured(text, first_width, continuation_width,
		                          [this](std::string_view candidate) { return measure_text(candidate); });
	}

	float font::run_advance(std::string_view text) const
	{
		float width = 0.0f;
		for (const char character : text)
		{
			if (const glyph* current = find_glyph(character))
			{
				width += current->advance;
			}
		}
		return width;
	}

	int font::measure_text(std::string_view text) const
	{
		return static_cast<int>(std::ceil(run_advance(text)));
	}

	int font::measure_text_drawn(const renderer& target, std::string_view text) const
	{
		const float ui = target.active_ui_scale() > 0.0f ? target.active_ui_scale() : 1.0f;
		const float to_window = target.logical_scale() * ui; // window px per logical (UI) px
		if (to_window <= 0.0f)
		{
			return measure_text(text);
		}
		return static_cast<int>(std::ceil(run_advance(text) * run_font_to_window(target, 1.0f) / to_window));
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
