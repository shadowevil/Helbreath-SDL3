#pragma once

#include "entity_renderer.h"
#include "font.h"
#include "game.h"
#include "screen.h"
#include "client_session.h"
#include "screen_manager.h"
#include "sprite_collection.h"

#include <memory>
#include <optional>

namespace hb::client
{

// The Helbreath game: owns the shared assets and the screen manager; all gameplay
// and presentation logic lives in the individual screen classes (one .h/.cpp each).
class helbreath_game final : public game
{
public:
	helbreath_game();

	[[nodiscard]] bool initialize(renderer& target, const std::filesystem::path& asset_root,
	                              std::string_view debug_start_screen, graphics_settings& settings,
	                              std::function<void()> persist_settings) override;

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target, double interpolation_alpha) override;
	void set_input_modifiers(input_modifiers mods) override;
	void on_display_changed(float logical_scale) override;

	[[nodiscard]] bool wants_quit() const override
	{
		return m_quit_requested;
	}

private:
	std::unique_ptr<font> m_font_regular;
	std::unique_ptr<font> m_font_bold;
	std::unique_ptr<font> m_font_medieval;
	sprite_collection m_ui_screens;
	sprite_collection m_ui_widgets;
	// shared character compositor: its body/hair/underwear paks load once per
	// process and survive screen transitions (exposed via screen_context)
	std::optional<entity_renderer> m_entities;
	screen_manager m_screen_manager;
	client_session m_session;
	std::optional<screen_context> m_screen_context;
	bool m_quit_requested = false;
};

} // namespace hb::client
