#include "app.h"

#include "client_assets.h"
#include "folder_dialog.h"
#include "map_writer.h"
#include "tile_sheets.h"

#include "shared/game/map_file.h"
#include "shared/util/log.h"

#include <imgui/imgui.h>
#include <imgui/imgui_impl_sdl3.h>
#include <imgui/imgui_impl_sdlrenderer3.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <exception>
#include <format>
#include <fstream>
#include <stdexcept>

namespace hb::tools::mapedit
{

namespace
{

constexpr int default_window_width = 1600;
constexpr int default_window_height = 900;
constexpr int idle_redraw_milliseconds = 100; // interaction redraws at event rate (vsync-capped)

// Anchored panel sizes (window pixels). The canvas is whatever is left in the middle.
constexpr float left_panel_width = 240.0f;
constexpr float right_panel_width = 330.0f;
constexpr float bottom_panel_height = 200.0f;

// Canvas clear color (the void around/under the map).
constexpr std::uint8_t canvas_clear_r = 26;
constexpr std::uint8_t canvas_clear_g = 26;
constexpr std::uint8_t canvas_clear_b = 30;

constexpr const char* session_file_name = "mapedit_session.json";
constexpr const char* window_title = "helbreath mapedit";

int wheel_steps(float wheel_y)
{
	if (wheel_y > 0.0f) return 1;
	if (wheel_y < 0.0f) return -1;
	return 0;
}

bool alt_held()
{
	return (SDL_GetModState() & SDL_KMOD_ALT) != 0;
}

bool shift_held()
{
	return (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
}

} // namespace

app::app(const std::vector<std::string>& arguments)
{
	m_session_path = session_file_name;

	for (std::size_t i = 0; i < arguments.size(); ++i)
	{
		const std::string& argument = arguments[i];
		const bool has_value = i + 1 < arguments.size();
#ifdef DEF_CLAUDE_TESTING
		if (argument == "--client" && has_value) m_client_arg = arguments[++i];
		else if (argument == "--open" && has_value) m_open_on_start = arguments[++i];
		else if (argument == "--frames" && has_value) m_frame_limit = std::atoi(arguments[++i].c_str());
		else if (argument == "--shot" && has_value) m_screenshot_path = arguments[++i];
		else if (argument == "--selftest" && has_value) m_selftest_map = arguments[++i];
		else log::warning("unknown argument ignored: {}", argument);
#else
		(void)has_value;
		log::warning("unknown argument ignored: {}", argument);
#endif
	}

	initialize();
}

app::~app()
{
	shutdown();
}

void app::initialize()
{
	if (!SDL_Init(SDL_INIT_VIDEO))
	{
		throw std::runtime_error(std::format("SDL_Init failed: {}", SDL_GetError()));
	}

	m_window = SDL_CreateWindow(window_title, default_window_width, default_window_height,
	                            SDL_WINDOW_RESIZABLE);
	if (m_window == nullptr)
	{
		throw std::runtime_error(std::format("window creation failed: {}", SDL_GetError()));
	}

	m_renderer = SDL_CreateRenderer(m_window, nullptr);
	if (m_renderer == nullptr)
	{
		throw std::runtime_error(std::format("renderer creation failed: {}", SDL_GetError()));
	}
	SDL_SetRenderVSync(m_renderer, 1);

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGui::StyleColorsDark();
	{
		ImGuiStyle& style = ImGui::GetStyle();
		style.WindowRounding = 4.0f;
		style.FrameRounding = 3.0f;
		style.GrabRounding = 3.0f;
		style.WindowPadding = ImVec2(10.0f, 10.0f);
		style.FramePadding = ImVec2(7.0f, 4.0f);
		style.ItemSpacing = ImVec2(7.0f, 6.0f);
		style.ScrollbarSize = 14.0f;
		ImGui::GetIO().FontGlobalScale = 1.10f;
	}
	ImGui_ImplSDL3_InitForSDLRenderer(m_window, m_renderer);
	ImGui_ImplSDLRenderer3_Init(m_renderer);

	load_session();

#ifdef DEF_CLAUDE_TESTING
	std::filesystem::path initial_folder = !m_client_arg.empty() ? m_client_arg : m_client_folder;
#else
	std::filesystem::path initial_folder = m_client_folder;
#endif

	bool client_loaded = false;
	if (!initial_folder.empty() && std::filesystem::exists(initial_folder))
	{
		client_loaded = load_client(initial_folder);
	}

#ifdef DEF_CLAUDE_TESTING
	if (!m_selftest_map.empty())
	{
		// Round-trip self-test runs headless and exits; no dialog, no main loop.
		if (!client_loaded)
		{
			log::error("selftest: no client folder (pass --client <folder>)");
		}
		else
		{
			run_round_trip_selftest(m_selftest_map);
		}
		m_running = false;
		return;
	}
	const bool automated_run = m_frame_limit > 0;
#else
	const bool automated_run = false;
#endif

	// Interactive launch with no usable client folder: ask for one (the editor is initialized
	// from a client directory). Automated capture runs never prompt - they pass --client.
	if (!client_loaded && !automated_run) prompt_open_client();

	std::string want_map = m_last_map;
#ifdef DEF_CLAUDE_TESTING
	if (!m_open_on_start.empty()) want_map = m_open_on_start;
#endif
	if (m_assets != nullptr && !want_map.empty()) open_map(want_map);

	log::info("mapedit ready");
}

void app::shutdown()
{
	// Textures (owned by tile_sheets) must die before the renderer they belong to.
	m_sheets.reset();
	m_assets.reset();
	if (m_renderer != nullptr)
	{
		ImGui_ImplSDLRenderer3_Shutdown();
		ImGui_ImplSDL3_Shutdown();
		ImGui::DestroyContext();
		SDL_DestroyRenderer(m_renderer);
		m_renderer = nullptr;
	}
	if (m_window != nullptr)
	{
		SDL_DestroyWindow(m_window);
		m_window = nullptr;
	}
	SDL_Quit();
}

int app::run()
{
	while (m_running)
	{
		SDL_Event event;
		bool wait_for_events = true;
#ifdef DEF_CLAUDE_TESTING
		if (m_frame_limit > 0) wait_for_events = false;
#endif
		if (wait_for_events)
		{
			if (SDL_WaitEventTimeout(&event, idle_redraw_milliseconds)) process_event(event);
		}
		while (SDL_PollEvent(&event)) process_event(event);

		render_frame();
	}
	return 0;
}

void app::process_event(const SDL_Event& event)
{
	ImGui_ImplSDL3_ProcessEvent(&event);
	const ImGuiIO& io = ImGui::GetIO();

	switch (event.type)
	{
	case SDL_EVENT_QUIT:
		m_running = false;
		break;

	case SDL_EVENT_MOUSE_WHEEL:
		if (!io.WantCaptureMouse && alt_held())
		{
			float mouse_x = 0.0f;
			float mouse_y = 0.0f;
			SDL_GetMouseState(&mouse_x, &mouse_y);
			m_view.zoom_at(mouse_x, mouse_y, wheel_steps(event.wheel.y));
		}
		break;

	case SDL_EVENT_MOUSE_BUTTON_DOWN:
		if (io.WantCaptureMouse) break;
		switch (event.button.button)
		{
		case SDL_BUTTON_LEFT:
			if (m_space_down) m_panning = true;
			else if (m_state.active == tool::clone && (shift_held() || !m_state.clip.valid()))
				begin_clone_capture(event.button.x, event.button.y);
			else begin_paint(event.button.x, event.button.y);
			break;
		case SDL_BUTTON_MIDDLE:
			navigate_palette_to(event.button.x, event.button.y);
			break;
		case SDL_BUTTON_RIGHT:
			open_context_menu(event.button.x, event.button.y);
			break;
		default:
			break;
		}
		break;

	case SDL_EVENT_MOUSE_BUTTON_UP:
		if (event.button.button == SDL_BUTTON_LEFT)
		{
			if (m_clone_capturing) finish_clone_capture();
			m_panning = false;
			m_painting = false;
			m_last_applied_x = -1;
			m_last_applied_y = -1;
		}
		break;

	case SDL_EVENT_MOUSE_MOTION:
		if (m_panning)
		{
			m_view.pan(event.motion.xrel, event.motion.yrel);
		}
		else if (m_clone_capturing)
		{
			update_clone_capture(event.motion.x, event.motion.y);
		}
		else if (m_painting && !io.WantCaptureMouse)
		{
			continue_paint(event.motion.x, event.motion.y);
		}
		break;

	case SDL_EVENT_KEY_DOWN:
		if (event.key.key == SDLK_SPACE && !io.WantCaptureKeyboard) m_space_down = true;
		if (io.WantCaptureKeyboard) break;
		switch (event.key.key)
		{
		case SDLK_B: m_state.active = tool::brush; break;
		case SDLK_D: m_state.active = tool::dropper; break;
		case SDLK_E: m_state.active = tool::eraser; break;
		case SDLK_K: m_state.active = tool::blocker; break;
		case SDLK_C: m_state.active = tool::clone; break;
		case SDLK_X: m_state.swap_slots(); break;
		case SDLK_G: m_state.show_grid = !m_state.show_grid; break;
		case SDLK_S:
			if ((SDL_GetModState() & SDL_KMOD_CTRL) != 0) save_map();
			break;
		default: break;
		}
		break;

	case SDL_EVENT_KEY_UP:
		if (event.key.key == SDLK_SPACE)
		{
			m_space_down = false;
			m_panning = false;
		}
		break;

	default:
		break;
	}
}

void app::compute_layout()
{
	int output_width = 0;
	int output_height = 0;
	SDL_GetRenderOutputSize(m_renderer, &output_width, &output_height);
	const float width = static_cast<float>(output_width);
	const float height = static_cast<float>(output_height);

	const float top = m_menu_height;
	const float middle_height = std::max(0.0f, height - top - bottom_panel_height);
	const float canvas_width = std::max(0.0f, width - left_panel_width - right_panel_width);

	m_left_rect = SDL_FRect{0.0f, top, left_panel_width, middle_height};
	m_right_rect = SDL_FRect{width - right_panel_width, top, right_panel_width, middle_height};
	m_bottom_rect = SDL_FRect{0.0f, height - bottom_panel_height, width, bottom_panel_height};
	m_canvas_rect = SDL_FRect{left_panel_width, top, canvas_width, middle_height};
}

void app::update_hover()
{
	m_hover_valid = false;
	if (!m_document.is_loaded()) return;

	int tile_x = 0;
	int tile_y = 0;
	const bool inside_viewport = m_view.screen_to_tile(m_mouse_x, m_mouse_y, tile_x, tile_y);
	if (inside_viewport && m_document.in_bounds(tile_x, tile_y))
	{
		m_hover_x = tile_x;
		m_hover_y = tile_y;
		m_hover_valid = true;
	}
}

void app::render_frame()
{
	compute_layout();
	m_view.set_viewport(m_canvas_rect);
	if (m_needs_frame && m_document.is_loaded())
	{
		m_view.frame_map(m_document.width(), m_document.height());
		m_needs_frame = false;
	}

	SDL_GetMouseState(&m_mouse_x, &m_mouse_y);
	update_hover();

	ImGui_ImplSDLRenderer3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
	ImGui::NewFrame();
	draw_ui();
	ImGui::Render();

	SDL_SetRenderDrawColor(m_renderer, canvas_clear_r, canvas_clear_g, canvas_clear_b, 255);
	SDL_RenderClear(m_renderer);

	const SDL_Rect clip{static_cast<int>(m_canvas_rect.x), static_cast<int>(m_canvas_rect.y),
	                    static_cast<int>(m_canvas_rect.w), static_cast<int>(m_canvas_rect.h)};
	if (clip.w > 0 && clip.h > 0)
	{
		SDL_SetRenderClipRect(m_renderer, &clip);
		if (m_sheets != nullptr)
		{
			m_view.render_map(m_renderer, *m_sheets, m_document, m_state);
			if (m_clone_capturing)
			{
				m_view.render_selection_outline(m_renderer, m_clone_anchor_x, m_clone_anchor_y,
				                                m_clone_end_x, m_clone_end_y);
			}
			else if (m_hover_valid)
			{
				m_view.render_cursor(m_renderer, *m_sheets, m_document, m_state, m_hover_x, m_hover_y);
			}
		}
		SDL_SetRenderClipRect(m_renderer, nullptr);
	}

	ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), m_renderer);

#ifdef DEF_CLAUDE_TESTING
	if (m_frame_limit > 0 && ++m_frames_rendered >= m_frame_limit)
	{
		if (!m_screenshot_path.empty())
		{
			SDL_Surface* capture = SDL_RenderReadPixels(m_renderer, nullptr);
			if (capture != nullptr)
			{
				if (m_screenshot_path.has_parent_path())
				{
					std::filesystem::create_directories(m_screenshot_path.parent_path());
				}
				SDL_SaveBMP(capture, m_screenshot_path.string().c_str());
				SDL_DestroySurface(capture);
				log::info("screenshot written: {}", m_screenshot_path.string());
			}
			else
			{
				log::error("screenshot failed: {}", SDL_GetError());
			}
		}
		m_running = false;
	}
#endif

