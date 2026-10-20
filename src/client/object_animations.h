#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Map-object ambient life from data/object_animations.json (tiles.hba): which display ids are TREES, and the
// looping frame cycles keyed by display id (the wind trees, the campfire). One table, one draw path.
namespace hb::client::object_animations
{
	// Where an animation's frames live.
	enum class art_sheet : std::uint8_t
	{
		objects, // the object sheets: consecutive cells from the display id's own cell (or first_frame)
		trees,   // sprites/trees/00 (the authored wind frames)
	};

	struct animation
	{
		std::uint16_t display_id = 0;
		art_sheet sheet = art_sheet::objects;
		std::optional<std::size_t> first_frame; // empty on the object sheets = the display id's own cell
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

	// The animation of a display id, or nullptr (a static object).
	[[nodiscard]] const animation* find(std::uint16_t display_id);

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
