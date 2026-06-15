#include "app.h"

#include "client_assets.h"
#include "tile_sheets.h"

#include "shared/game/map_file.h"
#include "shared/game/tile_registry.h"

#include <imgui/imgui.h>

#include <cfloat>
#include <cstdint>
#include <cstdio>

namespace hb::tools::mapedit
{

namespace
{

namespace mf = hb::shared::game::map_flags;

// Anchors a panel exactly to a window-pixel rect; the caller always pairs this with End().
bool begin_panel(const char* name, const SDL_FRect& rect)
{
	ImGui::SetNextWindowPos(ImVec2(rect.x, rect.y));
	ImGui::SetNextWindowSize(ImVec2(rect.w, rect.h));
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
	                               ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus;
	return ImGui::Begin(name, nullptr, flags);
}

// A colored swatch followed by an attribute-overlay checkbox (the legend doubles as a toggle).
void overlay_checkbox(const char* label, bool* value, ImU32 color)
{
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const float box = ImGui::GetFrameHeight();
	ImGui::GetWindowDrawList()->AddRectFilled(origin, ImVec2(origin.x + box, origin.y + box), color);
	ImGui::GetWindowDrawList()->AddRect(origin, ImVec2(origin.x + box, origin.y + box),
	                                    IM_COL32(255, 255, 255, 60));
	ImGui::Dummy(ImVec2(box, box));
	ImGui::SameLine();
	ImGui::Checkbox(label, value);
}

} // namespace

void app::draw_ui()
{
	draw_menu_bar();
	draw_toolbox();
	draw_info_panel();
	draw_tile_box();
	draw_context_menu();
}

void app::draw_menu_bar()
{
	if (!ImGui::BeginMainMenuBar()) return;
	m_menu_height = ImGui::GetWindowSize().y;

	if (ImGui::BeginMenu("File"))
	{
		if (ImGui::MenuItem("Open client folder...")) prompt_open_client();
		if (ImGui::BeginMenu("Open map", m_assets != nullptr))
		{
			if (m_assets != nullptr)
			{
				for (const std::string& name : m_assets->map_names())
				{
					const bool selected = m_document.is_loaded() && m_document.internal_name() == name;
					if (ImGui::MenuItem(name.c_str(), nullptr, selected)) open_map(name);
				}
			}
			ImGui::EndMenu();
		}
		ImGui::Separator();
		if (ImGui::MenuItem("Save", "Ctrl+S", false, m_document.is_loaded())) save_map();
		if (ImGui::MenuItem("Save As...", nullptr, false, m_document.is_loaded())) save_map_as();
		ImGui::Separator();
		if (ImGui::MenuItem("Exit")) m_running = false;
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("View"))
	{
		ImGui::MenuItem("Blocked overlay", nullptr, &m_state.overlays.blocked);
		ImGui::MenuItem("Farm overlay", nullptr, &m_state.overlays.farm);
		ImGui::MenuItem("Water overlay", nullptr, &m_state.overlays.water);
		ImGui::Separator();
		if (ImGui::MenuItem("Show all attributes")) m_state.overlays = overlay_flags{true, true, true};
		if (ImGui::MenuItem("Hide all attributes")) m_state.overlays = overlay_flags{};
		ImGui::Separator();
		ImGui::MenuItem("Tile grid", "G", &m_state.show_grid);
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu("Tools"))
	{
		if (ImGui::MenuItem("Brush", "B", m_state.active == tool::brush)) m_state.active = tool::brush;
		if (ImGui::MenuItem("Dropper", "D", m_state.active == tool::dropper)) m_state.active = tool::dropper;
		if (ImGui::MenuItem("Eraser", "E", m_state.active == tool::eraser)) m_state.active = tool::eraser;
		if (ImGui::MenuItem("Blocker", "K", m_state.active == tool::blocker)) m_state.active = tool::blocker;
		if (ImGui::MenuItem("Clone", "C", m_state.active == tool::clone)) m_state.active = tool::clone;
		ImGui::Separator();
		if (ImGui::MenuItem("Swap foreground/background", "X")) m_state.swap_slots();
		ImGui::EndMenu();
	}

	ImGui::EndMainMenuBar();
}

void app::draw_toolbox()
{
	if (begin_panel("Toolbox##toolbox", m_left_rect))
	{
		const auto tool_button = [this](const char* label, tool which)
		{
			const bool active = m_state.active == which;
			if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.45f, 0.75f, 1.0f));
			if (ImGui::Button(label, ImVec2(-FLT_MIN, 0.0f))) m_state.active = which;
			if (active) ImGui::PopStyleColor();
		};

