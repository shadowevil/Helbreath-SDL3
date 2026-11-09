#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)
#include "frame_manifest.h" // name -> frame index, read once at load
#include "screen.h"       // screen_context (fonts, content cache) + renderer/rect
#include "sprite_collection.h"
#include "tooltip_style.h" // scope - the tooltip draws at the UI scale (HB-0872)

#include "shared/net/protocol.h" // active_status_entry - the live per-status wire record
#include "shared/util/units.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The status icon sheet (`sprites/status_icons/00`): a backing plate plus a centred symbol per status. Frames
// are found by NAME through data/frames/status_icons_00.json; each status row's `icon_frame_name` picks its symbol
// (HB-0542), and a NULL name draws the plate alone.
namespace hb::client::status_icons
{
	// the manifest entry and the frame name of the plate every occupied slot draws first
	inline constexpr std::string_view manifest_entry = "data/frames/status_icons_00.json";
	inline constexpr std::string_view backing_name = "backing";

	// The icon's logical height and the bake density that recovers it (each frame reports 21x28), so the row's
	// geometry is derived from the frames. 91x120 is the measured max draw size to 1440p (see decisions/art-derivations.md).
	inline constexpr int icon_base_logical_height = 24; // the height the row shipped at
	inline constexpr int icon_growth_percent = 115;     // the user's +15% (2026-09-07)
	inline constexpr int percent_whole = 100; // the divisor icon_growth_percent is a percentage OF
	inline constexpr int icon_logical_height =
		(icon_base_logical_height * icon_growth_percent + percent_whole / 2) / percent_whole; // 27.6 -> 28
	inline constexpr int icon_cell_height = 120; // the baked cell, 9% of the 1012x1332 source art
	inline constexpr int icon_cell_width = 91;   // the same cell's width, holding the authored 253:333 shape
	inline constexpr float bake_density =
		static_cast<float>(icon_cell_height) / static_cast<float>(icon_logical_height);
	// the plate's corner arc, alpha-scanned off the baked art, so the countdown pie never paints its corners
	inline constexpr float plate_corner_radius_px = 25.4f;
	inline constexpr float plate_corner_radius_fraction =
		plate_corner_radius_px / static_cast<float>(icon_cell_width);
}

namespace hb::client
{

	// The status icon row above the action bar: positives pack from the bar's left edge, negatives from its
	// right, half the bar each, wrapping upward. Countdowns are wall-clock deadlines (see decisions/status-display.md).
	class status_icon_bar
	{
	public:
		explicit status_icon_bar(screen_context& context);

		// One laid-out icon. entry.remaining_ms is the last packet's snapshot; the time fields are the live clock.
		struct slot
		{
			hb::shared::net::active_status_entry entry{};
			std::size_t symbol_frame = 0;
			bool has_symbol = false; // false = the row names no icon (or an unknown one); the plate draws alone
			bool positive = false;   // which side it landed on (the cache row's own column)
			rect area{};             // HUD-LOCAL, before the action-bar scale
			std::chrono::steady_clock::time_point expires_at{}; // the clock, seeded from the packet's receipt time
			double remaining_seconds = 0.0; // a cached read of expires_at as of the last update(), not an accumulator
			// the pie's denominator: the largest remaining time this instance was seen with; 0 = no duration, no pie
			double ceiling_seconds = 0.0;
		};

		// maps a HUD-local rect on screen; the owner binds its hud_scale_rect, so this never knows the bar's scale
		using hud_mapper = std::function<rect(const rect&)>;

		// false (logged) when the sheet is absent: the row then draws nothing rather than failing the screen
		[[nodiscard]] bool load();

		// Rebuilds the row when the status set changes (not per frame) and re-seeds the clocks; an id new to
		// the row takes a fresh ceiling. `received_at` is the packet's delivery time, not the render pass's.
		void layout(const rect& bar_area, std::span<const hb::shared::net::active_status_entry> statuses,
		            std::chrono::steady_clock::time_point received_at);
		void render(renderer& target, const hud_mapper& to_screen);

		// the slot under a HUD-local point (where the draw placed it), or -1
		[[nodiscard]] int slot_at(int hud_local_x, int hud_local_y) const;
		// every frame: ages the countdowns and the hover dwell (a new slot restarts the dwell)
		void update(double step_seconds, int hovered);
		// the hovered slot's tooltip once the dwell passes; drawn last, over the HUD and the modals
		void render_tooltip(renderer& target, const tooltip_style::scope& tip, int hovered) const;

		[[nodiscard]] const std::vector<slot>& slots() const { return m_slots; }

#ifdef DEF_CLAUDE_TESTING
		// one `slot` widget per drawn icon, named as the tooltip resolves it, placed through the draw's own mapper
		void agent_widgets(std::vector<agent_widget>& out, const hud_mapper& to_screen) const;
#endif

	private:
		static constexpr std::string_view icon_sheet_group = "sprites/status_icons";

		// row geometry
		static constexpr int side_width_divisor = 2; // each side takes half the bar
		static constexpr int icon_gap = 2;            // logical px between icons, and between stacked rows
		static constexpr int bar_gap = 2;              // logical px between the bottom row and the bar's top edge
		// three rows a side hold all 32 statuses the wire allows, even on one side; past that the last row packs on
		static constexpr int max_icon_rows = 3;

		// time: the tooltip dwell and the local clock in wire milliseconds
		static constexpr double tooltip_dwell_seconds = 0.5; // half the spell book's dwell (user, 2026-09-07)
		// ceiling for a "remaining" reading before it is noise rather than data; duration_text takes an int
		static constexpr double max_remaining_ms = 24.0 * 60.0 * 60.0 * hb::shared::units::milliseconds_per_second;
#ifdef DEF_CLAUDE_TESTING
		// above this, a re-stated duration that grew is a refresh rather than clock drift
		static constexpr double drift_refresh_threshold_seconds = 0.5;
		// journals a status change on state.player (status_started / status_refreshed / status_ended) with the
		// countdown it carries, so a test reads the timer without the tooltip (HB-0361)
		void journal_status(std::string_view type, const slot& which, double remaining_seconds) const;
#endif
		// the local clock in duration_text's milliseconds, clamped so a malformed payload cannot wrap the cast
		[[nodiscard]] static int remaining_ms_of(double remaining_seconds);

		// tooltip content
		static constexpr std::string_view count_token = "{n}"; // the tooltip lang strings' count placeholder
		// the tooltip's substitution tokens, resolved against the live entry and its cache row
		[[nodiscard]] std::vector<std::pair<std::string, std::string>> description_values(const slot& which) const;
		// the localized status name, the raw internal name as fallback, or "" before the cache row arrives
		[[nodiscard]] std::string status_name(const slot& which) const;
		// the lang string `lang_id` with its count placeholder replaced by `count`
		[[nodiscard]] static std::string with_count(std::string_view lang_id, const std::string& count);

		screen_context& m_context;
		sprite_collection& m_sheet; // the session's sheet (world_assets.h), loaded once
		frame_manifest m_frames; // status_icons_00.json, read by load()
		std::size_t m_backing_frame = 0;
		std::vector<slot> m_slots;
		int m_timed_slot = -1;
		double m_hover_seconds = 0.0;
	};

} // namespace hb::client
