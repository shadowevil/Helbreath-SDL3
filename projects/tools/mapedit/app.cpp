#include "app.h"

#include "shared/util/log.h"

#include <imgui/imgui.h>
#include <imgui/imgui_impl_sdl3.h>
#include <imgui/imgui_impl_sdlrenderer3.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace hb::tools::mapedit
{

namespace
{

constexpr int default_window_width = 1600;
constexpr int default_window_height = 900;
// idle redraw cadence; interaction renders at event rate (vsync-capped)
constexpr int idle_redraw_milliseconds = 100;
constexpr int session_format_version = 2;
constexpr int repo_root_search_depth = 8;
constexpr int nudge_tiles = 1;
// seams derive only at rest (user directive: never per-move)
constexpr std::uint64_t settle_delay_milliseconds = 350;
// the seam margin (how far merge content eats into each map) is user-adjustable:
// app::m_seam_margin. Map borders hold rigid multi-tile composites (mountain ranges)
// whose frames only continue each other; the zone must swallow those whole and anchor
// on the flexible playable terrain beyond them, so deeper usually solves better.

// nearest multiple of step (the 3x2 block grid keeps seam phases aligned)
int snap_to(int value, int step)
{
	const int remainder = ((value % step) + step) % step;
	const int down = value - remainder;
	return (remainder * 2 >= step) ? down + step : down;
}

int snap_tile_x(int value) { return snap_to(value, block_width_tiles); }
int snap_tile_y(int value) { return snap_to(value, block_height_tiles); }

int floor_div(int value, int step)
{
	return (value - (((value % step) + step) % step)) / step;
}

std::uint64_t pack_block_coord(int block_x, int block_y)
{
	return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(block_x)) << 32) |
	       static_cast<std::uint32_t>(block_y);
}

} // namespace

std::uint32_t app::hash_text(std::string_view text)
{
	std::uint32_t hash = 0x811c9dc5u; // fnv-1a
	for (const char letter : text)
	{
		hash ^= static_cast<std::uint8_t>(letter);
		hash *= 0x01000193u;
	}
	return hash;
}

app::app(const std::vector<std::string>& arguments)
{
	const std::filesystem::path repo_root = find_repo_root();
	m_mapdata_directory = repo_root / "original" / "files" / "mapdata";
	m_sprites_directory = repo_root / "original" / "helbreath" / "sprites";
	m_session_path = "mapedit_session.json";

	for (std::size_t i = 0; i < arguments.size(); ++i)
	{
		const std::string& argument = arguments[i];
		const bool has_value = i + 1 < arguments.size();
		if (argument == "--mapdata" && has_value) m_mapdata_directory = arguments[++i];
		else if (argument == "--sprites" && has_value) m_sprites_directory = arguments[++i];
		else if (argument == "--session" && has_value) m_session_path = arguments[++i];
#ifdef DEF_CLAUDE_TESTING
		else if (argument == "--autotest-maps" && has_value) m_autotest_maps = arguments[++i];
		else if (argument == "--autotest-place" && has_value) m_autotest_place = arguments[++i];
		else if (argument == "--autotest-fill" && has_value) m_autotest_fill = arguments[++i];
		else if (argument == "--autotest-rect" && has_value) m_autotest_rect = arguments[++i];
		else if (argument == "--autotest-bounds" && has_value) m_autotest_bounds = arguments[++i];
		else if (argument == "--autotest-async") m_autotest_async = true;
		else if (argument == "--autotest-tool" && has_value) m_autotest_tool = arguments[++i];
		else if (argument == "--autotest-paint" && has_value) m_autotest_paint = arguments[++i];
		else if (argument == "--autotest-view" && has_value) m_autotest_view = arguments[++i];
		else if (argument == "--autotest-cursor" && has_value) m_autotest_cursor = arguments[++i];
		else if (argument == "--autotest-frames" && has_value) m_autotest_frames = std::atoi(arguments[++i].c_str());
		else if (argument == "--autotest-shot" && has_value) m_autotest_screenshot = arguments[++i];
#endif
		else log::warning("unknown argument ignored: {}", argument);
	}

	initialize();
}

app::~app()
{
	shutdown();
}

std::filesystem::path app::find_repo_root() const
{
	std::filesystem::path current = std::filesystem::current_path();
	for (int depth = 0; depth < repo_root_search_depth; ++depth)
	{
		if (std::filesystem::exists(current / "helbreath.slnx")) return current;
		if (!current.has_parent_path() || current.parent_path() == current) break;
		current = current.parent_path();
	}
	log::warning("repository root not found from {}; using working directory",
	             std::filesystem::current_path().string());
	return std::filesystem::current_path();
}

