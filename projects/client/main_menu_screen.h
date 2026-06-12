#pragma once

#include "screen.h"

namespace hb::client
{

// The main menu: full-screen page with three buttons (log in / new account / exit).
// Faithful to UpdateScreen_OnMainMenu (original Game.cpp:3200+): sticky focus follows
// the mouse, arrow keys cycle it, Enter or a click inside a button activates.
class main_menu_screen final : public screen
{
public:
	using screen::screen;

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	void activate(int button);

	// focus is sticky like the original: the last hovered/keyed button stays lit
	int m_focus = 1;
};

} // namespace hb::client