		ImGui::TextUnformatted("Tools");
		tool_button("Brush (B)", tool::brush);
		tool_button("Dropper (D)", tool::dropper);
		tool_button("Eraser (E)", tool::eraser);
		tool_button("Blocker (K)", tool::blocker);
		tool_button("Clone (C)", tool::clone);

		if (m_state.active == tool::clone)
		{
			if (m_state.clip.valid())
			{
				ImGui::Text("Clip: %d x %d", m_state.clip.width, m_state.clip.height);
			}
			else
			{
				ImGui::TextDisabled("No selection yet");
			}
			ImGui::TextDisabled("Shift+Drag: pick selection");
			ImGui::TextDisabled("Drag: stamp the clip");
		}

		ImGui::Separator();
		ImGui::TextUnformatted("Active tiles");

		constexpr float slot_size = 48.0f;
		ImGui::BeginGroup();
		ImGui::TextUnformatted("FG");
		draw_tile_image(m_state.foreground_tile, slot_size);
		ImGui::Text("%u", m_state.foreground_tile);
		ImGui::EndGroup();
		ImGui::SameLine();
		ImGui::BeginGroup();
		ImGui::TextUnformatted("BG");
		draw_tile_image(m_state.background_tile, slot_size);
		ImGui::Text("%u", m_state.background_tile);
		ImGui::EndGroup();
		if (ImGui::Button("Swap (X)", ImVec2(-FLT_MIN, 0.0f))) m_state.swap_slots();

		ImGui::Separator();
		ImGui::TextDisabled("Alt + Wheel : zoom");
		ImGui::TextDisabled("Space + Drag: pan");
		ImGui::TextDisabled("Middle click: find tile");
		ImGui::TextDisabled("Right click : attributes");
	}
	ImGui::End();
}