void app::initialize()
{
	if (!SDL_Init(SDL_INIT_VIDEO))
	{
		throw std::runtime_error(std::format("SDL_Init failed: {}", SDL_GetError()));
	}

	m_window = SDL_CreateWindow("helbreath mapedit", default_window_width, default_window_height,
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
		// readability + a calmer, more tool-like feel than the cramped defaults
		ImGuiStyle& style = ImGui::GetStyle();
		style.WindowRounding = 4.0f;
		style.FrameRounding = 3.0f;
		style.GrabRounding = 3.0f;
		style.TabRounding = 3.0f;
		style.WindowPadding = ImVec2(10.0f, 10.0f);
		style.FramePadding = ImVec2(8.0f, 5.0f);
		style.ItemSpacing = ImVec2(8.0f, 7.0f);
		style.ScrollbarSize = 14.0f;
		style.WindowBorderSize = 1.0f;
		ImGui::GetIO().FontGlobalScale = 1.15f;
	}
	ImGui_ImplSDL3_InitForSDLRenderer(m_window, m_renderer);
	ImGui_ImplSDLRenderer3_Init(m_renderer);

	m_art = std::make_unique<tile_art>(*m_renderer, m_sprites_directory);
	m_canvas = std::make_unique<canvas>(*m_renderer);
	m_map_entries = scan_mapdata(m_mapdata_directory);
	m_teleports = parse_teleports(m_mapdata_directory);

	// the grammar mine takes a moment; do it off-thread so the editor opens instantly
	// (autotest runs it inline so seams are deterministic within the frame budget)
	bool mine_on_thread = true;
#ifdef DEF_CLAUDE_TESTING
	if (m_autotest_frames > 0)
	{
		m_patterns.mine(m_mapdata_directory);
		mine_on_thread = false;
		// async test deliberately keeps generation threaded to validate the worker;
		// every other autotest solves inline for deterministic screenshots
		m_force_sync_generation = !m_autotest_async;
	}
#endif
	if (mine_on_thread)
	{
		m_mine_thread = std::thread([this] { m_patterns.mine(m_mapdata_directory); });
	}

	if (std::filesystem::exists(m_session_path)) load_session();

#ifdef DEF_CLAUDE_TESTING
	if (!m_autotest_maps.empty())
	{
		std::istringstream names(m_autotest_maps);
		std::string name;
		int cursor_x = 0;
		constexpr int autotest_gap_tiles = 10;
		while (std::getline(names, name, ','))
		{
			const auto entry = std::ranges::find(m_map_entries, name, &amd_entry::name);
			if (entry == m_map_entries.end())
			{
				log::warning("autotest: unknown map {}", name);
				continue;
			}
			add_map_to_canvas(*entry, cursor_x, 0);
			cursor_x += entry->width + autotest_gap_tiles;
		}
		m_frame_all_pending = true;
	}
	if (!m_autotest_place.empty())
	{
		std::istringstream entries(m_autotest_place);
		std::string entry_text;
		while (std::getline(entries, entry_text, ';'))
		{
			const std::size_t colon = entry_text.find(':');
			const std::size_t comma = entry_text.find(',', colon);
			if (colon == std::string::npos || comma == std::string::npos)
			{
				log::warning("autotest: bad placement spec {}", entry_text);
				continue;
			}
			const std::string name = entry_text.substr(0, colon);
			const int tile_x = std::atoi(entry_text.substr(colon + 1, comma - colon - 1).c_str());
			const int tile_y = std::atoi(entry_text.substr(comma + 1).c_str());
			const auto entry = std::ranges::find(m_map_entries, name, &amd_entry::name);
			if (entry == m_map_entries.end())
			{
				log::warning("autotest: unknown map {}", name);
				continue;
			}
			add_map_to_canvas(*entry, tile_x, tile_y);
		}
		m_selected = nullptr;
		m_frame_all_pending = true;
	}
	if (!m_autotest_bounds.empty())
	{
		int x = 0, y = 0, w = 0, h = 0;
		char separator = ',';
		std::istringstream spec(m_autotest_bounds);
		if (spec >> x >> separator >> y >> separator >> w >> separator >> h)
		{
			m_manual_bounds = true;
			m_bounds = {x, y, w, h};
			mark_layout_changed();
		}
	}
	if (!m_autotest_fill.empty())
	{
		int floor_id = 0, block_x = 0, block_y = 0;
		char separator = ':';
		std::istringstream spec(m_autotest_fill);
		if (spec >> floor_id >> separator >> block_x >> separator >> block_y)
		{
			m_fill_floor_id = static_cast<std::uint16_t>(floor_id);
			apply_fill_at(block_x, block_y);
		}
	}
	if (!m_autotest_rect.empty())
	{
		int x = 0, y = 0, w = 0, h = 0;
		char separator = ',';
		std::istringstream spec(m_autotest_rect);
		if (spec >> x >> separator >> y >> separator >> w >> separator >> h)
		{
			apply_rect_operation(x, y, x + w - 1, y + h - 1);
		}
	}
	if (!m_autotest_tool.empty())
	{
		if (m_autotest_tool == "select") m_tool = editor_tool::select;
		else if (m_autotest_tool == "eyedrop") m_tool = editor_tool::eyedrop;
		else if (m_autotest_tool == "brush") m_tool = editor_tool::brush;
		else if (m_autotest_tool == "fill") m_tool = editor_tool::fill;
		else if (m_autotest_tool == "rect") m_tool = editor_tool::rect_fill;
		else log::warning("autotest: unknown tool {}", m_autotest_tool);
	}
	if (!m_autotest_paint.empty())
	{
		// "id:bx,by:count" paints a horizontal run of blocks for verification
		std::istringstream spec(m_autotest_paint);
		int floor_id = 0, block_x = 0, block_y = 0, count = 1;
		char separator = ':';
		if (spec >> floor_id >> separator >> block_x >> separator >> block_y >> separator >> count)
		{
			m_fill_floor_id = static_cast<std::uint16_t>(floor_id);
			for (int i = 0; i < count; ++i)
			{
				m_last_painted = no_painted_block;
				paint_block(block_x + i, block_y, false);
			}
		}
	}
	if (!m_autotest_view.empty())
	{
		double view_x = 0.0, view_y = 0.0, view_zoom = 1.0;
		std::istringstream view(m_autotest_view);
		char separator = ',';
		if (view >> view_x >> separator >> view_y >> separator >> view_zoom)
		{
			m_canvas->set_viewport_center(view_x * canvas::tile_pixels, view_y * canvas::tile_pixels);
			m_canvas->set_zoom(view_zoom);
			m_frame_all_pending = false;
		}
	}
	if (!m_autotest_cursor.empty())
	{
		float cursor_x = 0.0f, cursor_y = 0.0f;
		char separator = ',';
		std::istringstream cursor(m_autotest_cursor);
		if (cursor >> cursor_x >> separator >> cursor_y)
		{
			SDL_WarpMouseInWindow(m_window, cursor_x, cursor_y);
		}
	}
#endif

	log::info("mapedit ready: {} maps, {} teleport links", m_map_entries.size(),
	          m_teleports.links.size());
}

