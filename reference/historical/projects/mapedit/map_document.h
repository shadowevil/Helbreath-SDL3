#pragma once

#include "layers.h"

#include "shared/game/map_file.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace hb::tools::mapedit
{

// The map being edited as a LOCKED BACKGROUND (the loaded .map) plus a stack of editable
// overlay LAYERS. Every tool writes to the active layer; the background is never mutated. What
// the editor shows (and what tile_at/attribute_at return) is the top-down composite of the
// visible layers over the background. Saving writes only the layer sidecar; Flatten composites
// the visible layers down into a single-plane map_data the game can read.
class map_document
{
public:
	// Loads the background map. Returns false (stays unloaded) on failure. Call load_layers()
	// afterwards to restore the editor sidecar (or seed a single empty layer).
	[[nodiscard]] bool load(const std::filesystem::path& map_path);

	[[nodiscard]] bool is_loaded() const { return m_loaded; }
	[[nodiscard]] bool is_dirty() const { return m_dirty; }
	void mark_clean() { m_dirty = false; }

	[[nodiscard]] const std::filesystem::path& path() const { return m_path; }
	[[nodiscard]] const std::string& internal_name() const { return m_background.internal_name; }
	[[nodiscard]] int width() const { return m_background.width; }
	[[nodiscard]] int height() const { return m_background.height; }
	[[nodiscard]] bool in_bounds(int x, int y) const { return m_loaded && m_background.in_bounds(x, y); }

	// Composited (visible layers over background) reads - what the canvas and tools see.
	[[nodiscard]] std::uint16_t tile_at(int x, int y) const;
	[[nodiscard]] std::uint8_t attribute_at(int x, int y) const;
	[[nodiscard]] std::uint16_t background_tile_at(int x, int y) const;

	// Undo grouping (covers cell edits on the active layer).
	void begin_edit();
	void commit_edit();
	[[nodiscard]] bool can_undo() const { return !m_undo.empty(); }
	[[nodiscard]] bool can_redo() const { return !m_redo.empty(); }
	void undo();
	void redo();

	// Edits - all target the active layer (no-ops if it is locked).
	void paint_tile(int x, int y, std::uint16_t tile);              // brush
	void erase_cell(int x, int y);                                  // eraser (clear override)
	void set_attribute_bit(int x, int y, std::uint8_t bit, bool on);// blocker / context menu
	void toggle_attribute_bit(int x, int y, std::uint8_t bit);
	void stamp_pattern(int anchor_x, int anchor_y, const tile_pattern& pattern);

	// Layer management (structural ops are explicit and not part of undo history).
	[[nodiscard]] std::size_t layer_count() const { return m_layers.size(); }
	[[nodiscard]] std::size_t active_layer() const { return m_active; }
	void set_active_layer(std::size_t index);
	[[nodiscard]] const map_layer& layer(std::size_t index) const { return m_layers[index]; }
	void set_layer_visible(std::size_t index, bool visible);
	void set_layer_locked(std::size_t index, bool locked);
	void rename_layer(std::size_t index, const std::string& name);
	void add_layer();
	void remove_layer(std::size_t index);
	void move_layer(std::size_t index, bool up);

	// Builds a pattern from a set of background cell indices, copying the composited tile and
	// attributes at each cell, offset from the selection's top-left.
	[[nodiscard]] tile_pattern capture_pattern(const std::vector<std::size_t>& cell_indices,
	                                            const std::string& name) const;

	// Composites visible layers over the background into a single-plane map (for Flatten).
	[[nodiscard]] hb::shared::game::map_data flatten() const;

	// Editor-side layer sidecar (replaces the layers; seeds one empty layer when absent).
	void load_layers(const std::filesystem::path& sidecar_path);
	void save_layers(const std::filesystem::path& sidecar_path) const;

private:
	struct layer_cell_state
	{
		bool present = false;
		layer_cell value;
	};
	struct cell_change
	{
		std::size_t layer = 0;
		std::size_t index = 0;
		layer_cell_state before;
		layer_cell_state after;
	};
	struct edit_action
	{
		std::vector<cell_change> changes;
	};

	[[nodiscard]] std::size_t index(int x, int y) const { return m_background.index(x, y); }
	[[nodiscard]] bool active_editable() const;
	[[nodiscard]] layer_cell_state cell_state_of(std::size_t layer, std::size_t cell) const;
	void record_before(std::size_t cell);
	void write_active_cell(std::size_t cell, const layer_cell& value); // value.empty() erases
	void apply_action(const edit_action& action, bool use_after);
	void reset_layers_to_default();

	hb::shared::game::map_data m_background;
	std::vector<map_layer> m_layers;
	std::size_t m_active = 0;
	std::filesystem::path m_path;
	bool m_loaded = false;
	bool m_dirty = false;

	bool m_recording = false;
	std::size_t m_recording_layer = 0;
	std::map<std::size_t, layer_cell_state> m_pending;
	std::vector<edit_action> m_undo;
	std::vector<edit_action> m_redo;
};

} // namespace hb::tools::mapedit
