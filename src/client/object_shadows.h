#pragma once

#include "shadow.h"

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Per-object shadow data from data/object_shadows.json (tiles.hba), keyed by display id: which map objects cast a
// ground shadow, and the knobs that shape how that shadow answers the global sun. An unlisted id casts none.
namespace hb::client::object_shadows
{
	// The neutral knob values: an entry with none set draws exactly the auto-baked shadow.
	inline constexpr float neutral_length = 1.0f;   // 1 = the light's own reach
	inline constexpr float neutral_squash = 1.0f;   // 1 = the light's own foreshorten
	inline constexpr float neutral_strength = 1.0f; // 1 = the light's own opacity
	inline constexpr int neutral_offset = 0;        // px the shadow anchor moves

	// The knob ceilings. Past them a value is a typo, not a look: a light already reins its stretch in at
	// light_source::max_stretch, so 4x its reach is a streak across the screen, and a 4x vertical squash the
	// same; draw() clamps opacity to 1, so a strength above it would silently do nothing; an offset past 8
	// tiles (256 px) leaves the shadow nowhere near the object that casts it.
	inline constexpr float max_length = 4.0f;
	inline constexpr float max_squash = 4.0f;
	inline constexpr float max_strength = 1.0f;
	inline constexpr int max_offset = 256;

	struct caster
	{
		bool casts = true;              // false lets the local overlay remove a shadow the archive lists
		std::optional<int> contact_row; // frame row of the ground line; empty = auto-detected
		std::optional<int> crop_top;    // frame rows above this leave the silhouette; empty = none
		int offset_x = neutral_offset;
		int offset_y = neutral_offset;
		float length = neutral_length;     // scales the whole projection
		float squash = neutral_squash;     // scales the projection's vertical part
		float strength = neutral_strength; // multiplies the light's shadow strength
	};

	// Parses the archive entry into the process-wide table (and, in testing builds, lays the local overlay on top).
	// False (table emptied, so nothing casts) when missing or malformed.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// The entry of a display id, or nullptr when it is unlisted. An entry may still have casts == false.
	[[nodiscard]] const caster* find(std::uint16_t display_id);

	// Whether a display id casts a ground shadow: listed, and not switched off.
	[[nodiscard]] bool casts(std::uint16_t display_id);

	// The light's projection reshaped by an entry: length scales it, squash its vertical part, strength its opacity.
	// The direction stays the light's own - the sun is global.
	[[nodiscard]] shadow_projection shaped(const caster& entry, const shadow_projection& light);

	// The knobs that change an entry's baked band.
	[[nodiscard]] shadow_bake_knobs bake_knobs_of(const caster& entry);

#ifdef DEF_CLAUDE_TESTING
	// The authoring overlay (data/object_shadows.local.json beside the client): its entries replace the archive's
	// per id. Set before load(); a missing file is no overlay.
	void set_local_overlay_path(std::filesystem::path path);

	// Re-reads the overlay from disk over the archive table already loaded, for the shadow editor. False (the
	// table keeps the archive entries alone) when the overlay is malformed.
	bool reload();

	// The shadow editor's live preview (HB-0680): puts `entry` in the merged table for a display id, bumps
	// revision(), and remembers the id as edited this session. Nothing touches the disk.
	void set_session_edit(std::uint16_t display_id, const caster& entry);

	// The ids edited since the last load, reload or save, ascending.
	[[nodiscard]] std::vector<std::uint16_t> session_edited_ids();

	// Writes the overlay file: every entry it already held plus this session's edits, each with its full knob set.
	// Then reloads, so the table is what the file says. False (error filled) when the file cannot be written.
	bool save_local_overlay(std::string& error);

	// Bumped by every load and reload, so a consumer drops what it derived from the old table.
	[[nodiscard]] std::uint64_t revision();
#endif
} // namespace hb::client::object_shadows
