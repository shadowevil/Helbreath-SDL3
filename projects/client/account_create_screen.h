#pragma once

#include "overlay.h"
#include "screen.h"
#include "text_box.h"

#include "shared/net/connection.h"

#include <optional>
#include <string>

namespace hb::client
{

// Account creation: the user-supplied background, a drawn panel, four text boxes
// (username, password, confirm password, email) and the original's Create / Clear /
// Cancel dialog buttons. Create talks to the login server; activity and the server's
// response are presented through the modal overlay.
//
// autotest_spec ("name,password,email" via --start-screen account-test:...) fills the
// fields and presses Create automatically - the agent test path through the REAL flow.
class account_create_screen final : public screen
{
public:
	explicit account_create_screen(screen_context& context, std::string autotest_spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	void on_create();
	void on_clear();
	void on_cancel();
	void finish_request(std::string_view lang_id, bool success);

	text_box m_username;
	text_box m_password;
	text_box m_confirm;
	text_box m_email;
	text_box_group m_boxes;
	overlay m_overlay;
	std::optional<hb::shared::net::connection> m_connection;
	double m_awaiting_elapsed = 0.0;
	bool m_awaiting_response = false;
	std::string m_autotest_spec;
	bool m_autotest_fired = false;
	int m_mouse_x = 0;
	int m_mouse_y = 0;
};

} // namespace hb::client
