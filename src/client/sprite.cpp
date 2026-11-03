#include "sprite.h"

#include "cover_fit.h"
#include "tint_recolor.h"

#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <utility>

namespace hb::client
{
	sprite::sprite(std::string name, std::unique_ptr<texture> sheet,
	               std::vector<hb::shared::sprite_sheet::sprite_frame> frames)
		: m_name(std::move(name)), m_sheet(std::move(sheet)), m_frames(std::move(frames))
	{
	}

	const hb::shared::sprite_sheet::sprite_frame* sprite::resolve_frame(std::size_t frame_index)
	{
		if (m_sheet == nullptr)
		{
			return nullptr; // the empty sprite stays silent - its owner already reported
		}
		if (frame_index >= m_frames.size())
		{
			if (m_reported_frames.insert(frame_index).second)
			{
				log::warning("sprite '{}': frame {} out of range ({} frames) - drawing nothing",
				             m_name, frame_index, m_frames.size());
			}
			return nullptr;
		}
		return &m_frames[frame_index];
	}

	void sprite::enable_sharp(std::vector<std::uint8_t> atlas_rgba, int atlas_width, int atlas_height,
	                          sharp_resampler& resampler, enlarge_filter enlarge)
	{
		m_atlas_pixels = std::move(atlas_rgba);
		m_atlas_width = atlas_width;
		m_atlas_height = atlas_height;
		m_resampler = &resampler;
		m_enlarge = enlarge;
		m_frame_uniform.clear();
		m_sharp_cache.clear();
		m_sharp_cache_bytes = 0;
		m_pair_tickets.clear();
	}

	void sprite::drop_recolored()
	{
		m_recolored.clear();
	}

	void sprite::keep_atlas_pixels(std::vector<std::uint8_t> atlas_rgba, int atlas_width, int atlas_height,
	                               ui_smoothing smoothing)
	{
		m_atlas_pixels = std::move(atlas_rgba);
		m_atlas_width = atlas_width;
		m_atlas_height = atlas_height;
		m_smoothing = smoothing;
		m_frame_uniform.clear();
		m_recolored.clear();
	}

	sprite* sprite::recolored(renderer& target, std::size_t frame_index, const sprite& masks, int mask_frame,
	                          const tint_recolor::tint_spec& tint)
	{
		const std::uint64_t mask_id = static_cast<std::uint64_t>(mask_frame + 1); // no_mask -> 0
		if (mask_id > recolor_key_mask_mask)
		{
			log::warning("sprite '{}': tint mask {} exceeds the recolor key's 16-bit mask field - drawing plain", m_name,
			             mask_frame);
			return nullptr;
		}
		const auto channel = [](int value)
		{
			return static_cast<std::uint64_t>(value + recolor_key_channel_bias);
		};
		const std::uint64_t key =
			((static_cast<std::uint64_t>(frame_index) & recolor_key_frame_mask) << recolor_key_frame_shift) |
			((mask_id & recolor_key_mask_mask) << recolor_key_mask_shift) |
			(static_cast<std::uint64_t>(tint.mode) << recolor_key_mode_shift) |
			(channel(tint.r) << (2 * recolor_key_channel_bits)) | (channel(tint.g) << recolor_key_channel_bits) |
			channel(tint.b);
		if (const auto found = m_recolored.find(key); found != m_recolored.end())
		{
			return found->second.get();
		}
		std::unique_ptr<sprite>& slot = m_recolored[key]; // stays nullptr when the bake cannot be made
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || m_atlas_pixels.empty())
		{
			return nullptr;
		}
		rect mask_rect{};
		if (mask_frame != no_mask)
		{
			if (mask_frame < 0 || static_cast<std::size_t>(mask_frame) >= masks.m_frames.size() ||
			    masks.m_atlas_pixels.empty())
			{
				log::warning("sprite '{}': tint mask {} is not in '{}' - drawing frame {} plain", m_name, mask_frame,
				             masks.m_name, frame_index);
				return nullptr;
			}
			const hb::shared::sprite_sheet::sprite_frame& mask = masks.m_frames[static_cast<std::size_t>(mask_frame)];
			mask_rect = rect{mask.x, mask.y, mask.width, mask.height};
		}
		const auto started = std::chrono::steady_clock::now();
		const tint_recolor::atlas_view atlas{m_atlas_pixels, m_atlas_width, m_atlas_height};
		const tint_recolor::atlas_view mask_atlas{masks.m_atlas_pixels, masks.m_atlas_width, masks.m_atlas_height};
		std::vector<std::uint8_t> pixels = tint_recolor::recolor_frame(
			atlas, rect{frame->x, frame->y, frame->width, frame->height}, mask_atlas, mask_rect, tint);
		if (pixels.empty())
		{
			log::warning("sprite '{}': frame {} cannot be recolored through mask {} (outside the atlas or a size "
			             "mismatch) - drawing it plain",
			             m_name, frame_index, mask_frame);
			return nullptr;
		}
		std::unique_ptr<texture> sheet =
			target.create_texture(pixels.data(), frame->width, frame->height, false, m_smoothing);
		hb::shared::sprite_sheet::sprite_frame single = *frame;
		single.x = 0;
		single.y = 0;
		slot = std::make_unique<sprite>(std::format("{}#{}~{}", m_name, frame_index, mask_frame), std::move(sheet),
		                                std::vector<hb::shared::sprite_sheet::sprite_frame>{single});
		if (m_resampler != nullptr)
		{
			slot->enable_sharp(std::move(pixels), frame->width, frame->height, *m_resampler, m_enlarge);
		}
		const double spent_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		if (spent_ms > recolor_report_ms)
		{
			log::warning("sprite '{}': recoloring frame {} ({}x{}) cost {:.2f} ms", m_name, frame_index,
			             frame->width, frame->height, spent_ms);
		}
		return slot.get();
	}

