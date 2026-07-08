#pragma once

#include "editor_state.h"
#include "map_document.h"
#include "map_view.h"

#include "shared/util/claude_testing.h"

#include <SDL3/SDL.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace hb::tools::mapedit
{

class client_assets;
class tile_sheets;
class pattern_library;

// The map editor application: owns the SDL window/renderer and the ImGui context, runs the
// event loop, and orchestrates the layered canvas + panels. The SDL window/renderer are raw
// owning pointers (the one sanctioned exception to unique_ptr-only ownership, for the renderer
// teardown order); everything else is a unique_ptr or a value member.
class app
{
public:
	explicit app(const std::vector<std::string>& arguments);
	~app();

	app(const app&) = delete;
	app& operator=(const app&) = delete;

	int run();

private:
	// Lifecycle / loop.
	void initialize();
	void shutdown();
	void process_event(const SDL_Event& event);
	void render_frame();
	void compute_layout();
	void update_hover();

	// Asset / map operations.
	void prompt_open_client();
	bool load_client(const std::filesystem::path& folder);
	void open_map(const std::string& internal_name);
	void save_document();   // writes the editor layer sidecar (does not touch the .map)
	void flatten_to_map();  // composites visible layers into the .map the game reads
	[[nodiscard]] std::filesystem::path layer_sidecar_path(const std::string& internal_name) const;

	// Canvas interaction.
	void begin_paint(float screen_x, float screen_y);
	void continue_paint(float screen_x, float screen_y);
	void apply_tool(int tile_x, int tile_y, bool is_drag);
	void begin_select(float screen_x, float screen_y);
	void continue_select(float screen_x, float screen_y);
	void finish_selection();
	void clear_selection();
	void update_current_pattern_from_selection();
	void save_selection_as_pattern(const std::string& name);
	void use_pattern(std::size_t index);
	void navigate_palette_to(float screen_x, float screen_y);
	void open_context_menu(float screen_x, float screen_y);

	// Session persistence (last client folder + last map).
	void load_session();
	void save_session();

	// UI panels (defined in ui.cpp).
	void draw_ui();
	void draw_menu_bar();
	void draw_toolbox();
	void draw_info_panel();
	void draw_layers_panel();
	void draw_tile_box();
	void draw_tiles_tab();
	void draw_patterns_tab();
	void draw_context_menu();
	void draw_pattern_name_popup();
	void draw_tile_image(std::uint16_t tile_id, float size);
	bool draw_tile_button(std::uint16_t tile_id, float size, int highlight_kind);

#ifdef DEF_CLAUDE_TESTING
	bool run_round_trip_selftest(const std::string& internal_name);
	bool run_undo_selftest(const std::string& internal_name);
	bool run_layer_selftest(const std::string& internal_name);
#endif

	SDL_Window* m_window = nullptr;
	SDL_Renderer* m_renderer = nullptr;
	bool m_running = true;

	std::unique_ptr<client_assets> m_assets;
	std::unique_ptr<tile_sheets> m_sheets;
	std::unique_ptr<pattern_library> m_patterns;
	map_document m_document;
	map_view m_view;
	editor_state m_state;

	// Layout rects in window pixels (no HiDPI scaling, so == ImGui coordinates).
	SDL_FRect m_canvas_rect{0.0f, 0.0f, 1.0f, 1.0f};
	SDL_FRect m_left_rect{};
	SDL_FRect m_right_rect{};
	SDL_FRect m_bottom_rect{};
	float m_menu_height = 0.0f;
	bool m_needs_frame = false;

	// Interaction state.
	bool m_space_down = false;
	bool m_panning = false;
	bool m_painting = false;
	float m_mouse_x = 0.0f;
	float m_mouse_y = 0.0f;
	int m_hover_x = 0;
	int m_hover_y = 0;
	bool m_hover_valid = false;
	int m_last_applied_x = -1;
	int m_last_applied_y = -1;

	// Blocker: the value the current stroke writes, decided by the first cell touched.
	bool m_blocker_target = true;

	// Select tool: the in-progress irregular selection (background cell indices).
	std::unordered_set<std::size_t> m_selection;
	bool m_selecting = false;
	bool m_select_subtract = false;

	bool m_open_context = false;
	int m_context_x = 0;
	int m_context_y = 0;

	// "Save selection as pattern" name prompt.
	bool m_request_pattern_name = false;
	std::string m_pattern_name;

	std::string m_status;
	std::filesystem::path m_session_path;
	std::filesystem::path m_data_dir;
	std::filesystem::path m_client_folder;
	std::string m_last_map;

#ifdef DEF_CLAUDE_TESTING
	int m_frame_limit = -1;
	int m_frames_rendered = 0;
	std::filesystem::path m_screenshot_path;
	std::filesystem::path m_client_arg;
	std::string m_open_on_start;
	std::string m_selftest_map;
	std::string m_undotest_map;
	std::string m_layertest_map;
#endif
};

} // namespace hb::tools::mapedit
