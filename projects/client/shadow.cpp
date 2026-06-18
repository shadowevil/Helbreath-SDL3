#include "shadow.h"

#include "object_shadow_table.h"
#include "renderer.h"

#include "shared/util/log.h"

#include <stb/stb_image.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace hb::client
{
namespace
{

// A source pixel counts as silhouette at or above this alpha. The object/body paks bake the per-sheet
// colorkey to alpha 0 with solid interiors at 255, so any sensible midpoint separates clear from solid.
constexpr std::uint8_t silhouette_alpha_threshold = 128;

// Shadow darkness. The original darkened the ground to ~1/4 (`(dst & mask) >> 2`). Compositing pure black
// at alpha a over the ground yields dst * (1 - a/255); a = 191 (darkness 0.75) gives dst * 0.252 - the
// 1999 value. The geometry (shear / squash / skew) and darkness live in default_shadow_params (shadow.h);
// see that struct for the meaning of each. We sample EVERY source row (the build loops step by 1) and OR
// collisions into one shadow row, so a solid shadow results, not the original's dashed every-third-row.
constexpr int shadow_darkness_alpha = static_cast<int>(default_shadow_params.darkness * 255.0f);

// Maximum TIP blur radius (in shadow pixels) per mode. crisp = 0 (hard edges throughout). The radius
// ramps from 0 at the base (the contact point stays sharp) to this maximum at the far tip.
constexpr int crisp_tip_blur = 0;
constexpr int crisp_soft_tip_blur = 2;
constexpr int soft_tip_blur = 5;

[[nodiscard]] int tip_blur_for(shadow_mode mode)
{
	switch (mode)
	{
	case shadow_mode::crisp: return crisp_tip_blur;
	case shadow_mode::crisp_soft: return crisp_soft_tip_blur;
	case shadow_mode::soft: return soft_tip_blur;
	case shadow_mode::off: return 0;
	default: return 0;
	}
}

[[nodiscard]] std::uint64_t cache_key(std::size_t sheet, std::size_t frame)
{
	return (static_cast<std::uint64_t>(sheet) << 32) | static_cast<std::uint32_t>(frame);
}

} // namespace

bool object_casts_shadow(std::uint16_t display_id)
{
	if (display_id >= object_shadow_table_size)
	{
		return true; // an id past the generated table (registry grew) - cast by default, then regenerate
	}
	return object_casts_shadow_table[display_id];
}

bool shadow_caster::load(const std::filesystem::path& pak_path)
{
	try
	{
		const hb::shared::pak::pak_file pak = hb::shared::pak::load(pak_path);
		m_sheets.clear();
		m_sheets.reserve(pak.sprites.size());
		for (const hb::shared::pak::sprite& source : pak.sprites)
		{
			alpha_sheet sheet;
			sheet.frames = source.frames;

			int width = 0;
			int height = 0;
			int channels = 0;
			stbi_uc* pixels = stbi_load_from_memory(source.image_data.data(),
			                                        static_cast<int>(source.image_data.size()), &width,
			                                        &height, &channels, 4);
			if (pixels == nullptr)
			{
				log::error("shadow caster: image decode failed for {}: {}", pak_path.string(),
				           stbi_failure_reason());
				m_sheets.clear();
				return false;
			}
			sheet.width = width;
			sheet.height = height;
			sheet.alpha.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
			for (std::size_t i = 0; i < sheet.alpha.size(); ++i)
			{
				sheet.alpha[i] = pixels[i * 4 + 3]; // keep only the alpha channel; the rest is discarded
			}
			stbi_image_free(pixels);
			m_sheets.push_back(std::move(sheet));
		}
		log::info("shadow caster: loaded {} sheet(s) from {}", m_sheets.size(), pak_path.stem().string());
		return true;
	}
	catch (const std::exception& error)
	{
		log::error("shadow caster: failed to load {}: {}", pak_path.string(), error.what());
		m_sheets.clear();
		return false;
	}
}

sprite* shadow_caster::build(renderer& target, std::size_t sheet_index, std::size_t frame_index)
{
	const alpha_sheet& sheet = m_sheets[sheet_index];
	const hb::shared::pak::sprite_frame& frame = sheet.frames[frame_index];
	const int fw = frame.width;
	const int fh = frame.height;
	if (fw <= 0 || fh <= 0)
	{
		return nullptr;
	}

	// The shadow's base must sit at the object's VISIBLE bottom (its contact line), not at the frame's
	// bottom row: many object frames carry transparent padding below the art, and anchoring to the frame
	// height drops the shadow below the art - the "floaty" look review flagged. So find the lowest OPAQUE
	// row and cascade up-left from there.
	int base_row = -1;
	for (int iy = fh - 1; iy >= 0; --iy)
	{
		const std::uint8_t* row =
			sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
		bool any_opaque = false;
		for (int ix = 0; ix < fw; ++ix)
		{
			if (row[ix] >= silhouette_alpha_threshold)
			{
				any_opaque = true;
				break;
			}
		}
		if (any_opaque)
		{
			base_row = iy;
			break;
		}
	}
	if (base_row < 0)
	{
		return nullptr; // fully transparent frame
	}

	// Project a source pixel (ix, iy) relative to the draw anchor onto the ground. Per pixel of HEIGHT
	// above the contact line it leans LEFT by `shear` and UP by `squash` (the lay-down toward the light,
	// along the iso depth axis: ~2:1, so shear ~ 2*squash). Independently, a pixel's horizontal distance
	// from the foot column tilts it by `skew`, so the CONTACT LINE follows the iso ground's diagonal
	// instead of a flat horizontal bottom (~0.5 for a 2:1 ground). The base row (height 0, at the foot
	// column) has zero offset, so the shadow stays joined to the object's foot.
	const double shear = default_shadow_params.shear;
	const double squash = default_shadow_params.squash;
	const double skew = default_shadow_params.skew;
	const int foot_col = -frame.pivot_x; // the column the anchor (foot) sits on, in frame space
	const auto project_x = [&](int ix, int iy)
	{ return frame.pivot_x + ix - static_cast<int>(std::lround((base_row - iy) * shear)); };
	const auto project_y = [&](int ix, int iy)
	{
		return frame.pivot_y + base_row - static_cast<int>(std::lround((base_row - iy) * squash))
		    + static_cast<int>(std::lround((ix - foot_col) * skew));
	};

	// pass 0: the projected silhouette's bounding box.
	int min_ox = std::numeric_limits<int>::max();
	int min_oy = std::numeric_limits<int>::max();
	int max_ox = std::numeric_limits<int>::min();
	int max_oy = std::numeric_limits<int>::min();
	for (int iy = 0; iy <= base_row; ++iy)
	{
		const std::uint8_t* row =
			sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
		for (int ix = 0; ix < fw; ++ix)
		{
			if (row[ix] < silhouette_alpha_threshold)
			{
				continue;
			}
			const int ox = project_x(ix, iy);
			const int oy = project_y(ix, iy);
			min_ox = std::min(min_ox, ox);
			max_ox = std::max(max_ox, ox);
			min_oy = std::min(min_oy, oy);
			max_oy = std::max(max_oy, oy);
		}
	}
	if (min_ox > max_ox) // no opaque pixels in this frame
	{
		return nullptr;
	}

	// Pad by the blur radius so the feathered tip has room to spread beyond the crisp silhouette.
	const int blur = tip_blur_for(m_cache_mode);
	const int silhouette_w = max_ox - min_ox + 1;
	const int silhouette_h = max_oy - min_oy + 1;
	const int img_w = silhouette_w + blur * 2;
	const int img_h = silhouette_h + blur * 2;
	const int origin_ox = min_ox - blur; // projected coord that image pixel (0, 0) represents
	const int origin_oy = min_oy - blur;

	// pass 1: rasterize the crisp coverage (0 / 255).
	std::vector<std::uint8_t> coverage(static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h), 0);
	for (int iy = 0; iy <= base_row; ++iy)
	{
		const std::uint8_t* row =
			sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
		for (int ix = 0; ix < fw; ++ix)
		{
			if (row[ix] < silhouette_alpha_threshold)
			{
				continue;
			}
			const int ox = project_x(ix, iy) - origin_ox;
			const int oy = project_y(ix, iy) - origin_oy;
			coverage[static_cast<std::size_t>(oy) * img_w + ox] = 255;
		}
	}

	// pass 2: per-row contact-hardening blur, then bake to a black RGBA sprite. The base (the greatest
	// projected oy = the feet) keeps radius 0; the radius ramps up to `blur` at the tip (least oy).
	std::vector<std::uint8_t> rgba(static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h) * 4, 0);
	const double span = static_cast<double>(silhouette_h - 1); // base-to-tip distance, in rows
	for (int r = 0; r < img_h; ++r)
	{
		int radius = 0;
		if (blur > 0 && span > 0.0)
		{
			const int oy = origin_oy + r;
			const double from_base = static_cast<double>(max_oy - oy) / span; // 0 at base, 1 at tip
			radius = static_cast<int>(std::lround(static_cast<double>(blur) * std::clamp(from_base, 0.0, 1.0)));
		}
		for (int c = 0; c < img_w; ++c)
		{
			int cov = coverage[static_cast<std::size_t>(r) * img_w + c];
			if (radius > 0)
			{
				int sum = 0;
				int count = 0;
				for (int dy = -radius; dy <= radius; ++dy)
				{
					const int rr = r + dy;
					if (rr < 0 || rr >= img_h)
					{
						continue;
					}
					for (int dx = -radius; dx <= radius; ++dx)
					{
						const int cc = c + dx;
						if (cc < 0 || cc >= img_w)
						{
							continue;
						}
						sum += coverage[static_cast<std::size_t>(rr) * img_w + cc];
						++count;
					}
				}
				cov = count > 0 ? sum / count : cov;
			}
			// pure black; the coverage becomes alpha scaled by the shadow darkness
			rgba[(static_cast<std::size_t>(r) * img_w + c) * 4 + 3] =
				static_cast<std::uint8_t>(cov * shadow_darkness_alpha / 255);
		}
	}

	std::unique_ptr<texture> tex = target.create_texture(rgba.data(), img_w, img_h);
	std::vector<hb::shared::pak::sprite_frame> shadow_frames;
	shadow_frames.push_back(hb::shared::pak::sprite_frame{
		0, 0, static_cast<std::uint16_t>(img_w), static_cast<std::uint16_t>(img_h),
		static_cast<std::int16_t>(origin_ox), static_cast<std::int16_t>(origin_oy)});
	auto inserted = m_cache.insert_or_assign(cache_key(sheet_index, frame_index),
	                                         sprite("shadow", std::move(tex), std::move(shadow_frames)));
	return &inserted.first->second;
}

void shadow_caster::draw(renderer& target, shadow_mode mode, std::size_t sheet, std::size_t frame, int sx,
                         int sy)
{
	if (mode == shadow_mode::off || sheet >= m_sheets.size() || frame >= m_sheets[sheet].frames.size())
	{
		return;
	}

	if (mode != m_cache_mode)
	{
		m_cache.clear(); // a mode change invalidates every built shadow; rebuild lazily for the new mode
		m_cache_mode = mode;
	}

	const std::uint64_t key = cache_key(sheet, frame);
	const auto found = m_cache.find(key);
	sprite* shadow = nullptr;
	if (found != m_cache.end())
	{
		shadow = &found->second;
	}
	else
	{
		shadow = build(target, sheet, frame);
		if (shadow == nullptr)
		{
			// memoize an empty sprite so a blank frame is not reprojected on every draw (draw is a no-op)
			shadow = &m_cache.insert_or_assign(key, sprite{}).first->second;
		}
	}
	shadow->draw(target, 0, sx, sy);
}

} // namespace hb::client