void app::draw_info_panel()
{
	if (begin_panel("Inspector##info", m_right_rect))
	{
		if (m_assets != nullptr)
		{
			ImGui::Text("Client: %s", m_assets->folder().filename().string().c_str());
		}
		else
		{
			ImGui::TextUnformatted("No client folder loaded.");
		}
		ImGui::Separator();

		if (m_document.is_loaded())
		{
			ImGui::Text("Map: %s%s", m_document.internal_name().c_str(),
			            m_document.is_dirty() ? " *" : "");
			ImGui::Text("Size: %d x %d", m_document.width(), m_document.height());
			ImGui::Text("Zoom: %.2fx", static_cast<double>(m_view.zoom()));
			ImGui::Separator();

			ImGui::TextUnformatted("Hovered tile");
			if (m_hover_valid)
			{
				ImGui::Text("Coords: %d, %d", m_hover_x, m_hover_y);
				const std::uint16_t id = m_document.tile_at(m_hover_x, m_hover_y);
				ImGui::Text("Tile id: %u", id);
				if (m_assets != nullptr)
				{
					const hb::shared::game::tile_entry* entry = m_assets->registry().entry_of(id);
					if (entry != nullptr)
					{
						ImGui::Text("Source: floor %u, frame %u (%s)", entry->floor_id, entry->frame,
						            entry->category.c_str());
					}
				}
				const std::uint8_t attribute = m_document.attribute_at(m_hover_x, m_hover_y);
				ImGui::TextUnformatted("Attributes:");
				if (attribute == mf::none)
				{
					ImGui::BulletText("(none)");
				}
				else
				{
					if ((attribute & mf::blocked) != 0) ImGui::BulletText("blocked (non-walkable)");
					if ((attribute & mf::farm) != 0) ImGui::BulletText("farm");
					if ((attribute & mf::water) != 0) ImGui::BulletText("water");
				}
			}
			else
			{
				ImGui::TextDisabled("(hover the map)");
			}
			ImGui::Separator();
			ImGui::Text("FG tile: %u    BG tile: %u", m_state.foreground_tile, m_state.background_tile);
		}
		else
		{
			ImGui::TextUnformatted("Open a map from the File menu.");
		}
		ImGui::Separator();

		ImGui::TextUnformatted("Attribute overlays");
		overlay_checkbox("Blocked", &m_state.overlays.blocked, IM_COL32(220, 50, 50, 255));
		overlay_checkbox("Farm", &m_state.overlays.farm, IM_COL32(210, 175, 45, 255));
		overlay_checkbox("Water", &m_state.overlays.water, IM_COL32(50, 120, 225, 255));
		if (ImGui::SmallButton("All")) m_state.overlays = overlay_flags{true, true, true};
		ImGui::SameLine();
		if (ImGui::SmallButton("None")) m_state.overlays = overlay_flags{};

		ImGui::Separator();
		ImGui::TextWrapped("%s", m_status.c_str());
	}
	ImGui::End();
}

void app::draw_tile_box()
{
	if (begin_panel("Tile box##tiles", m_bottom_rect))
	{
		if (m_sheets == nullptr)
		{
			ImGui::TextUnformatted("Load a client folder to browse tiles.");
		}
		else
		{
			const std::size_t total = m_sheets->total_tiles();
			const ImGuiStyle& style = ImGui::GetStyle();
			constexpr float thumb = 40.0f;
			const float cell_width = thumb + style.FramePadding.x * 2.0f + style.ItemSpacing.x;
			const float row_height = thumb + style.FramePadding.y * 2.0f + style.ItemSpacing.y;
			const float available = ImGui::GetContentRegionAvail().x;
			const int columns = std::max(1, static_cast<int>(available / cell_width));
			const int rows = static_cast<int>((total + static_cast<std::size_t>(columns) - 1) /
			                                  static_cast<std::size_t>(columns));

			// Middle-click on the canvas asks the tile box to jump to a tile (without selecting it).
			if (m_state.scroll_to_tile != 0)
			{
				const int target_row = (m_state.scroll_to_tile - 1) / columns;
				ImGui::SetScrollY(static_cast<float>(target_row) * row_height);
				m_state.scroll_to_tile = 0;
			}

			ImGuiListClipper clipper;
			clipper.Begin(rows, row_height);
			while (clipper.Step())
			{
				for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
				{
					for (int column = 0; column < columns; ++column)
					{
						const std::size_t index =
							static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) +
							static_cast<std::size_t>(column);
						if (index >= total) break;
						const std::uint16_t tile_id = static_cast<std::uint16_t>(index + 1);

						int highlight_kind = 0;
						if (tile_id == m_state.foreground_tile) highlight_kind = 1;
						else if (tile_id == m_state.highlight_tile) highlight_kind = 2;

						ImGui::PushID(static_cast<int>(tile_id));
						if (draw_tile_button(tile_id, thumb, highlight_kind))
						{
							m_state.foreground_tile = tile_id;
							m_state.highlight_tile = tile_id;
						}
						if (ImGui::IsItemHovered()) ImGui::SetTooltip("tile %u", tile_id);
						ImGui::PopID();

						if (column + 1 < columns) ImGui::SameLine();
					}
				}
			}
			clipper.End();
		}
	}
	ImGui::End();
}

