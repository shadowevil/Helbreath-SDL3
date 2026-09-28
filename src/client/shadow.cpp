#include "shadow.h"

#include "asset_archives.h"
#include "object_shadow_table.h"
#include "renderer.h"

#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace hb::client
{
	namespace
	{

		// A row counts as ground CONTACT at or above this alpha - a solid midpoint so anti-aliased fringe
		// cannot move the contact line. The object/body paks bake the per-sheet colorkey to alpha 0 with solid
		// interiors at 255, so any sensible midpoint separates clear from solid.
		constexpr std::uint8_t contact_alpha_threshold = 128;

		// A source pixel JOINS the silhouette above this alpha, contributing its actual alpha as coverage, so
		// anti-aliased edges and thin branches cast proportional part-shadows instead of being cut at a hard
		// midpoint (16 matches the item hitmask's opacity threshold).
		constexpr std::uint8_t silhouette_min_alpha = 16;

		// Shadow darkness. The original darkened the ground to ~1/4 (`(dst & mask) >> 2`). Compositing pure black
		// at alpha a over the ground yields dst * (1 - a/255); a = 191 (darkness 0.75) gives dst * 0.252 - the
		// 1999 value. We sample EVERY source row (the build loops step by 1) and max-combine collisions into one
		// shadow row, so a solid shadow results, not the original's dashed every-third-row.
		constexpr int shadow_darkness_alpha = static_cast<int>(shadow_darkness * 255.0f);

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

	bool shadow_caster::load(const asset_archives& archives, std::string_view prefix)
	{
		const std::vector<loaded_sprite> sprites = archives.load_group(prefix);
		if (sprites.empty())
		{
			log::error("shadow caster: group '{}' is empty or absent", std::string(prefix));
			m_sheets.clear();
			return false;
		}
		m_sheets.clear();
		m_sheets.reserve(sprites.size());
		for (const loaded_sprite& source : sprites)
		{
			alpha_sheet sheet;
			sheet.frames = source.frames;
			sheet.width = source.width;
			sheet.height = source.height;
			// the archive already handed back RGBA8 pixels; keep only the alpha channel (a gap slot is empty)
			const std::size_t pixels = static_cast<std::size_t>(source.width) * source.height;
			sheet.alpha.resize(pixels);
			for (std::size_t i = 0; i < pixels; ++i)
			{
				sheet.alpha[i] = source.rgba[i * 4 + 3];
			}
			m_sheets.push_back(std::move(sheet));
		}
		log::info("shadow caster: loaded {} sheet(s) from {}", m_sheets.size(), std::string(prefix));
		return true;
	}

	shadow_caster::baked_shadow* shadow_caster::build(renderer& target, std::size_t sheet_index,
	                                                  std::size_t frame_index)
	{
		const alpha_sheet& sheet = m_sheets[sheet_index];
		const hb::shared::sprite_sheet::sprite_frame& frame = sheet.frames[frame_index];
		const int fw = frame.width;
		const int fh = frame.height;
		if (fw <= 0 || fh <= 0)
		{
			return nullptr;
		}

		// The projection hinges on the CONTACT row - the row where the caster meets the ground. That is NOT
		// the frame's lowest opaque row: wide canopies and props droop below their trunk's contact at the
		// frame edges, and hinging on that droop slid the whole shadow off its base (the "base is off" bug).
		// The contact is where the art meets the caster's OWN TILE, so scan only the anchor column band:
		// objects anchor at their tile's LEFT edge (band = the tile's width right of the anchor column),
		// entities at their foot center (band straddles it). Measured over every casting sprite, this keeps
		// all slim props and bodies byte-identical and lifts only the drooping canopies onto their trunks.
		const int foot_col = -frame.pivot_x; // the column the anchor sits on, in frame space
		const int band_lo = m_anchor == shadow_anchor::tile_left
		                        ? foot_col
		                        : foot_col - hb::shared::game::tile_pixels / 2;
		const auto lowest_contact_row = [&](int col_lo, int col_hi) -> int
		{
			col_lo = std::max(col_lo, 0);
			col_hi = std::min(col_hi, fw);
			for (int iy = fh - 1; iy >= 0; --iy)
			{
				const std::uint8_t* row =
					sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
				for (int ix = col_lo; ix < col_hi; ++ix)
				{
					if (row[ix] >= contact_alpha_threshold)
					{
						return iy;
					}
				}
			}
			return -1;
		};
		int contact_row = lowest_contact_row(band_lo, band_lo + hb::shared::game::tile_pixels);
		if (contact_row < 0)
		{
			// the anchor band misses all opaque art (odd pivot / off-tile art) - fall back to the whole frame
			contact_row = lowest_contact_row(0, fw);
		}
		if (contact_row < 0)
		{
			return nullptr; // fully transparent frame
		}

		// Collapse the silhouette into the CANONICAL band: a pixel at HEIGHT h above the contact row lands
		// h * shadow_canonical_squash rows above it, same column - NO light direction here; draw() lays the
		// band along the live shadow_projection. The contact row itself has zero offset, so the band's base
		// edge is the caster's contact line; pixels BELOW the contact (canopy droop, the feet's own bottom
		// edge) are already ON the ground where drawn, so they keep their natural position - continuous at
		// the hinge, and their shadow tucks under the art instead of dragging the hinge off the base.
		const auto project_x = [&](int ix, int) { return frame.pivot_x + ix; };
		const auto project_y = [&](int, int iy)
		{
			const int height = contact_row - iy;
			if (height <= 0) return frame.pivot_y + iy; // at/below the contact: stays where drawn
			return frame.pivot_y + contact_row
			    - static_cast<int>(std::lround(height * shadow_canonical_squash));
		};

		// pass 0: the projected silhouette's bounding box.
		int min_ox = std::numeric_limits<int>::max();
		int min_oy = std::numeric_limits<int>::max();
		int max_ox = std::numeric_limits<int>::min();
		int max_oy = std::numeric_limits<int>::min();
		for (int iy = 0; iy < fh; ++iy)
		{
			const std::uint8_t* row =
				sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
			for (int ix = 0; ix < fw; ++ix)
			{
				if (row[ix] < silhouette_min_alpha)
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

		// pass 1: rasterize the coverage. Overlapping projections keep the strongest sample; a pixel's own
		// alpha IS its coverage, so anti-aliased edges cast part-shadows.
		std::vector<std::uint8_t> coverage(static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h), 0);
		for (int iy = 0; iy < fh; ++iy)
		{
			const std::uint8_t* row =
				sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
			for (int ix = 0; ix < fw; ++ix)
			{
				if (row[ix] < silhouette_min_alpha)
				{
					continue;
				}
				const int ox = project_x(ix, iy) - origin_ox;
				const int oy = project_y(ix, iy) - origin_oy;
				std::uint8_t& cell = coverage[static_cast<std::size_t>(oy) * img_w + ox];
				cell = std::max(cell, row[ix]);
			}
		}

		// pass 2: per-row contact-hardening blur, then bake to a black RGBA sprite. The CONTACT line (and
		// anything below it - droop, the feet's bottom edge) keeps radius 0; the radius ramps up to `blur`
		// at the far tip (least oy).
		std::vector<std::uint8_t> rgba(static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h) * 4, 0);
		const int contact_oy = frame.pivot_y + contact_row;               // the ground line, in anchor space
		const double span = static_cast<double>(contact_oy - min_oy);     // contact-to-tip distance, in rows
		for (int r = 0; r < img_h; ++r)
		{
			int radius = 0;
			if (blur > 0 && span > 0.0)
			{
				const int oy = origin_oy + r;
				const double from_base = static_cast<double>(contact_oy - oy) / span; // 0 at contact, 1 at tip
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
		std::vector<hb::shared::sprite_sheet::sprite_frame> shadow_frames;
		shadow_frames.push_back(hb::shared::sprite_sheet::sprite_frame{
			0, 0, static_cast<std::uint16_t>(img_w), static_cast<std::uint16_t>(img_h),
			static_cast<std::int16_t>(origin_ox), static_cast<std::int16_t>(origin_oy)});
		baked_shadow baked;
		baked.image = sprite("shadow", std::move(tex), std::move(shadow_frames));
		// the contact line in image rows: rows above it are the band, rows below on-the-ground content
		baked.contact_image_row = std::clamp(frame.pivot_y + contact_row - origin_oy, 0, img_h);
		auto inserted = m_cache.insert_or_assign(cache_key(sheet_index, frame_index), std::move(baked));
		return &inserted.first->second;
	}

	void shadow_caster::draw(renderer& target, shadow_mode mode, std::size_t sheet, std::size_t frame, int sx,
	                         int sy, const shadow_projection& projection)
	{
		if (mode == shadow_mode::off || projection.strength <= 0.0f || sheet >= m_sheets.size() ||
		    frame >= m_sheets[sheet].frames.size())
		{
			return;
		}

		if (mode != m_cache_mode)
		{
			m_cache.clear(); // a mode change invalidates every built band; rebuild lazily for the new mode
			m_cache_mode = mode;
		}

		const std::uint64_t key = cache_key(sheet, frame);
		const auto found = m_cache.find(key);
		baked_shadow* baked = nullptr;
		if (found != m_cache.end())
		{
			baked = &found->second;
		}
		else
		{
			baked = build(target, sheet, frame);
			if (baked == nullptr)
			{
				// memoize an empty bake so a blank frame is not reprojected on every draw (draw is a no-op)
				baked = &m_cache.insert_or_assign(key, baked_shadow{}).first->second;
			}
		}
		if (baked->image.is_empty())
		{
			return;
		}

		const hb::shared::sprite_sheet::sprite_frame band = baked->image.get_frame(0);
		const int image_w = band.width;
		const int image_h = band.height;
		const int origin_x = sx + band.pivot_x; // image pixel (0, 0) in screen space
		const int origin_y = sy + band.pivot_y;
		const int contact_row = baked->contact_image_row;
		const std::uint8_t alpha =
			static_cast<std::uint8_t>(std::lround(std::clamp(projection.strength, 0.0f, 1.0f) * 255.0f));
		const color tint{255, 255, 255, alpha};
		if (contact_row > 0)
		{
			// Lay the band onto the ground: the contact edge stays pinned at the caster's base, the tip edge
			// is displaced along the projection by the caster height the band's top row represents. The
			// quad's linear interpolation reproduces the affine projection exactly (position at height h =
			// contact + projection * h), so ANY light direction/length re-uses this one cached texture.
			const float base_y = static_cast<float>(origin_y + contact_row);
			const float tip_height = static_cast<float>(contact_row) / shadow_canonical_squash;
			const float tip_dx = projection.x_per_height * tip_height;
			const float tip_dy = projection.y_per_height * tip_height;
			const float left = static_cast<float>(origin_x);
			const float right = static_cast<float>(origin_x + image_w);
			const float corner_xs[4] = {left + tip_dx, right + tip_dx, right, left};
			const float corner_ys[4] = {base_y + tip_dy, base_y + tip_dy, base_y, base_y};
			baked->image.draw_region_quad(target, 0, rect{0, 0, image_w, contact_row}, corner_xs, corner_ys,
			                              tint);
		}
		if (contact_row < image_h)
		{
			// on-the-ground content below the contact line draws 1:1 at its natural position
			baked->image.draw_region_tinted(target, 0, rect{0, contact_row, image_w, image_h - contact_row},
			                                origin_x, origin_y + contact_row, tint);
		}
	}

	sprite* shadow_caster::build_silhouette(renderer& target, std::size_t sheet_index, std::size_t frame_index)
	{
		const alpha_sheet& sheet = m_sheets[sheet_index];
		const hb::shared::sprite_sheet::sprite_frame& frame = sheet.frames[frame_index];
		const int fw = frame.width;
		const int fh = frame.height;
		if (fw <= 0 || fh <= 0)
		{
			return nullptr;
		}
		// White pixels carrying the frame's OWN alpha. Nothing is collapsed, sheared or squashed here - this
		// is the sprite's footprint, so it lands exactly where the sprite lands. White because the tint at
		// draw time decides what the footprint MEANS, and a multiply can darken white to anything.
		std::vector<std::uint8_t> rgba(static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh) * 4, 0);
		bool any_opaque = false;
		for (int iy = 0; iy < fh; ++iy)
		{
			const std::uint8_t* row =
				sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
			for (int ix = 0; ix < fw; ++ix)
			{
				const std::size_t i = (static_cast<std::size_t>(iy) * static_cast<std::size_t>(fw)
				                       + static_cast<std::size_t>(ix))
				                      * 4;
				rgba[i + 0] = 255;
				rgba[i + 1] = 255;
				rgba[i + 2] = 255;
				rgba[i + 3] = row[ix];
				any_opaque = any_opaque || row[ix] != 0;
			}
		}
		if (!any_opaque)
		{
			return nullptr;
		}
		// the SOURCE frame's pivot, unchanged - that is what makes drawing at the sprite's own (sx, sy) put
		// the silhouette over the sprite rather than near it
		std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
		frames.push_back(hb::shared::sprite_sheet::sprite_frame{0, 0, static_cast<std::uint16_t>(fw),
		                                                        static_cast<std::uint16_t>(fh), frame.pivot_x,
		                                                        frame.pivot_y});
		sprite image("silhouette", target.create_texture(rgba.data(), fw, fh), std::move(frames));
		return &m_silhouettes.insert_or_assign(cache_key(sheet_index, frame_index), std::move(image))
		            .first->second;
	}

	void shadow_caster::draw_silhouette(renderer& target, std::size_t sheet, std::size_t frame, int sx, int sy,
	                                    const color& tint, tint_blend blend)
	{
		if (sheet >= m_sheets.size() || frame >= m_sheets[sheet].frames.size())
		{
			return;
		}
		const std::uint64_t key = cache_key(sheet, frame);
		const auto found = m_silhouettes.find(key);
		sprite* image = nullptr;
		if (found != m_silhouettes.end())
		{
			image = &found->second;
		}
		else
		{
			image = build_silhouette(target, sheet, frame);
			if (image == nullptr)
			{
				// memoize the empty result so a blank frame is not rescanned on every draw
				image = &m_silhouettes.insert_or_assign(key, sprite{}).first->second;
			}
		}
		if (image->is_empty())
		{
			return;
		}
		const hb::shared::sprite_sheet::sprite_frame shape = image->get_frame(0);
		image->draw_region_tinted(target, 0, rect{0, 0, shape.width, shape.height}, sx + shape.pivot_x,
		                          sy + shape.pivot_y, tint, blend);
	}

#ifdef DEF_CLAUDE_TESTING
	bool shadow_caster::set_pivots(std::size_t sheet_index,
	                               const std::vector<hb::shared::sprite_sheet::sprite_frame>& source)
	{
		if (sheet_index >= m_sheets.size())
		{
			return false;
		}
		alpha_sheet& sheet = m_sheets[sheet_index];
		if (sheet.frames.size() != source.size())
		{
			return false;
		}
		for (std::size_t i = 0; i < sheet.frames.size(); ++i)
		{
			sheet.frames[i].pivot_x = source[i].pivot_x;
			sheet.frames[i].pivot_y = source[i].pivot_y;
		}
		// Both caches key on (sheet << 32) | frame, so this sheet's entries are exactly the ones whose high
		// word matches. They rebuild lazily on the next draw of each affected frame.
		const auto owned_by_sheet = [sheet_index](const auto& item)
		{
			return static_cast<std::size_t>(item.first >> 32) == sheet_index;
		};
		std::erase_if(m_cache, owned_by_sheet);
		std::erase_if(m_silhouettes, owned_by_sheet);
		return true;
	}
#endif

} // namespace hb::client
