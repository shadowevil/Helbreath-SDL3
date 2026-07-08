#pragma once

#include "overlay.h"
#include "particle_system.h"
#include "screen.h"
#include "server_request.h"
#include "text_box.h"

#include <memory>
#include <string>

namespace hb::client
{

// The login screen: the gate-door backdrop lit by two flickering lanterns with drifting dust, a
// centered content-box panel with account/password fields, a "remember username" checkbox (persisted
// in the client directory), and Login / Return buttons. Login walks the connection stages on the
// overlay, then hands off to character selection.
//
// autotest_spec ("account,password" via --start-screen login-test:...) fills the fields and presses
// Login automatically - the agent test path.
class login_screen final : public screen
{
public:
	explicit login_screen(screen_context& context, std::string autotest_spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	void on_connect();
	void on_return();
	void toggle_remember();
	// After a successful login, fetches the char-select cache (archetype_presets + loc_archetype) from the
	// login server in a second request, then enters character select (design/plans/cache-system.md). Split out
	// so a cache success, failure, or timeout all funnel through the one navigation point.
	void begin_cache_sync();
	void enter_character_select();
	[[nodiscard]] rect button_rect(int index); // 0 = Login, 1 = Return
	[[nodiscard]] rect checkbox_rect();
	// (re)builds the dust sized to the current output so it fills the whole window at a consistent
	// density; called on first render and whenever the window size changes
	void build_effects(int out_w, int out_h);

	text_box m_account;
	text_box m_password;
	text_box_group m_boxes;
	std::unique_ptr<texture> m_glow;          // radial lantern-glow sprite
	int m_glow_size = 0;
	std::unique_ptr<particle_system> m_dust;  // ambient dust
	int m_fx_out_w = 0; // the output size m_dust was built for (rebuilt when the window changes)
	int m_fx_out_h = 0;
	overlay m_overlay;
	server_request m_request;
	// second one-shot request to the login server, issued after login succeeds, that hash-validates the
	// char-select cache resources; m_fetching_cache gates the update loop into servicing it before we leave
	// for character select.
	server_request m_cache_request;
	bool m_fetching_cache = false;
	bool m_waiting_shown = false; // the overlay advanced from Connecting to Waiting
	double m_elapsed = 0.0;       // drives the lantern flicker and dust
	bool m_remember = false;      // the remember-username checkbox state
	std::string m_remembered_name; // the name currently saved to disk (empty = none)
	std::string m_autotest_spec;
	bool m_autotest_fired = false;
};

} // namespace hb::client
