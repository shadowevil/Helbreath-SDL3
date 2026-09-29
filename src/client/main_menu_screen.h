#pragma once

#include "fog_field.h"
#include "particle_system.h"
#include "screen.h"
#include "sound_manager.h" // voice_handle (the looping menu ambiance)
#include "ui_effects.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>

namespace hb::client
{

	// The main menu: the gate backdrop with torch glows, dust and ground fog, and four buttons (Login / New
	// Account / Settings / Exit) along the bottom. Focus is sticky and follows the mouse; arrows cycle it.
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

		// The front-end's ambient dust, sized to the output so it reads the same at any resolution (the login
		// screen shares it).
		[[nodiscard]] static particle_config backdrop_dust(int out_w, int out_h);

	private:
		enum menu_button : std::size_t
		{
			button_login,
			button_new_account,
			button_settings,
			button_exit,
			button_count,
		};

		static constexpr color background_color{0, 0, 0, 255};
		static constexpr int view_width = 640;
		static constexpr int view_height = 480;
		static constexpr int no_button = -1;
		static constexpr float round_to_nearest = 0.5f;
		static constexpr std::string_view ambiance_bed = "main_menu_ambiance";

		// The buttons: kit L buttons in a centred row a fixed margin off the bottom (matching the loading bar).
		static constexpr int button_gap = 16;
		static constexpr int button_bottom_margin = 25;
		static constexpr std::array<std::string_view, button_count> button_labels{
			"menu.login", "menu.new_account", "menu.settings", "menu.exit"};

		// The dust at the 640x480 reference; backdrop_dust scales it to the output.
		static constexpr float dust_count_at_view = 46.0f;
		static constexpr float dust_drift_x = -40.0f;
		static constexpr float dust_swirl_amplitude = 13.0f;
		static constexpr float dust_swirl_frequency = 0.014f;
		static constexpr float dust_size_min = 1.1f;
		static constexpr float dust_size_max = 3.0f;
		static constexpr float dust_edge_fade = 70.0f;
		static constexpr float dust_trail_spacing = 2.5f;

		// The ground fog along the bottom: coarse near the ground, finer toward the back (depth).
		static constexpr float ground_fog_fraction = 0.18f; // the window height the fog fills
		static constexpr float fog_tile_width_at_view = 320.0f;
		static constexpr int fog_layers = 3;
		static constexpr int fog_base_cells = 8;
		static constexpr int fog_octaves = 3;
		static constexpr float fog_scroll_at_view = -20.0f; // right-to-left
		static constexpr float fog_density = 0.62f;
		static constexpr float fog_contrast = 1.9f;
		static constexpr float fog_layer_alpha = 0.34f;
		static constexpr float fog_top_fade = 0.22f;
		static constexpr float fog_size_near = 1.25f; // +25% feature size at the bottom (nearer)
		static constexpr float fog_size_far = 0.5f;   // -50% feature size at the top (farther)
		static constexpr color fog_tint{162, 162, 170, 255};
		static constexpr std::uint64_t fog_seed = 0x666f67ull; // "fog"

		static constexpr std::uint8_t darkening_opacity = 255; // the bottom darkening overlay opacity

		// The footer version stamp (versioning/version_display.md), in OUTPUT space so it hugs the window's
		// corner rather than the pillarboxed 4:3 view; the margin is logical and scales with the window.
		static constexpr color version_color{140, 150, 165, 255};
		static constexpr color version_shadow{12, 10, 8, 255};
		static constexpr int version_margin = 8;
		// the original's three-pass drop shadow (font::draw_text_shadowed), which has no scaled variant
		static constexpr std::array<std::pair<int, int>, 3> version_shadow_offsets{{{0, 1}, {1, 1}, {1, 0}}};

		// The two wall lanterns, in SOURCE-IMAGE pixels of the 1920x1080 gate art, followed through the cover
		// fit (estimated from the art). The style is backdrop_flame_style's defaults: other screens dim from it.
		static constexpr std::array<backdrop_flame, 2> torches{{
			{674, 450, 0.0},
			{1246, 450, 2.5},
		}};
		static constexpr int glow_texture_size = 128;
		static constexpr backdrop_flame_style torch_style{};

		void activate(std::size_t button);
		[[nodiscard]] rect button_rect(std::size_t index);
		[[nodiscard]] int button_at(int x, int y); // no_button when none
		// (re)builds the dust + fog for the output size; called on construction and whenever the window changes
		void build_effects(int out_w, int out_h);

		std::unique_ptr<texture> m_glow;         // radial flame-glow sprite, generated once at construction
		int m_glow_size = 0;
		std::unique_ptr<particle_system> m_dust; // ambient dust drifting across the scene
		std::unique_ptr<fog_field> m_fog;        // thick scrolling ground fog along the bottom of the scene
		int m_fx_out_w = 0; // the output size m_dust / m_fog were built for
		int m_fx_out_h = 0;
		double m_elapsed = 0.0; // drives the torch flicker

		std::size_t m_focus = button_login; // sticky focus
		int m_pressed = no_button;          // button index held down by the mouse
	};

} // namespace hb::client