void app::shutdown()
{
	finish_pending_generation();
	if (m_mine_thread.joinable()) m_mine_thread.join();
	m_overrides.clear(); // textures must die before the renderer
	m_canvas.reset();
	m_art.reset();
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
		if (m_autotest_frames > 0) wait_for_events = false;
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

	int viewport_width = 0, viewport_height = 0;
	SDL_GetRenderOutputSize(m_renderer, &viewport_width, &viewport_height);

	switch (event.type)
	{
	case SDL_EVENT_QUIT:
		m_running = false;
		break;

	case SDL_EVENT_MOUSE_WHEEL:
		if (!io.WantCaptureMouse)
		{
			m_canvas->zoom_at(event.wheel.mouse_x, event.wheel.mouse_y, event.wheel.y,
			                  viewport_width, viewport_height);
		}
		break;

	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	{
		if (io.WantCaptureMouse) break;
		// middle button always pans, whatever the tool
		if (event.button.button == SDL_BUTTON_MIDDLE)
		{
			m_panning = true;
			break;
		}
		switch (m_tool)
		{
		case editor_tool::select:
			if (event.button.button == SDL_BUTTON_RIGHT) m_panning = true;
			else if (event.button.button == SDL_BUTTON_LEFT)
			{
				const hover_info hit = m_canvas->hover_at(event.button.x, event.button.y,
				                                          viewport_width, viewport_height);
				m_selected = const_cast<placement*>(hit.over);
				if (m_selected != nullptr)
				{
					m_dragging = true;
					m_drag_grab_x = hit.world_tile_x - m_selected->tile_x;
					m_drag_grab_y = hit.world_tile_y - m_selected->tile_y;
				}
			}
			break;
		case editor_tool::eyedrop:
			if (event.button.button == SDL_BUTTON_RIGHT) m_panning = true;
			else if (event.button.button == SDL_BUTTON_LEFT)
			{
				// samples whatever is visible: brush, overrides or originals
				const auto key = world_tile_key_at(m_hover.world_tile_x, m_hover.world_tile_y);
				if (key.has_value())
				{
					m_fill_floor_id = static_cast<std::uint16_t>(*key >> 16);
					m_session_message = std::format("picked floor id {}", m_fill_floor_id);
				}
			}
			break;
		case editor_tool::brush:
			if (event.button.button == SDL_BUTTON_LEFT)
			{
				m_painting = true;
				paint_at_screen(event.button.x, event.button.y, false,
				                viewport_width, viewport_height);
			}
			else if (event.button.button == SDL_BUTTON_RIGHT)
			{
				m_erasing = true;
				paint_at_screen(event.button.x, event.button.y, true,
				                viewport_width, viewport_height);
			}
			break;
		case editor_tool::fill:
			if (event.button.button == SDL_BUTTON_RIGHT) m_panning = true;
			else if (event.button.button == SDL_BUTTON_LEFT)
			{
				int block_x = 0, block_y = 0;
				screen_to_block(event.button.x, event.button.y, viewport_width, viewport_height,
				                block_x, block_y);
				apply_fill_at(block_x, block_y);
			}
			break;
		case editor_tool::rect_fill:
			if (event.button.button == SDL_BUTTON_RIGHT) m_panning = true;
			else if (event.button.button == SDL_BUTTON_LEFT)
			{
				m_marquee_active = true;
				m_marquee_anchor_x = m_hover.world_tile_x;
				m_marquee_anchor_y = m_hover.world_tile_y;
				m_marquee_end_x = m_marquee_anchor_x;
				m_marquee_end_y = m_marquee_anchor_y;
			}
			break;
		default:
			break;
		}
		break;
	}

	case SDL_EVENT_MOUSE_BUTTON_UP:
		if (event.button.button == SDL_BUTTON_MIDDLE || event.button.button == SDL_BUTTON_RIGHT)
		{
			m_panning = false;
			m_erasing = false;
			m_last_painted = no_painted_block;
		}
		if (event.button.button == SDL_BUTTON_LEFT)
		{
			if (m_dragging) mark_layout_changed();
			m_dragging = false;
			m_painting = false;
			m_last_painted = no_painted_block;
			if (m_marquee_active)
			{
				m_marquee_active = false;
				apply_rect_operation(m_marquee_anchor_x, m_marquee_anchor_y,
				                     m_marquee_end_x, m_marquee_end_y);
			}
		}
		break;

	case SDL_EVENT_MOUSE_MOTION:
		if (m_panning)
		{
			m_canvas->pan_by_screen_delta(event.motion.xrel, event.motion.yrel);
		}
		else if ((m_painting || m_erasing) && !io.WantCaptureMouse)
		{
			paint_at_screen(event.motion.x, event.motion.y, m_erasing,
			                viewport_width, viewport_height);
		}
		else if (m_marquee_active && !io.WantCaptureMouse)
		{
			const hover_info hit = m_canvas->hover_at(event.motion.x, event.motion.y,
			                                          viewport_width, viewport_height);
			m_marquee_end_x = hit.world_tile_x;
			m_marquee_end_y = hit.world_tile_y;
		}
		else if (m_dragging && m_selected != nullptr && !io.WantCaptureMouse)
		{
			// snap to the 3x2 block grid: placement origin follows the grabbed tile
			const hover_info hit = m_canvas->hover_at(event.motion.x, event.motion.y,
			                                          viewport_width, viewport_height);
			m_selected->tile_x = snap_tile_x(hit.world_tile_x - m_drag_grab_x);
			m_selected->tile_y = snap_tile_y(hit.world_tile_y - m_drag_grab_y);
		}
		break;

	case SDL_EVENT_KEY_DOWN:
		if (io.WantCaptureKeyboard) break;
		switch (event.key.key)
		{
		case SDLK_ESCAPE:
			m_selected = nullptr;
			m_tool = editor_tool::select;
			m_marquee_active = false;
			m_painting = false;
			m_erasing = false;
			break;
		case SDLK_V:
			m_tool = editor_tool::select;
			break;
		case SDLK_E:
			m_tool = editor_tool::eyedrop;
			break;
		case SDLK_B:
			m_tool = editor_tool::brush;
			break;
		case SDLK_G:
			m_tool = editor_tool::fill; // G like photoshop's bucket
			break;
		case SDLK_R:
			m_tool = editor_tool::rect_fill;
			break;
		case SDLK_T:
			remove_hovered_teleports();
			break;
		case SDLK_DELETE:
			if (m_selected != nullptr)
			{
				finish_pending_generation(); // a worker may hold this map's pointer
				m_canvas->remove(m_selected);
				m_selected = nullptr;
				mark_layout_changed();
			}
			break;
		case SDLK_F:
			m_frame_all_pending = true;
			break;
		case SDLK_LEFT:
			if (m_selected != nullptr)
			{
				m_selected->tile_x -= block_width_tiles;
				mark_layout_changed();
			}
			break;
		case SDLK_RIGHT:
			if (m_selected != nullptr)
			{
				m_selected->tile_x += block_width_tiles;
				mark_layout_changed();
			}
			break;
		case SDLK_UP:
			if (m_selected != nullptr)
			{
				m_selected->tile_y -= block_height_tiles;
				mark_layout_changed();
			}
			break;
		case SDLK_DOWN:
			if (m_selected != nullptr)
			{
				m_selected->tile_y += block_height_tiles;
				mark_layout_changed();
			}
			break;
		default:
			break;
		}
		break;

	default:
		break;
	}
}

std::string app::teleport_key(const teleport_link& link)
{
	return std::format("{}|{}|{}|{}|{}|{}", link.source_map, link.source_x, link.source_y,
	                   link.destination_map, link.destination_x, link.destination_y);
}

bool app::is_teleport_removed(const teleport_link& link) const
{
	return m_removed_teleports.contains(teleport_key(link));
}

void app::remove_hovered_teleports()
{
	if (m_hover.over == nullptr) return;
	constexpr int reach_tiles = 1; // same forgiveness as the tooltip
	const std::string& hovered_map = m_hover.over->map.name;
	const auto within_reach = [](int a, int b) { return std::abs(a - b) <= reach_tiles; };

	int removed = 0;
	for (const teleport_link& link : m_teleports.links)
	{
		const bool at_source = link.source_map == hovered_map &&
		                       within_reach(link.source_x, m_hover.local_x) &&
		                       within_reach(link.source_y, m_hover.local_y);
		const bool at_arrival = link.destination_map == hovered_map &&
		                        within_reach(link.destination_x, m_hover.local_x) &&
		                        within_reach(link.destination_y, m_hover.local_y);
		if (!at_source && !at_arrival) continue;
		if (m_removed_teleports.insert(teleport_key(link)).second) ++removed;
	}
	if (removed > 0)
	{
		m_session_message = std::format("removed {} warp link(s)", removed);
		log::info("removed {} teleport link(s) at {} ({}, {})", removed, hovered_map,
		          m_hover.local_x, m_hover.local_y);
	}
}

