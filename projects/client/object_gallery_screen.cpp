#include "object_gallery_screen.h"

#ifdef DEF_CLAUDE_TESTING

#include "main_menu_screen.h"
#include "screen_manager.h"

#include "shared/game/object_registry.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <exception>
#include <format>
#include <fstream>

namespace hb::client
{
namespace
{

// Magenta: a color no map object uses, so any keyed (transparent) pixel shows through and a bad
// colorkey is immediately obvious (an object bleeding magenta where it should be solid).
constexpr color background_color{255, 0, 255, 255};
constexpr color label_color{0, 0, 0, 255};
constexpr color label_shadow{235, 235, 235, 255};

constexpr int grid_columns = 7;
constexpr int grid_rows = 4;
constexpr int cell_width = 90;
constexpr int cell_height = 112;
constexpr int grid_left = 4;
constexpr int grid_top = 8;
constexpr int per_page = grid_columns * grid_rows;
constexpr int footer_label_x = 8;
constexpr int footer_label_y = 466; // the bottom status line under the grid

bool is_category(const std::string& spec)
{
	return spec == "decal" || spec == "tree" || spec == "building" || spec == "object";
}

} // namespace

object_gallery_screen::object_gallery_screen(screen_context& context, std::string spec)
	: screen(context), m_objects("objects")
{
	static_cast<void>(
		m_objects.load_pak(m_context.target, m_context.asset_root / "sprites" / "objects.pak"));

	// spec is either a category filter or a page number into the full set.
	std::string category;
	if (is_category(spec))
	{
		category = spec;
		m_filter = spec;
	}
	else if (!spec.empty())
	{
		try
		{
			m_page = std::max(0, std::stoi(spec));
		}
		catch (const std::exception&)
		{
		}
	}

	// The object registry tells us which display_ids exist and their category (the gallery shows the
	// display_id space, which objects.pak is packed in - object_sheet_cell_of maps it to a cell).
	try
	{
		std::ifstream file(m_context.asset_root / "maps" / "object_registry.json");
		const nlohmann::json doc = nlohmann::json::parse(file);
		for (const auto& entry : doc.at("objects"))
		{
			if (!category.empty() && entry.value("category", std::string()) != category)
			{
				continue;
			}
			m_ids.push_back(entry.at("display_id").get<std::uint16_t>());
		}
	}
	catch (const std::exception& error)
	{
		log::warning("object gallery: cannot read object_registry.json: {}", error.what());
	}
	log::info("object gallery: {} objects (filter '{}')", m_ids.size(), m_filter);
}

int object_gallery_screen::page_count() const
{
	if (m_ids.empty())
	{
		return 1;
	}
	return static_cast<int>((m_ids.size() + per_page - 1) / per_page);
}

void object_gallery_screen::handle_event(const event& incoming)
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
	default:
		break;
	}
}

void object_gallery_screen::update(double step_seconds)
{
	static_cast<void>(step_seconds); // the gallery is static
}

void object_gallery_screen::render(renderer& target)
{
	target.clear(background_color);
	font& body_font = m_context.font_regular;

	const std::size_t start = static_cast<std::size_t>(m_page) * per_page;
	for (std::size_t i = 0; i < per_page && start + i < m_ids.size(); ++i)
	{
		const std::uint16_t display_id = m_ids[start + i];
		const int col = static_cast<int>(i) % grid_columns;
		const int row = static_cast<int>(i) / grid_columns;
		const int cell_x = grid_left + col * cell_width;
		const int cell_y = grid_top + row * cell_height;

		const hb::shared::game::object_sheet_cell cell =
			hb::shared::game::object_sheet_cell_of(display_id);
		const hb::shared::pak::sprite_frame frame = m_objects[cell.sprite].get_frame(cell.frame);
		// Pivot-cancel so the cell's top-left holds the object's top-left (a predictable grid layout;
		// in-world pivot placement is exercised by the map render, not here).
		m_objects[cell.sprite].draw(target, cell.frame, cell_x - frame.pivot_x, cell_y - frame.pivot_y);

		body_font.draw_text_shadowed(target, std::format("{}", display_id), cell_x,
		                             cell_y + cell_height - 12, label_color, label_shadow);
	}

	body_font.draw_text_shadowed(
		target,
		std::format("objects.pak   filter:{}   {} objects   page {}/{}", m_filter, m_ids.size(),
		            m_page + 1, page_count()),
		footer_label_x, footer_label_y, label_color, label_shadow);
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