	SDL_RenderPresent(m_renderer);
}

void app::prompt_open_client()
{
	const std::optional<std::filesystem::path> chosen =
		pick_folder("Select the client folder (contains sprites/ and maps/)");
	if (chosen.has_value()) load_client(*chosen);
}

bool app::load_client(const std::filesystem::path& folder)
{
	try
	{
		auto assets = std::make_unique<client_assets>(folder);
		auto sheets = std::make_unique<tile_sheets>(m_renderer, assets->tiles_pak_path());
		m_assets = std::move(assets);
		m_sheets = std::move(sheets);
		m_client_folder = folder;
		m_status = std::format("client: {} ({} maps)", folder.filename().string(),
		                       m_assets->map_names().size());
		save_session();
		return true;
	}
	catch (const std::exception& error)
	{
		log::error("could not load client folder {}: {}", folder.string(), error.what());
		m_status = std::format("load failed: {}", error.what());
		return false;
	}
}

void app::open_map(const std::string& internal_name)
{
	if (m_assets == nullptr) return;
	const std::filesystem::path* path = m_assets->map_path(internal_name);
	if (path == nullptr)
	{
		m_status = std::format("unknown map: {}", internal_name);
		return;
	}
	if (m_document.load(*path))
	{
		m_last_map = internal_name;
		m_needs_frame = true;
		m_status = std::format("opened {} ({}x{})", internal_name, m_document.width(),
		                       m_document.height());
		SDL_SetWindowTitle(m_window, std::format("{} - {}", window_title, internal_name).c_str());
		save_session();
	}
	else
	{
		m_status = std::format("failed to open {}", internal_name);
	}
}

