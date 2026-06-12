#pragma once

#include "overlay.h"
#include "screen.h"
#include "text_box.h"

#include "shared/net/connection.h"

#include <optional>
#include <string>

namespace hb::client
{

// The login screen, faithful to UpdateScreen_OnLogin (original Game.cpp:24648+):
// the login page art, the dialog plate fading in at (39,121), account/password
// fields, and the plate's baked Connect/Cancel buttons with hover overlays.
// Connect walks the connection stages on the overlay - Connecting / Waiting for
// response / Connected - then hands off to character selection. (The credential
// check itself arrives with the login protocol slice.)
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
	enum class stage : std::uint8_t
	{
		idle,
		connecting,
		waiting,
		connected,
	};

	void on_connect();
	void on_cancel();
	void fail_connection();
	void advance_stage();

	text_box m_account;
	text_box m_password;
	text_box_group m_boxes;
	overlay m_overlay;
	std::optional<hb::shared::net::connection> m_connection;
	stage m_stage = stage::idle;
	double m_stage_elapsed = 0.0;
	double m_elapsed = 0.0;
	std::string m_autotest_spec;
	bool m_autotest_fired = false;
	int m_mouse_x = 0;
	int m_mouse_y = 0;
};

} // namespace hb::client
