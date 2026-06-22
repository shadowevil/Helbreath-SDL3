#pragma once

#include "shared/util/claude_testing.h"
#ifdef DEF_CLAUDE_TESTING

#include "dialog.h"
#include "screen.h"

namespace hb::client
{

// Developer page for trying the Citadel content-box panel (draw_content_box) at small / medium /
// large sizes and with the frame + header variations. --start-screen panel-test. Escape -> menu.
class panel_test_screen final : public screen
{
public:
	using screen::screen;

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

	// interactive (clickable close buttons), so the cursor is shown
	[[nodiscard]] bool shows_cursor() const override
	{
		return true;
	}

	// dev screen: no fade, so a low --frames capture is not mid-fade-dark
	[[nodiscard]] double fade_in_duration() const override
	{
		return 0.0;
	}

	[[nodiscard]] double fade_out_duration() const override
	{
		return 0.0;
	}

private:
	int m_close_hover = -1;             // panel whose close button the mouse is over (-1 none)
	int m_close_press = -1;             // panel whose close button is held down (-1 none)
	bool m_visible[3] = {true, true, true}; // a close click hides that panel
	dialog_manager m_dialogs;           // dev: exercises the dialog system (the settings window)
	bool m_dialog_opened = false;
};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
