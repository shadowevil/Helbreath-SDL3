#pragma once

#include "overlay.h"
#include "screen.h"
#include "server_request.h"
#include "text_box.h"

#include <string>

namespace hb::client
{

// The login screen, faithful to UpdateScreen_OnLogin (original Game.cpp:24648+):
// the login page art, the dialog plate fading in at (39,121), account/password
// fields, and the plate's baked Connect/Cancel buttons with hover overlays.
// Connect walks the connection stages on the overlay - Connecting / Waiting for
// response - then hands off to character selection.
class login_screen final : public screen
{
public:
	// autotest_spec ("account,password" via --start-screen login-test:...) fills the
	// fields and presses Connect automatically - the agent test path
	explicit login_screen(screen_context& context, std::string autotest_spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	void on_connect();
	void on_cancel();

	text_box m_account;
	text_box m_password;
	text_box_group m_boxes;
	overlay m_overlay;
	server_request m_request;
	bool m_waiting_shown = false; // the overlay advanced from Connecting to Waiting
	double m_elapsed = 0.0;
	std::string m_autotest_spec;
	bool m_autotest_fired = false;
};

} // namespace hb::client
