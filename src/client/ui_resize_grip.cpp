#include "ui_resize_grip.h"

#include <algorithm>
#include <cmath>

namespace hb::client
{

	rect resize_grip_rect(int right, int bottom)
	{
		return rect{right - resize_grip_size, bottom - resize_grip_size, resize_grip_size, resize_grip_size};
	}

	void draw_resize_grip(renderer& target, const rect& grip, const color& ink, int thickness)
	{
		const int right = grip.x + grip.width;
		const int bottom = grip.y + grip.height;
		for (int notch = 0; notch < resize_grip_notches; ++notch)
		{
			// Each notch is an L inset one pitch further in, running to the corner: stopping a pitch short
			// left the innermost of the three with nothing to draw at 9 px.
			const int inset = notch * resize_grip_notch_gap;
			const int length = grip.width - inset;
			if (length <= 0)
			{
				continue;
			}
			target.fill_rect(rect{right - thickness - inset, bottom - length, thickness, length}, ink);
			target.fill_rect(rect{right - length, bottom - thickness - inset, length, thickness}, ink);
		}
	}

	void resize_drag::begin(int pointer_x, int pointer_y, const size_px& start)
	{
		m_active = true;
		m_grab_x = pointer_x;
		m_grab_y = pointer_y;
		m_start = start;
	}

	size_px resize_drag::size_at(int pointer_x, int pointer_y, float scale) const
	{
		const float draw_scale = std::max(scale, min_draw_scale);
		return size_px{m_start.width + static_cast<int>(std::lround(static_cast<float>(pointer_x - m_grab_x) / draw_scale)),
		               m_start.height + static_cast<int>(std::lround(static_cast<float>(pointer_y - m_grab_y) / draw_scale))};
	}

} // namespace hb::client