void app::draw_teleport_links(int viewport_width, int viewport_height)
{
	if (!m_view.show_teleports) return;

	constexpr double tile_center = canvas::tile_pixels / 2.0;
	SDL_SetRenderDrawColor(m_renderer, 0, 220, 220, 170);
	for (const teleport_link& link : m_teleports.links)
	{
		if (is_teleport_removed(link)) continue;
		const placement* source = m_canvas->find(link.source_map);
		const placement* destination = m_canvas->find(link.destination_map);
		if (source == nullptr || destination == nullptr) continue;
		if (source == destination) continue; // intra-map warps add noise, not layout signal

		float from_x = 0.0f, from_y = 0.0f, to_x = 0.0f, to_y = 0.0f;
		m_canvas->world_to_screen((source->tile_x + link.source_x) * static_cast<double>(canvas::tile_pixels) + tile_center,
		                          (source->tile_y + link.source_y) * static_cast<double>(canvas::tile_pixels) + tile_center,
		                          viewport_width, viewport_height, from_x, from_y);
		m_canvas->world_to_screen((destination->tile_x + link.destination_x) * static_cast<double>(canvas::tile_pixels) + tile_center,
		                          (destination->tile_y + link.destination_y) * static_cast<double>(canvas::tile_pixels) + tile_center,
		                          viewport_width, viewport_height, to_x, to_y);
		SDL_RenderLine(m_renderer, from_x, from_y, to_x, to_y);
	}

	// nodes: every gate (source) and arrival point on every placed map, for ALL links -
	// the other end does not have to be on the canvas. Cyan gate = destination placed,
	// orange gate = destination off-canvas (the hover tooltip names it), green = arrival.
	const float node_half = std::max(3.0f, static_cast<float>(canvas::tile_pixels * m_canvas->zoom() * 0.2));
	const auto draw_node = [this](const placement& placed, int local_x, int local_y, float half,
	                              int viewport_width, int viewport_height)
	{
		float x = 0.0f, y = 0.0f;
		m_canvas->world_to_screen(
			(placed.tile_x + local_x) * static_cast<double>(canvas::tile_pixels) + canvas::tile_pixels / 2.0,
			(placed.tile_y + local_y) * static_cast<double>(canvas::tile_pixels) + canvas::tile_pixels / 2.0,
			viewport_width, viewport_height, x, y);
		const SDL_FRect node{x - half, y - half, half * 2.0f, half * 2.0f};
		SDL_RenderFillRect(m_renderer, &node);
	};

	for (const teleport_link& link : m_teleports.links)
	{
		if (is_teleport_removed(link)) continue;
		const placement* destination = m_canvas->find(link.destination_map);
		if (destination != nullptr)
		{
			constexpr float arrival_scale = 0.7f;
			SDL_SetRenderDrawColor(m_renderer, 70, 220, 90, 255);
			draw_node(*destination, link.destination_x, link.destination_y,
			          node_half * arrival_scale, viewport_width, viewport_height);
		}

		const placement* source = m_canvas->find(link.source_map);
		if (source != nullptr)
		{
			if (destination != nullptr) SDL_SetRenderDrawColor(m_renderer, 0, 220, 220, 255);
			else SDL_SetRenderDrawColor(m_renderer, 255, 150, 40, 255);
			draw_node(*source, link.source_x, link.source_y, node_half,
			          viewport_width, viewport_height);
		}
	}
}

void app::render_frame()
{
	int viewport_width = 0, viewport_height = 0;
	SDL_GetRenderOutputSize(m_renderer, &viewport_width, &viewport_height);

	if (m_frame_all_pending)
	{
		m_canvas->frame_all(viewport_width, viewport_height);
		m_frame_all_pending = false;
	}

	pump_generation();

	float mouse_x = 0.0f, mouse_y = 0.0f;
	SDL_GetMouseState(&mouse_x, &mouse_y);
	m_hover = m_canvas->hover_at(mouse_x, mouse_y, viewport_width, viewport_height);

	ImGui_ImplSDLRenderer3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
	ImGui::NewFrame();
	draw_ui();
	ImGui::Render();

	SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
	SDL_SetRenderDrawColor(m_renderer, 24, 24, 28, 255);
	SDL_RenderClear(m_renderer);

	m_canvas->render(*m_art, &m_overrides, m_view, m_selected, viewport_width, viewport_height);
	draw_brush(viewport_width, viewport_height);
	draw_teleport_links(viewport_width, viewport_height);
	draw_tool_overlays(viewport_width, viewport_height);

	ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), m_renderer);

#ifdef DEF_CLAUDE_TESTING
	// the async test waits for the worker to finish and apply before counting frames
	const bool ready_to_shoot = !m_autotest_async ||
		(m_async_started && !m_gen_running && !m_layout_dirty);
	if (m_autotest_frames > 0 && ready_to_shoot && ++m_frames_rendered >= m_autotest_frames)
	{
		if (!m_autotest_screenshot.empty())
		{
			SDL_Surface* capture = SDL_RenderReadPixels(m_renderer, nullptr);
			if (capture != nullptr)
			{
				std::filesystem::create_directories(m_autotest_screenshot.parent_path());
				SDL_SaveBMP(capture, m_autotest_screenshot.string().c_str());
				SDL_DestroySurface(capture);
				log::info("autotest screenshot: {}", m_autotest_screenshot.string());
			}
			else
			{
				log::error("autotest screenshot failed: {}", SDL_GetError());
			}
		}
		m_running = false;
	}
#endif

	SDL_RenderPresent(m_renderer);
}

void app::add_map_to_canvas(const amd_entry& entry, int tile_x, int tile_y)
{
	if (m_canvas->find(entry.name) != nullptr)
	{
		log::warning("{} is already placed", entry.name);
		return;
	}
	try
	{
		m_selected = &m_canvas->add(load_amd(entry.path), *m_art,
		                            snap_tile_x(tile_x), snap_tile_y(tile_y));
		mark_layout_changed();
	}
	catch (const std::exception& error)
	{
		log::error("map load failed: {}", error.what());
	}
}

void app::mark_layout_changed()
{
	m_layout_dirty = true;
	m_layout_change_ticks = SDL_GetTicks();
	++m_layout_generation;
}

std::optional<std::pair<pattern_db::tile_key, bool>> app::brush_tile_at(int world_x, int world_y) const
{
	const int block_x = floor_div(world_x, block_width_tiles);
	const int block_y = floor_div(world_y, block_height_tiles);
	const auto it = m_brush_blocks.find(pack_block_coord(block_x, block_y));
	if (it == m_brush_blocks.end()) return std::nullopt;

	const int cell = (world_x - block_x * block_width_tiles) +
	                 (world_y - block_y * block_height_tiles) * block_width_tiles;
	const pattern_db::tile_key key =
		m_patterns.block_tiles(it->second)[static_cast<std::size_t>(cell)];
	const std::uint32_t tile = m_patterns.index_of(key);
	return std::make_pair(key, tile != pattern_db::no_tile && m_patterns.usually_blocked(tile));
}

std::optional<pattern_db::tile_key> app::world_tile_key_at(int world_x, int world_y) const
{
	if (const auto brush = brush_tile_at(world_x, world_y); brush.has_value())
	{
		return brush->first;
	}
	if (const auto view = m_overrides.at(world_x, world_y); view.has_value())
	{
		const std::size_t i = view->region->zone.index(world_x, world_y);
		return view->region->display_keys[i];
	}
	placement* placed = m_canvas->pick(world_x, world_y);
	if (placed == nullptr) return std::nullopt;
	const std::size_t i = placed->map.index(world_x - placed->tile_x, world_y - placed->tile_y);
	return (static_cast<pattern_db::tile_key>(placed->map.floor_id[i]) << 16) |
	       placed->map.floor_frame[i];
}

