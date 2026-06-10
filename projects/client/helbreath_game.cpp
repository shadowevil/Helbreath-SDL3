#include "helbreath_game.h"

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};

} // namespace

void helbreath_game::handle_event(const event& incoming)
{
	static_cast<void>(incoming);
}

void helbreath_game::update(double step_seconds)
{
	static_cast<void>(step_seconds);
}

void helbreath_game::render(renderer& target, double interpolation_alpha)
{
	static_cast<void>(interpolation_alpha);
	target.clear(background_color);
}

} // namespace hb::client
