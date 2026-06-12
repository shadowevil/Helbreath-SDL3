#include "panel.h"

namespace hb::client
{
namespace
{

constexpr color panel_fill{0, 0, 0, 186};
constexpr color border_outer{52, 38, 22, 255};   // dark bronze
constexpr color border_gold{196, 154, 80, 255};  // helbreath gold
constexpr color border_shadow{24, 18, 10, 255};  // inner shadow line

void outline(renderer& target, const rect& area, const color& line)
{
	target.fill_rect(rect{area.x, area.y, area.width, 1}, line);
	target.fill_rect(rect{area.x, area.y + area.height - 1, area.width, 1}, line);
	target.fill_rect(rect{area.x, area.y, 1, area.height}, line);
	target.fill_rect(rect{area.x + area.width - 1, area.y, 1, area.height}, line);
}

} // namespace

void draw_panel(renderer& target, const rect& area)
{
	target.fill_rect(area, panel_fill);
	outline(target, area, border_outer);
	outline(target, rect{area.x + 1, area.y + 1, area.width - 2, area.height - 2}, border_gold);
	outline(target, rect{area.x + 2, area.y + 2, area.width - 4, area.height - 4}, border_shadow);
}

} // namespace hb::client