std::uint32_t app::world_block_at(int block_x, int block_y) const
{
	pattern_db::block_value value;
	for (int cell = 0; cell < block_width_tiles * block_height_tiles; ++cell)
	{
		const auto key = world_tile_key_at(block_x * block_width_tiles + cell % block_width_tiles,
		                                   block_y * block_height_tiles + cell / block_width_tiles);
		if (!key.has_value()) return pattern_db::no_block;
		value[static_cast<std::size_t>(cell)] = *key;
	}
	return m_patterns.block_index_of(value);
}

void app::paint_block(int block_x, int block_y, bool erase)
{
	if (!m_patterns.ready()) return;
	const std::uint64_t key = pack_block_coord(block_x, block_y);

	if (erase)
	{
		m_brush_blocks.erase(key);
		return;
	}

	const std::uint32_t left = world_block_at(block_x - 1, block_y);
	const std::uint32_t up = world_block_at(block_x, block_y - 1);
	const std::uint32_t block = pick_family_block(m_patterns, m_fill_floor_id, left, up, m_brush_rng);
	if (block == pattern_db::no_block)
	{
		m_session_message = std::format("no mined blocks for floor id {} - pick a tile first",
		                                m_fill_floor_id);
		return;
	}
	m_brush_blocks[key] = block;
}

void app::screen_to_block(float screen_x, float screen_y, int viewport_width,
                          int viewport_height, int& block_x, int& block_y) const
{
	double world_x = 0.0, world_y = 0.0;
	m_canvas->screen_to_world(screen_x, screen_y, viewport_width, viewport_height, world_x, world_y);
	const int tile_x = static_cast<int>(std::floor(world_x / canvas::tile_pixels));
	const int tile_y = static_cast<int>(std::floor(world_y / canvas::tile_pixels));
	block_x = floor_div(tile_x, block_width_tiles);
	block_y = floor_div(tile_y, block_height_tiles);
}

bool app::stamp_covers(int offset_x, int offset_y) const
{
	const int reach = m_brush_size - 1;
	if (m_brush_shape == brush_shape::square)
	{
		return std::abs(offset_x) <= reach && std::abs(offset_y) <= reach;
	}
	// circle measured in world pixels so it reads round despite 96x64 px blocks
	const double offset_px_x = offset_x * static_cast<double>(block_width_tiles * canvas::tile_pixels);
	const double offset_px_y = offset_y * static_cast<double>(block_height_tiles * canvas::tile_pixels);
	const double radius_px = reach * static_cast<double>(block_width_tiles * canvas::tile_pixels) +
	                         block_width_tiles * canvas::tile_pixels / 2.0;
	return offset_px_x * offset_px_x + offset_px_y * offset_px_y <= radius_px * radius_px;
}

void app::paint_at_screen(float screen_x, float screen_y, bool erase,
                          int viewport_width, int viewport_height)
{
	int center_x = 0, center_y = 0;
	screen_to_block(screen_x, screen_y, viewport_width, viewport_height, center_x, center_y);
	const std::uint64_t key = pack_block_coord(center_x, center_y);
	if (key == m_last_painted) return;
	m_last_painted = key;

	// scanline order within the stamp keeps neighbor conditioning coherent
	const int reach = m_brush_size - 1;
	for (int offset_y = -reach; offset_y <= reach; ++offset_y)
	{
		for (int offset_x = -reach; offset_x <= reach; ++offset_x)
		{
			if (!stamp_covers(offset_x, offset_y)) continue;
			paint_block(center_x + offset_x, center_y + offset_y, erase);
		}
	}
}

std::optional<tile_rect> app::effective_bounds() const
{
	if (m_manual_bounds)
	{
		return m_bounds.empty() ? std::nullopt : std::optional<tile_rect>(m_bounds);
	}
	return m_canvas->bounding_box();
}

void app::apply_fill_at(int block_x, int block_y)
{
	if (!m_patterns.ready()) return;
	const auto bounds = effective_bounds();
	if (!bounds.has_value() ||
	    !bounds->contains(block_x * block_width_tiles, block_y * block_height_tiles))
	{
		m_session_message = "fill: click inside the map bounds";
		return;
	}
	const auto seed = hash_text(std::format("fill{}:{}:{}:{}", m_fill_floor_id, block_x, block_y,
	                                        m_fill_operations.size()));
	m_fill_operations.push_back({m_fill_floor_id, block_x, block_y, seed});
	mark_layout_changed();
}

void app::apply_rect_operation(int left, int top, int right, int bottom)
{
	const tile_rect rect{std::min(left, right), std::min(top, bottom),
	                     std::abs(right - left) + 1, std::abs(bottom - top) + 1};
	if (rect.width < block_width_tiles || rect.height < block_height_tiles)
	{
		m_session_message = "rect fill: drag at least one full block";
		return;
	}
	const auto seed = hash_text(std::format("rect{}:{}:{}:{}:{}", rect.x, rect.y, rect.width,
	                                        rect.height, m_rect_operations.size()));
	m_rect_operations.push_back({rect, seed});
	mark_layout_changed();
}

void app::draw_brush(int viewport_width, int viewport_height)
{
	if (m_brush_blocks.empty() || !m_patterns.ready()) return;
	const bool true_tiles =
		(canvas::tile_pixels * m_canvas->zoom()) >= canvas::true_tile_threshold_pixels;
	const float tile_screen_size = static_cast<float>(canvas::tile_pixels * m_canvas->zoom());

	for (const auto& [packed, block] : m_brush_blocks)
	{
		const int block_x = static_cast<std::int32_t>(packed >> 32);
		const int block_y = static_cast<std::int32_t>(packed & 0xffffffff);
		const int origin_x = block_x * block_width_tiles;
		const int origin_y = block_y * block_height_tiles;

		float left = 0.0f, top = 0.0f;
		m_canvas->world_to_screen(static_cast<double>(origin_x) * canvas::tile_pixels,
		                          static_cast<double>(origin_y) * canvas::tile_pixels,
		                          viewport_width, viewport_height, left, top);
		const float width = tile_screen_size * block_width_tiles;
		const float height = tile_screen_size * block_height_tiles;
		if (left + width < 0.0f || top + height < 0.0f ||
		    left > static_cast<float>(viewport_width) || top > static_cast<float>(viewport_height))
		{
			continue;
		}

		const pattern_db::block_value& value = m_patterns.block_tiles(block);
		for (int cell = 0; cell < block_width_tiles * block_height_tiles; ++cell)
		{
			const auto floor_id = static_cast<std::uint16_t>(value[static_cast<std::size_t>(cell)] >> 16);
			const auto frame_value = static_cast<std::uint16_t>(value[static_cast<std::size_t>(cell)] & 0xffff);
			const float cell_left = left + tile_screen_size * (cell % block_width_tiles);
			const float cell_top = top + tile_screen_size * (cell / block_width_tiles);
			if (true_tiles)
			{
				const tile_art::sheet* sheet = m_art->get_sheet(floor_id, false);
				if (sheet == nullptr || sheet->texture == nullptr || sheet->frames.empty()) continue;
				const std::size_t frame_index =
					(frame_value < sheet->frames.size()) ? frame_value : 0;
				const hb::shared::pak::sprite_frame& frame = sheet->frames[frame_index];
				const SDL_FRect source{static_cast<float>(frame.x), static_cast<float>(frame.y),
				                       static_cast<float>(frame.width), static_cast<float>(frame.height)};
				const SDL_FRect destination{cell_left, cell_top, tile_screen_size, tile_screen_size};
				SDL_RenderTexture(m_renderer, sheet->texture, &source, &destination);
			}
			else
			{
				const tile_color color = m_art->average_color(floor_id, frame_value, false);
				SDL_SetRenderDrawColor(m_renderer, color.valid ? color.r : 60,
				                       color.valid ? color.g : 60, color.valid ? color.b : 70, 255);
				const SDL_FRect destination{cell_left, cell_top, tile_screen_size, tile_screen_size};
				SDL_RenderFillRect(m_renderer, &destination);
			}
		}

		if (m_view.show_overrides)
		{
			SDL_SetRenderDrawColor(m_renderer, 255, 220, 0, 70);
			const SDL_FRect highlight{left, top, width, height};
			SDL_RenderFillRect(m_renderer, &highlight);
		}
	}
}