void app::save_map()
{
	if (!m_document.is_loaded()) return;
	try
	{
		write_map(m_document.path(), m_document.map());
		m_document.mark_clean();
		m_status = std::format("saved {}", m_document.internal_name());
	}
	catch (const std::exception& error)
	{
		log::error("save failed: {}", error.what());
		m_status = std::format("save failed: {}", error.what());
	}
}

void app::save_map_as()
{
	if (!m_document.is_loaded()) return;
	const std::optional<std::filesystem::path> chosen =
		pick_save_file("Save map as", m_document.internal_name() + ".map");
	if (!chosen.has_value()) return;
	try
	{
		write_map(*chosen, m_document.map());
		m_document.mark_clean();
		m_status = std::format("saved copy to {}", chosen->filename().string());
	}
	catch (const std::exception& error)
	{
		log::error("save-as failed: {}", error.what());
		m_status = std::format("save failed: {}", error.what());
	}
}

void app::begin_paint(float screen_x, float screen_y)
{
	int tile_x = 0;
	int tile_y = 0;
	if (!m_view.screen_to_tile(screen_x, screen_y, tile_x, tile_y)) return;
	if (!m_document.in_bounds(tile_x, tile_y)) return;

	if (m_state.active == tool::clone && !m_state.clip.valid())
	{
		m_status = "clone: Shift+drag to pick a selection first";
		return;
	}
	if (m_state.active == tool::blocker)
	{
		// The first cell decides the whole stroke: if it is currently blocked, the stroke
		// unblocks; otherwise it blocks. Drag then writes that one value to every cell.
		const bool currently_blocked =
			(m_document.attribute_at(tile_x, tile_y) & hb::shared::game::map_flags::blocked) != 0;
		m_blocker_target = !currently_blocked;
	}

	m_painting = true;
	m_last_applied_x = -1;
	m_last_applied_y = -1;
	apply_tool(tile_x, tile_y, false);
}

