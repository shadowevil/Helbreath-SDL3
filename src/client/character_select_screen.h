#pragma once

#include "doll.h"
#include "overlay.h"
#include "screen.h"
#include "server_request.h"
#include "text_box.h"

#include "shared/game/player.h"

#include <memory>
#include <string>
#include <vector>

namespace hb::client
{

// Character selection (original UpdateScreen_OnSelectCharacter, Game.cpp:19963+):
// the page art, the four slot boxes showing the account's characters walking in
// their in-game look (entity dolls, rotating), and the five original side
// buttons - Start, New Character, Delete Character, Change Password, Back.
// Delete confirmation and password change open as panels above the page, using
// the original's own dialog art (ND_GAME4 / the DialogText form layer).
//
// autotest_spec via --start-screen charselect-test:<op>,... :
//   passwd,<account>,<old>,<new>     change the password through the real flow
//   delete,<account>,<pw>,<name>     delete the character through the real flow
//   show-passwd,<account>,<pw>       open the password panel (visual capture)
//   show-delete,<account>,<pw>,<name> open the delete query (visual capture)
class character_select_screen final : public screen
{
public:
	explicit character_select_screen(screen_context& context, std::string autotest_spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

private:
	enum class panel_mode : std::uint8_t
	{
		none,
		confirm_delete,
		change_password,
	};

	void activate_button(int button);
	void rebuild_slot_dolls();
	void open_delete_confirm();
	void open_password_change();
	void close_panel();
	void send_delete(const std::string& name);
	void send_password_change(const std::string& old_password, const std::string& new_password);
	void send_enter_game();
	void submit_password_form();
	void finish_request(std::string_view lang_id, bool success);
	void render_delete_confirm(renderer& target);
	void render_password_change(renderer& target);

	std::vector<hb::shared::game::player> m_characters; // one per filled slot
	std::vector<doll> m_slot_dolls;
	std::vector<std::string> m_slot_levels; // formatted once per roster change

	panel_mode m_mode = panel_mode::none;
	std::string m_delete_name; // the character the query is about
	text_box m_old_password;
	text_box m_new_password;
	text_box m_confirm_password;
	text_box_group m_password_boxes;

	// which response the in-flight request expects (one request at a time)
	enum class pending_request : std::uint8_t
	{
		none,
		delete_character,
		change_password,
		enter_game,
	};

	server_request m_request;
	pending_request m_pending = pending_request::none;

	overlay m_overlay;
	double m_anim_elapsed = 0.0; // drives the selected-slot glow pulse and double-click timing
	int m_last_click_slot = -1;  // last slot clicked, for double-click (select + enter) detection
	double m_last_click_at = -10.0;
	int m_selected_slot = 0; // sticky like the original's focus
	std::string m_autotest_spec;
	bool m_autotest_fired = false;
};

} // namespace hb::client
