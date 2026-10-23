#include "world_label.h"

#include "content_box.h" // fill_rounded_rect, ui_corner_radius_tight
#include "font.h"

#include <cmath>

namespace hb::client
{

	world_label_box world_label_box_at(float centre_x, float top, float text_width, float text_height,
	                                   const world_label_style& style)
	{
		const float width = text_width + style.pad_x * 2.0f;
		return world_label_box{centre_x - width / 2.0f, top, width, text_height + style.pad_y * 2.0f};
	}

	void draw_world_label(renderer& target, font& face, std::string_view text, const world_label_box& box,
	                      const world_label_style& style)
	{
		const rect plate{static_cast<int>(std::lround(box.left)), static_cast<int>(std::lround(box.top)),
		                 static_cast<int>(std::lround(box.width)), static_cast<int>(std::lround(box.height))};
		fill_rounded_rect(target, plate, ui_corner_radius_tight, style.plate);
		face.draw_text_scaled(target, text, box.left + style.pad_x, box.top + style.pad_y, style.scale, style.ink);
	}

} // namespace hb::client