void app::continue_paint(float screen_x, float screen_y)
{
	int tile_x = 0;
	int tile_y = 0;
	if (!m_view.screen_to_tile(screen_x, screen_y, tile_x, tile_y)) return;
	if (!m_document.in_bounds(tile_x, tile_y)) return;
	if (tile_x == m_last_applied_x && tile_y == m_last_applied_y) return;
	apply_tool(tile_x, tile_y, true);
}

void app::apply_tool(int tile_x, int tile_y, bool is_drag)
{
	m_last_applied_x = tile_x;
	m_last_applied_y = tile_y;
	switch (m_state.active)
	{
	case tool::brush:
		m_document.set_tile(tile_x, tile_y, m_state.foreground_tile);
		break;
	case tool::dropper:
		if (!is_drag)
		{
			m_state.foreground_tile = m_document.tile_at(tile_x, tile_y);
			m_state.highlight_tile = m_state.foreground_tile;
			m_status = std::format("picked tile {}", m_state.foreground_tile);
		}
		break;
	case tool::eraser:
		m_document.revert_tile(tile_x, tile_y);
		break;
	case tool::blocker:
		// Whole stroke writes the value chosen from the first cell (block vs unblock).
		m_document.set_attribute_bit(tile_x, tile_y, hb::shared::game::map_flags::blocked,
		                             m_blocker_target);
		break;
	case tool::clone:
		stamp_clip(tile_x, tile_y);
		break;
	default:
		break;
	}
}

