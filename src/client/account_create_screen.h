#pragma once

#include "overlay.h"
#include "screen.h"
#include "server_request.h"
#include "text_box.h"

#include <memory>
#include <string>

namespace hb::client
{

// Account creation: the user-supplied background, a drawn panel, four text boxes
// (username, password, confirm password, email) and the original's Create / Clear /
// Cancel dialog buttons. Create talks to the login server; activity and the server's
// response are presented through the modal overlay.
class account_create_screen final : public screen
{
public:
	explicit account_create_screen(screen_context& context);

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;
#ifdef DEF_CLAUDE_TESTING
	[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
#endif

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
	server_request m_request;
};

} // namespace hb::client
