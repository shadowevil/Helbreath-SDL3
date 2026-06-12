#include "helbreath_game.h"

#include "account_create_screen.h"
#include "asset_ids.h"
#include "character_create_screen.h"
#include "character_select_screen.h"
#include "character_test_screen.h" // self-guarded: empty outside DEF_CLAUDE_TESTING
#include "exit_screen.h"
#include "lang.h"
#include "login_screen.h"
#include "main_menu_screen.h"
#include "splash_screen.h"
#include "sprite_font_tables.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

namespace hb::client
{
namespace
{

// The original renders its text in Tahoma 16px (DXC_ddraw.cpp CreateFont).
constexpr float body_text_height = 16.0f;

// bank order inside sprite_fonts.pak (recipes/sprite_fonts.json)
constexpr std::size_t sprite_font_bank_medieval = 0;

} // namespace

helbreath_game::helbreath_game()
	: m_ui_screens("ui_screens"), m_ui_widgets("ui_widgets")
{
}

bool helbreath_game::initialize(renderer& target, const std::filesystem::path& asset_root,
                                std::string_view debug_start_screen)
{
	// Bootstrap preload: fonts, the loading/splash screens and their widgets load
	// first, synchronously, so something is on screen from the very first frame.
	try
	{
		const std::filesystem::path fonts = asset_root / "fonts";
		m_font_regular = std::make_unique<font>(target, fonts / "tahoma.ttf", body_text_height);
		m_font_bold = std::make_unique<font>(target, fonts / "tahoma_bold.ttf", body_text_height);
	}
	catch (const std::exception& error)
	{
		log::error("font load failed: {}", error.what());
		return false;
	}

	const std::filesystem::path sprites = asset_root / "sprites";
	if (!m_ui_screens.load_pak(target, sprites / "ui_screens.pak"))
	{
		return false;
	}
	if (!m_ui_widgets.load_pak(target, sprites / "ui_widgets.pak"))
	{
		return false;
	}

	try
	{
		m_font_medieval = std::make_unique<font>(target, sprites / "sprite_fonts.pak",
		                                         sprite_font_bank_medieval,
		                                         sprite_font::medieval_first_char,
		                                         sprite_font::medieval_advances,
		                                         sprite_font::default_advance);
	}
	catch (const std::exception& error)
	{
		log::error("sprite font load failed: {}", error.what());
		return false;
	}
	if (!lang::load(asset_root / "lang.json"))
	{
		return false;
	}

	m_entities.emplace(target, asset_root);
	m_screen_context.emplace(screen_context{m_ui_screens, m_ui_widgets, *m_font_regular,
	                                        *m_font_bold, *m_font_medieval, m_screen_manager,
	                                        target, asset_root, m_session,
	                                        [this]() { m_quit_requested = true; }, *m_entities});
	m_screen_manager.set_context(*m_screen_context);

#ifdef DEF_CLAUDE_TESTING
	// agent/test tooling: boot straight into a named screen
	if (debug_start_screen == "menu")
	{
		m_screen_manager.set_screen<main_menu_screen>();
	}
	else if (debug_start_screen == "account")
	{
		m_screen_manager.set_screen<account_create_screen>();
	}
	else if (debug_start_screen.starts_with("account-test:"))
	{
		// agent automation: fills the form and presses Create through the real flow
		m_screen_manager.set_screen<account_create_screen>(
			std::string(debug_start_screen.substr(std::string_view("account-test:").size())));
	}
	else if (debug_start_screen == "exit")
	{
		m_screen_manager.set_screen<exit_screen>();
	}
	else if (debug_start_screen == "login")
	{
		m_screen_manager.set_screen<login_screen>();
	}
	else if (debug_start_screen.starts_with("login-test:"))
	{
		// agent automation: fills the login form and presses Connect
		m_screen_manager.set_screen<login_screen>(
			std::string(debug_start_screen.substr(std::string_view("login-test:").size())));
	}
	else if (debug_start_screen == "charselect")
	{
		m_screen_manager.set_screen<character_select_screen>();
	}
	else if (debug_start_screen.starts_with("charselect-test:"))
	{
		// agent automation: password change / character deletion ops
		m_screen_manager.set_screen<character_select_screen>(
			std::string(debug_start_screen.substr(std::string_view("charselect-test:").size())));
	}
	else if (debug_start_screen == "charcreate")
	{
		m_screen_manager.set_screen<character_create_screen>();
	}
	else if (debug_start_screen.starts_with("charcreate:"))
	{
		// agent automation: presets appearance/name and presses Create
		m_screen_manager.set_screen<character_create_screen>(
			std::string(debug_start_screen.substr(std::string_view("charcreate:").size())));
	}
	else if (debug_start_screen == "test")
	{
		m_screen_manager.set_screen<character_test_screen>();
	}
	else if (debug_start_screen.starts_with("test:"))
	{
		m_screen_manager.set_screen<character_test_screen>(
			std::string(debug_start_screen.substr(std::string_view("test:").size())));
	}
	else
	{
		if (!debug_start_screen.empty())
		{
			log::warning("unknown --start-screen '{}' - booting normally", debug_start_screen);
		}
		m_screen_manager.set_screen<splash_screen>();
	}
#else
	static_cast<void>(debug_start_screen);
	m_screen_manager.set_screen<splash_screen>();
#endif
	return true;
}

void helbreath_game::handle_event(const event& incoming)
{
	// cursor position lives in the context: the cursor draw and every screen's
	// hover logic read the same value
	if (incoming.type == event_type::mouse_move && m_screen_context.has_value())
	{
		m_screen_context->mouse_x = incoming.x;
		m_screen_context->mouse_y = incoming.y;
	}
	m_screen_manager.handle_event(incoming);
}

void helbreath_game::update(double step_seconds)
{
	m_screen_manager.update(step_seconds);
}

void helbreath_game::render(renderer& target, double interpolation_alpha)
{
	static_cast<void>(interpolation_alpha);
	m_screen_manager.render(target);

	// the game cursor draws above interactive screens (the OS cursor is hidden;
	// passive screens like splash/loading opt out via shows_cursor)
	if (m_screen_manager.cursor_visible() && m_screen_context.has_value())
	{
		m_ui_widgets[ui_widgets::cursor].draw(target, 0, m_screen_context->mouse_x,
		                                      m_screen_context->mouse_y);
	}
}

} // namespace hb::client
