#include "map_document.h"

#include "shared/game/tile_registry.h"
#include "shared/util/log.h"

#include <exception>

namespace hb::tools::mapedit
{

bool map_document::load(const std::filesystem::path& path)
{
	try
	{
		hb::shared::game::map_data loaded = hb::shared::game::load_map(path);
		m_original = loaded;
		m_working = std::move(loaded);
		m_path = path;
		m_loaded = true;
		m_dirty = false;
		m_recording = false;
		m_pending.clear();
		m_undo.clear();
		m_redo.clear();
		log::info("opened map {} ({}x{}) from {}", m_working.internal_name, m_working.width,
		          m_working.height, path.filename().string());
		return true;
	}
	catch (const std::exception& error)
	{
		log::error("failed to open map {}: {}", path.string(), error.what());
		return false;
	}
}

std::uint16_t map_document::tile_at(int x, int y) const
{
	if (!in_bounds(x, y)) return hb::shared::game::tile_registry::none;
	return m_working.tile_id[m_working.index(x, y)];
}

std::uint8_t map_document::attribute_at(int x, int y) const
{
	if (!in_bounds(x, y)) return hb::shared::game::map_flags::none;
	return m_working.attributes[m_working.index(x, y)];
}

std::uint16_t map_document::original_tile_at(int x, int y) const
{
	if (!in_bounds(x, y)) return hb::shared::game::tile_registry::none;
	return m_original.tile_id[m_original.index(x, y)];
}

void map_document::set_tile(int x, int y, std::uint16_t tile_id)
{
	if (!in_bounds(x, y)) return;
	const std::size_t i = m_working.index(x, y);
	if (m_working.tile_id[i] == tile_id) return;
	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	m_working.tile_id[i] = tile_id;
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::revert_tile(int x, int y)
{
	if (!in_bounds(x, y)) return;
	const std::size_t i = m_working.index(x, y);
	if (m_working.tile_id[i] == m_original.tile_id[i]) return;
	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	m_working.tile_id[i] = m_original.tile_id[i];
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::set_attribute(int x, int y, std::uint8_t attribute)
{
	if (!in_bounds(x, y)) return;
	const std::size_t i = m_working.index(x, y);
	if (m_working.attributes[i] == attribute) return;
	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	m_working.attributes[i] = attribute;
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::toggle_attribute_bit(int x, int y, std::uint8_t bit)
{
	if (!in_bounds(x, y)) return;
	const std::size_t i = m_working.index(x, y);
	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	m_working.attributes[i] = static_cast<std::uint8_t>(m_working.attributes[i] ^ bit);
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::set_attribute_bit(int x, int y, std::uint8_t bit, bool on)
{
	if (!in_bounds(x, y)) return;
	const std::size_t i = m_working.index(x, y);
	const std::uint8_t updated = on ? static_cast<std::uint8_t>(m_working.attributes[i] | bit)
	                                : static_cast<std::uint8_t>(m_working.attributes[i] & ~bit);
	if (updated == m_working.attributes[i]) return;
	const bool standalone = !m_recording;
	if (standalone) begin_edit();
	record_before(i);
	m_working.attributes[i] = updated;
	m_dirty = true;
	if (standalone) commit_edit();
}

void map_document::record_before(std::size_t index)
{
	if (!m_recording) return;
	m_pending.try_emplace(index, cell_snapshot{m_working.tile_id[index], m_working.attributes[index]});
}

void map_document::begin_edit()
{
	if (m_recording) commit_edit(); // close any stray open action first
	m_recording = true;
	m_pending.clear();
}

void map_document::commit_edit()
{
	if (!m_recording) return;
	m_recording = false;

	edit_action action;
	for (const auto& [index, before] : m_pending)
	{
		const cell_snapshot after{m_working.tile_id[index], m_working.attributes[index]};
		if (after.tile != before.tile || after.attribute != before.attribute)
		{
			action.changes.push_back(cell_change{index, before, after});
		}
	}
	m_pending.clear();
	if (action.changes.empty()) return; // a no-op stroke (e.g. the dropper) adds no history

	m_redo.clear(); // a fresh edit invalidates the redo branch
	m_undo.push_back(std::move(action));
	constexpr std::size_t max_history = 256;
	if (m_undo.size() > max_history) m_undo.erase(m_undo.begin());
}

void map_document::apply_action(const edit_action& action, bool use_after)
{
	for (const cell_change& change : action.changes)
	{
		const cell_snapshot& value = use_after ? change.after : change.before;
		m_working.tile_id[change.index] = value.tile;
		m_working.attributes[change.index] = value.attribute;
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

} // namespace hb::tools::mapedit
