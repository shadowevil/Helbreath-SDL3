#include "map_document.h"

#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <exception>
#include <fstream>
#include <limits>
#include <utility>

namespace hb::tools::mapedit
{

namespace
{

constexpr std::size_t max_history = 256;

bool same_cell(const layer_cell& a, const layer_cell& b)
{
	return a.has_tile == b.has_tile && a.tile == b.tile && a.has_attribute == b.has_attribute &&
	       a.attribute == b.attribute;
}

} // namespace

bool map_document::load(const std::filesystem::path& map_path)
{
	try
	{
		m_background = hb::shared::game::load_map(map_path);
		m_path = map_path;
		m_loaded = true;
		m_dirty = false;
		reset_layers_to_default();
		m_recording = false;
		m_pending.clear();
		m_undo.clear();
		m_redo.clear();
		log::info("opened map {} ({}x{}) from {}", m_background.internal_name, m_background.width,
		          m_background.height, map_path.filename().string());
		return true;
	}
	catch (const std::exception& error)
	{
		log::error("failed to open map {}: {}", map_path.string(), error.what());
		return false;
	}
}

void map_document::reset_layers_to_default()
{
	m_layers.clear();
	map_layer base;
	base.name = "Layer 1";
	m_layers.push_back(std::move(base));
	m_active = 0;
}

std::uint16_t map_document::tile_at(int x, int y) const
{
	if (!in_bounds(x, y)) return hb::shared::game::tile_registry::none;
	const std::size_t i = index(x, y);
	for (auto layer = m_layers.rbegin(); layer != m_layers.rend(); ++layer)
	{
		if (!layer->visible) continue;
		const auto cell = layer->cells.find(i);
		if (cell != layer->cells.end() && cell->second.has_tile) return cell->second.tile;
	}
	return m_background.tile_id[i];
}

std::uint8_t map_document::attribute_at(int x, int y) const
{
	if (!in_bounds(x, y)) return hb::shared::game::map_flags::none;
	const std::size_t i = index(x, y);
	for (auto layer = m_layers.rbegin(); layer != m_layers.rend(); ++layer)
	{
		if (!layer->visible) continue;
		const auto cell = layer->cells.find(i);
		if (cell != layer->cells.end() && cell->second.has_attribute) return cell->second.attribute;
	}
	return m_background.attributes[i];
}

std::uint16_t map_document::background_tile_at(int x, int y) const
{
	if (!in_bounds(x, y)) return hb::shared::game::tile_registry::none;
	return m_background.tile_id[index(x, y)];
}

bool map_document::active_editable() const
{
	return m_loaded && m_active < m_layers.size() && !m_layers[m_active].locked;
}

map_document::layer_cell_state map_document::cell_state_of(std::size_t layer, std::size_t cell) const
{
	const auto& cells = m_layers[layer].cells;
	const auto found = cells.find(cell);
	if (found == cells.end()) return layer_cell_state{false, layer_cell{}};
	return layer_cell_state{true, found->second};
}

void map_document::record_before(std::size_t cell)
{
	if (!m_recording) return;
	m_pending.try_emplace(cell, cell_state_of(m_recording_layer, cell));
}

void map_document::write_active_cell(std::size_t cell, const layer_cell& value)
{
	auto& cells = m_layers[m_active].cells;
	if (value.empty()) cells.erase(cell);
	else cells[cell] = value;
}

void map_document::begin_edit()
{
	if (m_recording) commit_edit();
	m_recording = true;
	m_recording_layer = m_active;
	m_pending.clear();
}

void map_document::commit_edit()
{
	if (!m_recording) return;
	m_recording = false;

	edit_action action;
	for (const auto& [cell, before] : m_pending)
	{
		const layer_cell_state after = cell_state_of(m_recording_layer, cell);
		const bool changed = before.present != after.present ||
		                     (after.present && !same_cell(before.value, after.value));
		if (changed) action.changes.push_back(cell_change{m_recording_layer, cell, before, after});
	}
	m_pending.clear();
	if (action.changes.empty()) return;

	m_redo.clear();
	m_undo.push_back(std::move(action));
	if (m_undo.size() > max_history) m_undo.erase(m_undo.begin());
}

void map_document::apply_action(const edit_action& action, bool use_after)
{
	for (const cell_change& change : action.changes)
	{
		const layer_cell_state& state = use_after ? change.after : change.before;
		auto& cells = m_layers[change.layer].cells;
		if (state.present) cells[change.index] = state.value;
		else cells.erase(change.index);
	}
	m_dirty = true;
}

void map_document::undo()
{
	if (m_undo.empty()) return;
	edit_action action = std::move(m_undo.back());
	m_undo.pop_back();
	apply_action(action, false);
	m_redo.push_back(std::move(action));
}

void map_document::redo()
{
	if (m_redo.empty()) return;
	edit_action action = std::move(m_redo.back());
	m_redo.pop_back();
	apply_action(action, true);
	m_undo.push_back(std::move(action));
}

void map_document::paint_tile(int x, int y, std::uint16_t tile)
{
	if (!in_bounds(x, y) || !active_editable()) return;
	const std::size_t i = index(x, y);
	auto& cells = m_layers[m_active].cells;
	const auto found = cells.find(i);
	layer_cell next = found != cells.end() ? found->second : layer_cell{};
	if (next.has_tile && next.tile == tile) return;
	next.has_tile = true;
	next.tile = tile;

	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	write_active_cell(i, next);
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::erase_cell(int x, int y)
{
	if (!in_bounds(x, y) || !active_editable()) return;
	const std::size_t i = index(x, y);
	if (!m_layers[m_active].cells.contains(i)) return; // nothing on the active layer here

	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	write_active_cell(i, layer_cell{}); // empty -> removes the override
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::set_attribute_bit(int x, int y, std::uint8_t bit, bool on)
{
	if (!in_bounds(x, y) || !active_editable()) return;
	const std::size_t i = index(x, y);
	const std::uint8_t base = attribute_at(x, y);
	const std::uint8_t updated = on ? static_cast<std::uint8_t>(base | bit)
	                                : static_cast<std::uint8_t>(base & ~bit);

	auto& cells = m_layers[m_active].cells;
	const auto found = cells.find(i);
	layer_cell next = found != cells.end() ? found->second : layer_cell{};
	if (next.has_attribute && next.attribute == updated) return;
	if (!next.has_attribute && updated == base) return; // no visible change to capture
	next.has_attribute = true;
	next.attribute = updated;

	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	write_active_cell(i, next);
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::toggle_attribute_bit(int x, int y, std::uint8_t bit)
{
	if (!in_bounds(x, y) || !active_editable()) return;
	const std::size_t i = index(x, y);
	const std::uint8_t updated = static_cast<std::uint8_t>(attribute_at(x, y) ^ bit);

	auto& cells = m_layers[m_active].cells;
	const auto found = cells.find(i);
	layer_cell next = found != cells.end() ? found->second : layer_cell{};
	next.has_attribute = true;
	next.attribute = updated;

	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	write_active_cell(i, next);
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::stamp_pattern(int anchor_x, int anchor_y, const tile_pattern& pattern)
{
	if (!active_editable() || !pattern.valid()) return;

	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	for (const pattern_cell& source : pattern.cells)
	{
		const int x = anchor_x + source.dx;
		const int y = anchor_y + source.dy;
		if (!in_bounds(x, y)) continue;
		const std::size_t i = index(x, y);
		auto& cells = m_layers[m_active].cells;
		const auto found = cells.find(i);
		layer_cell next = found != cells.end() ? found->second : layer_cell{};
		bool changed = false;
		if (source.has_tile && !(next.has_tile && next.tile == source.tile))
		{
			next.has_tile = true;
			next.tile = source.tile;
			changed = true;
		}
		if (source.has_attribute && !(next.has_attribute && next.attribute == source.attribute))
		{
			next.has_attribute = true;
			next.attribute = source.attribute;
			changed = true;
		}
		if (changed)
		{
			record_before(i);
			write_active_cell(i, next);
			m_dirty = true;
		}
	}
	if (standalone) commit_edit();
}

void map_document::set_active_layer(std::size_t index)
{
	if (index < m_layers.size()) m_active = index;
}

void map_document::set_layer_visible(std::size_t index, bool visible)
{
	if (index < m_layers.size()) m_layers[index].visible = visible;
}

void map_document::set_layer_locked(std::size_t index, bool locked)
{
	if (index < m_layers.size()) m_layers[index].locked = locked;
}

void map_document::rename_layer(std::size_t index, const std::string& name)
{
	if (index < m_layers.size() && !name.empty()) m_layers[index].name = name;
}

void map_document::add_layer()
{
	map_layer layer;
	layer.name = "Layer " + std::to_string(m_layers.size() + 1);
	m_layers.push_back(std::move(layer)); // on top; indices below are unchanged
	m_active = m_layers.size() - 1;
	m_dirty = true;
}

void map_document::remove_layer(std::size_t index)
{
	if (m_layers.size() <= 1 || index >= m_layers.size()) return; // keep at least one layer
	m_layers.erase(m_layers.begin() + static_cast<std::ptrdiff_t>(index));
	if (m_active >= m_layers.size()) m_active = m_layers.size() - 1;
	// Layer indices shifted; saved undo actions reference indices, so drop history.
	m_undo.clear();
	m_redo.clear();
	m_dirty = true;
}

void map_document::move_layer(std::size_t index, bool up)
{
	// "up" means toward the top of the stack (later in the vector = drawn on top).
	if (index >= m_layers.size()) return;
	const std::size_t other = up ? index + 1 : index - 1;
	if (up && index + 1 >= m_layers.size()) return;
	if (!up && index == 0) return;
	std::swap(m_layers[index], m_layers[other]);
	if (m_active == index) m_active = other;
	else if (m_active == other) m_active = index;
	m_undo.clear();
	m_redo.clear();
	m_dirty = true;
}

tile_pattern map_document::capture_pattern(const std::vector<std::size_t>& cell_indices,
                                           const std::string& name) const
{
	tile_pattern pattern;
	pattern.name = name;
	if (cell_indices.empty() || width() <= 0) return pattern;

	int min_x = std::numeric_limits<int>::max();
	int min_y = std::numeric_limits<int>::max();
	int max_x = std::numeric_limits<int>::min();
	int max_y = std::numeric_limits<int>::min();
	for (const std::size_t cell : cell_indices)
	{
		const int x = static_cast<int>(cell % static_cast<std::size_t>(width()));
		const int y = static_cast<int>(cell / static_cast<std::size_t>(width()));
		min_x = std::min(min_x, x);
		min_y = std::min(min_y, y);
		max_x = std::max(max_x, x);
		max_y = std::max(max_y, y);
	}
	pattern.width = max_x - min_x + 1;
	pattern.height = max_y - min_y + 1;

	for (const std::size_t cell : cell_indices)
	{
		const int x = static_cast<int>(cell % static_cast<std::size_t>(width()));
		const int y = static_cast<int>(cell / static_cast<std::size_t>(width()));
		pattern_cell pc;
		pc.dx = x - min_x;
		pc.dy = y - min_y;
		pc.has_tile = true;
		pc.tile = tile_at(x, y);
		pc.has_attribute = true;
		pc.attribute = attribute_at(x, y);
		pattern.cells.push_back(pc);
	}
	return pattern;
}

hb::shared::game::map_data map_document::flatten() const
{
	hb::shared::game::map_data out = m_background;
	for (int y = 0; y < height(); ++y)
	{
		for (int x = 0; x < width(); ++x)
		{
			const std::size_t i = index(x, y);
			out.tile_id[i] = tile_at(x, y);
			out.attributes[i] = attribute_at(x, y);
		}
	}
	return out;
}

void map_document::load_layers(const std::filesystem::path& sidecar_path)
{
	m_recording = false;
	m_pending.clear();
	m_undo.clear();
	m_redo.clear();

	if (!std::filesystem::exists(sidecar_path))
	{
		reset_layers_to_default();
		return;
	}

	try
	{
		std::ifstream file(sidecar_path);
		const nlohmann::json doc = nlohmann::json::parse(file);
		std::vector<map_layer> loaded;
		for (const auto& entry : doc.at("layers"))
		{
			map_layer layer;
			layer.name = entry.value("name", std::string("Layer"));
			layer.visible = entry.value("visible", true);
			layer.locked = entry.value("locked", false);
			for (const auto& cell : entry.at("cells"))
			{
				const int x = cell.at("x").get<int>();
				const int y = cell.at("y").get<int>();
				if (x < 0 || y < 0 || x >= width() || y >= height()) continue;
				layer_cell value;
				value.has_tile = cell.value("has_tile", false);
				value.tile = cell.value("tile", std::uint16_t{0});
				value.has_attribute = cell.value("has_attribute", false);
				value.attribute = cell.value("attribute", std::uint8_t{0});
				if (!value.empty()) layer.cells[index(x, y)] = value;
			}
			loaded.push_back(std::move(layer));
		}
		if (loaded.empty())
		{
			reset_layers_to_default();
			return;
		}
		m_layers = std::move(loaded);
		const std::size_t active = doc.value("active", std::size_t{0});
		m_active = std::min(active, m_layers.size() - 1);
		log::info("loaded {} layer(s) for {} from {}", m_layers.size(), internal_name(),
		          sidecar_path.filename().string());
	}
	catch (const std::exception& error)
	{
		log::warning("could not read layer sidecar {}: {}", sidecar_path.string(), error.what());
		reset_layers_to_default();
	}
}

void map_document::save_layers(const std::filesystem::path& sidecar_path) const
{
	try
	{
		nlohmann::ordered_json doc;
		doc["version"] = 1;
		doc["map"] = internal_name();
		doc["active"] = m_active;

		nlohmann::ordered_json layers = nlohmann::ordered_json::array();
		for (const map_layer& layer : m_layers)
		{
			nlohmann::ordered_json entry;
			entry["name"] = layer.name;
			entry["visible"] = layer.visible;
			entry["locked"] = layer.locked;
			nlohmann::ordered_json cells = nlohmann::ordered_json::array();
			for (const auto& [cell, value] : layer.cells)
			{
				const int x = static_cast<int>(cell % static_cast<std::size_t>(width()));
				const int y = static_cast<int>(cell / static_cast<std::size_t>(width()));
				cells.push_back({{"x", x},
				                 {"y", y},
				                 {"has_tile", value.has_tile},
				                 {"tile", value.tile},
				                 {"has_attribute", value.has_attribute},
				                 {"attribute", value.attribute}});
			}
			entry["cells"] = std::move(cells);
			layers.push_back(std::move(entry));
		}
		doc["layers"] = std::move(layers);

		if (sidecar_path.has_parent_path())
		{
			std::filesystem::create_directories(sidecar_path.parent_path());
		}
		std::ofstream file(sidecar_path, std::ios::trunc);
		file << doc.dump(2) << '\n';
	}
	catch (const std::exception& error)
	{
		log::error("could not write layer sidecar {}: {}", sidecar_path.string(), error.what());
	}
}

} // namespace hb::tools::mapedit
