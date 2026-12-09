#include "shadow.h"

#include "asset_archives.h"
#include "renderer.h"

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
	int shadow_caster::tip_blur_for(shadow_mode mode)
	{
		switch (mode)
		{
		case shadow_mode::crisp:
			return crisp_tip_blur;
		case shadow_mode::crisp_soft:
			return crisp_soft_tip_blur;
		case shadow_mode::soft:
			return soft_tip_blur;
		case shadow_mode::off:
			return crisp_tip_blur;
		default:
			return crisp_tip_blur;
		}
	}

	std::uint64_t shadow_caster::cache_key(std::size_t sheet, std::size_t frame)
	{
		return (static_cast<std::uint64_t>(sheet) << cache_key_sheet_shift) | static_cast<std::uint32_t>(frame);
	}

	shadow_caster::band_key shadow_caster::band_key_of(std::size_t sheet, std::size_t frame,
	                                                   const shadow_bake_knobs& knobs)
	{
		return band_key{cache_key(sheet, frame), knobs.contact_row.value_or(unset_knob_row),
		                knobs.crop_top.value_or(unset_knob_row)};
	}

	std::size_t shadow_caster::band_key_hash::operator()(const band_key& key) const
	{
		// the cell's hash mixed with the two knob rows
		constexpr int knob_shift = 16;
		const std::uint64_t knobs = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(key.contact_row))
		                             << knob_shift) ^ static_cast<std::uint32_t>(key.crop_top);
		return std::hash<std::uint64_t>{}(key.cell) ^ std::hash<std::uint64_t>{}(knobs);
	}

	bool shadow_caster::load(const asset_archives& archives, std::string_view prefix)
	{
		return load_decoded(archives.load_group(prefix), prefix);
	}

	bool shadow_caster::load_decoded(const std::vector<loaded_sprite>& sprites, std::string_view prefix)
	{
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
			// keep only the RGBA8 sheet's alpha channel (a gap slot is empty)
			const std::size_t pixels = static_cast<std::size_t>(source.width) * source.height;
			sheet.alpha.resize(pixels);
			for (std::size_t i = 0; i < pixels; ++i)
			{
				sheet.alpha[i] = source.rgba[i * rgba_bytes_per_pixel + rgba_alpha_offset];
			}
			m_sheets.push_back(std::move(sheet));
		}
		log::info("shadow caster: loaded {} sheet(s) from {}", m_sheets.size(), std::string(prefix));
		return true;
	}

	std::uint8_t shadow_caster::alpha_at(std::size_t sheet, std::size_t frame, int frame_x, int frame_y) const
	{
		if (sheet >= m_sheets.size() || frame >= m_sheets[sheet].frames.size())
		{
			return 0;
		}
		const alpha_sheet& source = m_sheets[sheet];
		const hb::shared::sprite_sheet::sprite_frame& cell = source.frames[frame];
		if (frame_x < 0 || frame_y < 0 || frame_x >= cell.width || frame_y >= cell.height)
		{
			return 0;
		}
		const int sheet_x = cell.x + frame_x;
		const int sheet_y = cell.y + frame_y;
		if (sheet_x >= source.width || sheet_y >= source.height)
		{
			return 0; // a frame record reaching past its own sheet
		}
		return source.alpha[static_cast<std::size_t>(sheet_y) * source.width + sheet_x];
	}

	const hb::shared::sprite_sheet::sprite_frame* shadow_caster::frame_at(std::size_t sheet, std::size_t frame) const
	{
		if (sheet >= m_sheets.size() || frame >= m_sheets[sheet].frames.size())
		{
			return nullptr;
		}
		return &m_sheets[sheet].frames[frame];
	}

	int shadow_caster::anchor_band_left(const hb::shared::sprite_sheet::sprite_frame& frame) const
	{
		const int foot_col = -frame.pivot_x; // the column the anchor sits on, in frame space
		return m_anchor == shadow_anchor::tile_left ? foot_col : foot_col - hb::shared::game::tile_pixels / 2;
	}

	int shadow_caster::lowest_contact_row(const alpha_sheet& sheet, const hb::shared::sprite_sheet::sprite_frame& frame,
	                                      int col_lo, int col_hi)
	{
		col_lo = std::max(col_lo, 0);
		col_hi = std::min(col_hi, static_cast<int>(frame.width));
		for (int iy = frame.height - 1; iy >= 0; --iy)
		{
			const std::uint8_t* row = sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
			for (int ix = col_lo; ix < col_hi; ++ix)
			{
				if (row[ix] >= contact_alpha_threshold)
				{
					return iy;
				}
			}
		}
		return -1;
	}

	int shadow_caster::detected_contact_row(const alpha_sheet& sheet,
	                                        const hb::shared::sprite_sheet::sprite_frame& frame) const
	{
		// The CONTACT row is where the art meets its OWN tile, not the lowest opaque row: hinging on a
		// canopy's droop slid the shadow off its base. So only the anchor column band is scanned.
		const int band_lo = anchor_band_left(frame);
		const int in_band = lowest_contact_row(sheet, frame, band_lo, band_lo + hb::shared::game::tile_pixels);
		// the anchor band misses all opaque art (odd pivot / off-tile art) - fall back to the whole frame
		return in_band >= 0 ? in_band : lowest_contact_row(sheet, frame, 0, frame.width);
	}

	int shadow_caster::standing_contact_top(const alpha_sheet& sheet, const hb::shared::sprite_sheet::sprite_frame& frame,
	                                        int contact_row)
	{
		int left = frame.width;
		int right = -1;
		int top = contact_row;
		for (int iy = 0; iy <= contact_row; ++iy)
		{
			for (int ix = 0; ix < frame.width; ++ix)
			{
				if (sheet.alpha[static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x + ix] >= contact_alpha_threshold)
				{
					left = std::min(left, ix);
					right = std::max(right, ix);
					top = std::min(top, iy);
				}
			}
		}
		const int width = std::max(right - left + 1, 1);
		const int height = contact_row - top + 1;
		const int divisor = height >= width ? tall_contact_divisor : wide_contact_divisor;
		// rounded up, so even a one-row silhouette presses with its row
		return contact_row - (height + divisor - 1) / divisor + 1;
	}

	const shadow_caster::contact_shape* shadow_caster::contact_shape_of(std::size_t sheet_index, std::size_t frame_index,
	                                                                   contact_extent extent) const
	{
		if (sheet_index >= m_sheets.size() || frame_index >= m_sheets[sheet_index].frames.size())
		{
			return nullptr;
		}
		const contact_key key{cache_key(sheet_index, frame_index), extent};
		const auto known = m_contact_shapes.find(key);
		if (known != m_contact_shapes.end())
		{
			return known->second.mask.empty() ? nullptr : &known->second;
		}
		const alpha_sheet& sheet = m_sheets[sheet_index];
		const hb::shared::sprite_sheet::sprite_frame& frame = sheet.frames[frame_index];
		contact_shape shape;
		const int contact_row = frame.width > 0 && frame.height > 0 ? detected_contact_row(sheet, frame) : -1;
		if (contact_row >= 0)
		{
			const auto solid = [&](int ix, int iy)
			{
				return sheet.alpha[static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x + ix] >= contact_alpha_threshold;
			};
			// a body lying down touches the ground everywhere; standing, the bottom of its silhouette does (HB-0884)
			const int first_row = extent == contact_extent::feet ? standing_contact_top(sheet, frame, contact_row) : 0;
			const int last_row = extent == contact_extent::feet ? contact_row : frame.height - 1;
			int left = frame.width;
			int right = -1;
			int top = frame.height;
			int bottom = -1;
			for (int iy = first_row; iy <= last_row; ++iy)
			{
				for (int ix = 0; ix < frame.width; ++ix)
				{
					if (solid(ix, iy))
					{
						left = std::min(left, ix);
						right = std::max(right, ix);
						top = std::min(top, iy);
						bottom = std::max(bottom, iy);
					}
				}
			}
			if (right >= left)
			{
				// anchor space: frame pixel (ix, iy) draws at anchor + pivot + (ix, iy)
				shape.left = frame.pivot_x + left;
				shape.top = frame.pivot_y + top;
				shape.width = right - left + 1;
				shape.height = bottom - top + 1;
				shape.centre_x = frame.pivot_x + anchor_band_left(frame) + hb::shared::game::tile_pixels / 2;
				shape.mask.assign(static_cast<std::size_t>(shape.width) * shape.height, 0);
				for (int iy = top; iy <= bottom; ++iy)
				{
					for (int ix = left; ix <= right; ++ix)
					{
						shape.mask[static_cast<std::size_t>(iy - top) * shape.width + (ix - left)] = solid(ix, iy) ? 1 : 0;
					}
				}
			}
		}
		const auto placed = m_contact_shapes.emplace(key, std::move(shape)).first;
		return placed->second.mask.empty() ? nullptr : &placed->second;
	}

	std::size_t shadow_caster::contact_key_hash::operator()(const contact_key& key) const
	{
		return std::hash<std::uint64_t>{}(key.cell ^ (static_cast<std::uint64_t>(key.extent) << cache_key_sheet_shift));
	}

	shadow_caster::baked_shadow* shadow_caster::build(renderer& target, std::size_t sheet_index,
	                                                  std::size_t frame_index, const shadow_bake_knobs& knobs)
	{
		const alpha_sheet& sheet = m_sheets[sheet_index];
		const hb::shared::sprite_sheet::sprite_frame& frame = sheet.frames[frame_index];
		const int fw = frame.width;
		const int fh = frame.height;
		if (fw <= 0 || fh <= 0)
		{
			return nullptr;
		}

		// an authored ground line wins where the art's lowest solid row is not where it stands
		const int contact_row = knobs.contact_row.has_value() ? std::min(*knobs.contact_row, fh - 1)
		                                                      : detected_contact_row(sheet, frame);
		if (contact_row < 0)
		{
			return nullptr; // fully transparent frame
		}
		// authored crop: rows above it (a roof overhang, a sign) leave the silhouette
		const int first_row = std::clamp(knobs.crop_top.value_or(0), 0, fh);

		// Height h above the contact lands h * squash above it, no light direction; pixels below the
		// contact are already on the ground and keep their natural position.
		const auto project_x = [&](int ix, int) { return frame.pivot_x + ix; };
		const auto project_y = [&](int, int iy)
		{
			const int height = contact_row - iy;
			if (height <= 0)
			{
				return frame.pivot_y + iy; // at/below the contact: stays where drawn
			}
			return frame.pivot_y + contact_row
			    - static_cast<int>(std::lround(height * shadow_canonical_squash));
		};

		// pass 0: the projected silhouette's bounding box.
		int min_ox = std::numeric_limits<int>::max();
		int min_oy = std::numeric_limits<int>::max();
		int max_ox = std::numeric_limits<int>::min();
		int max_oy = std::numeric_limits<int>::min();
		for (int iy = first_row; iy < fh; ++iy)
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

		// pass 1: rasterize the coverage; overlaps keep the strongest sample (solid, unlike 1999's dashed rows)
		std::vector<std::uint8_t> coverage(static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h), 0);
		for (int iy = first_row; iy < fh; ++iy)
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

		// pass 2: the contact-hardening blur (0 at and below the contact, `blur` at the tip), baked to black RGBA.
		// Each box mean is read off a summed-area table: the same clipped sum and count as walking the box, at four
		// reads a pixel instead of (2r+1)^2, so a first-sight bake no longer stalls the frame (HB-0349).
		const std::size_t table_w = static_cast<std::size_t>(img_w) + 1; // a zero row and column lead the table
		std::vector<std::int64_t> table(table_w * (static_cast<std::size_t>(img_h) + 1), 0);
		for (int r = 0; r < img_h; ++r)
		{
			std::int64_t row_sum = 0;
			const std::size_t above = static_cast<std::size_t>(r) * table_w;
			const std::size_t here = above + table_w;
			for (int c = 0; c < img_w; ++c)
			{
				row_sum += coverage[static_cast<std::size_t>(r) * img_w + c];
				table[here + static_cast<std::size_t>(c) + 1] = table[above + static_cast<std::size_t>(c) + 1] + row_sum;
			}
		}
		// the coverage summed over rows [top, bottom] and columns [left, right], both inclusive
		const auto box_sum = [&table, table_w](int top, int left, int bottom, int right)
		{
			const std::size_t upper = static_cast<std::size_t>(top) * table_w;
			const std::size_t lower = (static_cast<std::size_t>(bottom) + 1) * table_w;
			const std::size_t first = static_cast<std::size_t>(left);
			const std::size_t past = static_cast<std::size_t>(right) + 1;
			return table[lower + past] - table[upper + past] - table[lower + first] + table[upper + first];
		};
		std::vector<std::uint8_t> rgba(
			static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h) * rgba_bytes_per_pixel, 0);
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
			const int top = std::max(r - radius, 0);
			const int bottom = std::min(r + radius, img_h - 1);
			for (int c = 0; c < img_w; ++c)
			{
				int cov = coverage[static_cast<std::size_t>(r) * img_w + c];
				if (radius > 0)
				{
					const int left = std::max(c - radius, 0);
					const int right = std::min(c + radius, img_w - 1);
					const std::int64_t count = static_cast<std::int64_t>(bottom - top + 1) * (right - left + 1);
					cov = static_cast<int>(box_sum(top, left, bottom, right) / count);
				}
				// pure black; the coverage becomes alpha scaled by the shadow darkness
				rgba[(static_cast<std::size_t>(r) * img_w + c) * rgba_bytes_per_pixel + rgba_alpha_offset] =
					static_cast<std::uint8_t>(cov * shadow_darkness_alpha / channel_max);
			}
		}

		std::unique_ptr<texture> tex = target.create_texture(rgba.data(), img_w, img_h);
		std::vector<hb::shared::sprite_sheet::sprite_frame> shadow_frames;
		shadow_frames.push_back(hb::shared::sprite_sheet::sprite_frame{
			0, 0, static_cast<std::uint16_t>(img_w), static_cast<std::uint16_t>(img_h),
			static_cast<std::int16_t>(origin_ox), static_cast<std::int16_t>(origin_oy)});
		baked_shadow baked;
		baked.image = sprite(std::string(band_sprite_name), std::move(tex), std::move(shadow_frames));
		// the contact line in image rows: rows above it are the band, rows below on-the-ground content
		baked.contact_image_row = std::clamp(frame.pivot_y + contact_row - origin_oy, 0, img_h);
		auto inserted = m_cache.insert_or_assign(band_key_of(sheet_index, frame_index, knobs), std::move(baked));
		return &inserted.first->second;
	}

	void shadow_caster::draw(renderer& target, shadow_mode mode, std::size_t sheet, std::size_t frame, int sx,
	                         int sy, const shadow_projection& projection, const shadow_bake_knobs& knobs,
	                         int sink_px)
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

		const band_key key = band_key_of(sheet, frame, knobs);
		const auto found = m_cache.find(key);
		baked_shadow* baked = nullptr;
		if (found != m_cache.end())
		{
			baked = &found->second;
		}
		else
		{
			baked = build(target, sheet, frame, knobs);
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
			static_cast<std::uint8_t>(std::lround(std::clamp(projection.strength, 0.0f, 1.0f) * channel_max_f));
		const color tint{white_channel, white_channel, white_channel, alpha};
		// HB-0905: sunk in snow, the hidden legs cast nothing - the band loses the rows standing below the surface
		// (band rows are heights squashed by the canonical factor) and pivots at the surface, sink_px above the feet
		const int sink = std::max(0, sink_px);
		const int sunk_rows = static_cast<int>(std::lround(static_cast<float>(sink) * shadow_canonical_squash));
		const int band_rows = contact_row - sunk_rows;
		if (band_rows > 0)
		{
			// the contact edge pinned at the base, the tip displaced along the projection: the quad's linear
			// interpolation IS the affine projection, so any light re-uses this one texture
			const float base_y = static_cast<float>(origin_y + contact_row - sink);
			const float tip_height = static_cast<float>(band_rows) / shadow_canonical_squash;
			const float tip_dx = projection.x_per_height * tip_height;
			const float tip_dy = projection.y_per_height * tip_height;
			const float left = static_cast<float>(origin_x);
			const float right = static_cast<float>(origin_x + image_w);
			const quad_corners corner_xs{left + tip_dx, right + tip_dx, right, left};
			const quad_corners corner_ys{base_y + tip_dy, base_y + tip_dy, base_y, base_y};
			baked->image.draw_region_quad(target, 0, rect{0, 0, image_w, band_rows}, corner_xs, corner_ys,
			                              tint);
		}
		if (contact_row < image_h && sink == 0) // what lies on the ground is under the snow when sunk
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
		// white pixels carrying the frame's own alpha: the tint at draw time decides what the footprint means
		std::vector<std::uint8_t> rgba(static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh) * rgba_bytes_per_pixel, 0);
		bool any_opaque = false;
		for (int iy = 0; iy < fh; ++iy)
		{
			const std::uint8_t* row =
				sheet.alpha.data() + static_cast<std::size_t>(frame.y + iy) * sheet.width + frame.x;
			for (int ix = 0; ix < fw; ++ix)
			{
				const std::size_t i = (static_cast<std::size_t>(iy) * static_cast<std::size_t>(fw)
				                       + static_cast<std::size_t>(ix))
				                      * rgba_bytes_per_pixel;
				rgba[i + 0] = white_channel;
				rgba[i + 1] = white_channel;
				rgba[i + 2] = white_channel;
				const std::uint8_t alpha = !m_hard_edges ? row[ix] : (row[ix] >= hard_edge_alpha ? hard_edge_in : 0);
				rgba[i + rgba_alpha_offset] = alpha;
				any_opaque = any_opaque || alpha != 0;
			}
		}
		if (!any_opaque)
		{
			return nullptr;
		}
		// the SOURCE frame's pivot, so drawing at the sprite's own (sx, sy) lands on the sprite
		std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
		frames.push_back(hb::shared::sprite_sheet::sprite_frame{0, 0, static_cast<std::uint16_t>(fw),
		                                                        static_cast<std::uint16_t>(fh), frame.pivot_x,
		                                                        frame.pivot_y});
		sprite image(std::string(silhouette_sprite_name), target.create_texture(rgba.data(), fw, fh),
		             std::move(frames));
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
		// this sheet's entries are the ones whose key's high word matches; they rebuild lazily
		const auto owned_by_sheet = [sheet_index](std::uint64_t cell)
		{
			return static_cast<std::size_t>(cell >> cache_key_sheet_shift) == sheet_index;
		};
		std::erase_if(m_cache, [&owned_by_sheet](const auto& item) { return owned_by_sheet(item.first.cell); });
		std::erase_if(m_silhouettes, [&owned_by_sheet](const auto& item) { return owned_by_sheet(item.first); });
		if (std::erase_if(m_contact_shapes, [&owned_by_sheet](const auto& item) { return owned_by_sheet(item.first.cell); })
		    > 0)
		{
			++s_contact_generation;
		}
		return true;
	}

	void shadow_caster::drop_bakes()
	{
		m_cache.clear();
	}
#endif

} // namespace hb::client
