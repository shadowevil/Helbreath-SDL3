#pragma once

#include "fog_field.h"
#include "particle_system.h"
#include "screen.h"
#include "sound_manager.h" // voice_handle (the looping menu ambiance)

#include <cstddef>
#include <memory>

namespace hb::client
{

	// The main menu: the gate backdrop (shared with the loading screen) with a bottom darkening, two
	// flickering torch glows that keep the page feeling alive, and four buttons (Login / New Account /
	// Settings / Exit) along the bottom. Focus is sticky and follows the mouse; arrow keys cycle it; Enter or
	// a click activates; the buttons show their hover and pressed states. A looping ambiance bed plays for
	// the screen's lifetime (started on entry, faded out on exit).
	class main_menu_screen final : public screen
	{
	public:
		explicit main_menu_screen(screen_context& context);
		~main_menu_screen() override = default;

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void render(renderer& target) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
#endif

	private:
		void activate(std::size_t button);
		// the on-screen rect of button `index` (0..button_count-1), from the kit button size + layout
		[[nodiscard]] rect button_rect(std::size_t index);
		// the button under (x, y), or -1 when none
		[[nodiscard]] int button_at(int x, int y);
		// (re)builds the dust + fog sized to the current output, so they fill the whole window and read at a
		// consistent density / feature size at any resolution; called on first render and whenever it changes
		void build_effects(int out_w, int out_h);

		std::unique_ptr<texture> m_glow;       // radial flame-glow sprite, generated once at construction
		std::unique_ptr<particle_system> m_dust; // ambient dust drifting across the scene
		std::unique_ptr<fog_field> m_fog;        // thick scrolling ground fog along the bottom of the scene
		int m_fx_out_w = 0; // the output size m_dust / m_fog were built for (rebuilt when the window changes)
		int m_fx_out_h = 0;
		int m_glow_size = 0;
		double m_elapsed = 0.0;   // drives the torch flicker
		std::size_t m_focus = 0;  // sticky focus: 0 = Login, 1 = New Account, 2 = Settings, 3 = Exit
		int m_pressed = -1;       // button index held down by the mouse, or -1
	};

} // namespace hb::client
