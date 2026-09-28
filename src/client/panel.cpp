#include "panel.h"

namespace hb::client
{

	void draw_outline(renderer& target, const rect& area, const color& line)
	{
		target.fill_rect(rect{area.x, area.y, area.width, 1}, line);
		target.fill_rect(rect{area.x, area.y + area.height - 1, area.width, 1}, line);
		target.fill_rect(rect{area.x, area.y, 1, area.height}, line);
		target.fill_rect(rect{area.x + area.width - 1, area.y, 1, area.height}, line);
	}

} // namespace hb::client
