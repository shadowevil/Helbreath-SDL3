#include "sprite.h"

#include "cover_fit.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace hb::client
{
	namespace
	{

		// int-returning convenience for the blitters' destination arithmetic (the fallback itself lives in
		// sprite_frame::logical_width/height, pak.h): the frame's logical on-screen size, so HD art draws into
		// the same footprint as its 1x equivalent. A frame with design == atlas (every legacy / hd_scale-1
		// sprite) reports its atlas size and so takes the unchanged 1:1 path below.
		int design_w(const hb::shared::sprite_sheet::sprite_frame& frame)
		{
			return frame.logical_width();
		}

		int design_h(const hb::shared::sprite_sheet::sprite_frame& frame)
		{
			return frame.logical_height();
		}

	} // namespace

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

	void sprite::draw(renderer& target, std::size_t frame_index, int x, int y)
	{
		draw_tinted(target, frame_index, x, y, color{255, 255, 255, 255});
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
		const int dw = design_w(*frame);
		const int dh = design_h(*frame);
		if (dw == frame->width && dh == frame->height)
		{
			target.draw_tinted(*m_sheet, source, dest_x, dest_y, tint); // 1:1 (legacy / hd_scale 1)
			return;
		}
		// HD atlas: sample the dense source into a design-sized, window-snapped destination
		target.draw_tinted_scaled(*m_sheet, source, static_cast<float>(dest_x), static_cast<float>(dest_y),
		                          static_cast<float>(dw), static_cast<float>(dh), tint, true);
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
		const int dw = design_w(*frame);
		const int dh = design_h(*frame);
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
		const rect source{frame->x + fit.source.x, frame->y + fit.source.y, fit.source.width, fit.source.height};
		// draw across the whole physical window (the 4:3 logical view would clip it); the UI follows in the view
		target.begin_overlay();
		target.draw_scaled(*m_sheet, source, rect{0, 0, out_w, out_h});
		target.end_overlay();
	}

	void sprite::draw_tiled(renderer& target, std::size_t frame_index, const rect& dest)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || dest.width <= 0 || dest.height <= 0 || frame->width <= 0 || frame->height <= 0)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		const int step_x = design_w(*frame); // step by the LOGICAL tile size (== atlas size for legacy frames)
		const int step_y = design_h(*frame);
		const bool unity = (step_x == frame->width && step_y == frame->height);
		// repeat the source across the destination; the scissor clips the partial tiles at the far edges
		target.push_clip(dest);
		for (int ty = dest.y; ty < dest.y + dest.height; ty += step_y)
		{
			for (int tx = dest.x; tx < dest.x + dest.width; tx += step_x)
			{
				if (unity)
				{
					target.draw(*m_sheet, source, tx, ty); // 1:1 (legacy / hd_scale 1)
					continue;
				}
				// HD atlas: each tile samples the dense source into a design-sized, window-snapped dest
				target.draw_tinted_scaled(*m_sheet, source, static_cast<float>(tx), static_cast<float>(ty),
				                          static_cast<float>(step_x), static_cast<float>(step_y),
				                          color{255, 255, 255, 255}, true);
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
		const int dw = design_w(*frame);
		const int dh = design_h(*frame);
		const rect dest{center_x - dw / 2, center_y - dh / 2, dw, dh};
		target.draw_rotated(*m_sheet, source, dest, angle_degrees);
	}

	void sprite::draw_tinted_scaled(renderer& target, std::size_t frame_index, const rect& dest, const color& tint)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		target.draw_tinted_scaled(*m_sheet, source, static_cast<float>(dest.x), static_cast<float>(dest.y),
		                          static_cast<float>(dest.width), static_cast<float>(dest.height), tint);
	}

	void sprite::draw_tinted_scaled_additive(renderer& target, std::size_t frame_index, const rect& dest,
	                                         const color& tint)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr || dest.width <= 0 || dest.height <= 0)
		{
			return;
		}
		const rect source{frame->x, frame->y, frame->width, frame->height};
		target.draw_tinted_scaled_additive(*m_sheet, source, static_cast<float>(dest.x), static_cast<float>(dest.y),
		                                   static_cast<float>(dest.width), static_cast<float>(dest.height), tint);
	}

	void sprite::draw_partial_width(renderer& target, std::size_t frame_index, int x, int y, int clip_width)
	{
		const hb::shared::sprite_sheet::sprite_frame* frame = resolve_frame(frame_index);
		if (frame == nullptr)
		{
			return;
		}
		const int dw = design_w(*frame);
		const int dh = design_h(*frame);
		const int clip = std::clamp(clip_width, 0, dw); // clip_width is in LOGICAL (design) pixels
		if (clip == 0)
		{
			return;
		}
		const int dest_x = x + frame->pivot_x;
		const int dest_y = y + frame->pivot_y;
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
		                          static_cast<float>(clip), static_cast<float>(dh), color{255, 255, 255, 255}, true);
	}

	void sprite::draw_region_quad(renderer& target, std::size_t frame_index, const rect& region,
	                              const float (&corner_xs)[4], const float (&corner_ys)[4], const color& tint)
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
