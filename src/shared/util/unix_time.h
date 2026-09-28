#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace hb::shared::util
{

	// WALL-CLOCK TIME AS THE DATABASES AND THE WIRE CARRY IT (standards wave, user decision 2026-09-16).
	//
	// EVERY TIMESTAMP A DATABASE STORES IS WHOLE SECONDS SINCE THE UNIX EPOCH, UTC - accounts.created_at and
	// last_login_at, characters.created_at, player_items.obtained_when and last_updated, buyback_history.sold_at,
	// ground_items.dropped_at / despawn_at / owner_protect_until. Before this wave player.db and gamedata.db mixed
	// seconds and milliseconds column by column, and nothing but a comment said which a column held.
	//
	// THE WIRE KEEPS MILLISECONDS where it always carried them (ground_item_appeared.owner_protect_until), so the
	// one conversion between the two lives here as well, and nowhere else.
	//
	// THESE ARE std::chrono TIME POINTS, NOT BARE INTEGERS, on purpose. C++20 defines system_clock as Unix time,
	// so a sys_seconds IS a Unix-seconds instant - and the compiler refuses to hand one to something that wants
	// milliseconds, a duration, or a steady_clock reading. The bare std::int64_t only exists at the two edges:
	// the database column (to_db / unix_seconds_from_db) and the wire field (to_wire_millis).
	//
	// MILLISECONDS SURVIVE IN MEMORY ONLY: an in-memory cooldown (client_session::effect_cooldown_until_ms) and
	// the `now` a whole-second deadline is computed from. Nothing persisted is ever a unix_millis.
	using unix_seconds = std::chrono::sys_seconds;
	using unix_millis = std::chrono::sys_time<std::chrono::milliseconds>;

	// NOW, to the millisecond. For comparisons against a deadline and for in-memory cooldowns.
	[[nodiscard]] inline unix_millis now_unix_millis()
	{
		return std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
	}

	// NOW, as the instant a thing HAPPENED is stored: FLOORED, so a row never claims a second that had not yet
	// begun when it was written.
	[[nodiscard]] inline unix_seconds now_unix_seconds()
	{
		return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
	}

	// WHEN A WINDOW CLOSES, as a deadline is stored: the window of `length` opened at `start`, CEILED to the
	// whole second. A deadline therefore never closes a window EARLIER than the length it was given - a
	// 15 000 ms owner window lasts between 15 and 16 seconds, never 14.x. The rounding is always against
	// ending early, because an item that despawns or unlocks a moment before its configured time is a bug a
	// player can see, and one that lingers under a second longer is not.
	[[nodiscard]] constexpr unix_seconds deadline_after(unix_millis start, std::chrono::milliseconds length)
	{
		return std::chrono::ceil<std::chrono::seconds>(start + length);
	}

	// -- the database edge: an INTEGER column holding Unix seconds.

	[[nodiscard]] constexpr std::int64_t to_db(unix_seconds at)
	{
		return at.time_since_epoch().count();
	}

	[[nodiscard]] constexpr unix_seconds unix_seconds_from_db(std::int64_t stored)
	{
		return unix_seconds{std::chrono::seconds{stored}};
	}

	// -- the wire edge: an unsigned epoch-millisecond field. A pre-epoch instant (never produced, but a corrupt
	// row could hold one) clamps to 0 rather than wrapping to a date in the far future.
	[[nodiscard]] constexpr std::uint64_t to_wire_millis(unix_seconds at)
	{
		const std::int64_t millis = std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
		return static_cast<std::uint64_t>(std::max<std::int64_t>(0, millis));
	}

} // namespace hb::shared::util
