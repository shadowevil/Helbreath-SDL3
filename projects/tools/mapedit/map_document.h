#pragma once

#include "shared/game/map_file.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace hb::tools::mapedit
{

// The map being edited. Holds two copies of the loaded map: a pristine ORIGINAL (the eraser's
// revert target) and a WORKING copy that edits mutate. Saving serializes the working copy.
class map_document
{
public:
	// Loads <path> via the shared reader into both the original and working copies. Returns
	// false (and stays unloaded) on any read failure; the failure is logged.
	[[nodiscard]] bool load(const std::filesystem::path& path);

	[[nodiscard]] bool is_loaded() const { return m_loaded; }
	[[nodiscard]] bool is_dirty() const { return m_dirty; }
	void mark_clean() { m_dirty = false; }

	[[nodiscard]] const hb::shared::game::map_data& map() const { return m_working; }
	[[nodiscard]] const std::filesystem::path& path() const { return m_path; }
	[[nodiscard]] const std::string& internal_name() const { return m_working.internal_name; }
	[[nodiscard]] int width() const { return m_working.width; }
	[[nodiscard]] int height() const { return m_working.height; }

	[[nodiscard]] bool in_bounds(int x, int y) const { return m_loaded && m_working.in_bounds(x, y); }
	[[nodiscard]] std::uint16_t tile_at(int x, int y) const;
	[[nodiscard]] std::uint8_t attribute_at(int x, int y) const;
	[[nodiscard]] std::uint16_t original_tile_at(int x, int y) const;

	// Brush: stamp a tile id. Dropper reads tile_at; eraser uses revert_tile.
	void set_tile(int x, int y, std::uint16_t tile_id);
	// Eraser: restore the original map's tile at this cell.
	void revert_tile(int x, int y);
	// Replace the whole attribute byte (used by the right-click context menu).
	void set_attribute(int x, int y, std::uint8_t attribute);
	// Toggle a single attribute bit (used by the blocker tool).
	void toggle_attribute_bit(int x, int y, std::uint8_t bit);
	// Force a bit on/off (drag-painting walls with the blocker tool).
	void set_attribute_bit(int x, int y, std::uint8_t bit, bool on);

	// Undo grouping: bracket a logical action (e.g. a whole brush/clone/blocker stroke) with
	// begin_edit()/commit_edit() so it undoes as one step. Mutations made outside a bracket are
	// recorded as their own one-step action automatically.
	void begin_edit();
	void commit_edit();

	[[nodiscard]] bool can_undo() const { return !m_undo.empty(); }
	[[nodiscard]] bool can_redo() const { return !m_redo.empty(); }
	void undo();
	void redo();

private:
	struct cell_snapshot
	{
		std::uint16_t tile = 0;
		std::uint8_t attribute = 0;
	};
	struct cell_change
	{
		std::size_t index = 0;
		cell_snapshot before;
		cell_snapshot after;
	};
	struct edit_action
	{
		std::vector<cell_change> changes;
	};

	// Captures a cell's pre-change values once per action, before it is mutated.
	void record_before(std::size_t index);
	void apply_action(const edit_action& action, bool use_after);

	hb::shared::game::map_data m_original;
	hb::shared::game::map_data m_working;
	std::filesystem::path m_path;
	bool m_loaded = false;
	bool m_dirty = false;

	bool m_recording = false;
	std::map<std::size_t, cell_snapshot> m_pending; // before-values for the action in progress
	std::vector<edit_action> m_undo;
	std::vector<edit_action> m_redo;
};

} // namespace hb::tools::mapedit