void app::draw_tool_overlays(int viewport_width, int viewport_height)
{
	const auto world_rect_to_screen = [&](double left_tile, double top_tile, double width_tiles,
	                                      double height_tiles)
	{
		float left = 0.0f, top = 0.0f;
		m_canvas->world_to_screen(left_tile * canvas::tile_pixels, top_tile * canvas::tile_pixels,
		                          viewport_width, viewport_height, left, top);
		return SDL_FRect{left, top,
		                 static_cast<float>(width_tiles * canvas::tile_pixels * m_canvas->zoom()),
		                 static_cast<float>(height_tiles * canvas::tile_pixels * m_canvas->zoom())};
	};

	// map bounds: the future exported extent (manual or derived from placements)
	if (const auto bounds = effective_bounds(); bounds.has_value())
	{
		const SDL_FRect rect = world_rect_to_screen(bounds->x, bounds->y,
		                                            bounds->width, bounds->height);
		SDL_SetRenderDrawColor(m_renderer, 90, 200, 255, m_manual_bounds ? 255 : 120);
		SDL_RenderRect(m_renderer, &rect);
	}

	// rect-fill marquee while dragging
	if (m_marquee_active)
	{
		const int left = std::min(m_marquee_anchor_x, m_marquee_end_x);
		const int top = std::min(m_marquee_anchor_y, m_marquee_end_y);
		const int width = std::abs(m_marquee_end_x - m_marquee_anchor_x) + 1;
		const int height = std::abs(m_marquee_end_y - m_marquee_anchor_y) + 1;
		const SDL_FRect rect = world_rect_to_screen(left, top, width, height);
		SDL_SetRenderDrawColor(m_renderer, 255, 255, 255, 220);
		SDL_RenderRect(m_renderer, &rect);
	}

	// brush outline: the exact blocks the next click would affect
	if (m_tool == editor_tool::brush && !ImGui::GetIO().WantCaptureMouse)
	{
		float mouse_x = 0.0f, mouse_y = 0.0f;
		SDL_GetMouseState(&mouse_x, &mouse_y);
		int center_x = 0, center_y = 0;
		screen_to_block(mouse_x, mouse_y, viewport_width, viewport_height, center_x, center_y);
		SDL_SetRenderDrawColor(m_renderer, 255, 255, 255, 200);
		const int reach = m_brush_size - 1;
		for (int offset_y = -reach; offset_y <= reach; ++offset_y)
		{
			for (int offset_x = -reach; offset_x <= reach; ++offset_x)
			{
				if (!stamp_covers(offset_x, offset_y)) continue;
				const SDL_FRect rect = world_rect_to_screen(
					(center_x + offset_x) * block_width_tiles,
					(center_y + offset_y) * block_height_tiles,
					block_width_tiles, block_height_tiles);
				SDL_RenderRect(m_renderer, &rect);
			}
		}
	}

	// fill tool: outline the block the click would flood from
	if (m_tool == editor_tool::fill && !ImGui::GetIO().WantCaptureMouse)
	{
		float mouse_x = 0.0f, mouse_y = 0.0f;
		SDL_GetMouseState(&mouse_x, &mouse_y);
		int block_x = 0, block_y = 0;
		screen_to_block(mouse_x, mouse_y, viewport_width, viewport_height, block_x, block_y);
		const SDL_FRect rect = world_rect_to_screen(block_x * block_width_tiles,
		                                            block_y * block_height_tiles,
		                                            block_width_tiles, block_height_tiles);
		SDL_SetRenderDrawColor(m_renderer, 90, 200, 255, 220);
		SDL_RenderRect(m_renderer, &rect);
	}
}

namespace
{

std::uint32_t gen_hash(std::string_view text)
{
	std::uint32_t hash = 0x811c9dc5u; // fnv-1a
	for (const char letter : text)
	{
		hash ^= static_cast<std::uint8_t>(letter);
		hash *= 0x01000193u;
	}
	return hash;
}

std::optional<pattern_db::tile_key> snapshot_brush_key(const generation_input& input, int world_x,
                                                       int world_y)
{
	const int block_x = floor_div(world_x, block_width_tiles);
	const int block_y = floor_div(world_y, block_height_tiles);
	const auto it = input.brush_blocks.find(pack_block_coord(block_x, block_y));
	if (it == input.brush_blocks.end()) return std::nullopt;
	const int cell = (world_x - block_x * block_width_tiles) +
	                 (world_y - block_y * block_height_tiles) * block_width_tiles;
	return input.patterns->block_tiles(it->second)[static_cast<std::size_t>(cell)];
}

std::optional<tile_rect> snapshot_bounds(const generation_input& input)
{
	if (input.manual_bounds)
	{
		return input.bounds.empty() ? std::nullopt : std::optional<tile_rect>(input.bounds);
	}
	if (input.placements.empty()) return std::nullopt;
	int min_x = input.placements.front().tile_x, min_y = input.placements.front().tile_y;
	int max_x = min_x, max_y = min_y;
	for (const auto& placement : input.placements)
	{
		min_x = std::min(min_x, placement.tile_x);
		min_y = std::min(min_y, placement.tile_y);
		max_x = std::max(max_x, placement.tile_x + placement.map->width);
		max_y = std::max(max_y, placement.tile_y + placement.map->height);
	}
	return tile_rect{min_x, min_y, max_x - min_x, max_y - min_y};
}

// the world the worker sees: brush strokes win, then regions solved so far this pass
// (fill -> rect -> seam layering), then the snapshot placements
world_lookup snapshot_lookup(const generation_input& input, const override_store& done)
{
	return [&input, &done](int world_x, int world_y) -> std::optional<world_sample>
	{
		if (const auto brush = snapshot_brush_key(input, world_x, world_y); brush.has_value())
		{
			const std::uint32_t tile = input.patterns->index_of(*brush);
			const bool blocked = tile != pattern_db::no_tile && input.patterns->usually_blocked(tile);
			return world_sample{tile, blocked, nullptr};
		}
		if (const auto view = done.at(world_x, world_y); view.has_value())
		{
			return world_sample{view->tile, (view->attributes & tile_attribute::blocked) != 0, nullptr};
		}
		for (const auto& placement : input.placements)
		{
			if (world_x < placement.tile_x || world_x >= placement.tile_x + placement.map->width ||
			    world_y < placement.tile_y || world_y >= placement.tile_y + placement.map->height)
			{
				continue;
			}
			const std::size_t i =
				placement.map->index(world_x - placement.tile_x, world_y - placement.tile_y);
			const pattern_db::tile_key key =
				(static_cast<pattern_db::tile_key>(placement.map->floor_id[i]) << 16) |
				placement.map->floor_frame[i];
			return world_sample{input.patterns->index_of(key),
			                    (placement.map->attributes[i] & tile_attribute::blocked) != 0,
			                    placement.map};
		}
		return std::nullopt;
	};
}

} // namespace

