#include "app.h"

#include "shared/util/log.h"

#include <imgui/imgui.h>

#include <algorithm>
#include <cstdlib>
#include <format>
#include <map>
#include <string>
#include <vector>

namespace hb::tools::mapedit
{

namespace
{

// fixed dock geometry (logical pixels; the font scale enlarges contents within)
constexpr float tool_column_width = 120.0f;
constexpr float right_panel_width = 360.0f;
constexpr float tool_options_height = 64.0f;

// edge-docked panels: pinned, non-movable, no scroll-to-front stealing
constexpr ImGuiWindowFlags dock_flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;

const ImVec4 accent_color{0.20f, 0.50f, 0.90f, 1.0f};
const ImVec4 solving_color{0.50f, 0.80f, 1.0f, 1.0f};
const ImVec4 ok_color{1.0f, 0.86f, 0.0f, 1.0f};
const ImVec4 fail_color{1.0f, 0.35f, 0.35f, 1.0f};
const ImVec4 island_color{1.0f, 0.55f, 0.20f, 1.0f};

const char* tool_name(editor_tool tool)
{
	switch (tool)
	{
	case editor_tool::select: return "Select";
	case editor_tool::eyedrop: return "Eyedropper";
	case editor_tool::brush: return "Brush";
	case editor_tool::fill: return "Fill";
	case editor_tool::rect_fill: return "Rectangle";
	default: return "?";
	}
}

const char* tool_hint(editor_tool tool)
{
	switch (tool)
	{
	case editor_tool::select: return "left-drag a map to move it (snaps to the block grid)";
	case editor_tool::eyedrop: return "click any tile to set the active terrain family";
	case editor_tool::brush: return "left paints, right erases - sized/shaped stamp";
	case editor_tool::fill: return "click empty space to flood it with the family";
	case editor_tool::rect_fill: return "drag a rectangle; empty space inside is generated";
	default: return "";
	}
}

const char* attribute_text(std::uint8_t attribute)
{
	switch (attribute)
	{
	case tile_attribute::blocked: return "blocked";
	case tile_attribute::teleport: return "teleport";
	case tile_attribute::farm: return "farm";
	case tile_attribute::none: return "-";
	default: return "unexpected";
	}
}

} // namespace

void app::draw_ui()
{
	const ImGuiIO& io = ImGui::GetIO();

	draw_menu_bar();
	const float menu_height = ImGui::GetFrameHeight();
	const float status_height = ImGui::GetFrameHeightWithSpacing();
	const float body_top = menu_height;
	const float body_height = io.DisplaySize.y - menu_height - status_height;

	draw_tool_column(0.0f, body_top, tool_column_width, body_height);

	const float center_left = tool_column_width;
	const float center_width = io.DisplaySize.x - tool_column_width - right_panel_width;
	draw_tool_options(center_left, body_top, center_width, tool_options_height);

	draw_right_panel(io.DisplaySize.x - right_panel_width, body_top, right_panel_width, body_height);
	draw_status_bar(status_height);
	draw_teleport_tooltip();
}

void app::draw_menu_bar()
{
	if (!ImGui::BeginMainMenuBar()) return;

	if (ImGui::BeginMenu("File"))
	{
		if (ImGui::MenuItem("Save session")) save_session();
		if (ImGui::MenuItem("Load session")) load_session();
		ImGui::Separator();
		if (ImGui::MenuItem("Quit")) m_running = false;
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("View"))
	{
		ImGui::MenuItem("Attributes", nullptr, &m_view.show_attributes);
		ImGui::MenuItem("Teleports", nullptr, &m_view.show_teleports);
		ImGui::MenuItem("Map borders", nullptr, &m_view.show_placement_borders);
		ImGui::MenuItem("Override highlight", nullptr, &m_view.show_overrides);
		ImGui::Separator();
		if (ImGui::MenuItem("Frame all", "F")) m_frame_all_pending = true;
		ImGui::EndMenu();
	}

	// right-aligned live status: solving indicator + zoom
	const std::string zoom = std::format("zoom {:.0f}%", m_canvas->zoom() * 100.0);
	const char* solving = m_gen_running ? "solving... " : (m_layout_dirty ? "pending... " : "");
	const float right = ImGui::GetWindowWidth() - ImGui::CalcTextSize(zoom.c_str()).x -
	                    ImGui::CalcTextSize(solving).x - 30.0f;
	ImGui::SameLine(std::max(right, 0.0f));
	if (solving[0] != '\0') ImGui::TextColored(solving_color, "%s", solving);
	ImGui::TextDisabled("%s", zoom.c_str());
	ImGui::EndMainMenuBar();
}

void app::draw_tool_column(float x, float y, float w, float h)
{
	ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
	if (!ImGui::Begin("##tool_column", nullptr, dock_flags))
	{
		ImGui::End();
		return;
	}

	ImGui::TextDisabled("TOOLS");
	ImGui::Separator();
	const auto tool_button = [this](const char* label, const char* key, editor_tool tool)
	{
		const bool active = (m_tool == tool);
		if (active) ImGui::PushStyleColor(ImGuiCol_Button, accent_color);
		if (ImGui::Button(std::format("{}\n[{}]", label, key).c_str(), ImVec2(-1.0f, 42.0f)))
		{
			m_tool = tool;
		}
		if (active) ImGui::PopStyleColor();
	};
	tool_button("Select", "V", editor_tool::select);
	tool_button("Eyedrop", "E", editor_tool::eyedrop);
	tool_button("Brush", "B", editor_tool::brush);
	tool_button("Fill", "G", editor_tool::fill);
	tool_button("Rect", "R", editor_tool::rect_fill);

	ImGui::End();
}

void app::draw_tool_options(float x, float y, float w, float h)
{
	ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
	if (!ImGui::Begin("##tool_options", nullptr, dock_flags))
	{
		ImGui::End();
		return;
	}

	ImGui::TextColored(accent_color, "%s", tool_name(m_tool));
	ImGui::SameLine();
	ImGui::TextDisabled("|");
	ImGui::SameLine();
	if (m_fill_floor_id != 0) ImGui::Text("family %u", m_fill_floor_id);
	else ImGui::TextDisabled("no family (eyedrop a tile)");

	if (m_tool == editor_tool::brush)
	{
		ImGui::SameLine();
		ImGui::SetNextItemWidth(170.0f);
		ImGui::SliderInt("size", &m_brush_size, min_brush_size, max_brush_size, "%d blocks");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(110.0f);
		ImGui::Combo("shape", &m_brush_shape, "square\0circle\0");
	}

	ImGui::TextDisabled("%s", tool_hint(m_tool));
	ImGui::End();
}

void app::draw_right_panel(float x, float y, float w, float h)
{
	ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
	if (!ImGui::Begin("##right_panel", nullptr, dock_flags))
	{
		ImGui::End();
		return;
	}

	if (ImGui::BeginTabBar("##tabs"))
	{
		if (ImGui::BeginTabItem("Maps"))
		{
			draw_maps_tab();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Layout"))
		{
			draw_layout_tab();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Help"))
		{
			draw_view_tab();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
	ImGui::End();
}

void app::draw_maps_tab()
{
	static char filter[64] = "";
	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##filter", "filter maps...", filter, sizeof(filter));

	if (!ImGui::BeginTable("map_table", 4,
	                       ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
	                       ImGuiTableFlags_SizingStretchProp))
	{
		return;
	}
	ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed);
	ImGui::TableSetupColumn("links", ImGuiTableColumnFlags_WidthFixed);
	ImGui::TableSetupColumn("##action", ImGuiTableColumnFlags_WidthFixed);
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableHeadersRow();

	const std::string filter_text = filter;
	for (const amd_entry& entry : m_map_entries)
	{
		if (!filter_text.empty() && entry.name.find(filter_text) == std::string::npos) continue;

		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		ImGui::TextUnformatted(entry.name.c_str());
		if (m_teleports.is_isolated(entry.name))
		{
			ImGui::SameLine();
			ImGui::TextColored(island_color, "[island]");
		}

		ImGui::TableNextColumn();
		ImGui::Text("%dx%d", entry.width, entry.height);

		ImGui::TableNextColumn();
		const auto connectivity = m_teleports.connectivity.find(entry.name);
		if (connectivity != m_teleports.connectivity.end())
		{
			ImGui::Text("%d>%d", connectivity->second.inbound, connectivity->second.outbound);
		}
		else
		{
			ImGui::TextUnformatted("-");
		}

		ImGui::TableNextColumn();
		ImGui::PushID(entry.name.c_str());
		placement* placed = m_canvas->find(entry.name);
		if (placed == nullptr)
		{
			if (ImGui::SmallButton("add"))
			{
				add_map_to_canvas(entry, m_hover.world_tile_x, m_hover.world_tile_y);
			}
		}
		else if (ImGui::SmallButton("focus"))
		{
			focus_placement(*placed);
			m_selected = placed;
		}
		ImGui::PopID();
	}
	ImGui::EndTable();
}

void app::draw_layout_tab()
{
	ImGui::SeparatorText("placed maps");
	if (m_canvas->placements().empty())
	{
		ImGui::TextDisabled("no maps placed - add one from the Maps tab");
	}

	const placement* remove_request = nullptr;
	for (const auto& placed : m_canvas->placements())
	{
		ImGui::PushID(placed.get());
		const bool is_selected = (placed.get() == m_selected);
		if (ImGui::Selectable(placed->map.name.c_str(), is_selected,
		                      ImGuiSelectableFlags_AllowDoubleClick))
		{
			m_selected = placed.get();
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) focus_placement(*placed);
		}
		ImGui::SameLine();
		ImGui::TextDisabled("(%d, %d)", placed->tile_x, placed->tile_y);
		ImGui::SameLine(ImGui::GetContentRegionAvail().x);
		if (ImGui::SmallButton("x")) remove_request = placed.get();
		ImGui::PopID();
	}
	if (remove_request != nullptr)
	{
		finish_pending_generation(); // a worker may hold this map's pointer
		if (m_selected == remove_request) m_selected = nullptr;
		m_canvas->remove(remove_request);
		mark_layout_changed();
	}

	if (m_selected != nullptr)
	{
		int position[2] = {m_selected->tile_x, m_selected->tile_y};
		ImGui::SetNextItemWidth(180.0f);
		if (ImGui::InputInt2(std::format("{}##sel", m_selected->map.name).c_str(), position))
		{
			m_selected->tile_x = position[0] - (((position[0] % block_width_tiles) + block_width_tiles) % block_width_tiles);
			m_selected->tile_y = position[1] - (((position[1] % block_height_tiles) + block_height_tiles) % block_height_tiles);
			mark_layout_changed();
		}
	}

	ImGui::SeparatorText("map bounds");
	if (ImGui::Checkbox("manual bounds", &m_manual_bounds) && m_manual_bounds)
	{
		if (const auto bounds = m_canvas->bounding_box(); bounds.has_value()) m_bounds = *bounds;
		mark_layout_changed();
	}
	if (m_manual_bounds)
	{
		int origin[2] = {m_bounds.x, m_bounds.y};
		int size[2] = {m_bounds.width, m_bounds.height};
		bool changed = false;
		ImGui::SetNextItemWidth(180.0f);
		changed |= ImGui::InputInt2("origin", origin);
		ImGui::SetNextItemWidth(180.0f);
		changed |= ImGui::InputInt2("size", size);
		if (changed)
		{
			m_bounds = {origin[0], origin[1], std::max(size[0], 0), std::max(size[1], 0)};
			mark_layout_changed();
		}
		if (ImGui::SmallButton("from placements"))
		{
			if (const auto bounds = m_canvas->bounding_box(); bounds.has_value())
			{
				m_bounds = *bounds;
				mark_layout_changed();
			}
		}
	}
	else if (const auto bounds = m_canvas->bounding_box(); bounds.has_value())
	{
		ImGui::TextDisabled("auto: %d x %d at (%d, %d)", bounds->width, bounds->height,
		                    bounds->x, bounds->y);
	}

	ImGui::SeparatorText("generation");
	if (!m_patterns.ready())
	{
		ImGui::TextDisabled("mining tile patterns...");
		return;
	}

	if (ImGui::Button("re-roll seams"))
	{
		m_seam_salt++;
		mark_layout_changed();
	}
	ImGui::SetNextItemWidth(180.0f);
	if (ImGui::SliderInt("merge depth", &m_seam_margin, min_seam_margin_tiles,
	                     max_seam_margin_tiles, "%d tiles"))
	{
		mark_layout_changed();
	}

	ImGui::Text("%zu fill | %zu rect | %zu brush", m_fill_operations.size(),
	            m_rect_operations.size(), m_brush_blocks.size());
	if (!m_fill_operations.empty())
	{
		if (ImGui::SmallButton("clear fills")) { m_fill_operations.clear(); mark_layout_changed(); }
		ImGui::SameLine();
	}
	if (!m_rect_operations.empty())
	{
		if (ImGui::SmallButton("clear rects")) { m_rect_operations.clear(); mark_layout_changed(); }
		ImGui::SameLine();
	}
	if (!m_brush_blocks.empty())
	{
		if (ImGui::SmallButton("clear brush")) m_brush_blocks.clear();
		ImGui::SameLine();
	}
	ImGui::NewLine();
	if (!m_removed_teleports.empty())
	{
		if (ImGui::SmallButton(std::format("restore {} removed warp(s)##restore",
		                                   m_removed_teleports.size()).c_str()))
		{
			m_removed_teleports.clear();
		}
	}

	if (m_gen_running)
	{
		ImGui::TextColored(solving_color, "solving in background...");
	}
	else if (m_layout_dirty)
	{
		ImGui::TextDisabled("waiting for rest...");
	}

	// per-region report (the quality numbers)
	if (ImGui::BeginChild("##regions", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
	{
		for (const override_region& region : m_overrides.regions())
		{
			const char* kind = "seam";
			if (region.source == override_source::fill) kind = "fill";
			else if (region.source == override_source::rect_fill) kind = "rect";
			if (region.state == region_state::solved)
			{
				ImGui::TextColored(ok_color, "%s %s%s%s", kind, region.pair_a.c_str(),
				                   region.pair_a.empty() ? "" : "|", region.pair_b.c_str());
				ImGui::SameLine();
				ImGui::TextDisabled("%dx%d %ums novel %d quads %d path %s",
				                    region.zone.width, region.zone.height,
				                    region.solve_milliseconds, region.novel_pairs,
				                    region.novel_quads, region.connected ? "yes" : "NO");
				if (!region.failure_reason.empty())
				{
					ImGui::TextColored(fail_color, "  %s", region.failure_reason.c_str());
				}
			}
			else if (region.state == region_state::failed)
			{
				ImGui::TextColored(fail_color, "%s %s|%s: %s", kind, region.pair_a.c_str(),
				                   region.pair_b.c_str(), region.failure_reason.c_str());
			}
		}
	}
	ImGui::EndChild();
}

void app::draw_view_tab()
{
	ImGui::SeparatorText("overlays");
	ImGui::Checkbox("attributes", &m_view.show_attributes);
	ImGui::Checkbox("teleports", &m_view.show_teleports);
	ImGui::Checkbox("map borders", &m_view.show_placement_borders);
	ImGui::Checkbox("override highlight", &m_view.show_overrides);

	ImGui::SeparatorText("shortcuts");
	ImGui::TextDisabled("V / E / B / G / R    select tools");
	ImGui::TextDisabled("Esc                   back to Select");
	ImGui::TextDisabled("middle / right drag   pan");
	ImGui::TextDisabled("wheel                 zoom");
	ImGui::TextDisabled("arrows                nudge selected map");
	ImGui::TextDisabled("Del                   remove selected map");
	ImGui::TextDisabled("F                     frame all");
	ImGui::TextDisabled("T                     remove hovered warps");

	if (!m_session_message.empty())
	{
		ImGui::SeparatorText("last action");
		ImGui::TextWrapped("%s", m_session_message.c_str());
	}
}

void app::draw_teleport_tooltip()
{
	if (!m_view.show_teleports || m_hover.over == nullptr) return;
	if (ImGui::GetIO().WantCaptureMouse) return; // never through a panel

	constexpr int match_reach_tiles = 1;
	const std::string& hovered_map = m_hover.over->map.name;
	const auto within_reach = [](int a, int b) { return std::abs(a - b) <= match_reach_tiles; };

	std::vector<std::string> gate_lines;
	std::map<std::string, int> arrivals;
	for (const teleport_link& link : m_teleports.links)
	{
		if (is_teleport_removed(link)) continue;
		if (link.source_map == hovered_map && within_reach(link.source_x, m_hover.local_x) &&
		    within_reach(link.source_y, m_hover.local_y))
		{
			const bool placed = m_canvas->find(link.destination_map) != nullptr;
			std::string line = std::format("-> {} ({}, {}){}", link.destination_map,
			                               link.destination_x, link.destination_y,
			                               placed ? "" : "  [not placed]");
			if (std::ranges::find(gate_lines, line) == gate_lines.end())
			{
				gate_lines.push_back(std::move(line));
			}
		}
		if (link.destination_map == hovered_map && within_reach(link.destination_x, m_hover.local_x) &&
		    within_reach(link.destination_y, m_hover.local_y))
		{
			arrivals[link.source_map]++;
		}
	}
	if (gate_lines.empty() && arrivals.empty()) return;

	ImGui::BeginTooltip();
	for (const std::string& line : gate_lines)
	{
		ImGui::TextColored(ImVec4(0.4f, 1.0f, 1.0f, 1.0f), "%s", line.c_str());
	}
	for (const auto& [source_map, count] : arrivals)
	{
		ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.6f, 1.0f), "<- %s (%d gate%s)",
		                   source_map.c_str(), count, (count == 1) ? "" : "s");
	}
	ImGui::TextDisabled("T removes these warps");
	ImGui::EndTooltip();
}

void app::draw_status_bar(float height)
{
	const ImGuiIO& io = ImGui::GetIO();
	ImGui::SetNextWindowPos(ImVec2(0.0f, io.DisplaySize.y - height), ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, height), ImGuiCond_Always);
	constexpr ImGuiWindowFlags status_flags = dock_flags | ImGuiWindowFlags_NoScrollbar;
	if (!ImGui::Begin("##status", nullptr, status_flags))
	{
		ImGui::End();
		return;
	}

	const auto brushed = brush_tile_at(m_hover.world_tile_x, m_hover.world_tile_y);
	const auto override_view = m_overrides.at(m_hover.world_tile_x, m_hover.world_tile_y);
	if (brushed.has_value())
	{
		ImGui::Text("world (%d, %d)   |   BRUSH   |   floor %u   |   %s",
		            m_hover.world_tile_x, m_hover.world_tile_y,
		            static_cast<std::uint16_t>(brushed->first >> 16),
		            brushed->second ? "blocked" : "-");
	}
	else if (override_view.has_value())
	{
		const override_region& region = *override_view->region;
		const auto floor_id = static_cast<std::uint16_t>(
			region.display_keys[region.zone.index(m_hover.world_tile_x, m_hover.world_tile_y)] >> 16);
		ImGui::Text("world (%d, %d)   |   OVERRIDE %s %s%s%s   |   floor %u   |   %s",
		            m_hover.world_tile_x, m_hover.world_tile_y,
		            (region.source == override_source::fill) ? "fill"
		                : (region.source == override_source::rect_fill) ? "rect" : "seam",
		            region.pair_a.c_str(), region.pair_a.empty() ? "" : "|", region.pair_b.c_str(),
		            floor_id,
		            ((override_view->attributes & tile_attribute::blocked) != 0) ? "blocked" : "-");
	}
	else if (m_hover.over != nullptr)
	{
		const amd_map& map = m_hover.over->map;
		const std::size_t i = map.index(m_hover.local_x, m_hover.local_y);
		ImGui::Text("world (%d, %d)   |   %s (%d, %d)   |   floor %u:%u   |   %s",
		            m_hover.world_tile_x, m_hover.world_tile_y, map.name.c_str(),
		            m_hover.local_x, m_hover.local_y,
		            map.floor_id[i], map.floor_frame[i], attribute_text(map.attributes[i]));
	}
	else
	{
		ImGui::Text("world (%d, %d)", m_hover.world_tile_x, m_hover.world_tile_y);
	}
	ImGui::End();
}

} // namespace hb::tools::mapedit
