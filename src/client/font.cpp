#include "font.h"

#include "asset_archives.h"

#include "shared/game/pak.h"
#include "shared/util/log.h"

#include <stb/stb_image.h>
#include <stb/stb_truetype.h>

#include <algorithm>
#include <cmath>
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

void font::rebake(renderer& target, float device_scale)
{
	if (m_ttf_data.empty())
	{
		return; // sprite font: fixed-resolution art, magnifies with the world - nothing to re-bake
	}
	bake_truetype(target, m_pixel_height, device_scale);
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

font::font(renderer& target, const std::filesystem::path& pak_path, std::size_t sprite_index,
           int first_char, std::span<const std::uint8_t> advances, int default_advance)
{
	const hb::shared::pak::pak_file pak = hb::shared::pak::load(pak_path);
	if (sprite_index >= pak.sprites.size())
	{
		throw std::runtime_error(std::format("sprite font: {} has no sprite {}", pak_path.string(),
		                                     sprite_index));
	}
	const hb::shared::pak::sprite& bank = pak.sprites[sprite_index];

	int width = 0, height = 0, channels = 0;
	stbi_uc* decoded = stbi_load_from_memory(bank.image_data.data(),
	                                         static_cast<int>(bank.image_data.size()), &width,
	                                         &height, &channels, 4);
	if (decoded == nullptr)
	{
		throw std::runtime_error(std::format("sprite font: sheet decode failed for {}[{}]: {}",
		                                     pak_path.string(), sprite_index, stbi_failure_reason()));
	}
	init_sprite_font(target, decoded, width, height, bank.frames, first_char, advances, default_advance,
	                 pak_path.filename().string());
	stbi_image_free(decoded);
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
                            std::span<const hb::shared::pak::sprite_frame> frames, int first_char,
                            std::span<const std::uint8_t> advances, int default_advance,
                            std::string_view source_label)
{
	m_atlas = target.create_texture(rgba, width, height);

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
		const hb::shared::pak::sprite_frame& frame = frames[i];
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
			const float glyph_window_y = baseline_window + std::round(current->y_offset * font_to_window);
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