void run_generation(const generation_input& input, override_store& out, const cancel_token& cancel)
{
	const std::uint64_t start_ticks = SDL_GetTicks();
	const auto bounds = snapshot_bounds(input);

	for (const generation_input::fill_op& op : input.fills)
	{
		if (cancel.load(std::memory_order_relaxed)) return;
		if (!bounds.has_value()) break;
		override_region region;
		region.zone = *bounds;
		region.source = override_source::fill;
		region.fill_floor_id = op.floor_id;
		region.fill_block_x = op.block_x;
		region.fill_block_y = op.block_y;
		region.seed = op.seed;
		solve_fill(*input.patterns, region, snapshot_lookup(input, out), &cancel);
		if (region.state == region_state::solved) out.regions().push_back(std::move(region));
	}
	for (const generation_input::rect_op& op : input.rects)
	{
		if (cancel.load(std::memory_order_relaxed)) return;
		override_region region;
		region.zone = op.rect;
		region.source = override_source::rect_fill;
		region.pair_a = "rect";
		region.seed = op.seed;
		solve_seam(*input.patterns, region, snapshot_lookup(input, out), nullptr, nullptr, &cancel);
		if (region.state == region_state::solved) out.regions().push_back(std::move(region));
	}
	for (std::size_t a = 0; a < input.placements.size(); ++a)
	{
		for (std::size_t b = a + 1; b < input.placements.size(); ++b)
		{
			if (cancel.load(std::memory_order_relaxed)) return;
			const generation_input::placement_ref& first = input.placements[a];
			const generation_input::placement_ref& second = input.placements[b];
			const tile_rect rect_a{first.tile_x, first.tile_y, first.map->width, first.map->height};
			const tile_rect rect_b{second.tile_x, second.tile_y, second.map->width, second.map->height};
			const tile_rect zone =
				tile_rect::intersect(tile_rect::expand(rect_a, input.seam_margin),
				                     tile_rect::expand(rect_b, input.seam_margin));
			if (zone.empty()) continue;

			override_region region;
			region.zone = zone;
			region.source = override_source::seam;
			region.pair_a = std::min(first.name, second.name);
			region.pair_b = std::max(first.name, second.name);
			region.seed = gen_hash(std::format("{}|{}|{}|{}|{}", region.pair_a, region.pair_b,
			                                   second.tile_x - first.tile_x,
			                                   second.tile_y - first.tile_y, input.seam_salt));
			solve_seam(*input.patterns, region, snapshot_lookup(input, out),
			           first.map, second.map, &cancel);
			if (region.state == region_state::solved) out.regions().push_back(std::move(region));
		}
	}
	log::info("override derivation: {} region(s) in {} ms", out.regions().size(),
	          SDL_GetTicks() - start_ticks);
}

generation_input app::snapshot_input() const
{
	generation_input input;
	input.patterns = &m_patterns;
	for (const auto& placed : m_canvas->placements())
	{
		input.placements.push_back({placed->map.name, placed->tile_x, placed->tile_y, &placed->map});
	}
	input.brush_blocks = m_brush_blocks;
	for (const fill_operation& op : m_fill_operations)
	{
		input.fills.push_back({op.floor_id, op.block_x, op.block_y, op.seed});
	}
	for (const rect_operation& op : m_rect_operations)
	{
		input.rects.push_back({op.rect, op.seed});
	}
	input.seam_margin = m_seam_margin;
	input.seam_salt = m_seam_salt;
	input.manual_bounds = m_manual_bounds;
	input.bounds = m_bounds;
	return input;
}

void app::start_generation()
{
	m_gen_result.clear();
	m_gen_input = snapshot_input();
	m_gen_active_generation = m_layout_generation;
	m_gen_cancel.store(false);
	m_gen_done.store(false);
	m_gen_running = true;
	m_async_started = true;
	if (m_force_sync_generation)
	{
		// autotest: solve on the main thread so the next screenshot sees the result
		run_generation(m_gen_input, m_gen_result, m_gen_cancel);
		m_gen_done.store(true);
		return;
	}
	m_gen_thread = std::thread([this]
	{
		run_generation(m_gen_input, m_gen_result, m_gen_cancel);
		m_gen_done.store(true, std::memory_order_release);
	});
}

void app::apply_generation()
{
	if (m_gen_thread.joinable()) m_gen_thread.join();
	const bool stale = (m_gen_active_generation != m_layout_generation);
	if (!stale)
	{
		m_overrides.clear();
		for (override_region& region : m_gen_result.regions())
		{
			override_store::build_textures(region, *m_renderer, *m_art);
			m_overrides.regions().push_back(std::move(region));
		}
		// drop fill clicks that no longer landed on empty space (maps moved off them)
		std::erase_if(m_fill_operations, [this](const fill_operation& op)
		              {
			              for (const override_region& region : m_overrides.regions())
			              {
				              if (region.source == override_source::fill &&
				                  region.fill_block_x == op.block_x &&
				                  region.fill_block_y == op.block_y) return false;
			              }
			              return true;
		              });
	}
	m_gen_result.regions().clear();
	m_gen_running = false;
	m_gen_done.store(false);
}

void app::finish_pending_generation()
{
	if (!m_gen_running) return;
	m_gen_cancel.store(true);
	if (m_gen_thread.joinable()) m_gen_thread.join();
	m_gen_result.regions().clear();
	m_gen_running = false;
	m_gen_done.store(false);
}

void app::pump_generation()
{
	if (m_gen_running)
	{
		// a change landed mid-solve: cancel so the new layout takes over promptly
		if (m_layout_generation != m_gen_active_generation)
		{
			m_gen_cancel.store(true, std::memory_order_relaxed);
		}
		if (m_gen_done.load(std::memory_order_acquire)) apply_generation();
		return; // one job at a time
	}
	// start at rest: nothing moving, settle delay elapsed, grammar mined
	if (m_layout_dirty && !m_dragging && m_patterns.ready() &&
	    SDL_GetTicks() - m_layout_change_ticks >= settle_delay_milliseconds)
	{
		m_layout_dirty = false;
		start_generation();
	}
}

