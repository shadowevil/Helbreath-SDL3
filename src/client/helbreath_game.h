#pragma once

#include "asset_archives.h"
#include "backdrop_flames.h"
#include "client_session.h"
#include "content_cache.h"
#include "creature_renderer.h"
#include "effect_player.h"
#include "font.h"
#include "font_cache.h"
#include "game.h"
#include "hardware_cursor.h"
#include "item_catalog.h"
#include "light_reload.h"
#include "pivot_reload.h"
#include "player_model_renderer.h"
#include "player_renderer.h"
#include "screen.h"
#include "screen_manager.h"
#include "shadow.h"
#include "sharp_resampler.h"
#include "sound_manager.h"
#include "sprite_collection.h"
#include "ui_frame_sizes.h"
#include "world_assets.h"

#include "shared/game/entity_registry.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The Helbreath game: owns the shared assets and the screen manager; all gameplay and presentation
	// lives in the screen classes.
	class helbreath_game final : public game
	{
	public:
		helbreath_game();

		[[nodiscard]] bool initialize(renderer& target, const std::filesystem::path& asset_root,
		                              std::string_view debug_start_screen, graphics_settings& settings,
		                              std::function<void()> persist_settings, game_settings& game,
		                              std::function<void()> persist_game,
		                              std::function<void()> apply_display, sound_settings& sound,
		                              std::function<void()> persist_sound) override;

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void poll_network() override;
		void close_network() override;
		void render(renderer& target, double interpolation_alpha) override;
		void set_input_modifiers(input_modifiers mods) override;
		void on_display_changed(float logical_scale) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::string agent_state_json() override;
		[[nodiscard]] std::string agent_probe(int logical_x, int logical_y) override;
		[[nodiscard]] agent_front agent_front_at(int logical_x, int logical_y) override;
		[[nodiscard]] std::string agent_reload_pivots(std::string_view archive, std::string_view entry,
		                                              std::string_view dir) override;
		[[nodiscard]] std::string agent_reload_lights() override;
		void agent_attached(bool attached) override;
		[[nodiscard]] bool agent_debug_kill() override;
		[[nodiscard]] bool agent_debug_status(std::string_view status, std::uint32_t duration_ms,
		                                      std::uint32_t target_object_id, std::string& detail) override;
		[[nodiscard]] bool agent_preview_status(std::string_view internal_name) override;
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
		void agent_frame_presented() override;
		[[nodiscard]] bool agent_set_audio(const agent_audio_request& request, std::string& reply_json,
		                                   std::string& error) override;
		[[nodiscard]] bool agent_world(const agent_world_request& request, std::string& reply_json,
		                               std::string& error) override;
		[[nodiscard]] bool agent_model_atlas(renderer& target, const std::filesystem::path& output_path,
		                                     std::string& reply_json, std::string& error) override;
		[[nodiscard]] bool agent_set_player_models(bool on, const renderer& target, std::string& reply_json,
		                                           std::string& error) override;
		[[nodiscard]] bool agent_doll_probe(std::optional<int> time_ms, std::optional<bool> morph,
		                                    std::optional<bool> underwear, std::string& reply_json,
		                                    std::string& error) override;
		[[nodiscard]] bool agent_model_items_probe(std::string& reply_json, std::string& error) override;
		[[nodiscard]] bool agent_self_tests(std::string& reply_json, std::string& error) override;
		[[nodiscard]] bool agent_model_bench_start(int count, bool models, double seconds, bool lineup,
		                                           std::string& error) override;
		[[nodiscard]] bool agent_model_bench_result(std::string& reply_json) override;
		input_modifiers agent_set_modifier_latch(std::optional<bool> shift, std::optional<bool> ctrl,
		                                         std::optional<bool> alt) override;
#endif

		[[nodiscard]] bool wants_quit() const override
		{
			return m_quit_requested;
		}

	private:
		// The five TrueType bindings screen_context hands out at ONE density: references into m_fonts.
		struct bound_fonts
		{
			font& regular;
			font& bold;
			font& label;
			font& icon;
			font& title;
		};

		// Font sizes. The original rendered Tahoma 16px (DXC_ddraw.cpp CreateFont); the body face draws at 14.
		static constexpr float body_text_height = 14.0f;
		static constexpr float label_text_height = 11.0f; // the small kit button label font
		// the icons are inline MARKERS beside a label, so smaller than the body text (an em square = on-screen size)
		static constexpr float icon_height = 9.0f;
		// the decorative faces keep the 20px glyph box of the sprite-font banks they replaced
		static constexpr float title_text_height = 20.0f;
		// The combat face pins at its BIG tier (1999 type 0), the size the cast shout draws at; the medium
		// tier is a smaller lazy bake.
		static constexpr float combat_text_height = 18.0f;
		// The general UI face. The 1999 Tahoma was 16; 13 / 10 keep today's widths (plans/completed/font_overhaul.md Q4).
		static constexpr float general_text_height = 13.0f;
		static constexpr float general_label_height = 10.0f;
		// The 1999 type 2 sprite font: 8px capitals in an 11px cell, about 10 of our height units.
		static constexpr float overlay_small_text_height = 10.0f;

		// Archive paths: the data files, then the sprite groups this object loads and owns.
		static constexpr std::string_view data_directory = "data";
		static constexpr std::string_view cache_directory = "cache";
		static constexpr std::string_view lang_path = "data/lang.json";
		static constexpr std::string_view items_path = "data/items.json";
		static constexpr std::string_view light_emitters_path = "data/light_emitters.json";
		static constexpr std::string_view map_environments_path = "data/map_environments.json";
		static constexpr std::string_view object_animations_path = "data/object_animations.json";
		static constexpr std::string_view object_shadows_path = "data/object_shadows.json";
		static constexpr std::string_view object_draw_layers_path = "data/object_draw_layers.json"; // HB-0803
#ifdef DEF_CLAUDE_TESTING
		// the shadow editor's loose override, in the client's dev directory (dev_directory.h); never inside an archive
		static constexpr std::string_view object_shadows_local_file = "object_shadows.local.json";
#endif
		static constexpr std::string_view entity_registry_path = "data/entity_registry.json";
		static constexpr std::string_view sounds_path = "data/sounds.json";
		static constexpr std::string_view music_path = "data/music.json";
		static constexpr std::string_view ui_screens_group = "sprites/ui_screens";
		static constexpr std::string_view ui_widgets_group = "sprites/ui_widgets";
		static constexpr std::string_view objects_group = object_frames_group;
		static constexpr std::size_t first_group_slot = 0;
		// the item atlas sheets drawn sharp: the inventory icons only (item_catalog::inventory_atlas_sprite)
		static constexpr std::array<std::size_t, 1> sharp_item_atlases{item_catalog::inventory_atlas_sprite};
		// the NEAREST item atlas sheets UI anti-aliasing may smooth: the equip sheet the dolls wear. (The inventory icons
		// are smoothed through their sharp frames; the ground icons are world art.)
		static constexpr std::array<std::size_t, 1> smoothed_item_atlases{item_catalog::equip_atlas_sprite};
		// how the dialogs enlarge the 1x inventory icons: the user's pick of the HB-0396 candidates
		static constexpr enlarge_filter item_icon_filter = enlarge_filter::sharp_unsharp;
		// the backdrops are authored at screen size: drawn by cover fit, never at a logical size of their own
		static constexpr float backdrop_density = 1.0f;
		static constexpr float round_to_nearest = 0.5f;

		// the --start-screen value that runs the load itself instead of running it up front
		static constexpr std::string_view loading_start_screen = "loading";

		// Pins the five bindings at `density` (font_cache::pin); idempotent, baking only on the first call.
		[[nodiscard]] bound_fonts pin_fonts(font_density density);
		// Re-targets the dialog-density bindings to display scale x UI scale, so dialog text stays crisp.
		void retarget_dialog_fonts();
#ifdef DEF_CLAUDE_TESTING
		// The Debug tab's item-upscaler pick, applied to the inventory icons (their cached sizes rebake on next draw).
		void apply_item_upscaler();
#endif

		// The bulk-load phases the loading screen runs under its progress bar, one lang.json label each.
		void build_loading_stages(renderer& target);
		// The first screen: the splash, or a named --start-screen in a testing build.
		void start_first_screen(std::string_view debug_start_screen);

#ifdef DEF_CLAUDE_TESTING
		// The sprite groups the live pivot reload may write into: only groups this object owns for the whole
		// process, so the raw pointers outlive the call (per-model art comes and goes with the screen).
		[[nodiscard]] std::vector<pivot_reload_group> pivot_groups();
#endif

		// Every TrueType size the client draws with; the screen_context bindings are PINNED entries, re-baked
		// in place on a rescale. Constructed in initialize() once the renderer is known.
		std::optional<font_cache> m_fonts;
		// Pinned at SCREEN density: world text sits on the display's pixel grid, never a dialog's.
		font* m_font_combat = nullptr;        // floating combat text and the cast shout
		font* m_font_overlay_small = nullptr; // the small combat tier
		font* m_font_general = nullptr;       // the front end's body text
		font* m_font_general_bold = nullptr;  // the front end's bold names
		font* m_font_general_label = nullptr; // the front end's kit button labels
		font* m_font_general_label_bold = nullptr; // ...and their bold twin, a popup's primary action
		font* m_dialog_font_label_bold = nullptr;  // the dialog-density kit label's bold twin (dialog density)
		font* m_font_emoji = nullptr;  // the colour emoji face, pinned at SCREEN density (chat draws it every frame)

		// The mounted data/*.hba set, file-backed and lazy; every screen loads its art from it.
		std::optional<asset_archives> m_assets;
		// the UI art's sharp resampler and the per-frame logical sizes it lays out by; declared before every
		// collection that points at it, so it outlives them (HB-0295)
		sharp_resampler m_sharp_resampler;
		ui_frame_sizes m_ui_frame_sizes;
		backdrop_flames m_backdrop_flames;
		sprite_collection m_ui_screens;
		sprite_collection m_ui_widgets;
		// the OS-drawn cursor (HB-0835); its SDL cursors are freed in close_network, before the window goes
		hardware_cursor m_hardware_cursor;
		sprite_collection m_item_atlases; // the item icon sheets: ground / inventory / equip (+ their tint masks)
		// the map-independent static-object art and its shadows, preloaded once so a map change never re-decodes it
		sprite_collection m_object_sprites{"objects"};
		shadow_caster m_object_shadows{shadow_anchor::tile_left}; // objects anchor at their tile's left edge
		sprite_collection m_dynamic_sprites{"dynamic_objects"}; // HB-0722: the dynamic objects' own sheets
		shadow_caster m_dynamic_shadows{shadow_anchor::tile_left}; // their shadow masks, anchored like the objects'
		// the effect catalogue and its lightmap bake, loaded on the loading screen, never on map entry
		effect_player m_effect_player;
		// The shared compositors and the entity registry, loaded once and kept across screen transitions.
		std::optional<player_renderer> m_entities;
		// the 3D player bodies over the sprite compositor above: what every screen draws players with (sprites until
		// models are switched on)
		std::optional<player_model_renderer> m_model_entities;
		hb::shared::game::entity_registry m_entity_registry;
		std::optional<creature_renderer> m_creatures;

		screen_manager m_screen_manager;
		client_session m_session;
		// server-authored static content, with its files under asset_root/cache
		std::optional<content_cache> m_content_cache;
		// session-lived world state the in-world screens share (world_assets.h)
		std::optional<world_assets> m_world_assets;
		// the sound engine; its device init is non-fatal
		std::optional<sound_manager> m_sound_manager;
		// render() pumps the audio on real elapsed time, independent of the fixed sim step
		std::chrono::steady_clock::time_point m_last_audio_pump = std::chrono::steady_clock::now();
		std::vector<loading_stage> m_loading_stages;
		std::optional<screen_context> m_screen_context;
		bool m_quit_requested = false;

#ifdef DEF_CLAUDE_TESTING
		// the live pivot reload and its mtime watcher, on its own half-second timer inside update()
		pivot_reload m_pivot_reload;
		// the live light reload: the dev override of light_emitters.json, polled inside update() (HB-0720)
		light_reload m_light_reload;
		// The agent bridge's HELD-MODIFIER LATCH, OR-ed over the hardware state so a real held key still works;
		// all false (the start state) = the client behaves exactly as without the bridge.
		input_modifiers m_agent_modifier_latch;
		// HB-0724: the agent's god wish, kept here so it survives a screen change (logout and re-entry); cleared
		// when the agent detaches. Handed to the active screen with the attachment every frame.
		bool m_agent_attached = false;
		bool m_agent_god = false;
		// set_god: stores the wish on any screen and reports whether it is queued on the link yet.
		[[nodiscard]] bool agent_set_god(bool on, std::string& reply_json, std::string& error);

		// MODEL BENCH (wave 9): one run at a time. The frames of the warm-up (the models' first load, the atlas's
		// first pages) are not counted; every frame after it until the window closes is, then the dummies go and
		// the player-models setting is put back as it was.
		static constexpr double model_bench_warmup_seconds = 1.0;
		// the sample vectors are reserved for this many frames a second, so a run never reallocates mid-window
		static constexpr double model_bench_reserved_fps = 1000.0;
		struct model_bench_run
		{
			bool running = false;
			bool models = false;
			int count = 0;
			double seconds = 0.0;
			std::size_t spawned = 0;
			std::chrono::steady_clock::time_point measure_from{};
			std::chrono::steady_clock::time_point measure_until{};
			std::chrono::steady_clock::time_point last_frame{};
			bool has_last_frame = false;
			std::vector<double> frame_ms;
			std::vector<double> prepare_ms;
			std::vector<double> atlas_render_ms;
			std::vector<double> composite_ms;
			std::size_t bodies_total = 0;
			std::size_t modelled_total = 0;
			std::size_t fallbacks_total = 0;
			std::size_t pages_max = 0;
			std::size_t cells_max = 0;
			std::size_t cells_per_page = 0;
			int cell_side = 0;
		};
		// per rendered frame: samples the frame while a bench runs and closes it when its window is over
		void model_bench_frame(const renderer& target);
		// the dummies removed and the reply built; a non-empty `failure` makes it an error reply (the world was left)
		void finish_model_bench(std::string_view failure);
		model_bench_run m_model_bench;
		std::optional<std::string> m_model_bench_reply; // a finished bench's reply, until collected
#endif
	};

} // namespace hb::client