void app::stamp_clip(int anchor_tile_x, int anchor_tile_y)
{
	const clone_clip& clip = m_state.clip;
	if (!clip.valid()) return;
	for (int cy = 0; cy < clip.height; ++cy)
	{
		for (int cx = 0; cx < clip.width; ++cx)
		{
			const std::uint16_t id =
				clip.tiles[static_cast<std::size_t>(cy) * static_cast<std::size_t>(clip.width) +
				           static_cast<std::size_t>(cx)];
			m_document.set_tile(anchor_tile_x + cx, anchor_tile_y + cy, id);
		}
	}
}

void app::begin_clone_capture(float screen_x, float screen_y)
{
	int tile_x = 0;
	int tile_y = 0;
	if (!m_view.screen_to_tile(screen_x, screen_y, tile_x, tile_y)) return;
	if (!m_document.in_bounds(tile_x, tile_y)) return;
	m_clone_capturing = true;
	m_clone_anchor_x = tile_x;
	m_clone_anchor_y = tile_y;
	m_clone_end_x = tile_x;
	m_clone_end_y = tile_y;
}

void app::update_clone_capture(float screen_x, float screen_y)
{
	int tile_x = 0;
	int tile_y = 0;
	m_view.screen_to_tile(screen_x, screen_y, tile_x, tile_y);
	m_clone_end_x = std::clamp(tile_x, 0, m_document.width() - 1);
	m_clone_end_y = std::clamp(tile_y, 0, m_document.height() - 1);
}

void app::finish_clone_capture()
{
	m_clone_capturing = false;
	const int x0 = std::min(m_clone_anchor_x, m_clone_end_x);
	const int y0 = std::min(m_clone_anchor_y, m_clone_end_y);
	const int x1 = std::max(m_clone_anchor_x, m_clone_end_x);
	const int y1 = std::max(m_clone_anchor_y, m_clone_end_y);
	const int width = x1 - x0 + 1;
	const int height = y1 - y0 + 1;

	clone_clip clip;
	clip.width = width;
	clip.height = height;
	clip.tiles.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
	for (int cy = 0; cy < height; ++cy)
	{
		for (int cx = 0; cx < width; ++cx)
		{
			clip.tiles[static_cast<std::size_t>(cy) * static_cast<std::size_t>(width) +
			           static_cast<std::size_t>(cx)] = m_document.tile_at(x0 + cx, y0 + cy);
		}
	}
	m_state.clip = std::move(clip);
	m_status = std::format("clone selection: {} x {} tiles", width, height);
}

