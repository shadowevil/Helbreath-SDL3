#pragma once

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

// HB-0803: which draw layer each map object's art takes, from data/object_draw_layers.json (tiles.hba), keyed by
// display id. A ground object (a flat pad) draws straight after the ground and the grass tint, under every character,
// object and effect, never depth-sorted; it casts no shadow and marks the depth stamp so no grass blade draws over it.
// An unlisted id is depth-sorted with the other sprites, as before. Drawing only: blocking stays the server footprint.
namespace hb::client::object_draw_layers
{
	enum class draw_layer : std::uint8_t
	{
		sorted, // depth-sorted with the characters and the other objects (the default)
		ground, // in the ground pass, under everything that stands
	};

	// the authored names of the layers in the file
	inline constexpr std::string_view sorted_name = "sorted";
	inline constexpr std::string_view ground_name = "ground";

	// Parses the archive entry into the process-wide table (and, in testing builds, lays the local overlay on top).
	// False (table emptied, so every object sorts) when missing or malformed.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// The layer a display id draws in; unlisted = sorted.
	[[nodiscard]] draw_layer layer_of(std::uint16_t display_id);
	[[nodiscard]] bool is_ground(std::uint16_t display_id);

#ifdef DEF_CLAUDE_TESTING
	// The Object Editor's overlay (dev/object_draw_layers.local.json beside the client): its entries replace the
	// archive's per id. Set before load(); a missing file is no overlay.
	inline constexpr std::string_view local_file = "object_draw_layers.local.json";
	void set_local_overlay_path(std::filesystem::path path);

	// The editor's toggle: puts `layer` in the live table for a display id and writes the overlay at once (an id set
	// back to the archive's layer leaves the file). False (error filled, the live table unchanged) when the overlay
	// cannot be written, or did not load (a save would destroy what it holds).
	[[nodiscard]] bool set_and_save(std::uint16_t display_id, draw_layer layer, std::string& error);

	// Whether the overlay file sets this display id (the editor shows it as an unmerged edit).
	[[nodiscard]] bool overlay_sets(std::uint16_t display_id);
#endif
} // namespace hb::client::object_draw_layers