void app::focus_placement(const placement& placed)
{
	m_canvas->set_viewport_center(
		(placed.tile_x + placed.map.width / 2.0) * canvas::tile_pixels,
		(placed.tile_y + placed.map.height / 2.0) * canvas::tile_pixels);
}

void app::save_session()
{
	nlohmann::ordered_json session;
	session["version"] = session_format_version;
	session["placements"] = nlohmann::ordered_json::array();
	for (const auto& placed : m_canvas->placements())
	{
		session["placements"].push_back(
			{{"map", placed->map.name}, {"x", placed->tile_x}, {"y", placed->tile_y}});
	}
	if (!m_fill_operations.empty())
	{
		nlohmann::ordered_json fills = nlohmann::ordered_json::array();
		for (const fill_operation& operation : m_fill_operations)
		{
			fills.push_back({{"floor_id", operation.floor_id}, {"x", operation.block_x},
			                 {"y", operation.block_y}, {"seed", operation.seed}});
		}
		session["fills"] = std::move(fills);
	}
	if (!m_rect_operations.empty())
	{
		nlohmann::ordered_json rects = nlohmann::ordered_json::array();
		for (const rect_operation& operation : m_rect_operations)
		{
			rects.push_back({{"x", operation.rect.x}, {"y", operation.rect.y},
			                 {"width", operation.rect.width}, {"height", operation.rect.height},
			                 {"seed", operation.seed}});
		}
		session["rect_fills"] = std::move(rects);
	}
	if (m_manual_bounds)
	{
		session["bounds"] = {{"x", m_bounds.x}, {"y", m_bounds.y},
		                     {"width", m_bounds.width}, {"height", m_bounds.height}};
	}
	session["seam_margin"] = m_seam_margin;
	if (!m_removed_teleports.empty())
	{
		session["removed_teleports"] =
			std::vector<std::string>(m_removed_teleports.begin(), m_removed_teleports.end());
	}
	if (!m_brush_blocks.empty())
	{
		// strokes persist as block VALUES (the six tile keys), not mined indices, so
		// sessions survive any future change to the pattern database
		nlohmann::ordered_json strokes = nlohmann::ordered_json::array();
		for (const auto& [packed, block] : m_brush_blocks)
		{
			const pattern_db::block_value& value = m_patterns.block_tiles(block);
			strokes.push_back({{"x", static_cast<std::int32_t>(packed >> 32)},
			                   {"y", static_cast<std::int32_t>(packed & 0xffffffff)},
			                   {"tiles", value}});
		}
		session["brush"] = std::move(strokes);
	}

	std::ofstream file(m_session_path);
	file << session.dump(2) << '\n';
	if (file.fail())
	{
		m_session_message = std::format("save failed: {}", m_session_path.string());
		log::error("session save failed: {}", m_session_path.string());
		return;
	}
	m_session_message = std::format("saved {} placement(s)", m_canvas->placements().size());
	log::info("session saved: {}", m_session_path.string());
}

void app::load_session()
{
	std::ifstream file(m_session_path);
	if (!file.is_open())
	{
		m_session_message = std::format("no session at {}", m_session_path.string());
		return;
	}

	try
	{
		const nlohmann::json session = nlohmann::json::parse(file, nullptr, true, true);
		finish_pending_generation(); // a worker may hold pointers into these maps
		m_selected = nullptr;
		m_canvas->clear();
		for (const auto& entry_json : session.at("placements"))
		{
			const std::string name = entry_json.at("map").get<std::string>();
			const auto entry = std::ranges::find(m_map_entries, name, &amd_entry::name);
			if (entry == m_map_entries.end())
			{
				log::warning("session references unknown map: {}", name);
				continue;
			}
			add_map_to_canvas(*entry, entry_json.at("x").get<int>(), entry_json.at("y").get<int>());
		}
		if (session.contains("fill"))
		{
			log::warning("session uses the old whole-canvas fill; re-apply with the fill tool");
		}
		m_fill_operations.clear();
		if (session.contains("fills"))
		{
			for (const auto& entry : session.at("fills"))
			{
				m_fill_operations.push_back({entry.at("floor_id").get<std::uint16_t>(),
				                             entry.at("x").get<int>(), entry.at("y").get<int>(),
				                             entry.at("seed").get<std::uint32_t>()});
			}
		}
		m_rect_operations.clear();
		if (session.contains("rect_fills"))
		{
			for (const auto& entry : session.at("rect_fills"))
			{
				m_rect_operations.push_back({tile_rect{entry.at("x").get<int>(),
				                                       entry.at("y").get<int>(),
				                                       entry.at("width").get<int>(),
				                                       entry.at("height").get<int>()},
				                             entry.at("seed").get<std::uint32_t>()});
			}
		}
		m_manual_bounds = session.contains("bounds");
		if (m_manual_bounds)
		{
			m_bounds = {session.at("bounds").at("x").get<int>(),
			            session.at("bounds").at("y").get<int>(),
			            session.at("bounds").at("width").get<int>(),
			            session.at("bounds").at("height").get<int>()};
		}
		m_seam_margin = std::clamp(session.value("seam_margin", default_seam_margin_tiles),
		                           min_seam_margin_tiles, max_seam_margin_tiles);
		m_removed_teleports.clear();
		if (session.contains("removed_teleports"))
		{
			for (const auto& key : session.at("removed_teleports"))
			{
				m_removed_teleports.insert(key.get<std::string>());
			}
		}
		m_brush_blocks.clear();
		if (session.contains("brush"))
		{
			if (!m_patterns.ready())
			{
				log::warning("session brush strokes need the pattern mine; load again once ready");
			}
			for (const auto& stroke : session.at("brush"))
			{
				pattern_db::block_value value{};
				const auto& tiles = stroke.at("tiles");
				for (std::size_t cell = 0; cell < value.size() && cell < tiles.size(); ++cell)
				{
					value[cell] = tiles.at(cell).get<pattern_db::tile_key>();
				}
				const std::uint32_t block = m_patterns.ready() ? m_patterns.block_index_of(value)
				                                               : pattern_db::no_block;
				if (block == pattern_db::no_block)
				{
					log::warning("session brush stroke at ({}, {}) no longer matches a mined block",
					             stroke.at("x").get<int>(), stroke.at("y").get<int>());
					continue;
				}
				m_brush_blocks[pack_block_coord(stroke.at("x").get<int>(),
				                                stroke.at("y").get<int>())] = block;
			}
		}
		m_selected = nullptr;
		m_frame_all_pending = true;
		mark_layout_changed();
		m_session_message = std::format("loaded {} placement(s)", m_canvas->placements().size());
		log::info("session loaded: {}", m_session_path.string());
	}
	catch (const std::exception& error)
	{
		m_session_message = std::format("load failed: {}", error.what());
		log::error("session load failed: {}", error.what());
	}
}

} // namespace hb::tools::mapedit
