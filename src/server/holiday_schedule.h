#pragma once

#include "shared/game/holiday.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace hb::server
{

	// A calendar day. The fixed windows repeat every year and ignore `year`; an Easter-relative window needs it (0 = not
	// known, which no Easter-relative window matches).
	struct month_day
	{
		int month = 1;
		int day = 1;
		int year = 0;

		[[nodiscard]] bool operator==(const month_day&) const = default;
	};

	// HB-0751: which holiday the world wears now. The windows come from holidays.json (authored, loaded at boot);
	// a GM can force a holiday over the schedule. The world asks refresh() on a slow cadence and tells its clients
	// when it answers true.
	class holiday_schedule
	{
	public:
		// <assets>/data/holidays.json
		static constexpr std::string_view directory_name = "data";
		static constexpr std::string_view file_name = "holidays.json";
		// How often the world re-evaluates the date: a rollover needs no finer than this.
		static constexpr double check_interval_seconds = 60.0;

		// How far an Easter-relative offset may reach after Easter Sunday, in days. A window is judged within Easter's
		// own year, so an offset reaching into another year would never be seen.
		static constexpr int easter_offset_limit = 100;
		// The most an offset may reach BEFORE Easter Sunday: the earliest Easter (Mar 22) is day 81 of the year, so -80
		// is Jan 1; anything lower could reach the previous year and would never match, so it is refused instead.
		static constexpr int easter_offset_floor = -80;

		// Fixed form: "from"/"to" as MM-DD. Moveable form: "easter_from"/"easter_to", whole days from Easter Sunday
		// (negative before it), computed each year.
		struct window
		{
			hb::shared::game::holiday which = hb::shared::game::holiday::none;
			month_day from;
			month_day to; // inclusive; before `from` means the window wraps the year end
			bool easter_relative = false;
			int easter_from = 0; // inclusive, <= easter_to
			int easter_to = 0;
		};

		// Reads the file; a missing file is logged once and leaves no holidays. Returns the windows kept.
		std::size_t load_file(const std::filesystem::path& file);

		// Reads authored json text. A bad entry is logged (with `source`) and skipped; an unreadable document
		// leaves no windows. Returns the windows kept.
		std::size_t parse(std::string_view text, std::string_view source);

		// The first window holding the day, else none (the schedule alone, ignoring a forced holiday).
		[[nodiscard]] hb::shared::game::holiday scheduled_on(month_day day) const;

		// A GM override: the forced holiday holds until clear_forced().
		void force(hb::shared::game::holiday forced_holiday);
		void clear_forced();
		[[nodiscard]] bool is_forced() const;

		// The holiday in force as of the last refresh (none before the first).
		[[nodiscard]] hb::shared::game::holiday active() const;

		// Re-evaluates for `today`; true when the active holiday changed.
		[[nodiscard]] bool refresh(month_day today);

		[[nodiscard]] std::size_t window_count() const;

		// The server's local calendar day.
		[[nodiscard]] static month_day local_today();

		// Easter Sunday of a Gregorian year (the Meeus/Jones/Butcher computus), year set.
		[[nodiscard]] static month_day easter_sunday(int year);

#ifdef DEF_CLAUDE_TESTING
		// json parse (fixed, wrap-around, Easter-relative, bad entries), the computus, the day lookup at the window
		// edges (fixed and Easter-relative), the force override, and the world_enter_response / holiday_changed wire round-trips.
		[[nodiscard]] static bool self_test();
#endif

	private:
		std::vector<window> m_windows;
		std::optional<hb::shared::game::holiday> m_forced;
		hb::shared::game::holiday m_active = hb::shared::game::holiday::none;
	};

} // namespace hb::server
