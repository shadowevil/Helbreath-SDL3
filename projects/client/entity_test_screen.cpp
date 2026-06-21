#include "entity_test_screen.h"

#ifdef DEF_CLAUDE_TESTING

#include "main_menu_screen.h"
#include "renderer.h"
#include "screen_manager.h"
#include "tile_sheet_set.h"

#include "shared/game/direction.h"
#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <sstream>
#include <string_view>

namespace hb::client
{
namespace
{

constexpr int view_width = 640;
constexpr int view_height = 480;
constexpr int tile_pixels = 32;

// the entity patrols within +/- this many tiles of home so the fixed camera keeps it in view
constexpr int patrol_radius = 4;

// gallery (all-entities) grid - generous cells so even large / multi-tile entities fit when scaled
constexpr int gallery_cols = 5;
constexpr int gallery_rows = 4;
constexpr int gallery_per_page = gallery_cols * gallery_rows;
constexpr int gallery_footer_h = 16;
constexpr int gallery_pad = 4;
constexpr double gallery_action_dwell_seconds = 1.4; // each action plays this long, then cycles
constexpr double gallery_frame_period_seconds = 0.12;
constexpr int gallery_face_dir = 4; // south - faces the camera, the most recognisable pose
constexpr color gallery_bg{58, 62, 70, 255};
constexpr color doll_panel{40, 36, 48, 255};
constexpr color doll_panel_edge{96, 90, 112, 255};

constexpr color sky_color{40, 44, 52, 255};       // shows through where the map has no ground tile
constexpr color fallback_ground{96, 132, 70, 255}; // no map backdrop available
constexpr color grid_color{0, 0, 0, 60};
constexpr color label_color{245, 245, 245, 255};
constexpr color label_shadow{12, 12, 12, 255};

// canonical action ids (creature_action order); the sheet index IS this id
constexpr const char* action_names[] = {"stand", "walk", "attack", "hit", "dying"};
constexpr const char* direction_names[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};

[[nodiscard]] std::vector<std::string> split_commas(const std::string& spec)
{
	std::vector<std::string> parts;
	std::stringstream stream(spec);
	std::string token;
	while (std::getline(stream, token, ','))
	{
		parts.push_back(token);
	}
	return parts;
}

[[nodiscard]] std::string_view mode_name(shadow_mode mode)
{
	switch (mode)
	{
	case shadow_mode::off: return "off";
	case shadow_mode::crisp: return "crisp";
	case shadow_mode::crisp_soft: return "crisp-soft";
	case shadow_mode::soft: return "soft";
	default: return "?";
	}
}

} // namespace

entity_test_screen::entity_test_screen(screen_context& context, std::string spec)
	: screen(context),
	  m_renderer(context.target, context.asset_root, m_registry),
	  m_camera(view_width, view_height, view_width / 2, view_height / 2, tile_pixels)
{
	static_cast<void>(m_registry.load(m_context.asset_root / "data" / "entity_registry.json"));

	// a real map's ground so the shadow and footing are judged on actual isometric terrain
	try
	{
		m_ground_map = hb::shared::game::load_map(m_context.asset_root / "maps" / "aresden.map");
		tile_sheet_set sheets(m_context.asset_root / "sprites" / "tiles.pak");
		m_ground_ready = m_ground_atlas.build(m_context.target, sheets, m_ground_map.tile_id);
		m_home_x = static_cast<std::int16_t>(m_ground_map.width / 2);
		m_home_y = static_cast<std::int16_t>(m_ground_map.height / 2);
	}
	catch (const std::exception& error)
	{
		log::warning("entity test: no ground backdrop ({})", error.what());
	}
	// fixed camera centered on the patrol anchor: the entity slides across the static ground
	m_camera.set_center(m_home_x * tile_pixels + tile_pixels / 2.0,
	                    m_home_y * tile_pixels + tile_pixels / 2.0);

	// discover which entity paks actually exist, indexed by display_id (so missing art is skipped)
	const std::filesystem::path entities_dir = m_context.asset_root / "sprites" / "entities";
	std::error_code ec;
	if (std::filesystem::is_directory(entities_dir, ec))
	{
		for (const auto& item : std::filesystem::directory_iterator(entities_dir, ec))
		{
			if (!item.is_regular_file() || item.path().extension() != ".pak")
			{
				continue;
			}
			if (const auto id = m_registry.find_by_name(item.path().stem().string()))
			{
				m_available.push_back(*id);
			}
		}
	}
	std::sort(m_available.begin(), m_available.end());

	// spec: "gallery[,doll][,<page>]" for the all-entities grid, else "<name>[,<action>[,move]]" detail
	const std::vector<std::string> tokens = split_commas(spec);
	if (!tokens.empty() && tokens[0] == "gallery")
	{
		m_gallery = true;
		for (std::size_t i = 1; i < tokens.size(); ++i)
		{
			if (tokens[i] == "doll")
			{
				m_doll = true;
			}
			else
			{
				try
				{
					m_page = std::max(0, std::stoi(tokens[i]));
				}
				catch (const std::exception&)
				{
					// ignore a non-numeric token
				}
			}
		}
		if (!m_available.empty())
		{
			m_page = std::min(m_page, std::max(0, gallery_page_count() - 1));
			load_gallery_page();
		}
	}
	else if (!m_available.empty())
	{
		std::size_t start_index = 0;
		std::uint8_t start_action = 0;
		int start_direction = -1; // -1 = leave at the select default (south)
		if (!tokens.empty() && !tokens[0].empty())
		{
			if (const auto id = m_registry.find_by_name(tokens[0]))
			{
				const auto found = std::find(m_available.begin(), m_available.end(), *id);
				if (found != m_available.end())
				{
					start_index = static_cast<std::size_t>(found - m_available.begin());
				}
			}
		}
		for (std::size_t i = 1; i < tokens.size(); ++i)
		{
			for (std::uint8_t a = 0; a < std::size(action_names); ++a)
			{
				if (tokens[i] == action_names[a]) { start_action = a; }
			}
			if (tokens[i] == "move") { m_walking = true; }
			// "dir<N>" (N = 0..7 clockwise from north): preset the facing for a directional capture
			else if (tokens[i].rfind("dir", 0) == 0)
			{
				try { start_direction = std::stoi(tokens[i].substr(3)); }
				catch (const std::exception&) { /* ignore a malformed dir token */ }
			}
		}
		select_entity(start_index);
		set_action(start_action);
		if (start_direction >= 0)
		{
			m_subject->set_direction(static_cast<std::uint8_t>(start_direction));
		}
		if (m_walking)
		{
			begin_step();
		}
	}
	else
	{
		log::warning("entity test: no entity paks found in {}", entities_dir.string());
	}
	log::info("entity test: {} entity pak(s) available{}", m_available.size(), m_gallery ? " (gallery)" : "");
}

void entity_test_screen::select_entity(std::size_t index)
{
	if (m_available.empty())
	{
		return;
	}
	m_index = index % m_available.size();
	const std::uint16_t display_id = m_available[m_index];
	m_subject = hb::shared::game::make_entity(m_registry, display_id);
	// key its animation clock to the real per-action frame counts of its pak (same as the live game)
	m_renderer.configure_entity(*m_subject);
	m_subject->set_tile(m_home_x, m_home_y);
	m_subject->set_direction(static_cast<std::uint8_t>(hb::shared::game::direction::south));
	m_walking = false;
	m_action = 0;
	m_subject->start_action(m_action);
}

std::uint8_t entity_test_screen::sheet_count() const
{
	// the entity CLASS is the source of truth for how many actions it defines (not the registry, not
	// the pak) - shared client/server code, so the count can never drift
	const std::uint8_t count = m_subject ? m_subject->action_count() : 0;
	return count == 0 ? 1 : count;
}

void entity_test_screen::set_action(std::uint8_t action)
{
	m_action = action % sheet_count();
	if (m_subject)
	{
		m_subject->start_action(m_action);
	}
}

void entity_test_screen::begin_step()
{
	if (!m_subject)
	{
		return;
	}
	using hb::shared::game::direction;
	const hb::shared::game::tile_delta delta =
		hb::shared::game::direction_delta(static_cast<direction>(m_subject->facing()));
	const int next_x = m_subject->tile_x() + delta.dx;
	const int next_y = m_subject->tile_y() + delta.dy;
	// turn around at the edge of the patrol box so the entity stays within the fixed view
	if (std::abs(next_x - m_home_x) > patrol_radius || std::abs(next_y - m_home_y) > patrol_radius)
	{
		m_subject->set_direction(static_cast<std::uint8_t>((m_subject->facing() + 4) % 8));
	}
	m_subject->start_move(static_cast<direction>(m_subject->facing()), false);
}

void entity_test_screen::handle_event(const event& incoming)
{
	if (incoming.type != event_type::key_down)
	{
		return;
	}
	if (m_gallery)
	{
		switch (incoming.key)
		{
		case key_code::escape:
			m_context.manager.set_screen<main_menu_screen>();
			break;
		case key_code::left:
			m_page = (m_page + gallery_page_count() - 1) % gallery_page_count();
			load_gallery_page();
			break;
		case key_code::right:
			m_page = (m_page + 1) % gallery_page_count();
			load_gallery_page();
			break;
		case key_code::p:
			m_doll = !m_doll; // paper-doll (stationary UI) vs in-world animated
			break;
		case key_code::o:
		{
			const int next = (static_cast<int>(m_context.graphics.shadow) + 1) % 4;
			m_context.graphics.shadow = static_cast<shadow_mode>(next);
			break;
		}
		default:
			break;
		}
		return;
	}
	switch (incoming.key)
	{
	case key_code::escape:
		m_context.manager.set_screen<main_menu_screen>();
		break;
	case key_code::down:
		select_entity(m_index + 1);
		break;
	case key_code::up:
		select_entity(m_index + m_available.size() - 1);
		break;
	case key_code::right:
		if (m_subject) m_subject->set_direction(static_cast<std::uint8_t>((m_subject->facing() + 1) % 8));
		break;
	case key_code::left:
		if (m_subject) m_subject->set_direction(static_cast<std::uint8_t>((m_subject->facing() + 7) % 8));
		break;
	case key_code::a:
		m_walking = false; // inspecting an action stops the walk so it is visible
		set_action(static_cast<std::uint8_t>((m_action + 1) % sheet_count()));
		break;
	case key_code::r:
		m_walking = false;
		set_action(m_action); // replay (restart the clock) - useful for the one-shot actions
		break;
	case key_code::w:
		m_walking = !m_walking;
		if (m_walking)
		{
			begin_step();
		}
		else if (m_subject)
		{
			m_subject->start_action(m_action);
		}
		break;
	case key_code::o:
	{
		const int next = (static_cast<int>(m_context.graphics.shadow) + 1) % 4;
		m_context.graphics.shadow = static_cast<shadow_mode>(next);
		if (m_context.persist_graphics_settings)
		{
			m_context.persist_graphics_settings();
		}
		break;
	}
	case key_code::g:
		m_grid = !m_grid;
		break;
	default:
		break;
	}
}

void entity_test_screen::update(double step_seconds)
{
	if (m_gallery)
	{
		m_gallery_elapsed += step_seconds; // drives action + frame cycling for every cell
		return;
	}
	if (!m_subject)
	{
		return;
	}
	m_subject->advance(step_seconds);
	if (m_walking && (!m_subject->is_moving() || m_subject->move_progress() >= 1.0))
	{
		begin_step();
	}
}

void entity_test_screen::draw_ground(renderer& target)
{
	target.clear(sky_color);
	if (!m_ground_ready)
	{
		target.fill_rect(rect{0, 0, view_width, view_height}, fallback_ground);
		return;
	}
	const int origin_x = m_camera.origin_x();
	const int origin_y = m_camera.origin_y();
	// the visible tile range under the fixed camera (a few tiles of margin, off-map cells skipped)
	const int first_tx = (-origin_x) / tile_pixels - 1;
	const int last_tx = (view_width - origin_x) / tile_pixels + 1;
	const int first_ty = (-origin_y) / tile_pixels - 1;
	const int last_ty = (view_height - origin_y) / tile_pixels + 1;
	for (int ty = first_ty; ty <= last_ty; ++ty)
	{
		for (int tx = first_tx; tx <= last_tx; ++tx)
		{
			if (tx < 0 || ty < 0 || tx >= m_ground_map.width || ty >= m_ground_map.height)
			{
				continue;
			}
			const std::uint16_t id = m_ground_map.tile_id[m_ground_map.index(tx, ty)];
			if (id == hb::shared::game::tile_registry::none)
			{
				continue;
			}
			m_ground_atlas.draw(target, id, origin_x + tx * tile_pixels, origin_y + ty * tile_pixels);
		}
	}
}

void entity_test_screen::draw_grid(renderer& target)
{
	const int origin_x = m_camera.origin_x();
	const int origin_y = m_camera.origin_y();
	for (int x = origin_x % tile_pixels; x < view_width; x += tile_pixels)
	{
		target.fill_rect(rect{x, 0, 1, view_height}, grid_color);
	}
	for (int y = origin_y % tile_pixels; y < view_height; y += tile_pixels)
	{
		target.fill_rect(rect{0, y, view_width, 1}, grid_color);
	}
}

void entity_test_screen::render(renderer& target)
{
	if (m_gallery)
	{
		render_gallery(target);
		return;
	}
	render_detail(target);
}

void entity_test_screen::render_detail(renderer& target)
{
	draw_ground(target);
	if (m_grid)
	{
		draw_grid(target);
	}

	font& body_font = m_context.font_regular;
	const shadow_mode mode = m_context.graphics.shadow;

	if (m_subject)
	{
		const double extra_seconds = m_context.interpolation_alpha * simulation_step_seconds;
		const world_point center = entity_render_center(*m_subject, extra_seconds, tile_pixels);
		const int sx = m_camera.to_screen_x(center.x);
		const int sy = m_camera.to_screen_y(center.y);
		m_renderer.draw_shadow(*m_subject, sx, sy, mode);
		m_renderer.draw(*m_subject, sx, sy);

		const hb::shared::game::entity_entry* entry = m_registry.entry_of(m_available[m_index]);
		const std::string name = entry != nullptr ? entry->internal_name : std::string("?");
		const std::uint8_t act = m_subject->action();
		const char* act_name = act < std::size(action_names) ? action_names[act] : "?";
		const std::uint8_t dir = m_subject->facing();
		body_font.draw_text_shadowed(
			target,
			std::format("entity {}/{}  display_id {}  {}", m_index + 1, m_available.size(),
			            m_available[m_index], name),
			8, 8, label_color, label_shadow);
		body_font.draw_text_shadowed(
			target,
			std::format("action {} ({})  dir {} ({})  frame {}{}", static_cast<int>(act), act_name,
			            static_cast<int>(dir), direction_names[dir % 8], m_subject->animation_step(),
			            m_walking ? "  [walking]" : ""),
			8, 26, label_color, label_shadow);
	}
	else
	{
		body_font.draw_text_shadowed(target, "no entity paks in sprites/entities", 8, 8, label_color,
		                             label_shadow);
	}

	body_font.draw_text_shadowed(
		target,
		std::format("shadow:{}  up/down=entity left/right=turn a=action r=replay w=walk o=shadow g=grid",
		            mode_name(mode)),
		8, 462, label_color, label_shadow);
}

int entity_test_screen::gallery_page_count() const
{
	if (m_available.empty())
	{
		return 1;
	}
	return static_cast<int>((m_available.size() + gallery_per_page - 1) / gallery_per_page);
}

void entity_test_screen::load_gallery_page()
{
	m_cells.clear(); // only the current page is resident (entity paks are large)
	const std::size_t start = static_cast<std::size_t>(m_page) * gallery_per_page;
	for (std::size_t i = 0; i < gallery_per_page && start + i < m_available.size(); ++i)
	{
		const std::uint16_t display_id = m_available[start + i];
		const hb::shared::game::entity_entry* entry = m_registry.entry_of(display_id);
		if (entry == nullptr)
		{
			continue;
		}
		gallery_cell cell;
		cell.display_id = display_id;
		cell.name = entry->internal_name;
		cell.sheets = std::make_unique<sprite_collection>(entry->internal_name);
		const std::filesystem::path pak =
			m_context.asset_root / "sprites" / "entities" / (entry->internal_name + ".pak");
		if (cell.sheets->load_pak(m_context.target, pak))
		{
			static_cast<void>(cell.shadow.load(pak));
			// the pak is the source of truth for how many actions and frames it actually has
			for (std::size_t s = 0; !(*cell.sheets)[s].is_empty(); ++s)
			{
				cell.sheet_frames.push_back((*cell.sheets)[s].get_frame_count());
			}
		}
		m_cells.push_back(std::move(cell));
	}
}

void entity_test_screen::render_gallery(renderer& target)
{
	target.clear(gallery_bg);
	font& body_font = m_context.font_regular;
	const int label_h = body_font.get_line_height();
	const int cell_w = view_width / gallery_cols;
	const int cell_h = (view_height - gallery_footer_h) / gallery_rows;
	const shadow_mode mode = m_context.graphics.shadow;
	const int action_phase = static_cast<int>(m_gallery_elapsed / gallery_action_dwell_seconds);

	for (std::size_t i = 0; i < m_cells.size(); ++i)
	{
		gallery_cell& cell = m_cells[i];
		const int col = static_cast<int>(i) % gallery_cols;
		const int row = static_cast<int>(i) / gallery_cols;
		const int cell_x = col * cell_w;
		const int cell_y = row * cell_h;

		if (m_doll)
		{
			// a plain UI panel behind each entity - the paper-doll framing (a ui representation)
			target.fill_rect(rect{cell_x + 1, cell_y + 1, cell_w - 2, cell_h - 2}, doll_panel);
			target.fill_rect(rect{cell_x + 1, cell_y + 1, cell_w - 2, 1}, doll_panel_edge);
		}

		body_font.draw_text_shadowed(target, cell.name, cell_x + 3, cell_y + 2, label_color, label_shadow);

		if (!cell.sheets || cell.sheet_frames.empty())
		{
			continue;
		}

		const std::size_t action_count = cell.sheet_frames.size();
		// paper-doll = stationary stand pose (action 0, frame 0); animated = cycle actions + frames
		const std::size_t a = m_doll ? 0 : (static_cast<std::size_t>(action_phase) % action_count);
		const std::size_t fpd =
			std::max<std::size_t>(1, cell.sheet_frames[a] / hb::shared::game::direction_count);
		const std::size_t step =
			m_doll ? 0 : (static_cast<std::size_t>(m_gallery_elapsed / gallery_frame_period_seconds) % fpd);
		const std::size_t frame = hb::shared::game::frame_index(gallery_face_dir, step, fpd);

		const hb::shared::pak::sprite_frame fr = (*cell.sheets)[a].get_frame(frame);
		if (fr.width == 0 || fr.height == 0)
		{
			continue;
		}

		// scale to fit the cell (never upscale) - generous cells so even large entities read; the foot
		// is seated near the cell bottom centre, the shadow projecting from the same anchor
		const int avail_w = cell_w - 2 * gallery_pad;
		const int avail_h = cell_h - 2 * gallery_pad - label_h;
		double scale = 1.0;
		scale = std::min(scale, static_cast<double>(avail_w) / fr.width);
		scale = std::min(scale, static_cast<double>(avail_h) / fr.height);
		if (scale <= 0.0)
		{
			scale = 1.0;
		}
		const int foot_x = cell_x + cell_w / 2;
		const int foot_y = cell_y + cell_h - gallery_pad;
		target.set_render_scale(static_cast<float>(scale), static_cast<float>(scale));
		const int anchor_x = static_cast<int>(std::lround(foot_x / scale)) - fr.pivot_x - fr.width / 2;
		const int anchor_y = static_cast<int>(std::lround(foot_y / scale)) - fr.pivot_y - fr.height;
		if (!m_doll && mode != shadow_mode::off)
		{
			cell.shadow.draw(target, mode, a, frame, anchor_x, anchor_y);
		}
		(*cell.sheets)[a].draw(target, frame, anchor_x, anchor_y);
		target.set_render_scale(1.0f, 1.0f);
	}

	body_font.draw_text_shadowed(
		target,
		std::format("ALL ENTITIES{}  page {}/{}  ({} shown)  left/right=page  p=paper-doll  o=shadow  esc=menu",
		            m_doll ? " (paper doll)" : "", m_page + 1, gallery_page_count(), m_cells.size()),
		6, view_height - label_h, label_color, label_shadow);
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