void app::draw_context_menu()
{
	if (m_open_context)
	{
		ImGui::OpenPopup("tile_attributes");
		m_open_context = false;
	}
	if (ImGui::BeginPopup("tile_attributes"))
	{
		if (m_document.in_bounds(m_context_x, m_context_y))
		{
			ImGui::Text("Tile (%d, %d)", m_context_x, m_context_y);
			ImGui::Text("id %u", m_document.tile_at(m_context_x, m_context_y));
			ImGui::Separator();
			const std::uint8_t attribute = m_document.attribute_at(m_context_x, m_context_y);
			bool blocked = (attribute & mf::blocked) != 0;
			bool farm = (attribute & mf::farm) != 0;
			bool water = (attribute & mf::water) != 0;
			if (ImGui::Checkbox("Blocked (non-walkable)", &blocked))
			{
				m_document.set_attribute_bit(m_context_x, m_context_y, mf::blocked, blocked);
			}
			if (ImGui::Checkbox("Farm", &farm))
			{
				m_document.set_attribute_bit(m_context_x, m_context_y, mf::farm, farm);
			}
			if (ImGui::Checkbox("Water", &water))
			{
				m_document.set_attribute_bit(m_context_x, m_context_y, mf::water, water);
			}
		}
		else
		{
			ImGui::TextUnformatted("(out of bounds)");
		}
		ImGui::EndPopup();
	}
}

void app::draw_tile_image(std::uint16_t tile_id, float size)
{
	resolved_tile art;
	if (m_sheets != nullptr && m_sheets->resolve(tile_id, art) && art.texture != nullptr &&
	    art.sheet_width > 0 && art.sheet_height > 0)
	{
		const float sheet_w = static_cast<float>(art.sheet_width);
		const float sheet_h = static_cast<float>(art.sheet_height);
		const ImVec2 uv0(art.frame.x / sheet_w, art.frame.y / sheet_h);
		const ImVec2 uv1((art.frame.x + art.frame.width) / sheet_w,
		                 (art.frame.y + art.frame.height) / sheet_h);
		ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(art.texture)),
		             ImVec2(size, size), uv0, uv1);
	}
	else
	{
		ImGui::Dummy(ImVec2(size, size));
		ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
		                                    IM_COL32(90, 90, 100, 255));
	}
}

bool app::draw_tile_button(std::uint16_t tile_id, float size, int highlight_kind)
{
	bool clicked = false;
	resolved_tile art;
	if (m_sheets != nullptr && m_sheets->resolve(tile_id, art) && art.texture != nullptr &&
	    art.sheet_width > 0 && art.sheet_height > 0)
	{
		const float sheet_w = static_cast<float>(art.sheet_width);
		const float sheet_h = static_cast<float>(art.sheet_height);
		const ImVec2 uv0(art.frame.x / sheet_w, art.frame.y / sheet_h);
		const ImVec2 uv1((art.frame.x + art.frame.width) / sheet_w,
		                 (art.frame.y + art.frame.height) / sheet_h);
		clicked = ImGui::ImageButton("##tile",
		                             static_cast<ImTextureID>(reinterpret_cast<intptr_t>(art.texture)),
		                             ImVec2(size, size), uv0, uv1);
	}
	else
	{
		const ImGuiStyle& style = ImGui::GetStyle();
		char label[16];
		std::snprintf(label, sizeof(label), "%u", tile_id);
		clicked = ImGui::Button(label, ImVec2(size + style.FramePadding.x * 2.0f,
		                                      size + style.FramePadding.y * 2.0f));
	}

	if (highlight_kind != 0)
	{
		const ImU32 color = highlight_kind == 1 ? IM_COL32(90, 230, 120, 255)
		                                        : IM_COL32(80, 210, 230, 255);
		ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), color,
		                                    0.0f, 0, 2.0f);
	}
	return clicked;
}

} // namespace hb::tools::mapedit
