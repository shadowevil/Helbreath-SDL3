#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client
{
	class asset_archives;
	struct loaded_sprite;
} // namespace hb::client

// Map-object ambient life from data/object_animations.json (tiles.hba): which display ids are TREES, and the
// looping frame cycles keyed by display id (the wind trees, the campfire). One table, one draw path.
namespace hb::client::object_animations
{
	// Where an animation's frames live.
	enum class art_sheet : std::uint8_t
	{
		objects, // the object sheets: consecutive cells from the display id's own cell (or first_frame)
		trees,   // the tree's own folder sprites/trees/<display_id>: sheet 00 its wind frames, sheet 01 its stump
	};

	struct animation
	{
		std::uint16_t display_id = 0;
		art_sheet sheet = art_sheet::objects;
		std::optional<std::size_t> first_frame; // object sheets only; empty = the display id's own cell
		std::size_t tree_slot = 0;              // trees only: the wind sheet's slot in the tree sprite group
		int frame_count = 1;
		double fps = 1.0;
		double rate_spread = 0.0;            // each object's rate is within +-this share of fps
		double start_frames_per_phase = 0.0; // start offset in frames per unit of the tile phase
		bool follows_tree_sway = false;      // the Tree sway setting stills it
	};

	// Scrambles the tile phase into the rate jitter, so the rate and the start frame vary independently.
	inline constexpr double rate_seed = 2.71;

	// Parses the archive entry into the process-wide table. False (table emptied) when missing or malformed.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// Every wind tree's folder "<group>/<display_id>" decoded into one sheet list, slot = animation::tree_slot (wind)
	// and tree_slot + tree_stump_slot_offset (stump); a tree without stump art leaves its stump slot a gap.
	[[nodiscard]] std::vector<loaded_sprite> load_tree_sheets(const asset_archives& archives, std::string_view group);

	// The animation of a display id, or nullptr (a static object).
	[[nodiscard]] const animation* find(std::uint16_t display_id);

	// The tree sprite group's slots of a wind tree: its wind sheet, and its stump one slot after it.
	inline constexpr std::size_t tree_stump_slot_offset = 1;
	inline constexpr std::size_t tree_slots_per_tree = 2;

	// Whether a display id is a tree (fireflies, the tree shadow treatment).
	[[nodiscard]] bool is_tree(std::uint16_t display_id);

	// Every animation, in file order (the debug check walks it).
	[[nodiscard]] const std::vector<animation>& all();

	// The slowest sway-following animation's whole cycle: a Tree sway toggle has settled this long after.
	[[nodiscard]] double sway_settle_seconds();

	// One object's rate in frames per second, jittered from its tile phase.
	[[nodiscard]] double rate_of(const animation& anim, double phase);

	// The frame (0 .. count-1) a position (in frames) falls on.
	[[nodiscard]] int frame_at(const animation& anim, double position);
} // namespace hb::client::object_animations
