#include "nine_slice_batch.h"

#include "sprite.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace hb::client
{

	namespace
	{
		// the logical span whose pixel size reads the pixels-per-logical-px ratio without rounding noise
		constexpr int ratio_probe_span = 1000;
		// a piece scaled by a fractional ratio samples this far inside its source rect, so neighbouring atlas texels
		// never bleed in. A whole-number ratio needs none: the pixel-art filter only blends within half an output
		// pixel of a texel boundary, and at an integer ratio every output pixel centre sits at least that far from one.
		constexpr float scaled_source_inset = 0.5f;
		constexpr float inset_both_sides = 2.0f; // the inset is taken from the left and the right (top and bottom)
		constexpr float whole_ratio_tolerance = 0.001f;
		constexpr int min_piece_pixels = 1;
		constexpr int corner_share_divisor = 2; // a too-small button splits its width / height between two corners
		// nine_slice_frames positions
		constexpr std::size_t piece_tl = static_cast<std::size_t>(ui_widgets::nine_slice::tl);
		constexpr std::size_t piece_t = static_cast<std::size_t>(ui_widgets::nine_slice::t);
		constexpr std::size_t piece_tr = static_cast<std::size_t>(ui_widgets::nine_slice::tr);
		constexpr std::size_t piece_l = static_cast<std::size_t>(ui_widgets::nine_slice::l);
		constexpr std::size_t piece_c = static_cast<std::size_t>(ui_widgets::nine_slice::c);
		constexpr std::size_t piece_r = static_cast<std::size_t>(ui_widgets::nine_slice::r);
		constexpr std::size_t piece_bl = static_cast<std::size_t>(ui_widgets::nine_slice::bl);
		constexpr std::size_t piece_b = static_cast<std::size_t>(ui_widgets::nine_slice::b);
		constexpr std::size_t piece_br = static_cast<std::size_t>(ui_widgets::nine_slice::br);

		[[nodiscard]] bool whole_ratio(int output, float source)
		{
			const float ratio = static_cast<float>(output) / source;
			return std::abs(ratio - std::round(ratio)) < whole_ratio_tolerance;
		}

		struct batch_builder
		{
			sprite& kit;
			float scale; // output pixels per atlas px
			std::vector<pixel_quad>& quads;

			[[nodiscard]] int pixels_of(int atlas) const
			{
				return std::max(min_piece_pixels, static_cast<int>(std::lround(static_cast<float>(atlas) * scale)));
			}

			// one piece: the frame's texels onto `area`; a piece shorter than the frame's natural pixel size is
			// cropped from its top-left in proportion (the cut last tile)
			void piece(std::size_t frame_index, const rect& area)
			{
				if (area.width <= 0 || area.height <= 0)
				{
					return;
				}
				const auto frame = kit.get_frame(frame_index);
				const float natural_w = static_cast<float>(pixels_of(frame.width));
				const float natural_h = static_cast<float>(pixels_of(frame.height));
				float source_w =
					static_cast<float>(frame.width) * std::min(1.0f, static_cast<float>(area.width) / natural_w);
				float source_h =
					static_cast<float>(frame.height) * std::min(1.0f, static_cast<float>(area.height) / natural_h);
				float source_x = static_cast<float>(frame.x);
				float source_y = static_cast<float>(frame.y);
				if (source_w > static_cast<float>(min_piece_pixels) && !whole_ratio(area.width, source_w))
				{
					source_x += scaled_source_inset;
					source_w -= inset_both_sides * scaled_source_inset;
				}
				if (source_h > static_cast<float>(min_piece_pixels) && !whole_ratio(area.height, source_h))
				{
					source_y += scaled_source_inset;
					source_h -= inset_both_sides * scaled_source_inset;
				}
				quads.push_back(pixel_quad{area, source_x, source_y, source_w, source_h});
			}

			// the frame repeated at its pixel pitch across `area`; the last tile is cut, never squeezed. A frame one
			// texel thick along an axis is one stretched quad along it: every output pixel would sample that same texel
			void tile(std::size_t frame_index, const rect& area)
			{
				const auto frame = kit.get_frame(frame_index);
				const int step_x = frame.width == min_piece_pixels ? std::max(area.width, min_piece_pixels)
				                                                   : pixels_of(frame.width);
				const int step_y = frame.height == min_piece_pixels ? std::max(area.height, min_piece_pixels)
				                                                    : pixels_of(frame.height);
				for (int y = area.y; y < area.y + area.height; y += step_y)
				{
					const int h = std::min(step_y, area.y + area.height - y);
					for (int x = area.x; x < area.x + area.width; x += step_x)
					{
						piece(frame_index, rect{x, y, std::min(step_x, area.x + area.width - x), h});
					}
				}
			}
		};
	} // namespace

	bool draw_nine_slice_batched(renderer& target, sprite& kit, const nine_slice_frames& frames, const rect& dest,
	                             float density, const color& tint, pixel_blend blend)
	{
		const texture* sheet = kit.sheet_texture();
		if (sheet == nullptr || density <= 0.0f)
		{
			return false;
		}
		if (dest.width <= 0 || dest.height <= 0)
		{
			return true;
		}
		rect whole{};
		rect probe{};
		const float x = static_cast<float>(dest.x);
		const float y = static_cast<float>(dest.y);
		if (!target.ui_rect_to_pixels(x, y, static_cast<float>(dest.width), static_cast<float>(dest.height), whole) ||
		    !target.ui_rect_to_pixels(x, y, static_cast<float>(ratio_probe_span), static_cast<float>(ratio_probe_span),
		                              probe))
		{
			return false;
		}
		// the render loop is single-threaded; the scratch keeps its capacity so a warm batch never allocates
		static thread_local std::vector<pixel_quad> quads;
		quads.clear();
		batch_builder build{kit,
		                    static_cast<float>(probe.width) / static_cast<float>(ratio_probe_span) / density, quads};

		const auto corner_tl = kit.get_frame(frames[piece_tl]);
		const auto corner_br = kit.get_frame(frames[piece_br]);
		int left = build.pixels_of(corner_tl.width);
		int right = build.pixels_of(corner_br.width);
		int top = build.pixels_of(corner_tl.height);
		int bottom = build.pixels_of(corner_br.height);
		// a button smaller than its corners shares the width / height between them
		if (left + right > whole.width)
		{
			left = whole.width / corner_share_divisor;
			right = whole.width - left;
		}
		if (top + bottom > whole.height)
		{
			top = whole.height / corner_share_divisor;
			bottom = whole.height - top;
		}
		const int x0 = whole.x;
		const int x1 = x0 + left;
		const int x3 = x0 + whole.width;
		const int x2 = x3 - right;
		const int y0 = whole.y;
		const int y1 = y0 + top;
		const int y3 = y0 + whole.height;
		const int y2 = y3 - bottom;
		const int mid_w = x2 - x1;
		const int mid_h = y2 - y1;
		build.piece(frames[piece_tl], rect{x0, y0, left, top});
		build.piece(frames[piece_tr], rect{x2, y0, right, top});
		build.piece(frames[piece_bl], rect{x0, y2, left, bottom});
		build.piece(frames[piece_br], rect{x2, y2, right, bottom});
		build.tile(frames[piece_t], rect{x1, y0, mid_w, top});
		build.tile(frames[piece_b], rect{x1, y2, mid_w, bottom});
		build.tile(frames[piece_l], rect{x0, y1, left, mid_h});
		build.tile(frames[piece_r], rect{x2, y1, right, mid_h});
		build.tile(frames[piece_c], rect{x1, y1, mid_w, mid_h});
		target.draw_pixel_quads(*sheet, quads, tint, blend);
		return true;
	}

} // namespace hb::client