void app::navigate_palette_to(float screen_x, float screen_y)
{
	int tile_x = 0;
	int tile_y = 0;
	if (!m_view.screen_to_tile(screen_x, screen_y, tile_x, tile_y)) return;
	if (!m_document.in_bounds(tile_x, tile_y)) return;
	const std::uint16_t id = m_document.tile_at(tile_x, tile_y);
	if (id == hb::shared::game::tile_registry::none) return;
	m_state.scroll_to_tile = id;
	m_state.highlight_tile = id;
	m_status = std::format("located tile {} in the tile box", id);
}

void app::open_context_menu(float screen_x, float screen_y)
{
	int tile_x = 0;
	int tile_y = 0;
	if (!m_view.screen_to_tile(screen_x, screen_y, tile_x, tile_y)) return;
	if (!m_document.in_bounds(tile_x, tile_y)) return;
	m_context_x = tile_x;
	m_context_y = tile_y;
	m_open_context = true;
}

void app::load_session()
{
	if (!std::filesystem::exists(m_session_path)) return;
	try
	{
		std::ifstream file(m_session_path);
		const nlohmann::json session = nlohmann::json::parse(file);
		if (session.contains("client_folder"))
		{
			m_client_folder = session.at("client_folder").get<std::string>();
		}
		if (session.contains("last_map"))
		{
			m_last_map = session.at("last_map").get<std::string>();
		}
	}
	catch (const std::exception& error)
	{
		log::warning("could not read session: {}", error.what());
	}
}

void app::save_session()
{
	try
	{
		nlohmann::ordered_json session;
		session["client_folder"] = m_client_folder.string();
		session["last_map"] = m_last_map;
		std::ofstream file(m_session_path, std::ios::trunc);
		file << session.dump(2) << '\n';
	}
	catch (const std::exception& error)
	{
		log::warning("could not write session: {}", error.what());
	}
}

#ifdef DEF_CLAUDE_TESTING
bool app::run_round_trip_selftest(const std::string& internal_name)
{
	const std::filesystem::path* source = m_assets->map_path(internal_name);
	if (source == nullptr)
	{
		log::error("selftest FAIL: unknown map {}", internal_name);
		return false;
	}

	try
	{
		const hb::shared::game::map_data original = hb::shared::game::load_map(*source);

		const std::filesystem::path out_dir =
			std::filesystem::temp_directory_path() / "mapedit_selftest";
		std::filesystem::create_directories(out_dir);
		const std::filesystem::path out_path = out_dir / (internal_name + ".map");

		write_map(out_path, original);
		const hb::shared::game::map_data reloaded = hb::shared::game::load_map(out_path);

		const bool dims_ok = reloaded.internal_name == original.internal_name &&
		                     reloaded.width == original.width && reloaded.height == original.height;
		const bool tiles_ok = reloaded.tile_id == original.tile_id;
		const bool attrs_ok = reloaded.attributes == original.attributes;
		const std::uint64_t expected_hash =
			hb::shared::game::compute_map_content_hash(original.tile_id, original.attributes);
		const bool hash_ok = reloaded.content_hash == expected_hash;

		if (dims_ok && tiles_ok && attrs_ok && hash_ok)
		{
			log::info("selftest PASS: {} ({}x{}, hash {:016x})", internal_name, original.width,
			          original.height, reloaded.content_hash);
			return true;
		}
		log::error("selftest FAIL: {} dims={} tiles={} attrs={} hash={}", internal_name, dims_ok,
		           tiles_ok, attrs_ok, hash_ok);
		return false;
	}
	catch (const std::exception& error)
	{
		log::error("selftest FAIL: {} threw {}", internal_name, error.what());
		return false;
	}
}
#endif

} // namespace hb::tools::mapedit
