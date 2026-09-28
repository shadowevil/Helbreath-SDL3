#include "status_icon_bar.h"

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect / fill_pie_sweep / cursor_overlay_bounds
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "lang.h"
#include "renderer.h"
#include "spell_text.h" // weave / wrap_spans / duration_text - the SHARED description substituter
#include "tooltip_style.h"
#include "ui_colors.h" // status_pie_veil - the countdown wedge's shade

#include "shared/game/localization.h"   // the 'status_effect.<entity>.<field>' key shape
#include "shared/game/spell_magnitude.h" // status_tick_roll_min - the low end of every tick's roll
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{
	namespace
	{

		namespace loc = hb::shared::game::localization;
		namespace ts = tooltip_style;

		// THE ICON BINDING, authored rather than derived. The art's file names and world.db's internal names do
		// not line up - `chilled` art carries the `freeze` row, `protection_from_arrow` carries
		// `arrow_protection`, `poisoned` carries `poison` - and no string rule turns one into the other, so
		// inventing one would be inventing arithmetic to reproduce a mapping somebody has to state anyway.
		//
		// FOUR of the pairs below are not near-misses but different WORDS, because the art is named for the
		// SPELL and the status for what happens to the VICTIM: `confuse_language`/`babbling`,
		// `confusion`/`confused`, `invisibility`/`invisible`, `inhibition_casting`/`inhibited`. asset_ids.h's
		// header states that as the sheet's general rule; THIS TABLE is the only place the two vocabularies
		// meet, and it is the reason the rule can stay stated once instead of footnoted per member.
		//
		// A status missing from this table draws the plate ALONE: a visible gap, on purpose. "An icon with no
		// status" and "a status with no icon" are different problems and neither may look like nothing.
		struct icon_binding
		{
			std::string_view internal_name;
			std::size_t symbol_frame;
		};

		constexpr std::array<icon_binding, 18> icon_bindings = {{
			{"defense_shield", status_icons::defense_shield},
			{"greater_defense_shield", status_icons::greater_defense_shield},
			{"arrow_protection", status_icons::protection_from_arrow},
			{"magic_protection", status_icons::protection_from_magic},
			// ABSOLUTE MAGIC PROTECTION (world.db migration 0095 seeds status id 8 as `absolute_magic_protection`).
			// Its symbol has been on the sheet since the icon art was authored - the barred disc with fire, ice,
			// lightning and void plumes turned away from it, frame 1 - and only the binding was missing, so the
			// ward drew its backing plate alone. The user named the frame directly (2026-09-08: "it's not using
			// it's status icon which is 1 in the status_icons, 00 in general.hba"), which agrees with what
			// asset_ids.h has always called it.
			//
			// It is NOT the same symbol as magic_protection above, and that matters: the two wards deliberately
			// share one AURA sheet (told apart there by an authored hue), so the icon is the one place their
			// difference is stated outright rather than by colour.
			{"absolute_magic_protection", status_icons::absolute_protection_from_magic},
			{"poison", status_icons::poisoned},
			// ONE KEY, AND IT USED TO BE TWO. world.db migration 0077 renamed status id 1 from `freeze` to
			// `chilled` (it only slows; it never immobilised anything), and while that migration was authored but
			// not yet deployed BOTH spellings were bound here - scaffolding with a stated removal condition, so
			// the icon was correct on either side of the deploy in either order. The condition is met: world.db
			// is at migration 103 and its status_effects row for id 1 reads `chilled`, so the `freeze` row was
			// binding a status that no longer exists and has been removed. The audit below (bound_status_names,
			// called from in_game_screen) is what would have said so on its own.
			{"chilled", status_icons::chilled},
			// BERSERK. The symbol has been in the sheet since the icon art was authored; only the binding was
			// missing, because at the time there was no `berserk` row in status_effects to bind it to and a
			// guessed internal name is worse than a visible gap. The body treatment is now built (spells.md 4.50
			// item 18) against exactly this name, so the two halves of 4.53's rule - an icon for its owner, a
			// body visual for everyone else - agree on one spelling. If the server seeds the status under a
			// different internal_name, THIS ROW and the statuses.json record are what change, together.
			{"berserk", status_icons::berserk},
			// HOLD PERSON AND PARALYZE SHARE ONE SYMBOL, and that is correct rather than a compromise (world.db
			// migration 0097 seeds them as two rows, `immobile` and `paralyzed`). They differ only in how long
			// they last and whether damage breaks them; what they DO to you is the same thing, and the icon's job
			// is to say what is happening, not which spell caused it. The pie timer already separates them - a
			// 30 s ring and a 15 s ring - so nothing is lost by sharing the art.
			//
			// It is the same two-keys-one-symbol shape as `freeze`/`chilled` above, but for a different reason
			// and with NO removal condition: that pair is scaffolding around a rename and one of them goes away,
			// where these are two permanent statuses that genuinely look alike.
			{"immobile", status_icons::immobile},
			{"paralyzed", status_icons::immobile},
			// INVISIBLE, and the KEY IS `invisible` - not `invisibility`, which is what the art file is called
			// and what the frame is therefore named. The two spellings meet HERE and nowhere else, which is the
			// whole point of an authored table: no string rule turns one into the other, and the last time this
			// pair drifted the body treatment in data/statuses.json was keyed on the file name and did nothing
			// at all. The boot-time audit (bound_status_names, called from in_game_screen) now checks this key
			// against the status cache, so a rename on the server side reports rather than silently unbinding.
			//
			// The symbol was authored on 2026-09-08 and the sheet re-baked to carry it (asset_ids.h frame 9):
			// a translucent figure dissolving into water and air, which is the one thing on the sheet that reads
			// as unseen. Until then this status drew its backing plate alone - deliberately, because a wrong
			// symbol is read as fact where a gap is read as a gap.
			{"invisible", status_icons::invisibility},
			// INHIBITED, and the KEY IS `inhibited` (world.db migration 0097 seeds it as status id 12) where the
			// art file is `inhibition_casting` - the same art/status spelling split as `invisible` above, met
			// here and nowhere else. Until 2026-09-08 this row could not exist: the audit below reported
			// `inhibited` as the one status whose symbol was withheld ON PURPOSE rather than simply unauthored,
			// because the only two frames that could have stood in were both WARDS on the barred-disc glyph
			// (protection_from_magic, absolute_protection_from_magic) and either would have told the player they
			// were PROTECTED from magic at the moment they were cut off from casting it - the exact inverse. The
			// new symbol is the shape the gap actually called for: a hand whose arcane charge is breaking apart.
			{"inhibited", status_icons::inhibition_casting},
			// BURN, on the `burning` frame. Held back until 2026-09-08 for a reason worth keeping: the sheet's
			// frame is a fire glyph and world.db seeds a `burn` row (id 7), and a resemblance between two
			// independently authored names is not a statement that they mean one thing. Refusing that guess was
			// correct - it is exactly what this table exists to refuse. It has since been ANSWERED rather than
			// assumed: there is one burning status, applied by Mass Fire Strike and Meteor Strike, and one fire
			// glyph for it. Confirmed, so bound.
			{"burn", status_icons::burning},
			// ELECTROCUTED. Held back for the other reason a binding gets withheld - the art existed and the
			// status did not, so there was nothing to bind to and a row here would have named a status world.db
			// never seeds. Migration 0105 seeds it as id 18, so the condition is met.
			{"electrocuted", status_icons::electrocuted},
			// THE FOUR AUTHORED 2026-09-08, which is what closes this table. Each drew a bare plate until its
			// symbol existed, and two of them are the art/status spelling split the header describes - the file
			// is named for the spell that inflicts it, the status for what the victim is doing.
			{"babbling", status_icons::confuse_language},
			{"confused", status_icons::confusion},
			{"illusion", status_icons::illusion},
			{"illusion_movement", status_icons::illusion_movement},
			//
			// THIS TABLE IS COMPLETE. world.db carries eighteen status_effects rows and every one of them is
			// bound above, so no status draws a bare backing plate any more and the sheet has no unauthored
			// symbol left. That is a statement of fact at a point in time, not a property: the moment a
			// migration seeds a nineteenth status it is incomplete again, and the boot-time audit
			// (bound_status_names, called from in_game_screen) is what will say so. The deliberate gap this
			// table leaves for an unbound status is still the designed behaviour - there is simply nothing in
			// it today.
		}};

		[[nodiscard]] bool bound_symbol(std::string_view internal_name, std::size_t& symbol_frame)
		{
			const auto found = std::find_if(icon_bindings.begin(), icon_bindings.end(),
			                                [internal_name](const icon_binding& binding)
			                                { return binding.internal_name == internal_name; });
			if (found == icon_bindings.end())
			{
				return false;
			}
			symbol_frame = found->symbol_frame;
			return true;
		}

		// EACH SIDE TAKES HALF THE BAR, anchored to that half's OUTER edge - positives from the bar's left edge
		// packing right, negatives from its right edge packing left. One divisor, because the two sides split the
		// whole bar rather than a strip inside it (the header records why the earlier quarter-width reading was
		// wrong). At 638px that is 319px a side, which holds 13 icons at the pitch below.
		constexpr int side_width_divisor = 2;
		// Logical px between neighbouring icons, and between stacked rows. It stays 2 across the +15% size
		// change on purpose: 2 x 1.15 rounds back to 2, and the PITCH is derived (icon width + this), so it grew
		// 20 -> 23 on its own when the plate did. A separation is not art and does not scale with it.
		constexpr int icon_gap = 2;
		constexpr int bar_gap = 2; // logical px between the bottom row's lower edge and the bar's top edge

		// How many rows a side may stack before it stops adding them. Three is measured, not chosen: a side holds
		// 13 icons at 21px wide on a 638px bar, and max_active_statuses caps an entity at 32 statuses TOTAL, so
		// three rows (39) still cover the worst set the wire can deliver even if every one of them lands on the
		// same side. Two would not - it did before the icons grew, at 16 a row. When the clamp does bite, the
		// last row keeps packing past its side instead of dropping a status, because an invisible status is the
		// one outcome worth avoiding.
		constexpr int max_icon_rows = 3;

		// How long the cursor must REST on an icon before its tooltip appears. HALF the spell book's 1 s dwell,
		// by the user's call (2026-09-07): a status icon is a small target the pointer is aimed AT, where a spell
		// row is one of many the pointer crosses on its way down a list, so the same delay reads as sluggish here
		// and as protective there. The spell book keeps its own constant and its own second.
		constexpr double tooltip_dwell_seconds = 0.5;

		constexpr double milliseconds_per_second = 1000.0;

#ifdef DEF_CLAUDE_TESTING
		// Above this, a re-stated duration that GREW is a refresh rather than drift. Half a second is far above
		// any plausible clock error over a status's life and far below any refresh worth the name, so nothing
		// interesting lands in the gap.
		constexpr double drift_refresh_threshold_seconds = 0.5;
#endif

		constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

		// Beyond a day a "remaining" reading is noise, and duration_text takes an int. One named ceiling rather
		// than a bare cast that would wrap on a malformed payload.
		constexpr double max_remaining_ms = 24.0 * 60.0 * 60.0 * 1000.0;

		// The LOCAL clock, in the milliseconds duration_text speaks. Reads the aged copy, never the wire snapshot,
		// so every surface that prints a time - tooltip, agent widget, woven {remaining} token - ticks off the
		// same number the pie is drawn from and none of them can disagree.
		[[nodiscard]] int remaining_ms_of(double remaining_seconds)
		{
			const double milliseconds = remaining_seconds * milliseconds_per_second;
			return static_cast<int>(std::clamp(milliseconds, 0.0, max_remaining_ms));
		}

	} // namespace

	status_icon_bar::status_icon_bar(screen_context& context) : m_context(context)
	{
	}

	std::vector<std::string_view> status_icon_bar::bound_status_names()
	{
		std::vector<std::string_view> names;
		names.reserve(icon_bindings.size());
		for (const icon_binding& binding : icon_bindings)
		{
			names.emplace_back(binding.internal_name);
		}
		return names;
	}

	bool status_icon_bar::load()
	{
		// smooth=true is redundant beside a bake density above 1 (load_group already forces LINEAR for HD
		// art) and is passed anyway: this sheet is drawn at roughly a fourteenth of its baked size, so the
		// sampling mode is the whole reason the dense bake is worth carrying and it should not be implicit.
		if (!m_sheet.load_group(m_context.target, m_context.archives, "sprites/status_icons", 0, true,
		                        status_icons::bake_density))
		{
			log::warning("status icons: sprites/status_icons failed to load - the status row draws nothing");
			return false;
		}
		return true;
	}

	void status_icon_bar::layout(const rect& bar_area,
	                             std::span<const hb::shared::net::active_status_entry> statuses,
	                             std::chrono::steady_clock::time_point received_at)
	{
		// THE PREVIOUS ROW IS THE CLOCK'S MEMORY. Held whole rather than copied into a side table: an id in
		// here is an instance that was already on screen and keeps its ceiling, an id that is not is a NEW
		// instance and takes this packet's remaining time as its full duration. That is the whole first-sight
		// rule, and it needs no container of its own.
		const std::vector<slot> previous = std::move(m_slots);
		m_slots.clear();
		const auto previously_seen = [&previous](std::uint16_t status_effect_id) -> const slot*
		{
			const auto seen = std::find_if(previous.begin(), previous.end(),
			                               [status_effect_id](const slot& past)
			                               { return past.entry.status_effect_id == status_effect_id; });
			return seen == previous.end() ? nullptr : &*seen;
		};

		sprite& sheet = m_sheet[0];
		const auto plate = sheet.get_frame(status_icons::backing);
		const int icon_w = static_cast<int>(plate.logical_width());
		const int icon_h = static_cast<int>(plate.logical_height());
		if (icon_w <= 0 || icon_h <= 0)
		{
			return; // the sheet never loaded; draw nothing rather than dividing by a zero pitch below
		}

		// Split by the cache row's `positive` column. A status whose row has NOT been delivered is skipped
		// entirely - content_cache's rule is that the caller draws nothing rather than guessing, and a
		// guessed side would be worse than an absent icon.
		std::vector<slot> left;  // positive
		std::vector<slot> right; // negative
		for (const hb::shared::net::active_status_entry& live : statuses)
		{
			const hb::shared::net::status_effect_cache_row* row =
				m_context.content.status_effect_of(live.status_effect_id);
			if (row == nullptr)
			{
				continue;
			}
			slot made;
			made.entry = live;
			made.positive = row->positive != 0;
			made.has_symbol = bound_symbol(row->internal_name, made.symbol_frame);
			// RE-SEED FROM THE SERVER: this packet's number is authoritative and replaces whatever the local
			// clock had aged to. 0 on the wire means "no duration", which stays 0 here and draws no pie.
			const double fresh_seconds = static_cast<double>(live.remaining_ms) / milliseconds_per_second;
			made.expires_at = received_at + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			                                   std::chrono::duration<double>(fresh_seconds));
			made.remaining_seconds = fresh_seconds;
			const slot* before = previously_seen(live.status_effect_id);
			// RAISE-ONLY. A refresh policy that extends a live status pushes the ceiling up; nothing ever
			// pulls it down, or the arc would jump back to full and lie about how long is left. No previous
			// slot means a NEW instance, and first sight is its full duration.
			made.ceiling_seconds = before == nullptr ? fresh_seconds
			                                        : std::max(before->ceiling_seconds, fresh_seconds);
#ifdef DEF_CLAUDE_TESTING
			// THE DRIFT MEASUREMENT the local countdown exists to be judged on: how far the locally aged value
			// had wandered from the authoritative one by the time a packet re-stated it. Only meaningful for a
			// status that was ALREADY running and whose duration did not change - a refresh re-states the full
			// duration and its difference is the refresh, not drift - so those are reported separately rather
			// than averaged into one misleading number. It carries the one-way latency as a constant offset:
			// the server computed remaining_ms before sending, the client is reading it now.
			if (before != nullptr && before->ceiling_seconds > 0.0)
			{
				const double drift_ms = (before->remaining_seconds - fresh_seconds) * milliseconds_per_second;
				const bool refreshed = fresh_seconds > before->remaining_seconds + drift_refresh_threshold_seconds;
				log::debug("status clock: id {} aged {:.3f}s server {:.3f}s {} {:.1f} ms", live.status_effect_id,
				           before->remaining_seconds, fresh_seconds, refreshed ? "refreshed by" : "drift",
				           refreshed ? -drift_ms : drift_ms);
			}
#endif
			(made.positive ? left : right).push_back(made);
		}
#ifdef DEF_CLAUDE_TESTING
		// THE OTHER HALF OF THE DRIFT MEASUREMENT: an instance that was running and is NOT in this set has
		// just been retired BY THE SERVER, on the server's own clock. Whatever our countdown reads at that
		// instant is the whole client-side error over that status's entire life - it should be 0. The number
		// carries two confounds worth naming rather than hiding: the one-way latency of the removal message,
		// and however late the server's own expiry check runs after the true deadline. Both push it negative
		// (we reach zero first), so a POSITIVE reading here would be the interesting one.
		for (const slot& past : previous)
		{
			if (past.ceiling_seconds <= 0.0)
			{
				continue;
			}
			const auto still_here = std::find_if(statuses.begin(), statuses.end(),
			                                     [&past](const hb::shared::net::active_status_entry& live)
			                                     { return live.status_effect_id == past.entry.status_effect_id; });
			if (still_here == statuses.end())
			{
				// read the deadline HERE rather than trusting the cached per-frame value: update() ran before
				// the network pump this frame, so that copy is up to one frame stale against the packet
				const double left_on_our_clock =
					std::chrono::duration<double>(past.expires_at - received_at).count();
				log::debug("status clock: id {} retired by server with {:.1f} ms still on the local clock "
				           "(over a {:.1f}s life)",
				           past.entry.status_effect_id, left_on_our_clock * milliseconds_per_second,
				           past.ceiling_seconds);
			}
		}
#endif

		// Ordered by id so the row is DETERMINISTIC: the wire list's order is the server's business and a
		// reshuffle there must not make the icons swap places under the player's cursor.
		const auto by_id = [](const slot& a, const slot& b)
		{ return a.entry.status_effect_id < b.entry.status_effect_id; };
		std::sort(left.begin(), left.end(), by_id);
		std::sort(right.begin(), right.end(), by_id);

		// The two anchors are the BAR'S OWN EDGES. Positives grow inward from the left one, negatives inward
		// from the right one, and each may consume up to half the bar before it has to wrap.
		const int side_w = bar_area.width / side_width_divisor;
		const int bar_left = bar_area.x;
		const int bar_right = bar_area.x + bar_area.width;
		const int pitch = icon_w + icon_gap;
		const int row_pitch = icon_h + icon_gap;
		// n icons span n*pitch - icon_gap (the last one carries no trailing gap), so this is the largest n
		// that still fits the side. At least one, or a side narrower than a single icon would divide to zero
		// and wrap every icon onto a row of its own.
		const int per_row = std::max(1, (side_w + icon_gap) / pitch);
		// ROW 0 IS THE BOTTOM ROW, sitting just above the bar; later rows stack UPWARD, away from it.
		const auto row_y_for = [&bar_area, icon_h, row_pitch](int row)
		{ return bar_area.y - bar_gap - icon_h - row * row_pitch; };

		// One placement rule for both sides, mirrored by `leftward`. `column` is the icon's distance from its
		// side's anchor in slots, and it keeps counting past `per_row` on the LAST allowed row - that is the
		// deliberate overflow: pack past the side rather than drop a status. It is unreachable at the current
		// art size (16 a row, 32 statuses on the wire) and is here so it stays unreachable if either changes.
		const auto place = [&](std::vector<slot>& side, bool leftward)
		{
			for (std::size_t i = 0; i < side.size(); ++i)
			{
				const int index = static_cast<int>(i);
				const int row = std::min(index / per_row, max_icon_rows - 1);
				const int column = index - row * per_row;
				const int offset = column * pitch;
				const int x = leftward ? bar_right - icon_w - offset : bar_left + offset;
				side[i].area = rect{x, row_y_for(row), icon_w, icon_h};
				m_slots.push_back(side[i]);
			}
		};
		place(left, false);
		place(right, true);
	}

	void status_icon_bar::render(renderer& target, const hud_mapper& to_screen)
	{
		if (m_slots.empty() || !to_screen)
		{
			return;
		}
		sprite& sheet = m_sheet[0];
		for (const slot& which : m_slots)
		{
			// The plate and the symbol take the SAME destination rect. That is the whole payoff of the
			// authored canvas alignment: every symbol is centred on its 253x333 cell to within half a pixel,
			// so one uniform bake factor kept them centred and the draw needs no per-symbol offset.
			const rect dest = to_screen(which.area);
			sheet.draw_scaled(target, status_icons::backing, dest);
			if (which.has_symbol)
			{
				sheet.draw_scaled(target, which.symbol_frame, dest);
			}
			// THE COUNTDOWN PIE, over both layers, and only where there is a duration to count. A status that
			// holds until it is removed draws NO pie at all rather than a wheel pinned at full: a dial that
			// never moves reads as a broken widget, where a clean icon reads as "this one has no clock".
			if (which.ceiling_seconds > 0.0)
			{
				const double spent = 1.0 - which.remaining_seconds / which.ceiling_seconds;
				// The clip radius comes from the DESTINATION width, so it tracks the action-bar scale and the
				// window resolution the same way the plate itself does - a radius measured once in logical px
				// would leave a bare corner at 1.9x and over-eat the plate at 0.475x.
				const int corner = static_cast<int>(std::lround(
					static_cast<float>(dest.width) * status_icons::plate_corner_radius_fraction));
				fill_pie_sweep(target, dest, spent, corner, ui_colors::status_pie_veil);
			}
		}
	}

	int status_icon_bar::slot_at(int hud_local_x, int hud_local_y) const
	{
		// Walked in REVERSE, back to front. The pitch is fixed and rows wrap, so nothing normally overlaps -
		// but the deliberate last-row overflow (see layout) can push one side's icons under the other's, and
		// picking the last DRAWN is picking the one on top, which is the one the cursor is actually pointing at.
		for (std::size_t i = m_slots.size(); i > 0; --i)
		{
			if (m_slots[i - 1].area.contains(hud_local_x, hud_local_y))
			{
				return static_cast<int>(i - 1);
			}
		}
		return -1;
	}

	void status_icon_bar::update(double step_seconds, int hovered)
	{
		// THE COUNTDOWNS FIRST, and unconditionally - they are not the cursor's business. entity_status_effects
		// arrives on CHANGE, so the number the last packet carried is a snapshot; reading the deadline here is
		// what makes the pie sweep and an open tooltip tick rather than sit on the value they were built with.
		// A slot whose clock reaches 0 while the server has not yet removed it holds at 0 and draws a full
		// veil - a visible "this should be gone" rather than a silent one.
		//
		// `step_seconds` is deliberately NOT what advances them (it still drives the hover dwell below, where a
		// hang is not a correctness problem). It is the FIXED simulation step, not real elapsed time, and the
		// frame loop discards the surplus when it saturates, so a countdown built from it loses whole seconds
		// across a hang. The deadline is read against the wall clock instead.
		const auto now = std::chrono::steady_clock::now();
		for (slot& which : m_slots)
		{
			if (which.ceiling_seconds > 0.0)
			{
				which.remaining_seconds =
					std::max(0.0, std::chrono::duration<double>(which.expires_at - now).count());
			}
		}
		if (hovered != m_timed_slot)
		{
			m_timed_slot = hovered;
			m_hover_seconds = 0.0;
			return;
		}
		if (hovered >= 0)
		{
			m_hover_seconds += step_seconds;
		}
	}

	std::string status_icon_bar::status_name(const slot& which) const
	{
		const hb::shared::net::status_effect_cache_row* row =
			m_context.content.status_effect_of(which.entry.status_effect_id);
		if (row == nullptr)
		{
			return {};
		}
		// The RAW internal name is the fallback, per the localization-by-origin rule: server-authored
		// content that has no localization row shows raw on purpose, so the gap stays visible.
		return m_context.content.localization().resolve(loc::ns_status_effect, row->internal_name,
		                                                loc::field_name, row->internal_name);
	}

	std::vector<std::pair<std::string, std::string>> status_icon_bar::description_values(const slot& which) const
	{
		// The tokens a STATUS description may weave. They are whatever this list names - spell_text::weave
		// resolves against the caller's own values and knows nothing about spells - so this is the contract
		// a description author writes against, and an unlisted token renders VERBATIM rather than vanishing.
		//
		// Deliberately NOT offered: {status_duration}. It already means the AUTHORED full duration in a
		// spell description, and the client only ever holds the REMAINING time here; binding the same token
		// to a different quantity is how two tooltips come to disagree about the same word.
		std::vector<std::pair<std::string, std::string>> values;
		const hb::shared::net::status_effect_cache_row* row =
			m_context.content.status_effect_of(which.entry.status_effect_id);
		if (row == nullptr)
		{
			return values;
		}
		values.emplace_back("remaining", spell_text::duration_text(remaining_ms_of(which.remaining_seconds)));
		values.emplace_back("defense_bonus", std::to_string(row->defense_bonus));
		// PERCENT STOPPED, not percent taken. The column inverted and was renamed with its meaning in world.db
		// 0078 (shared/game/spell.h, the protection convention); protocol.h records that nothing on the client
		// read the field yet and that "reduces magic damage by N%" would read straight off the new one. This
		// tooltip is that first reader, so the token carries the NEW name and the new sense - a description
		// author writing {magic_protection_pct} gets the number they mean.
		values.emplace_back("magic_protection_pct", std::to_string(row->magic_protection_pct));
		values.emplace_back("stacks", std::to_string(static_cast<int>(which.entry.stacks)));
		// THE TICK BAND, {tick_min} and {tick_max} (.claude/design/plans/spells.md 4.78). A tick rolls
		// [status_tick_roll_min, magnitude], and the strength belongs to the INSTANCE rather than the catalogue
		// row - Poison lands at 12 and Cloud Kill at 18 under the one status, each scaled by its own caster - which
		// is why it rides the wire entry beside `remaining` and `stacks` instead of the cache row.
		//
		// BOTH FIELDS ABOVE 0, OR NEITHER TOKEN BINDS. A ward carries a clock and no tick, and a magnitude with no
		// interval never takes a point of health, so a band under either would describe damage that never lands.
		// Unbound, the tokens render verbatim - the visible gap the raw-interim rule asks for, where "1 to 0" would
		// be a quiet lie. It is the band BEFORE the victim's wards, which act at tick time: the tooltip describes
		// the status, not what a ward will leave of it.
		if (which.entry.magnitude > 0 && which.entry.tick_ms > 0)
		{
			values.emplace_back("tick_min", std::to_string(hb::shared::game::status_tick_roll_min));
			values.emplace_back("tick_max", std::to_string(which.entry.magnitude));
		}
		// DELIBERATELY ABSENT: {arrow_protection_pct}, which Arrow Protection's authored description asks for
		// and which this client CANNOT answer. world.db 0078 moved every protection into
		// status_effect_damage_modifiers keyed by (status_effect_id, damage_type), and the cache blob was
		// deliberately not widened with it - cache_service::load_status_effects projects the `magic` row alone
		// into the same u16 that used to be a column, so the `arrow` row never reaches the client at all.
		// Binding the token to 0 would print "turning aside 0% of what one would do" under an icon that is in
		// fact protecting the player, which is worse than the raw token: the token is visibly broken, the zero
		// is quietly wrong. It stays unbound and renders verbatim until the blob carries per-aspect rows,
		// which is a packet change and belongs to client and server together.
		return values;
	}

	void status_icon_bar::render_tooltip(renderer& target, int hovered) const
	{
		if (hovered < 0 || hovered >= static_cast<int>(m_slots.size()) || m_hover_seconds < tooltip_dwell_seconds)
		{
			return;
		}
		const slot& which = m_slots[static_cast<std::size_t>(hovered)];
		const hb::shared::net::status_effect_cache_row* row =
			m_context.content.status_effect_of(which.entry.status_effect_id);
		if (row == nullptr)
		{
			return;
		}

		// The ITEM tooltip's look and its three post-scales: a status is a plain named thing with a
		// sentence, not a spell title, so it takes the body_bold hierarchy rather than the calligraphic one.
		// Every colour, padding, radius and gap comes from tooltip_style.h.
		const float overlay_scale = target.active_ui_scale();
		const ts::fonts faces = ts::bind_fonts(m_context, overlay_scale, font_face::body_bold,
		                                       ts::item_name_scale, ts::item_stat_scale, ts::item_desc_scale);
		font& name_font = faces.name;
		font& stat_font = faces.stat;
		font& body_font = faces.desc;

		const content_localization& strings = m_context.content.localization();
		const std::string display_name = status_name(which);
		// NO FALLBACK SENTENCE. A status with no authored description shows no description block at all -
		// an invented line would read as content and hide the gap the raw-interim rule exists to expose.
		const std::string display_desc =
			strings.resolve(loc::ns_status_effect, row->internal_name, loc::field_description, "");

		// LISTED rows: the live countdown, and the stack count only where stacking is actually in play.
		std::string remaining_str;
		if (const std::string text = spell_text::duration_text(remaining_ms_of(which.remaining_seconds));
		    !text.empty())
		{
			remaining_str = std::string(lang::get("status.tooltip.remaining"));
			if (const std::size_t at = remaining_str.find("{n}"); at != std::string::npos)
			{
				remaining_str.replace(at, 3, text);
			}
		}
		std::string stacks_str;
		if (which.entry.stacks > 1)
		{
			stacks_str = std::string(lang::get("status.tooltip.stacks"));
			if (const std::size_t at = stacks_str.find("{n}"); at != std::string::npos)
			{
				stacks_str.replace(at, 3, std::to_string(static_cast<int>(which.entry.stacks)));
			}
		}

		const std::vector<std::pair<std::string, std::string>> values = description_values(which);
		const std::vector<spell_text::description_span> spans = spell_text::weave(display_desc, values);
		const int desc_wrap_width = static_cast<int>(static_cast<float>(ts::desc_wrap) / ts::item_desc_scale);
		const std::vector<std::vector<spell_text::description_span>> lines = spell_text::wrap_spans(
			spans, desc_wrap_width, [&body_font](std::string_view piece) { return body_font.measure_text(piece); });

		const bool has_name = !display_name.empty();
		const bool has_stats = !remaining_str.empty() || !stacks_str.empty();
		const bool has_desc = !lines.empty();
		if (!has_name && !has_stats && !has_desc)
		{
			return;
		}

		const int name_h = ts::scaled_height(name_font, ts::item_name_scale);
		const int stat_h = ts::scaled_height(stat_font, ts::item_stat_scale);
		const int line_h = ts::scaled_height(body_font, ts::item_desc_scale);

		int content_w = has_name ? ts::scaled_width(name_font, display_name, ts::item_name_scale) : 0;
		content_w = std::max(content_w, ts::scaled_width(stat_font, remaining_str, ts::item_stat_scale));
		content_w = std::max(content_w, ts::scaled_width(stat_font, stacks_str, ts::item_stat_scale));
		for (const std::vector<spell_text::description_span>& line : lines)
		{
			int width = 0;
			for (const spell_text::description_span& run : line)
			{
				width += ts::scaled_width(body_font, run.text, ts::item_desc_scale);
			}
			content_w = std::max(content_w, width);
		}
		content_w = std::min(content_w, ts::max_content_width);

		int box_h = ts::pad_y;
		if (has_name)
		{
			box_h += name_h;
		}
		if (has_stats)
		{
			box_h += (has_name ? ts::section_gap : 0) + (remaining_str.empty() ? 0 : stat_h) +
			         (stacks_str.empty() ? 0 : stat_h);
		}
		if (has_desc)
		{
			box_h += 2 * ts::section_gap + 1 + static_cast<int>(lines.size()) * line_h; // gap + divider + gap
		}
		box_h += ts::pad_y;
		const int box_w = content_w + 2 * ts::pad_x;

		// Anchored near the cursor and clamped to the UI view through the same helper the item and spell
		// tooltips place themselves with. The HUD draws outside any UI-scale scope, so overlay_scale is 1.0
		// here and this degrades to the plain clamp - which is exactly what it is meant to do.
		const overlay_bounds x_range =
			cursor_overlay_bounds(overlay_scale, m_context.mouse_x, box_w, m_context.target.ui_width());
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, m_context.mouse_y, box_h, view_height);
		const int box_x = std::clamp(m_context.mouse_x + ts::cursor_offset, x_range.low, x_range.high);
		// The row sits ABOVE the bar and the cursor is therefore near the bottom of the view, so the box
		// prefers to go UP from the pointer; the clamp still has the final say.
		const int box_y = std::clamp(m_context.mouse_y - box_h - ts::cursor_offset, y_range.low, y_range.high);

		const rect box{box_x, box_y, box_w, box_h};
		fill_rounded_rect(target, box, ts::corner_radius, ts::fill_color);
		stroke_rounded_rect(target, box, ts::corner_radius, ts::border_color);

		const int text_x = box_x + ts::pad_x;
		int y = box_y + ts::pad_y;
		if (has_name)
		{
			name_font.draw_text_scaled(target, display_name, static_cast<float>(text_x), static_cast<float>(y),
			                           ts::item_name_scale, ts::name_color);
			y += name_h;
		}
		if (has_stats)
		{
			y += has_name ? ts::section_gap : 0;
			const auto stat_row = [&](const std::string& text)
			{
				if (text.empty())
				{
					return;
				}
				stat_font.draw_text_scaled(target, text, static_cast<float>(text_x), static_cast<float>(y),
				                           ts::item_stat_scale, ts::stat_color);
				y += stat_h;
			};
			stat_row(remaining_str);
			stat_row(stacks_str);
		}
		if (has_desc)
		{
			y += ts::section_gap;
			target.fill_rect(rect{text_x, y, box_w - 2 * ts::pad_x, 1}, ts::divider_color);
			y += 1 + ts::section_gap;
			for (const std::vector<spell_text::description_span>& line : lines)
			{
				float x = static_cast<float>(text_x);
				for (const spell_text::description_span& run : line)
				{
					body_font.draw_text_scaled(target, run.text, x, static_cast<float>(y), ts::item_desc_scale,
					                           run.emphasis ? ts::desc_value_color : ts::desc_color);
					x += static_cast<float>(ts::scaled_width(body_font, run.text, ts::item_desc_scale));
				}
				y += line_h;
			}
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void status_icon_bar::agent_widgets(std::vector<agent_widget>& out, const hud_mapper& to_screen) const
	{
		if (!to_screen)
		{
			return;
		}
		const std::size_t first = out.size();
		for (std::size_t i = 0; i < m_slots.size(); ++i)
		{
			const slot& which = m_slots[i];
			// The label is the name EXACTLY as the tooltip resolves it, so an un-localized status reports
			// raw the same way it draws. The value carries the polarity and the live countdown, which is
			// what a test actually asserts on ("is poison on the right, and is it ticking down?").
			const std::string label = status_name(which);
			std::string value = which.positive ? "positive" : "negative";
			if (const std::string text = spell_text::duration_text(remaining_ms_of(which.remaining_seconds));
			    !text.empty())
			{
				value.append(", ").append(text);
			}
			// THE PIE'S OWN TWO NUMBERS, so a test can assert the wedge without reading pixels: the ceiling
			// this instance was first seen with, and the swept fraction drawn from it. "no timer" is the
			// third state and says so outright rather than reporting a 0 that could be read as "just expired".
			if (which.ceiling_seconds > 0.0)
			{
				const double spent = std::clamp(1.0 - which.remaining_seconds / which.ceiling_seconds, 0.0, 1.0);
				value.append(std::format(", pie {:.2f} of {:.1f}s", spent, which.ceiling_seconds));
			}
			else
			{
				value.append(", no timer");
			}
			if (!which.has_symbol)
			{
				value.append(", no icon"); // the plate drew alone - say so rather than letting it read as art
			}
			add_widget_value(out, std::format("hud.status{}", i), widget_kind::slot, label,
			                 to_screen(which.area), std::move(value));
		}
		set_widget_owner(out, first, "screen:in_game");
	}
#endif

} // namespace hb::client