#ifdef DEF_CLAUDE_TESTING
	void sprite::set_enlarge_filter(enlarge_filter enlarge)
	{
		if (enlarge == m_enlarge)
		{
			return;
		}
		m_enlarge = enlarge;
		m_sharp_cache.clear();
		m_sharp_cache_bytes = 0;
		m_pair_tickets.clear();
	}
#endif

	std::uint64_t sprite::sharp_key(std::size_t frame_index, std::uint8_t flags, int width, int height)
	{
		constexpr std::uint64_t size_mask = (std::uint64_t{1} << sharp_key_size_bits) - 1;
		return (static_cast<std::uint64_t>(frame_index) << sharp_key_frame_shift) |
		       (static_cast<std::uint64_t>(flags) << sharp_key_flag_shift) |
		       ((static_cast<std::uint64_t>(height) & size_mask) << sharp_key_size_bits) |
		       (static_cast<std::uint64_t>(width) & size_mask);
	}

	const texture* sprite::sharp_texture(renderer& target, std::size_t frame_index,
	                                     const hb::shared::sprite_sheet::sprite_frame& frame, const rect& region,
	                                     int width, int height, std::uint8_t flags, std::uint8_t check_uniform,
	                                     std::uint8_t* uniform)
	{
		if (m_resampler == nullptr || width <= 0 || height <= 0 || region.width <= 0 || region.height <= 0)
		{
			return nullptr;
		}
		const std::uint64_t key = sharp_key(frame_index, flags, width, height);
		const std::uint64_t now = target.frame_serial();
		if (const auto hit = m_sharp_cache.find(key); hit != m_sharp_cache.end())
		{
			hit->second.last_frame = now;
			if (uniform != nullptr)
			{
				*uniform = hit->second.uniform;
			}
			return hit->second.pixels.get();
		}
		const resample_source source{m_atlas_pixels.data(), m_atlas_width, frame.x + region.x, frame.y + region.y,
		                             region.width, region.height};
		const std::vector<std::uint8_t> pixels = m_resampler->resample(
			source, width, height,
			(flags & sharp_premultiplied) != 0 ? alpha_model::premultiplied : alpha_model::straight,
			(flags & sharp_wrap_x) != 0 ? edge_mode::wrap : edge_mode::clamp,
			(flags & sharp_wrap_y) != 0 ? edge_mode::wrap : edge_mode::clamp, m_enlarge,
			std::format("{}#{}", m_name, frame_index));
		sharp_entry entry;
		// a rotated blit filters only the turn (the size is already exact); every other draw is NEAREST 1:1, which
		// UI anti-aliasing leaves alone - it smooths a UI frame through its pair (paired_texture)
		const bool rotated = (flags & sharp_rotated) != 0;
		entry.pixels = target.create_texture(pixels.data(), width, height, rotated, ui_smoothing::never);
		entry.bytes = pixels.size();
		entry.first_frame = now;
		entry.last_frame = now;
		// checked on the resampled bytes themselves, so a stretch only ever repeats what tiling would have drawn
		if (check_uniform != 0)
		{
			entry.uniform =
				static_cast<std::uint8_t>(uniform_axes(pixels, width, rect{0, 0, width, height}) & check_uniform);
		}
		if (uniform != nullptr)
		{
			*uniform = entry.uniform;
		}
		m_sharp_cache_bytes += entry.bytes;
		const texture* made = entry.pixels.get();
		m_sharp_cache.insert_or_assign(key, std::move(entry));
		trim_sharp_cache(now);
		return made;
	}

	std::uint8_t sprite::frame_uniform(std::size_t frame_index, const hb::shared::sprite_sheet::sprite_frame& frame)
	{
		if (m_frame_uniform.size() != m_frames.size())
		{
			m_frame_uniform.assign(m_frames.size(), 0);
		}
		std::uint8_t& known = m_frame_uniform[frame_index];
		if ((known & uniform_known) == 0)
		{
			const rect source{frame.x, frame.y, frame.width, frame.height};
			known = static_cast<std::uint8_t>(uniform_known | uniform_axes(m_atlas_pixels, m_atlas_width, source));
		}
		return static_cast<std::uint8_t>(known & (uniform_columns | uniform_rows));
	}

	std::uint8_t sprite::uniform_axes(std::span<const std::uint8_t> rgba, int row_pixels, const rect& region)
	{
		const std::size_t pixel_bytes = static_cast<std::size_t>(rgba_bytes_per_pixel);
		if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0 ||
		    region.x + region.width > row_pixels)
		{
			return 0;
		}
		const std::size_t row_bytes = static_cast<std::size_t>(region.width) * pixel_bytes;
		const auto row_at = [&](int y)
		{
			const std::size_t start =
				(static_cast<std::size_t>(region.y + y) * static_cast<std::size_t>(row_pixels) +
				 static_cast<std::size_t>(region.x)) * pixel_bytes;
			return rgba.subspan(start, row_bytes);
		};
		const std::size_t region_end =
			(static_cast<std::size_t>(region.y + region.height - 1) * static_cast<std::size_t>(row_pixels) +
			 static_cast<std::size_t>(region.x + region.width)) * pixel_bytes;
		if (region_end > rgba.size())
		{
			return 0;
		}
		std::uint8_t axes = uniform_columns | uniform_rows;
		const std::span<const std::uint8_t> first_row = row_at(0);
		for (int y = 0; y < region.height && axes != 0; ++y)
		{
			const std::span<const std::uint8_t> row = row_at(y);
			if ((axes & uniform_rows) != 0 && !std::ranges::equal(row, first_row))
			{
				axes = static_cast<std::uint8_t>(axes & ~uniform_rows);
			}
			const std::span<const std::uint8_t> first_pixel = row.first(pixel_bytes);
			for (std::size_t at = pixel_bytes; at < row_bytes && (axes & uniform_columns) != 0; at += pixel_bytes)
			{
				if (!std::ranges::equal(row.subspan(at, pixel_bytes), first_pixel))
				{
					axes = static_cast<std::uint8_t>(axes & ~uniform_columns);
				}
			}
		}
		return axes;
	}

	const texture* sprite::paired_texture(renderer& target, std::size_t frame_index,
	                                      const hb::shared::sprite_sheet::sprite_frame& frame, int width, int height)
	{
		const std::uint64_t key = sharp_key(frame_index, sharp_paired, width, height);
		const std::uint64_t now = target.frame_serial();
		if (const auto hit = m_sharp_cache.find(key); hit != m_sharp_cache.end())
		{
			hit->second.last_frame = now;
			return hit->second.pixels.get();
		}
		const auto plain = m_sharp_cache.find(sharp_key(frame_index, 0, width, height));
		const auto pending = m_pair_tickets.find(key);
		if (pending == m_pair_tickets.end())
		{
			if (plain != m_sharp_cache.end() && now >= plain->second.first_frame + pair_settle_frames)
			{
				const resample_source source{m_atlas_pixels.data(), m_atlas_width, frame.x, frame.y, frame.width,
				                             frame.height};
				m_pair_tickets.emplace(key, m_resampler->request_pair(source, width, height, m_enlarge,
				                                                      std::format("{}#{}", m_name, frame_index)));
			}
			return nullptr;
		}
		std::vector<std::uint8_t> pixels;
		const pair_status status = m_resampler->poll_pair(pending->second, pixels);
		if (status == pair_status::baking)
		{
			return nullptr;
		}
		m_pair_tickets.erase(pending);
		if (status != pair_status::ready)
		{
			return nullptr; // dropped before it was collected: the next settled draw asks again
		}
		// the pair's left half is the plain bake, so the plain entry goes: two bakes' memory, never three
		if (plain != m_sharp_cache.end())
		{
			m_sharp_cache_bytes -= plain->second.bytes;
			m_sharp_cache.erase(plain);
		}
		sharp_entry entry;
		entry.pixels = target.create_texture(pixels.data(), width * pair_halves, height, false, ui_smoothing::paired);
		entry.bytes = pixels.size();
		entry.first_frame = now;
		entry.last_frame = now;
		m_sharp_cache_bytes += entry.bytes;
		const texture* made = entry.pixels.get();
		m_sharp_cache.insert_or_assign(key, std::move(entry));
		trim_sharp_cache(now);
		return made;
	}

	void sprite::trim_sharp_cache(std::uint64_t now)
	{
		// a size stays cached while the budget holds, so re-opening a window never resamples it again (HB-0349);
		// past the budget, everything not drawn this frame or the last goes
		if (m_sharp_cache_bytes <= sharp_cache_budget_bytes)
		{
			return;
		}
		for (auto it = m_sharp_cache.begin(); it != m_sharp_cache.end();)
		{
			if (now > it->second.last_frame + sharp_recent_frames)
			{
				m_sharp_cache_bytes -= it->second.bytes;
				it = m_sharp_cache.erase(it);
				continue;
			}
			++it;
		}
	}

	bool sprite::draw_sharp(renderer& target, std::size_t frame_index, float x, float y, float width, float height,
	                        const color& tint, pixel_blend blend, std::uint8_t flags, double angle_degrees)
	{
		if (m_resampler == nullptr)
		{
			return false;
		}
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return true; // nothing to draw, and the ordinary path would draw nothing either
		}
		rect pixels{};
		if (!target.ui_rect_to_pixels(x, y, width, height, pixels))
		{
			return false;
		}
		// UI anti-aliasing smooths an enlarged plain alpha draw through its pair, once baked (HB-0396)
		const bool pairable = flags == 0 && angle_degrees == 0.0 && blend == pixel_blend::alpha &&
		                      (pixels.width > frame->width || pixels.height > frame->height) &&
		                      target.ui_pairs_wanted();
		if (pairable)
		{
			if (const texture* paired = paired_texture(target, frame_index, *frame, pixels.width, pixels.height))
			{
				target.draw_at_pixels(*paired, rect{0, 0, pixels.width, pixels.height}, pixels, tint, blend,
				                      angle_degrees);
				return true;
			}
		}
		const texture* resampled = sharp_texture(target, frame_index, *frame, rect{0, 0, frame->width, frame->height},
		                                         pixels.width, pixels.height, flags);
		if (resampled != nullptr)
		{
			target.draw_at_pixels(*resampled, rect{0, 0, pixels.width, pixels.height}, pixels, tint, blend,
			                      angle_degrees);
		}
		return true;
	}

	bool sprite::draw_sharp_tiled(renderer& target, std::size_t frame_index, const rect& dest, int step_x, int step_y,
	                              const color& tint)
	{
		if (m_resampler == nullptr)
		{
			return false;
		}
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return true;
		}
		rect area{};
		rect tile{};
		const float x = static_cast<float>(dest.x);
		const float y = static_cast<float>(dest.y);
		if (!target.ui_rect_to_pixels(x, y, static_cast<float>(dest.width), static_cast<float>(dest.height), area) ||
		    !target.ui_rect_to_pixels(x, y, static_cast<float>(step_x), static_cast<float>(step_y), tile))
		{
			return false;
		}
		if (area.width <= 0 || area.height <= 0 || tile.width <= 0 || tile.height <= 0)
		{
			return true;
		}
		// resample the tile once at its pixel pitch, then repeat THAT; an axis that repeats wraps its filter taps
		std::uint8_t flags = 0;
		if (area.width > tile.width)
		{
			flags |= sharp_wrap_x;
		}
		if (area.height > tile.height)
		{
			flags |= sharp_wrap_y;
		}
		// a repeating axis whose atlas texels are all alike is a candidate for one stretched draw (HB-0685)
		const std::uint8_t repeating = static_cast<std::uint8_t>(((flags & sharp_wrap_x) != 0 ? uniform_columns : 0) |
		                                                         ((flags & sharp_wrap_y) != 0 ? uniform_rows : 0));
		const std::uint8_t candidates = static_cast<std::uint8_t>(repeating & frame_uniform(frame_index, *frame));
		std::uint8_t uniform = 0;
		const texture* resampled = sharp_texture(target, frame_index, *frame, rect{0, 0, frame->width, frame->height},
		                                         tile.width, tile.height, flags, candidates, &uniform);
		if (resampled == nullptr)
		{
			return true;
		}
		// along an axis whose resampled tile repeats one column (row), one draw stretches it across the span: every
		// output pixel then reads a byte-identical texel to the tile it replaces, so the result is the same
		const bool stretch_x = (uniform & uniform_columns) != 0;
		const bool stretch_y = (uniform & uniform_rows) != 0;
		const int pixel_step_x = stretch_x ? area.width : tile.width;
		const int pixel_step_y = stretch_y ? area.height : tile.height;
		const int right = area.x + area.width;
		const int bottom = area.y + area.height;
		for (int ty = area.y; ty < bottom; ty += pixel_step_y)
		{
			const int h = std::min(pixel_step_y, bottom - ty);
			const int source_h = stretch_y ? tile.height : h;
			for (int tx = area.x; tx < right; tx += pixel_step_x)
			{
				const int w = std::min(pixel_step_x, right - tx); // the last tile is cut, not squeezed
				const int source_w = stretch_x ? tile.width : w;
				target.draw_at_pixels(*resampled, rect{0, 0, source_w, source_h}, rect{tx, ty, w, h}, tint,
				                      pixel_blend::alpha, 0.0);
			}
		}
		return true;
	}

	void sprite::draw(renderer& target, std::size_t frame_index, int x, int y)
	{
		draw_tinted(target, frame_index, x, y, untinted_color);
	}

	void sprite::draw_tinted(renderer& target, std::size_t frame_index, int x, int y, const color& tint)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		const int dest_x = x + frame->pivot_x; // pivot is in design space (== atlas space for legacy frames)
		const int dest_y = y + frame->pivot_y;
		const int dw = frame->logical_width();
		const int dh = frame->logical_height();
		if (draw_sharp(target, frame_index, static_cast<float>(dest_x), static_cast<float>(dest_y),
		               static_cast<float>(dw), static_cast<float>(dh), tint, pixel_blend::alpha))
		{
			return;
		}
		if (dw == frame->width && dh == frame->height)
		{
			target.draw_tinted(*m_sheet, source, dest_x, dest_y, tint); // 1:1 (legacy / hd_scale 1)
			return;
		}
		// HD atlas: sample the dense source into a design-sized, window-snapped destination
		target.draw_tinted_scaled(*m_sheet, source, static_cast<float>(dest_x), static_cast<float>(dest_y),
		                          static_cast<float>(dw), static_cast<float>(dh), tint, true);
	}

	void sprite::draw_additive_at(renderer& target, std::size_t frame_index, float x, float y, const color& tint)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		// scale-ok: translation only; the dest is the frame's own size (one position-minus-pivot, never rounded)
		target.draw_tinted_scaled_additive(*m_sheet, source, x + static_cast<float>(frame->pivot_x),
		                                   y + static_cast<float>(frame->pivot_y), static_cast<float>(frame->width),
		                                   static_cast<float>(frame->height), tint);
	}

	void sprite::draw_tinted_additive(renderer& target, std::size_t frame_index, int x, int y, const color& tint)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		const int dest_x = x + frame->pivot_x;
		const int dest_y = y + frame->pivot_y;
		const int dw = frame->logical_width();
		const int dh = frame->logical_height();
		if (draw_sharp(target, frame_index, static_cast<float>(dest_x), static_cast<float>(dest_y),
		               static_cast<float>(dw), static_cast<float>(dh), tint, pixel_blend::additive))
		{
			return;
		}
		if (dw == frame->width && dh == frame->height)
		{
			target.draw_tinted_additive(*m_sheet, source, dest_x, dest_y, tint); // 1:1 (legacy / hd_scale 1)
			return;
		}
		target.draw_tinted_scaled_additive(*m_sheet, source, static_cast<float>(dest_x),
		                                   static_cast<float>(dest_y), static_cast<float>(dw),
		                                   static_cast<float>(dh), tint, true);
	}

	void sprite::draw_scaled(renderer& target, std::size_t frame_index, const rect& dest)
	{
		if (draw_sharp(target, frame_index, static_cast<float>(dest.x), static_cast<float>(dest.y),
		               static_cast<float>(dest.width), static_cast<float>(dest.height), untinted_color,
		               pixel_blend::alpha))
		{
			return;
		}
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		target.draw_scaled(*m_sheet, source, dest);
	}

	void sprite::draw_screen_cover(renderer& target, std::size_t frame_index)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || frame->width <= 0 || frame->height <= 0)
		{
			return;
		}
		int out_w = 0, out_h = 0;
		target.get_output_size(out_w, out_h);
		if (out_w <= 0 || out_h <= 0)
		{
			return;
		}
		// the centered crop that fills the output preserving the frame's aspect (source-cropped, so nothing
		// is drawn off-screen); the cover source is frame-local, so offset it by the frame's atlas position
		const cover_fit fit = compute_cover_fit(frame->width, frame->height, out_w, out_h);
		// sharp: the crop resampled once to the window's exact pixels, then blitted 1:1 (HB-0295)
		if (m_resampler != nullptr)
		{
			const texture* resampled = sharp_texture(target, frame_index, *frame, fit.source, out_w, out_h, sharp_cover);
			if (resampled != nullptr)
			{
				target.begin_overlay();
				target.draw_at_pixels(*resampled, rect{0, 0, out_w, out_h}, rect{0, 0, out_w, out_h}, untinted_color,
				                      pixel_blend::alpha, 0.0);
				target.end_overlay();
			}
			return;
		}
		const rect source{frame->x + fit.source.x, frame->y + fit.source.y, fit.source.width, fit.source.height};
		// draw across the whole physical window (the 4:3 logical view would clip it); the UI follows in the view
		target.begin_overlay();
		target.draw_scaled(*m_sheet, source, rect{0, 0, out_w, out_h});
		target.end_overlay();
	}

	void sprite::draw_tiled(renderer& target, std::size_t frame_index, const rect& dest, const color& tint)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || dest.width <= 0 || dest.height <= 0 || frame->width <= 0 || frame->height <= 0)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		const int step_x = frame->logical_width(); // the LOGICAL tile size (== atlas size for legacy frames)
		const int step_y = frame->logical_height();
		if (draw_sharp_tiled(target, frame_index, dest, step_x, step_y, tint))
		{
			return;
		}
		const bool unity = (step_x == frame->width && step_y == frame->height);
		// repeat the source across the destination; the scissor clips the partial tiles at the far edges
		target.push_clip(dest);
		for (int ty = dest.y; ty < dest.y + dest.height; ty += step_y)
		{
			for (int tx = dest.x; tx < dest.x + dest.width; tx += step_x)
			{
				if (unity)
				{
					target.draw_tinted(*m_sheet, source, tx, ty, tint); // 1:1 (legacy / hd_scale 1)
					continue;
				}
				// HD atlas: each tile samples the dense source into a design-sized, window-snapped dest
				target.draw_tinted_scaled(*m_sheet, source, static_cast<float>(tx), static_cast<float>(ty),
				                          static_cast<float>(step_x), static_cast<float>(step_y), tint, true);
			}
		}
		target.pop_clip();
	}

	void sprite::draw_rotated(renderer& target, std::size_t frame_index, int center_x, int center_y,
	                          double angle_degrees)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		// the renderer scales source -> dest, so a design-sized dest samples a dense HD frame down (and is
		// identical to the atlas size, hence a no-op, for legacy frames)
		const int dw = frame->logical_width();
		const int dh = frame->logical_height();
		const rect dest{center_x - dw / 2, center_y - dh / 2, dw, dh};
		// resampled to its on-screen size first, so the rotation's own filtering never also has to scale
		if (draw_sharp(target, frame_index, static_cast<float>(dest.x), static_cast<float>(dest.y),
		               static_cast<float>(dw), static_cast<float>(dh), untinted_color, pixel_blend::alpha,
		               sharp_rotated, angle_degrees))
		{
			return;
		}
		target.draw_rotated(*m_sheet, source, dest, angle_degrees);
	}

	bool sprite::draw_resized_rotated(renderer& target, std::size_t frame_index, int center_x, int center_y, int width,
	                                  int height, double angle_degrees)
	{
		if (m_resampler == nullptr || width <= 0 || height <= 0)
		{
			return false;
		}
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return true; // nothing to draw
		}
		// scale-ok: a dense source reduced by the sharp (Lanczos) resample to its exact size; the turn samples NEAREST
		const texture* resampled = sharp_texture(target, frame_index, *frame, rect{0, 0, frame->width, frame->height},
		                                         width, height, sharp_nearest_turn);
		if (resampled != nullptr)
		{
			target.draw_rotated(*resampled, rect{0, 0, width, height},
			                    rect{center_x - width / 2, center_y - height / 2, width, height}, angle_degrees);
		}
		return true;
	}

	bool sprite::scaled_source(std::size_t frame_index, const rect& dest, rect& source)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || dest.width <= 0 || dest.height <= 0)
		{
			return false;
		}
		source = rect{frame->x, frame->y, frame->width, frame->height};
		return true;
	}

	void sprite::draw_tinted_scaled(renderer& target, std::size_t frame_index, const rect& dest, const color& tint)
	{
		if (draw_sharp(target, frame_index, static_cast<float>(dest.x), static_cast<float>(dest.y),
		               static_cast<float>(dest.width), static_cast<float>(dest.height), tint, pixel_blend::alpha))
		{
			return;
		}
		rect source{};
		if (!scaled_source(frame_index, dest, source))
		{
			return;
		}
		target.draw_tinted_scaled(*m_sheet, source, static_cast<float>(dest.x), static_cast<float>(dest.y),
		                          static_cast<float>(dest.width), static_cast<float>(dest.height), tint);
	}

	void sprite::draw_tinted_scaled_additive(renderer& target, std::size_t frame_index, const rect& dest,
	                                         const color& tint)
	{
		if (draw_sharp(target, frame_index, static_cast<float>(dest.x), static_cast<float>(dest.y),
		               static_cast<float>(dest.width), static_cast<float>(dest.height), tint, pixel_blend::additive))
		{
			return;
		}
		rect source{};
		if (!scaled_source(frame_index, dest, source))
		{
			return;
		}
		target.draw_tinted_scaled_additive(*m_sheet, source, static_cast<float>(dest.x), static_cast<float>(dest.y),
		                                   static_cast<float>(dest.width), static_cast<float>(dest.height), tint);
	}

	void sprite::draw_tinted_scaled_screen(renderer& target, std::size_t frame_index, const rect& dest,
	                                       const color& tint)
	{
		// the overlay is stored premultiplied, so it is resampled in that space as it stands
		if (draw_sharp(target, frame_index, static_cast<float>(dest.x), static_cast<float>(dest.y),
		               static_cast<float>(dest.width), static_cast<float>(dest.height), tint, pixel_blend::screen,
		               sharp_premultiplied))
		{
			return;
		}
		rect source{};
		if (!scaled_source(frame_index, dest, source))
		{
			return;
		}
		target.draw_tinted_scaled_screen(*m_sheet, source, static_cast<float>(dest.x), static_cast<float>(dest.y),
		                                 static_cast<float>(dest.width), static_cast<float>(dest.height), tint);
	}

	void sprite::draw_partial_width(renderer& target, std::size_t frame_index, int x, int y, int clip_width)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return;
		}
		const int dw = frame->logical_width();
		const int dh = frame->logical_height();
		const int clip = std::clamp(clip_width, 0, dw); // clip_width is in LOGICAL (design) pixels
		if (clip == 0)
		{
			return;
		}
		const int dest_x = x + frame->pivot_x;
		const int dest_y = y + frame->pivot_y;
		rect whole{};
		rect shown{};
		if (m_resampler != nullptr &&
		    target.ui_rect_to_pixels(static_cast<float>(dest_x), static_cast<float>(dest_y), static_cast<float>(dw),
		                             static_cast<float>(dh), whole) &&
		    target.ui_rect_to_pixels(static_cast<float>(dest_x), static_cast<float>(dest_y),
		                             static_cast<float>(clip), static_cast<float>(dh), shown))
		{
			// the whole frame resampled once; the clip only chooses how many of its pixel columns show
			const texture* resampled = sharp_texture(target, frame_index, *frame, rect{0, 0, frame->width, frame->height},
			                                               whole.width, whole.height, 0);
			const int columns = std::min(shown.width, whole.width);
			if (resampled != nullptr && columns > 0)
			{
				target.draw_at_pixels(*resampled, rect{0, 0, columns, whole.height},
				                      rect{whole.x, whole.y, columns, whole.height}, untinted_color, pixel_blend::alpha,
				                      0.0);
			}
			return;
		}
		if (dw == frame->width && dh == frame->height)
		{
			const rect source{frame->x, frame->y, clip, frame->height}; // 1:1 (legacy / hd_scale 1)
			target.draw(*m_sheet, source, dest_x, dest_y);
			return;
		}
		// HD: take the proportional left slice of the dense atlas, drawn into the clip-wide design dest
		const int source_w = static_cast<int>(std::lround(static_cast<double>(clip) * frame->width / dw));
		const rect source{frame->x, frame->y, source_w, frame->height};
		target.draw_tinted_scaled(*m_sheet, source, static_cast<float>(dest_x), static_cast<float>(dest_y),
		                          static_cast<float>(clip), static_cast<float>(dh), untinted_color, true);
	}

	void sprite::draw_region_quad(renderer& target, std::size_t frame_index, const rect& region,
	                              const quad_corners& corner_xs, const quad_corners& corner_ys, const color& tint)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || region.width <= 0 || region.height <= 0)
		{
			return;
		}
		const rect source{frame->x + region.x, frame->y + region.y, region.width, region.height};
		target.draw_quad(*m_sheet, source, corner_xs, corner_ys, tint);
	}

	void sprite::draw_region_tinted(renderer& target, std::size_t frame_index, const rect& region, int x, int y,
	                                const color& tint, tint_blend blend)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || region.width <= 0 || region.height <= 0)
		{
			return;
		}
		const rect source{frame->x + region.x, frame->y + region.y, region.width, region.height};
		if (blend == tint_blend::additive)
		{
			target.draw_tinted_additive(*m_sheet, source, x, y, tint);
			return;
		}
		if (blend == tint_blend::subtractive)
		{
			target.draw_tinted_subtractive(*m_sheet, source, x, y, tint);
			return;
		}
		if (blend == tint_blend::mark)
		{
			target.draw_tinted_mark(*m_sheet, source, x, y, tint);
			return;
		}
		target.draw_tinted(*m_sheet, source, x, y, tint);
	}

	hb::shared::sprite_sheet::sprite_frame sprite::get_frame(std::size_t frame_index) const
	{
		if (frame_index < m_frames.size())
		{
			return m_frames[frame_index];
		}
		return {};
	}

	std::vector<std::uint8_t> sprite::resampled_rgba(std::size_t frame_index, int width, int height)
	{
		if (m_resampler == nullptr || m_atlas_pixels.empty() || width <= 0 || height <= 0 || frame_index >= m_frames.size())
		{
			return {};
		}
		const auto& frame = m_frames[frame_index];
		if (frame.width == 0 || frame.height == 0)
		{
			return {};
		}
		const resample_source source{m_atlas_pixels.data(), m_atlas_width, frame.x, frame.y, frame.width, frame.height};
		return m_resampler->resample(source, width, height, alpha_model::straight, edge_mode::clamp, edge_mode::clamp,
		                             m_enlarge, std::format("{}#{}", m_name, frame_index));
	}

#ifdef DEF_CLAUDE_TESTING
	bool sprite::set_pivots(const std::vector<hb::shared::sprite_sheet::sprite_frame>& source)
	{
		if (source.size() != m_frames.size())
		{
			return false;
		}
		for (std::size_t i = 0; i < m_frames.size(); ++i)
		{
			m_frames[i].pivot_x = source[i].pivot_x;
			m_frames[i].pivot_y = source[i].pivot_y;
		}
		return true;
	}
#endif

} // namespace hb::client
