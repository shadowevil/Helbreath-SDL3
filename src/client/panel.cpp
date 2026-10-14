#include "panel.h"

#include <algorithm>

namespace hb::client
{

	void draw_outline(renderer& target, const rect& area, const color& line)
	{
		target.fill_rect(rect{area.x, area.y, area.width, 1}, line);
		target.fill_rect(rect{area.x, area.y + area.height - 1, area.width, 1}, line);
		target.fill_rect(rect{area.x, area.y, 1, area.height}, line);
		target.fill_rect(rect{area.x + area.width - 1, area.y, 1, area.height}, line);
	}

	void draw_dashed_outline(renderer& target, const rect& area, const color& line, int dash, int gap)
	{
		const int dash_px = std::max(1, dash);
		const int step = dash_px + std::max(0, gap);
		for (int offset = 0; offset < area.width; offset += step)
		{
			const int length = std::min(dash_px, area.width - offset);
			target.fill_rect(rect{area.x + offset, area.y, length, 1}, line);
			target.fill_rect(rect{area.x + offset, area.y + area.height - 1, length, 1}, line);
		}
		for (int offset = 0; offset < area.height; offset += step)
		{
			const int length = std::min(dash_px, area.height - offset);
			target.fill_rect(rect{area.x, area.y + offset, 1, length}, line);
			target.fill_rect(rect{area.x + area.width - 1, area.y + offset, 1, length}, line);
		}
	}

} // namespace hb::client
