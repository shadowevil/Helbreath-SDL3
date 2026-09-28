#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)
#include "asset_ids.h"    // status_icons::frame - a slot's symbol index
#include "screen.h"       // screen_context (fonts, content cache) + renderer/rect
#include "sprite_collection.h"

#include "shared/net/protocol.h" // active_status_entry - the live per-status wire record

#include <chrono>
#include <cstddef>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The STATUS ICON ROW that rides just above the action bar: one plate per status the player currently
	// carries, positive statuses growing rightward from the left half and negative growing leftward from the
	// right half, with a hover tooltip naming each.
	//
	// LAYOUT, as the user corrected it against the running client (2026-09-07): positives are anchored to the
	// BAR'S LEFT EDGE and pack rightward, negatives to the BAR'S RIGHT EDGE and pack leftward, each side
	// taking up to HALF the bar. An earlier reading centred a half-width strip and gave each side a quarter;
	// the user was looking at that on screen when they said the positioning was doing "some math wrong", so
	// the halves are the two halves of the WHOLE bar and each side is twice as wide as it was.
	//
	// Everything is measured off the bar rect the owner passes in, never off a hardcoded 640, and every rect
	// this produces is HUD-LOCAL: the owner maps it through the same hud_scale_rect the vitals and the action
	// grid go through, so the row scales and re-centres with the bar for free and cannot drift a pixel away
	// from it at reduced scale.
	//
	// OVERFLOW WRAPS, it does not compress. A side that runs out of width starts a NEW ROW stacked UPWARD
	// (downward is the bar), because squeezing the pitch to fit makes icons overlap and hides the thing the
	// row exists to show. At the 21px icon and 2px gap the 638px bar gives 13 slots per row per side, and
	// max_active_statuses caps an entity at 32 statuses in total, so the three-row limit holds every set the
	// wire is able to deliver even if all of them land on one side. If that limit is ever reached, the last
	// allowed row keeps packing past its side rather than dropping a status.
	//
	// THE COUNTDOWN RUNS LOCALLY, FROM AN ABSOLUTE DEADLINE. entity_status_effects arrives on CHANGE, so
	// remaining_ms is a snapshot and re-reading it every frame freezes the clock (it did: a status read
	// "60 seconds" for 90 s of wall time). Each slot turns that snapshot into a steady_clock deadline ONCE,
	// at the moment the packet landed, and every frame simply asks how far away that deadline still is.
	//
	// SUBTRACTING THE FRAME DELTA INSTEAD WOULD BE WRONG, and measurably so on this client. application.cpp
	// runs a fixed 60 Hz accumulator capped at 5 updates per rendered frame and ZEROES the leftover when it
	// saturates (application.cpp:264-276), so a frame that took 5 seconds hands the game 83 ms of simulated
	// time and throws the other 4.9 s away. An accumulating countdown loses exactly that; a deadline does not
	// notice, because the wall clock ran whether or not the client did. The same immunity covers alt-tab, a
	// debugger breakpoint, and the pauses this project's own bridge tooling causes.
	//
	// THE PIE'S DENOMINATOR IS FIRST SIGHT. The wire carries no total, and it does not need to: this row is
	// SELF-ONLY and statuses are not persisted across a logout (active_status.h), so the first packet that
	// mentions a status instance IS the moment it was applied and its remaining_ms IS its full duration. The
	// ceiling is therefore raise-only - a refresh that extends a live status pushes it up, nothing ever pulls
	// it down, because a shrinking denominator would make the arc lie about the time left.
	//
	// WHAT DECIDES A SIDE is the status cache row's `positive` column, which the server has always sent and
	// nothing has ever read. It is not a client-side list of names, and it is deliberately not a gameplay
	// decision - only which half of the row an icon lands in.
	//
	// A status whose cache row has not arrived draws NOTHING (content_cache's stated rule - the caller draws
	// nothing rather than guessing), and a status whose internal name has no icon binding draws the plate
	// ALONE. Those are different failures and they look different on purpose.
	class status_icon_bar
	{
	public:
		explicit status_icon_bar(screen_context& context);

		// One laid-out icon. `entry` is the live wire record kept whole (id and stacks read off it), but the
		// TIME does not: entry.remaining_ms is the snapshot the last packet carried and the two fields below
		// are the live clock, so nothing downstream can accidentally read the frozen number.
		struct slot
		{
			hb::shared::net::active_status_entry entry{};
			std::size_t symbol_frame = status_icons::backing;
			bool has_symbol = false; // false = bound to no icon yet; the plate draws alone
			bool positive = false;   // which side it landed on (the cache row's own column)
			rect area{};             // HUD-LOCAL, before the action-bar scale
			// WHEN the countdown reaches zero, seeded once from the packet's receipt time. This is the clock;
			// everything else about the time is derived from it.
			std::chrono::steady_clock::time_point expires_at{};
			// seconds left as of the last update() - a cached read of `expires_at`, not an accumulator, so a
			// hung or throttled client resumes with the right number rather than a stale one
			double remaining_seconds = 0.0;
			// the pie's denominator: the largest remaining time this INSTANCE has ever been seen with.
			// 0 means the status carries no duration at all - no pie is drawn, rather than one pinned at
			// full, because a wheel that never moves reads as a broken widget.
			double ceiling_seconds = 0.0;
		};

		// Maps a HUD-local rect to its on-screen rect. Passed in rather than taken as a dependency so this
		// component never has to know how the bar is anchored or scaled - the owner binds its own
		// hud_scale_rect against the transform it built this frame.
		using hud_mapper = std::function<rect(const rect&)>;

		// Loads the icon sheet. Returns false (after logging) when the group is absent - the row then draws
		// nothing rather than failing the screen, exactly as the NPC portraits do.
		[[nodiscard]] bool load();

		// EVERY internal_name the icon table binds a symbol to, for the boot-time audit that checks each one
		// against the status cache. The table itself stays private - it is an implementation detail of the
		// row - but its KEYS are the same class of drift data/statuses.json's are: a binding naming a status
		// that does not exist draws nothing and reports nothing, because `bound_symbol` simply misses and a
		// miss is a legitimate outcome (a status with no icon draws the plate alone, on purpose). The two
		// tables are audited together because they are keyed on the same string and have drifted together
		// before - the `freeze` -> `chilled` rename left a dead row in each.
		[[nodiscard]] static std::vector<std::string_view> bound_status_names();

		// Rebuilds the row from the player's CURRENT status list. Cheap and idempotent, but it is a measure
		// pass and not a draw: the owner calls it when the set changes, not every frame.
		//
		// It also RE-SEEDS the clocks from the numbers this packet carried, carrying each surviving instance's
		// ceiling across (an id present now and absent from the previous layout is a NEW instance and takes a
		// fresh ceiling - so an expiry followed by a reapply starts its pie over, which is correct).
		//
		// `received_at` is when the OWNER took delivery of the packet these entries came from, not when this
		// call happens: the layout runs in the render pass, a frame or two later, and seeding the deadline
		// from `now` here would quietly bake that lag into every countdown.
		void layout(const rect& bar_area, std::span<const hb::shared::net::active_status_entry> statuses,
		            std::chrono::steady_clock::time_point received_at);

		void render(renderer& target, const hud_mapper& to_screen);

		// The slot under a HUD-LOCAL point, or -1. Hit-tested in HUD-local space for the same reason the
		// stamina and hunger tooltips are: hud_local_point already inverts the bar scale, so a hit test there
		// cannot disagree with the draw about where an icon is.
		[[nodiscard]] int slot_at(int hud_local_x, int hud_local_y) const;

		// Advances the hover dwell AND every slot's countdown. Moving to another slot restarts the dwell, so a
		// tooltip only ever belongs to the icon the cursor has actually settled on; the countdowns run
		// regardless of the cursor, which is what keeps an OPEN tooltip ticking instead of freezing at the
		// value it had when it appeared. Must be called every frame.
		void update(double step_seconds, int hovered);

		// Draws the hovered slot's tooltip once the cursor has rested long enough. Called LAST, after the HUD
		// and the modals, so a tooltip is never painted over by the bar it hangs above.
		void render_tooltip(renderer& target, int hovered) const;

		[[nodiscard]] const std::vector<slot>& slots() const { return m_slots; }

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge WIDGET DISCOVERY: one `slot` widget per drawn icon, labelled with the status name
		// EXACTLY as the tooltip resolves it (so an un-localized status reports raw, like it draws) and
		// carrying its remaining time as the value. Reported from the CACHED layout mapped forward through
		// the same mapper the draw used, so a report and a click cannot disagree.
		void agent_widgets(std::vector<agent_widget>& out, const hud_mapper& to_screen) const;
#endif

	private:
		// The tooltip's four substitution tokens, resolved against the live entry and its cache row.
		[[nodiscard]] std::vector<std::pair<std::string, std::string>> description_values(const slot& which) const;
		// The localized status NAME, falling back to the raw internal name (server content shows raw on
		// purpose), or "" when the cache row has not arrived.
		[[nodiscard]] std::string status_name(const slot& which) const;

		screen_context& m_context;
		sprite_collection m_sheet{"status_icons"};
		std::vector<slot> m_slots;
		int m_timed_slot = -1;
		double m_hover_seconds = 0.0;
	};

} // namespace hb::client
