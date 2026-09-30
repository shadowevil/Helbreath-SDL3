#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace hb::shared::util
{

	// WALL-CLOCK TIME (user decision, 2026-09-16): every stored timestamp is whole UTC Unix SECONDS, the wire keeps
	// milliseconds where it had them, and std::chrono types keep the two apart; bare integers only at the edges.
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

	// WHEN A WINDOW CLOSES, CEILED to the whole second, so a deadline never ends a window early (a 15 000 ms window
	// lasts 15-16 s, never 14.x).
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
