#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)
#include "asset_ids.h"    // status_icons::frame - a slot's symbol index
#include "screen.h"       // screen_context (fonts, content cache) + renderer/rect
#include "sprite_collection.h"

#include "shared/net/protocol.h" // active_status_entry - the live per-status wire record

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The STATUS ICON ROW above the action bar: one plate per status the player carries, positives packing
	// rightward from the bar's left edge, negatives leftward from its right edge, each side up to half the
	// bar wide (corrected against the running client, 2026-09-07 - see RATIONALE TO FILE). Measured off the
	// owner's bar rect (never a hardcoded 640) and mapped HUD-local through the owner's hud_scale_rect.
	// A side that runs out of width wraps to a new row stacked upward rather than compressing the pitch.
	// The countdown is a local steady_clock DEADLINE seeded once per packet, not a per-frame subtraction -
	// application.cpp's fixed-step accumulator drops leftover time on a stall, which broke a subtractive
	// countdown measurably (see RATIONALE TO FILE). The pie's denominator is raise-only from first sight,
	// since the wire carries no total and this row is self-only (active_status.h). Which side an icon lands
	// on is the status cache row's `positive` column. A status with no cache row draws nothing; one with no
	// icon binding draws its plate alone - different failures, shown differently on purpose.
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
		// --- icon binding table: internal status name -> sheet symbol, authored rather than derived (the art
		// file names and world.db's internal names do not line up, so a rule to convert one to the other would
		// itself be a guess). A status missing here draws its plate ALONE - a visible gap, on purpose. Every
		// per-entry rationale (renames, migration numbers, dated authoring notes) is filed in the RATIONALE TO
		// FILE section of the batch report that trimmed this table, pending a decisions-doc home.
		struct icon_binding
		{
			std::string_view internal_name;
			std::size_t symbol_frame;
		};
		static constexpr std::array<icon_binding, 18> icon_bindings = {{
			{"defense_shield", status_icons::defense_shield},
			{"greater_defense_shield", status_icons::greater_defense_shield},
			{"arrow_protection", status_icons::protection_from_arrow},
			{"magic_protection", status_icons::protection_from_magic},
			// world.db 0095 seeds status id 8 as this name; not the same symbol as magic_protection above,
			// which matters since the two wards share one AURA sheet told apart only there by hue.
			{"absolute_magic_protection", status_icons::absolute_protection_from_magic},
			{"poison", status_icons::poisoned},
			// world.db 0077 renamed status id 1 `freeze` -> `chilled`; the dead `freeze` row is removed.
			{"chilled", status_icons::chilled},
			{"berserk", status_icons::berserk},
			// Hold Person and Paralyze (world.db 0097) share one symbol on purpose - same effect, different
			// duration/breakability; the pie timer already tells them apart.
			{"immobile", status_icons::immobile},
			{"paralyzed", status_icons::immobile},
			// key is `invisible` (the status), art file is `invisibility` - the two vocabularies meet only here.
			{"invisible", status_icons::invisibility},
			// key is `inhibited` (world.db 0097 id 12), art file is `inhibition_casting`.
			{"inhibited", status_icons::inhibition_casting},
			// world.db seeds `burn` (id 7); the sheet's frame is named `burning`.
			{"burn", status_icons::burning},
			{"electrocuted", status_icons::electrocuted}, // world.db 0105 id 18
			{"babbling", status_icons::confuse_language},
			{"confused", status_icons::confusion},
			{"illusion", status_icons::illusion},
			{"illusion_movement", status_icons::illusion_movement},
			// TABLE COMPLETE as of world.db's eighteen status_effects rows; bound_status_names() is the
			// boot-time audit that reports drift the moment a nineteenth status is seeded.
		}};
		[[nodiscard]] static bool bound_symbol(std::string_view internal_name, std::size_t& symbol_frame);

		// --- row geometry: how icons pack into the bar and wrap into rows ---
		static constexpr int side_width_divisor = 2; // each side takes HALF the bar (see class banner)
		static constexpr int icon_gap = 2;            // logical px between icons, and between stacked rows
		static constexpr int bar_gap = 2;              // logical px between the bottom row and the bar's top edge
		// Rows a side may stack before it stops adding them: measured against max_active_statuses (32) at the
		// current icon pitch, not chosen freely - see RATIONALE TO FILE for the arithmetic.
		static constexpr int max_icon_rows = 3;
		static constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

		// --- time: the dwell before a tooltip opens, and the local-clock <-> wire-ms conversion ---
		// Half the spell book's 1 s dwell (user's call, 2026-09-07): a status icon is a small aimed-at target,
		// not a row the pointer crosses in passing.
		static constexpr double tooltip_dwell_seconds = 0.5;
		static constexpr double milliseconds_per_second = 1000.0;
		// Ceiling for a "remaining" reading before it is noise rather than data; duration_text takes an int.
		static constexpr double max_remaining_ms = 24.0 * 60.0 * 60.0 * 1000.0;
#ifdef DEF_CLAUDE_TESTING
		// Above this, a re-stated duration that GREW is a refresh rather than clock drift.
		static constexpr double drift_refresh_threshold_seconds = 0.5;
#endif
		// The local clock in the milliseconds duration_text speaks, clamped to max_remaining_ms so a malformed
		// payload cannot wrap the cast.
		[[nodiscard]] static int remaining_ms_of(double remaining_seconds);

		// --- tooltip content ---
		// The tooltip's four substitution tokens, resolved against the live entry and its cache row.
		[[nodiscard]] std::vector<std::pair<std::string, std::string>> description_values(const slot& which) const;
		// The localized status NAME, falling back to the raw internal name (server content shows raw on
		// purpose), or "" when the cache row has not arrived.
		[[nodiscard]] std::string status_name(const slot& which) const;

		screen_context& m_context;
		sprite_collection& m_sheet; // the session's sheet (world_assets.h), loaded once
		std::vector<slot> m_slots;
		int m_timed_slot = -1;
		double m_hover_seconds = 0.0;
	};

} // namespace hb::client
