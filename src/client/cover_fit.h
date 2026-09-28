#pragma once

#include "renderer.h" // rect

#include <cstdint>

namespace hb::client
{

	// The "cover" fit of a source image (img_w x img_h) onto an output (out_w x out_h): the largest
	// centered crop of the source whose aspect matches the output, so scaling that crop to fill the output
	// preserves the source's aspect and crops the overflow (it never letterboxes). A 16:9 source shows
	// whole on a 16:9 display, its central 4:3 region on a 4:3 display, and a central horizontal band on an
	// ultrawide display.
	//
	// Besides drawing a cover background, this maps a point in SOURCE-IMAGE pixels to OUTPUT pixels - so an
	// overlay anchored to the scene (a lantern glow, ground fog) can follow the image as the visible crop
	// changes with resolution. Image coordinates are frame-local (0,0 = the frame's top-left), so callers
	// pass positions measured in the source art, independent of where the frame sits in its atlas.
	struct cover_fit
	{
		rect source;    // the shown source sub-rect, in frame-local image pixels (centered)
		int out_w = 0;
		int out_h = 0;

		[[nodiscard]] float scale_x() const
		{
			return source.width > 0 ? static_cast<float>(out_w) / static_cast<float>(source.width) : 1.0f;
		}
		[[nodiscard]] float scale_y() const
		{
			return source.height > 0 ? static_cast<float>(out_h) / static_cast<float>(source.height) : 1.0f;
		}
		// for a true cover fit scale_x == scale_y; one representative scale for sizing radii / feature sizes
		[[nodiscard]] float scale() const { return scale_y(); }

		[[nodiscard]] float to_output_x(float image_x) const
		{
			return (image_x - static_cast<float>(source.x)) * scale_x();
		}
		[[nodiscard]] float to_output_y(float image_y) const
		{
			return (image_y - static_cast<float>(source.y)) * scale_y();
		}
	};

	[[nodiscard]] inline cover_fit compute_cover_fit(int img_w, int img_h, int out_w, int out_h)
	{
		cover_fit fit;
		fit.out_w = out_w;
		fit.out_h = out_h;
		fit.source = rect{0, 0, img_w, img_h};
		if (img_w <= 0 || img_h <= 0 || out_w <= 0 || out_h <= 0)
		{
			return fit;
		}
		// compare aspects by cross-multiplying (out_w/out_h vs img_w/img_h) to stay in integers
		const std::int64_t out_by_img_h = static_cast<std::int64_t>(out_w) * img_h;
		const std::int64_t out_by_img_w = static_cast<std::int64_t>(out_h) * img_w;
		if (out_by_img_h < out_by_img_w)
		{
			// output narrower than the source (e.g. 4:3 vs 16:9): keep full height, crop the sides
			const int crop_w = static_cast<int>((static_cast<std::int64_t>(img_h) * out_w) / out_h);
			fit.source = rect{(img_w - crop_w) / 2, 0, crop_w, img_h};
		}
		else if (out_by_img_h > out_by_img_w)
		{
			// output wider than the source (ultrawide): keep full width, crop top and bottom
			const int crop_h = static_cast<int>((static_cast<std::int64_t>(img_w) * out_h) / out_w);
			fit.source = rect{0, (img_h - crop_h) / 2, img_w, crop_h};
		}
		return fit;
	}

} // namespace hb::client
