#include "shadow_test_screen.h"

#ifdef DEF_CLAUDE_TESTING

#include "graphics_settings.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "tile_sheet_set.h"

#include "shared/game/map_file.h"
#include "shared/game/object_registry.h" // object_sheet_cell_of, objects_per_sheet
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <sstream>
#include <string_view>

namespace hb::client
{
namespace
{

constexpr int view_width = 640;
constexpr int view_height = 480;

// --- detail mode (two large objects per page) ---
constexpr int detail_per_page = 2;
constexpr color grass_color{96, 132, 70, 255};
constexpr color stone_color{168, 168, 174, 255};
constexpr color baseline_color{0, 0, 0, 80};
constexpr int baseline_y = 372; // y of the ground line; each object's foot is seated here in detail mode
constexpr int baseline_thickness = 2;

// --- grid mode (every object scaled into a labelled cell) ---
constexpr int grid_cols = 8;
constexpr int grid_rows = 5;
constexpr int grid_per_page = grid_cols * grid_rows;
constexpr int grid_footer_h = 16;
constexpr int grid_pad = 5;
constexpr color grid_bg_color{126, 138, 120, 255}; // light so the dark shadow always shows

// The shadow shears left by ~height/3 (the 1999 projection); a cell must fit the object plus that.
constexpr int shadow_shear_divisor = 3;

constexpr color label_color{245, 245, 245, 255};
constexpr color label_shadow{12, 12, 12, 255};

// Default DETAIL set when no ids are given: a spread of the largest / most irregular objects.
constexpr std::uint16_t default_ids[] = {1209, 1403, 348, 282, 1299, 1451, 268, 1290};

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

shadow_test_screen::shadow_test_screen(screen_context& context, std::string spec)
	: screen(context), m_objects("objects")
{
	const auto objects_pak = m_context.asset_root / "sprites" / "objects.pak";
	static_cast<void>(m_objects.load_pak(m_context.target, objects_pak));
	static_cast<void>(m_shadows.load(objects_pak));

	// a real isometric map's ground as the detail backdrop, so shadows are judged on actual terrain
	try
	{
		m_ground_map = hb::shared::game::load_map(m_context.asset_root / "maps" / "aresden.map");
		tile_sheet_set sheets(m_context.asset_root / "sprites" / "tiles.pak");
		m_ground_ready = m_ground_atlas.build(m_context.target, sheets, m_ground_map.tile_id);
	}
	catch (const std::exception& error)
	{
		log::warning("shadow test: no ground backdrop ({})", error.what());
	}

	const std::vector<std::string> tokens = split_commas(spec);
	if (!tokens.empty() && (tokens[0] == "grid" || tokens[0] == "all"))
	{
		m_grid = true;
		build_all_ids();
		if (tokens.size() > 1)
		{
			try
			{
				m_page = std::max(0, std::stoi(tokens[1]));
			}
			catch (const std::exception&)
			{
				// ignore a non-numeric page
			}
		}
		m_page = std::min(m_page, std::max(0, page_count() - 1));
	}
	else
	{
		for (const std::string& token : tokens)
		{
			try
			{
				m_ids.push_back(static_cast<std::uint16_t>(std::stoi(token)));
			}
			catch (const std::exception&)
			{
				// skip a non-numeric token
			}
		}
		if (m_ids.empty())
		{
			m_ids.assign(std::begin(default_ids), std::end(default_ids));
		}
	}
	log::info("shadow test: {} object(s){}", m_ids.size(), m_grid ? " (grid)" : "");
}

void shadow_test_screen::build_all_ids()
{
	m_ids.clear();
	std::size_t sheet_count = 0;
	while (!m_objects[sheet_count].is_empty())
	{
		++sheet_count;
	}
	// display_ids are 1-based and packed densely (objects_per_sheet per sheet), so a straight walk over
	// the id space, validated against each sheet's real frame table, enumerates every object.
	for (int display_id = 1;; ++display_id)
	{
		const hb::shared::game::object_sheet_cell cell =
			hb::shared::game::object_sheet_cell_of(static_cast<std::uint16_t>(display_id));
		if (cell.sprite >= sheet_count)
		{
			break; // past the last sheet
		}
		if (cell.frame >= m_objects[cell.sprite].get_frame_count())
		{
			continue; // a gap in the last partial sheet
		}
		const hb::shared::pak::sprite_frame frame = m_objects[cell.sprite].get_frame(cell.frame);
		if (frame.width == 0 || frame.height == 0)
		{
			continue;
		}
		// the grid is for sweeping SHADOWS, so omit objects that cast none (decals, building parts, flat
		// structures) - every cell then has a shadow to check, which makes the review far quicker
		if (!object_casts_shadow(static_cast<std::uint16_t>(display_id)))
		{
			continue;
		}
		m_ids.push_back(static_cast<std::uint16_t>(display_id));
	}
}

int shadow_test_screen::per_page() const
{
	return m_grid ? grid_per_page : detail_per_page;
}

int shadow_test_screen::page_count() const
{
	if (m_ids.empty())
	{
		return 1;
	}
	return static_cast<int>((m_ids.size() + per_page() - 1) / per_page());
}

void shadow_test_screen::handle_event(const event& incoming)
{
	if (incoming.type != event_type::key_down)
	{
		return;
	}
	switch (incoming.key)
	{
	case key_code::escape:
		m_context.manager.set_screen<main_menu_screen>();
		break;
	case key_code::left:
		m_page = (m_page + page_count() - 1) % page_count();
		break;
	case key_code::right:
		m_page = (m_page + 1) % page_count();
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
}

void shadow_test_screen::update(double step_seconds)
{
	static_cast<void>(step_seconds); // the inspector is static
}

void shadow_test_screen::render(renderer& target)
{
	if (m_grid)
	{
		render_grid(target);
	}
	else
	{
		render_detail(target);
	}
}

void shadow_test_screen::render_detail(renderer& target)
{
	draw_ground(target); // real iso ground behind the objects

	const shadow_mode mode = m_context.graphics.shadow;
	font& body_font = m_context.font_regular;

	const int column_width = view_width / detail_per_page;
	const std::size_t start = static_cast<std::size_t>(m_page) * detail_per_page;
	for (std::size_t i = 0; i < detail_per_page && start + i < m_ids.size(); ++i)
	{
		const std::uint16_t display_id = m_ids[start + i];
		const hb::shared::game::object_sheet_cell cell =
			hb::shared::game::object_sheet_cell_of(display_id);
		const hb::shared::pak::sprite_frame frame = m_objects[cell.sprite].get_frame(cell.frame);

		// seat the object's foot on the baseline, centered in the column; the anchor (foot - pivot) is the
		// SAME anchor the shadow projects from, so the base meets the foot exactly as it does in the world.
		const int column_center = static_cast<int>(i) * column_width + column_width / 2;
		const int top_left_x = column_center - frame.width / 2;
		const int top_left_y = baseline_y - frame.height;
		const int anchor_x = top_left_x - frame.pivot_x;
		const int anchor_y = top_left_y - frame.pivot_y;

		m_shadows.draw(target, mode, cell.sprite, cell.frame, anchor_x, anchor_y);
		m_objects[cell.sprite].draw(target, cell.frame, anchor_x, anchor_y);

		body_font.draw_text_shadowed(
			target,
			std::format("id {}  {}x{}  pivot {},{}", display_id, frame.width, frame.height, frame.pivot_x,
			            frame.pivot_y),
			static_cast<int>(i) * column_width + 6, baseline_y + 10, label_color, label_shadow);
	}

	body_font.draw_text_shadowed(
		target,
		std::format("shadow: {}   page {}/{}   (o = mode, arrows = page, esc = menu)", mode_name(mode),
		            m_page + 1, page_count()),
		8, 462, label_color, label_shadow);
}

void shadow_test_screen::render_grid(renderer& target)
{
	target.fill_rect(rect{0, 0, view_width, view_height}, grid_bg_color);

	const shadow_mode mode = m_context.graphics.shadow;
	font& body_font = m_context.font_regular;
	const int label_h = body_font.get_line_height();
	const int cell_w = view_width / grid_cols;
	const int cell_h = (view_height - grid_footer_h) / grid_rows;

	const std::size_t start = static_cast<std::size_t>(m_page) * static_cast<std::size_t>(per_page());
	for (int i = 0; i < per_page() && start + static_cast<std::size_t>(i) < m_ids.size(); ++i)
	{
		const std::uint16_t display_id = m_ids[start + static_cast<std::size_t>(i)];
		const int cell_x = (i % grid_cols) * cell_w;
		const int cell_y = (i / grid_cols) * cell_h;

		const hb::shared::game::object_sheet_cell cell =
			hb::shared::game::object_sheet_cell_of(display_id);
		const hb::shared::pak::sprite_frame frame = m_objects[cell.sprite].get_frame(cell.frame);
		const int width = frame.width;
		const int height = frame.height;

		// fit the object PLUS its leftward shadow shear (~height/3) into the cell, never upscaling
		const int effective_w = width + height / shadow_shear_divisor;
		const int avail_w = cell_w - 2 * grid_pad;
		const int avail_h = cell_h - 2 * grid_pad - label_h;
		double scale = 1.0;
		if (effective_w > 0)
		{
			scale = std::min(scale, static_cast<double>(avail_w) / effective_w);
		}
		if (height > 0)
		{
			scale = std::min(scale, static_cast<double>(avail_h) / height);
		}
		if (scale <= 0.0)
		{
			scale = 1.0;
		}

		// seat the foot a little right of the cell centre (the shadow falls left) near the cell bottom; the
		// per-cell render scale shrinks the object + shadow together, so both stay aligned (set_render_scale
		// multiplies every coordinate, so the anchor is divided back out by the scale).
		const int foot_x = cell_x + cell_w * 6 / 10;
		const int foot_y = cell_y + cell_h - grid_pad;
		target.set_render_scale(static_cast<float>(scale), static_cast<float>(scale));
		const int anchor_x = static_cast<int>(std::lround(foot_x / scale)) - frame.pivot_x - width / 2;
		const int anchor_y = static_cast<int>(std::lround(foot_y / scale)) - frame.pivot_y - height;
		// gate exactly as the in-world draw does, so this sweep is a faithful compliance view (redundant
		// with build_all_ids' filter, but keeps the two screens' shadow rule identical)
		if (object_casts_shadow(display_id))
		{
			m_shadows.draw(target, mode, cell.sprite, cell.frame, anchor_x, anchor_y);
		}
		m_objects[cell.sprite].draw(target, cell.frame, anchor_x, anchor_y);
		target.set_render_scale(1.0f, 1.0f);

		body_font.draw_text_shadowed(target, std::format("{}", display_id), cell_x + 3, cell_y + 2,
		                             label_color, label_shadow);
	}

	body_font.draw_text_shadowed(
		target,
		std::format("ALL OBJECTS  shadow:{}  page {}/{}  ({} objects)  o=mode  arrows=page",
		            mode_name(mode), m_page + 1, page_count(), m_ids.size()),
		6, view_height - label_h, label_color, label_shadow);
}

void shadow_test_screen::draw_ground(renderer& target)
{
	if (!m_ground_ready)
	{
		target.fill_rect(rect{0, 0, view_width, view_height}, grass_color);
		return;
	}
	constexpr int tile = 32;
	// a central region of the map (the iso ground art - paths/edges run on 2:1 diagonals)
	const int origin_tx = std::max(0, m_ground_map.width / 2 - view_width / (2 * tile));
	const int origin_ty = std::max(0, m_ground_map.height / 2 - view_height / (2 * tile));
	for (int row = 0; row * tile <= view_height; ++row)
	{
		for (int col = 0; col * tile <= view_width; ++col)
		{
			const int tx = origin_tx + col;
			const int ty = origin_ty + row;
			if (tx >= m_ground_map.width || ty >= m_ground_map.height)
			{
				continue;
			}
			m_ground_atlas.draw(target, m_ground_map.tile_id[m_ground_map.index(tx, ty)], col * tile,
			                    row * tile);
		}
	}
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
