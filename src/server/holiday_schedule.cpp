#include "server/holiday_schedule.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <nlohmann/json.hpp>

#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <exception>
#include <fstream>
#include <optional>
#include <string_view>
#include <sstream>
#include <string>

namespace hb::server
{

	namespace game = hb::shared::game;

	namespace
	{

		constexpr std::size_t date_text_size = 5; // "MM-DD"
		constexpr std::size_t month_digits = 2;
		constexpr std::size_t date_separator_at = 2;
		constexpr std::size_t day_digits_at = 3;
		constexpr int months_per_year = 12;
		// Fewest-to-most days a month can hold, February at its leap length: a window repeats every year.
		constexpr std::array<int, months_per_year> days_in_month = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
		constexpr int max_days_in_month = 31;
		// month * scale + day orders two calendar days within a year
		constexpr int month_scale = 100;

		int day_key(month_day day)
		{
			return day.month * month_scale + day.day;
		}

		bool read_digits(std::string_view text, int& value)
		{
			const char* const end = text.data() + text.size();
			const auto parsed = std::from_chars(text.data(), end, value);
			return parsed.ec == std::errc{} && parsed.ptr == end;
		}

		// "MM-DD" with a real month and a day that month can hold; nothing else.
		std::optional<month_day> parse_month_day(std::string_view text)
		{
			if (text.size() != date_text_size || text[date_separator_at] != '-')
			{
				return std::nullopt;
			}
			month_day parsed;
			if (!read_digits(text.substr(0, month_digits), parsed.month) ||
			    !read_digits(text.substr(day_digits_at), parsed.day))
			{
				return std::nullopt;
			}
			if (parsed.month < 1 || parsed.month > months_per_year || parsed.day < 1 ||
			    parsed.day > days_in_month[static_cast<std::size_t>(parsed.month - 1)])
			{
				return std::nullopt;
			}
			return parsed;
		}

		// The string field of an entry, or nullopt when absent or not a string.
		std::optional<std::string> string_field(const nlohmann::json& entry, const char* key)
		{
			const auto found = entry.find(key);
			if (found == entry.end() || !found->is_string())
			{
				return std::nullopt;
			}
			return found->get<std::string>();
		}

		// The integer field of an entry, or nullopt when absent or not a whole number.
		std::optional<int> integer_field(const nlohmann::json& entry, const char* key)
		{
			const auto found = entry.find(key);
			if (found == entry.end() || !found->is_number_integer())
			{
				return std::nullopt;
			}
			const std::int64_t value = found->get<std::int64_t>();
			constexpr std::int64_t reach = 1'000'000; // far past any sane offset; keeps the cast to int safe
			return value < -reach || value > reach ? std::nullopt : std::optional<int>(static_cast<int>(value));
		}

		// One authored entry into `entry`; empty when it is good, else why it is refused.
		std::string read_window(const nlohmann::json& source, holiday_schedule::window& entry)
		{
			if (!source.is_object())
			{
				return "it is not an object";
			}
			const std::optional<std::string> tag = string_field(source, "holiday");
			if (!tag.has_value())
			{
				return "it needs a string \"holiday\"";
			}
			entry.which = game::holiday_from_tag(*tag);
			if (entry.which == game::holiday::none)
			{
				return "unknown holiday '" + *tag + "'";
			}
			const bool fixed_form = source.contains("from") || source.contains("to");
			const bool easter_form = source.contains("easter_from") || source.contains("easter_to");
			if (fixed_form == easter_form)
			{
				return "it needs exactly one form: \"from\"+\"to\" or \"easter_from\"+\"easter_to\"";
			}
			if (fixed_form)
			{
				const std::optional<std::string> from_text = string_field(source, "from");
				const std::optional<std::string> to_text = string_field(source, "to");
				const std::optional<month_day> from = from_text.has_value() ? parse_month_day(*from_text) : std::nullopt;
				const std::optional<month_day> to = to_text.has_value() ? parse_month_day(*to_text) : std::nullopt;
				if (!from.has_value() || !to.has_value())
				{
					return "\"from\" and \"to\" must both be a real MM-DD";
				}
				entry.from = *from;
				entry.to = *to;
				return {};
			}
			const std::optional<int> from = integer_field(source, "easter_from");
			const std::optional<int> to = integer_field(source, "easter_to");
			constexpr int limit = holiday_schedule::easter_offset_limit;
			if (!from.has_value() || !to.has_value() || *from < holiday_schedule::easter_offset_floor || *to > limit || *from > *to)
			{
				return "\"easter_from\" and \"easter_to\" must be whole days from " +
				       std::to_string(holiday_schedule::easter_offset_floor) + " to " + std::to_string(limit) +
				       " of Easter, from <= to";
			}
			entry.easter_relative = true;
			entry.easter_from = *from;
			entry.easter_to = *to;
			return {};
		}

		// Days from Easter Sunday of `day`'s own year to `day` (negative before it).
		int days_from_easter(month_day day)
		{
			namespace chrono = std::chrono;
			const month_day easter = holiday_schedule::easter_sunday(day.year);
			const auto ordinal = [](month_day value)
			{
				return chrono::sys_days{chrono::year{value.year} / chrono::month{static_cast<unsigned>(value.month)} /
				                        chrono::day{static_cast<unsigned>(value.day)}};
			};
			return static_cast<int>((ordinal(day) - ordinal(easter)).count());
		}

		bool covers(const holiday_schedule::window& entry, month_day day)
		{
			if (entry.easter_relative)
			{
				if (day.year <= 0)
				{
					return false;
				}
				const int offset = days_from_easter(day);
				return offset >= entry.easter_from && offset <= entry.easter_to;
			}
			const int key = day_key(day);
			const int from = day_key(entry.from);
			const int to = day_key(entry.to);
			return from <= to ? key >= from && key <= to : key >= from || key <= to;
		}

	} // namespace

	std::size_t holiday_schedule::load_file(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
		{
			log::warning("holidays: '{}' not found - no holidays are scheduled", file.string());
			m_windows.clear();
			return 0;
		}
		std::ostringstream text;
		text << stream.rdbuf();
		return parse(text.str(), file.string());
	}

	std::size_t holiday_schedule::parse(std::string_view text, std::string_view source)
	{
		m_windows.clear();
		nlohmann::json document;
		try
		{
			// allow_exceptions=true, ignore_comments=true
			document = nlohmann::json::parse(std::string(text), nullptr, true, true);
		}
		catch (const std::exception& failure)
		{
			log::warning("holidays: '{}' is not valid json - no holidays are scheduled ({})", source, failure.what());
			return 0;
		}
		const auto list = document.is_object() ? document.find("holidays") : document.end();
		if (!document.is_object() || list == document.end() || !list->is_array())
		{
			log::warning("holidays: '{}' has no \"holidays\" array - no holidays are scheduled", source);
			return 0;
		}
		std::size_t index = 0;
		for (const nlohmann::json& entry : *list)
		{
			const std::size_t at = index++;
			window parsed;
			const std::string refusal = read_window(entry, parsed);
			if (!refusal.empty())
			{
				log::warning("holidays: '{}' entry {} is skipped: {}", source, at, refusal);
				continue;
			}
			m_windows.push_back(parsed);
		}
		return m_windows.size();
	}

	game::holiday holiday_schedule::scheduled_on(month_day day) const
	{
		for (const window& entry : m_windows)
		{
			if (covers(entry, day))
			{
				return entry.which;
			}
		}
		return game::holiday::none;
	}

	void holiday_schedule::force(game::holiday forced_holiday)
	{
		m_forced = forced_holiday;
	}

	void holiday_schedule::clear_forced()
	{
		m_forced.reset();
	}

	bool holiday_schedule::is_forced() const
	{
		return m_forced.has_value();
	}

	game::holiday holiday_schedule::active() const
	{
		return m_active;
	}

	bool holiday_schedule::refresh(month_day today)
	{
		const game::holiday wanted = m_forced.value_or(scheduled_on(today));
		if (wanted == m_active)
		{
			return false;
		}
		m_active = wanted;
		return true;
	}

	std::size_t holiday_schedule::window_count() const
	{
		return m_windows.size();
	}

	month_day holiday_schedule::local_today()
	{
		namespace chrono = std::chrono;
		chrono::year_month_day date;
		try
		{
			const chrono::zoned_time local{chrono::current_zone(), chrono::system_clock::now()};
			date = chrono::year_month_day{chrono::floor<chrono::days>(local.get_local_time())};
		}
		catch (const std::exception&)
		{
			// no time-zone database: the UTC day is the best calendar this host has
			date = chrono::year_month_day{chrono::floor<chrono::days>(chrono::system_clock::now())};
		}
		return {.month = static_cast<int>(static_cast<unsigned>(date.month())),
		        .day = static_cast<int>(static_cast<unsigned>(date.day())),
		        .year = static_cast<int>(date.year())};
	}

	month_day holiday_schedule::easter_sunday(int year)
	{
		// Meeus/Jones/Butcher: the Gregorian computus in integer arithmetic. The constants are the algorithm's.
		constexpr int metonic_cycle = 19;   // years until the moon repeats its dates
		constexpr int century = 100;
		constexpr int leap_cycle = 4;
		constexpr int lunar_correction_period = 25;
		constexpr int lunar_correction_offset = 8;
		constexpr int solar_correction_period = 3;
		constexpr int epact_base = 15;
		constexpr int lunar_month_days = 30;
		constexpr int week_days = 7;
		constexpr int weekday_base = 32;
		constexpr int overflow_divisor = 451;
		constexpr int overflow_weight = 22;
		constexpr int epact_weight = 11;
		constexpr int march_offset = 114;
		constexpr int march_days = 31; // March has 31 days: the quotient is the month, the remainder the day
		constexpr int pair_weight = 2;
		const int golden = year % metonic_cycle;
		const int century_part = year / century;
		const int year_part = year % century;
		const int century_leaps = century_part / leap_cycle;
		const int century_rest = century_part % leap_cycle;
		const int lunar_fix = (century_part + lunar_correction_offset) / lunar_correction_period;
		const int solar_fix = (century_part - lunar_fix + 1) / solar_correction_period;
		const int epact = (metonic_cycle * golden + century_part - century_leaps - solar_fix + epact_base) % lunar_month_days;
		const int year_leaps = year_part / leap_cycle;
		const int year_rest = year_part % leap_cycle;
		const int weekday = (weekday_base + pair_weight * century_rest + pair_weight * year_leaps - epact - year_rest) % week_days;
		const int overflow = (golden + epact_weight * epact + overflow_weight * weekday) / overflow_divisor;
		const int shifted = epact + weekday - week_days * overflow + march_offset;
		return {.month = shifted / march_days, .day = shifted % march_days + 1, .year = year};
	}

#ifdef DEF_CLAUDE_TESTING

	bool holiday_schedule::self_test()
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr std::string_view good =
			R"({"holidays": [{"holiday": "halloween", "from": "10-24", "to": "10-31"},)"
			R"( {"holiday": "day_of_dead", "from": "11-01", "to": "11-02"}]})";
		holiday_schedule schedule;
		check(schedule.parse(good, "self-test good") == 2 && schedule.window_count() == 2,
		      "holidays: the authored shape loads both windows");
		const auto on = [&](int month, int day) { return schedule.scheduled_on({.month = month, .day = day}); };
		check(on(10, 23) == game::holiday::none && on(10, 24) == game::holiday::halloween &&
		          on(10, 31) == game::holiday::halloween && on(11, 1) == game::holiday::day_of_dead &&
		          on(11, 2) == game::holiday::day_of_dead && on(11, 3) == game::holiday::none && on(6, 15) == game::holiday::none,
		      "holidays: windows are inclusive at both edges, the day outside each is none");

		constexpr std::string_view wrapping =
			R"({"holidays": [{"holiday": "christmas", "from": "12-20", "to": "01-05"}]})";
		holiday_schedule wrapped;
		check(wrapped.parse(wrapping, "self-test wrap") == 1, "holidays: a window past the year end loads");
		const auto wrapped_on = [&](int month, int day) { return wrapped.scheduled_on({.month = month, .day = day}); };
		check(wrapped_on(12, 19) == game::holiday::none && wrapped_on(12, 20) == game::holiday::christmas &&
		          wrapped_on(12, 31) == game::holiday::christmas && wrapped_on(1, 1) == game::holiday::christmas &&
		          wrapped_on(1, 5) == game::holiday::christmas && wrapped_on(1, 6) == game::holiday::none,
		      "holidays: a wrapping window holds from its start to the year end and from January to its end");

		constexpr std::string_view mixed =
			R"({"holidays": [{"holiday": "nonsense", "from": "10-01", "to": "10-02"},)"
			R"( {"holiday": "none", "from": "10-01", "to": "10-02"},)"
			R"( {"holiday": "easter", "from": "13-01", "to": "13-02"},)"
			R"( {"holiday": "easter", "from": "02-30", "to": "03-01"},)"
			R"( {"holiday": "easter", "from": "4-1", "to": "04-02"},)"
			R"( {"holiday": "easter", "from": "04-01"},)"
			R"( 7,)"
			R"( {"holiday": "carnival", "from": "02-28", "to": "03-02"},)"
			R"( {"holiday": "easter", "from": "03-01", "to": "03-05"}]})";
		holiday_schedule bad;
		check(bad.parse(mixed, "self-test bad") == 2, "holidays: every bad entry is skipped and the good ones kept");
		check(bad.scheduled_on({.month = 3, .day = 1}) == game::holiday::carnival &&
		          bad.scheduled_on({.month = 3, .day = 3}) == game::holiday::easter,
		      "holidays: where windows overlap the first entry wins");
		// Easter Sunday by the computus, the two ends of the Gregorian range included (earliest Mar 22, latest Apr 25).
		const auto easter_is = [](int year, int month, int day)
		{ return holiday_schedule::easter_sunday(year) == month_day{.month = month, .day = day, .year = year}; };
		check(easter_is(2025, 4, 20) && easter_is(2026, 4, 5) && easter_is(2027, 3, 28) && easter_is(2028, 4, 16) &&
		          easter_is(2038, 4, 25) && easter_is(2285, 3, 22),
		      "holidays: Easter Sunday for 2025, 2026, 2027, 2028, 2038 (latest) and 2285 (earliest)");

		// The authored file's five windows: fixed and Easter-relative, none overlapping.
		constexpr std::string_view authored =
			R"({"holidays": [{"holiday": "christmas", "from": "12-18", "to": "12-26"},)"
			R"( {"holiday": "easter", "easter_from": -2, "easter_to": 1},)"
			R"( {"holiday": "carnival", "easter_from": -52, "easter_to": -47},)"
			R"( {"holiday": "halloween", "from": "10-24", "to": "10-31"},)"
			R"( {"holiday": "day_of_dead", "from": "11-01", "to": "11-02"}]})";
		holiday_schedule real;
		check(real.parse(authored, "self-test authored") == 5, "holidays: the Easter-relative form loads beside the fixed one");
		const auto in = [&](int year, int month, int day)
		{ return real.scheduled_on({.month = month, .day = day, .year = year}); };
		using game::holiday;
		check(in(2027, 12, 17) == holiday::none && in(2027, 12, 18) == holiday::christmas &&
		          in(2027, 12, 26) == holiday::christmas && in(2027, 12, 27) == holiday::none,
		      "holidays: Christmas holds Dec 18 to Dec 26 inclusive");
		check(in(2027, 3, 25) == holiday::none && in(2027, 3, 26) == holiday::easter && in(2027, 3, 28) == holiday::easter &&
		          in(2027, 3, 29) == holiday::easter && in(2027, 3, 30) == holiday::none,
		      "holidays: Easter 2027 (Sunday Mar 28) is Good Friday Mar 26 to Easter Monday Mar 29");
		check(in(2028, 4, 13) == holiday::none && in(2028, 4, 14) == holiday::easter && in(2028, 4, 17) == holiday::easter &&
		          in(2028, 4, 18) == holiday::none,
		      "holidays: Easter 2028 (Sunday Apr 16) is Apr 14 to Apr 17");
		check(in(2027, 2, 3) == holiday::none && in(2027, 2, 4) == holiday::carnival && in(2027, 2, 9) == holiday::carnival &&
		          in(2027, 2, 10) == holiday::none,
		      "holidays: Carnival 2027 is the six days up to Shrove Tuesday Feb 9");
		check(in(2028, 2, 23) == holiday::none && in(2028, 2, 24) == holiday::carnival &&
		          in(2028, 2, 29) == holiday::carnival && in(2028, 3, 1) == holiday::none,
		      "holidays: Carnival 2028 (leap) ends on Shrove Tuesday Feb 29");
		check(in(2025, 2, 26) == holiday::none && in(2025, 2, 27) == holiday::carnival &&
		          in(2025, 2, 28) == holiday::carnival && in(2025, 3, 1) == holiday::carnival &&
		          in(2025, 3, 4) == holiday::carnival && in(2025, 3, 5) == holiday::none,
		      "holidays: Carnival 2025 crosses from February into March");
		check(real.scheduled_on({.month = 3, .day = 27}) == holiday::none,
		      "holidays: an Easter-relative window never matches a day with no year");

		constexpr std::string_view bad_easter =
			R"({"holidays": [{"holiday": "easter", "from": "03-01", "to": "03-02", "easter_from": -2, "easter_to": 1},)"
			R"( {"holiday": "easter", "easter_from": -2},)"
			R"( {"holiday": "easter", "easter_to": 1},)"
			R"( {"holiday": "easter", "from": "03-01", "easter_to": 1},)"
			R"( {"holiday": "easter", "easter_from": "-2", "easter_to": 1},)"
			R"( {"holiday": "easter", "easter_from": -1.5, "easter_to": 1},)"
			R"( {"holiday": "easter", "easter_from": -81, "easter_to": 1},)"
			R"( {"holiday": "easter", "easter_from": -2, "easter_to": 101},)"
			R"( {"holiday": "easter", "easter_from": 1, "easter_to": -1},)"
			R"( {"holiday": "easter"}]})";
		holiday_schedule floor_entry;
		check(floor_entry.parse(R"({"holidays": [{"holiday": "easter", "easter_from": -80, "easter_to": 100}]})", "self-test floor") == 1,
		      "holidays: the in-year floor (-80) and the upper limit (100) are accepted");
		holiday_schedule refused;
		check(refused.parse(bad_easter, "self-test bad easter") == 0,
		      "holidays: mixed, missing, non-integer, out-of-range and reversed Easter entries are all skipped");

		holiday_schedule broken;
		check(broken.parse("{not json", "self-test broken") == 0 && broken.parse("[]", "self-test array") == 0 &&
		          broken.scheduled_on({.month = 10, .day = 25}) == game::holiday::none,
		      "holidays: an unreadable document leaves no holidays");
		check(broken.load_file(std::filesystem::path("holidays_that_do_not_exist.json")) == 0,
		      "holidays: a missing file leaves no holidays");

		const month_day inside = {.month = 10, .day = 25};
		const month_day outside = {.month = 6, .day = 15};
		const bool entered = schedule.refresh(inside);
		const bool unchanged = !schedule.refresh(inside);
		const bool left = schedule.refresh(outside);
		check(entered && unchanged && left && schedule.active() == game::holiday::none,
		      "holidays: refresh answers true only when the active holiday changed");
		schedule.force(game::holiday::easter);
		const bool forced = schedule.refresh(outside);
		const bool held = !schedule.refresh(inside);
		schedule.clear_forced();
		const bool returned = schedule.refresh(inside);
		check(forced && held && returned && !schedule.is_forced() && schedule.active() == game::holiday::halloween,
		      "holidays: a forced holiday holds over the schedule until it is cleared");
		const month_day today = holiday_schedule::local_today();
		check(today.year > 0 && today.month >= 1 && today.month <= months_per_year && today.day >= 1 && today.day <= max_days_in_month,
		      "holidays: the local calendar day is a real MM-DD");

		net::world_enter_response enter;
		enter.result = net::world_enter_result::ok;
		enter.character_id = 0x00ABCDEF;
		enter.holiday = static_cast<std::uint8_t>(game::holiday::day_of_dead);
		const net::message enter_wire = enter.serialize();
		const std::optional<net::world_enter_response> enter_back = net::world_enter_response::deserialize(enter_wire);
		// HB-0752 appended the fixed layout_name after the holiday byte
		// HB-0757 appended the u32 map_id after it
		constexpr std::size_t layout_tail_bytes = net::map_name_size + sizeof(std::uint32_t);
		check(enter_back.has_value() && enter_back->holiday == static_cast<std::uint8_t>(game::holiday::day_of_dead) &&
		          enter_back->character_id == enter.character_id && enter_wire.payload.size() > layout_tail_bytes &&
		          enter_wire.payload[enter_wire.payload.size() - layout_tail_bytes - 1] ==
		              static_cast<std::uint8_t>(game::holiday::day_of_dead),
		      "holiday wire: world_enter_response carries the holiday as the byte before its layout name");
		net::world_enter_response skewed = enter;
		skewed.result = net::world_enter_result::clock_skew;
		skewed.server_window = 0x01020304;
		const std::optional<net::world_enter_response> skewed_back = net::world_enter_response::deserialize(skewed.serialize());
		check(skewed_back.has_value() && skewed_back->server_window == skewed.server_window &&
		          skewed_back->holiday == enter.holiday,
		      "holiday wire: a clock_skew response keeps its window and the holiday behind it");
		net::message older = enter_wire;
		older.payload.resize(older.payload.size() - layout_tail_bytes - 1);
		const std::optional<net::world_enter_response> older_back = net::world_enter_response::deserialize(older);
		check(older_back.has_value() && older_back->holiday == 0 && older_back->character_id == enter.character_id,
		      "holiday wire: a world_enter_response without the byte still parses, holiday none");

		// HB-0752: layout_name, empty and set, on both messages that name a map
		constexpr std::uint32_t own_map_id = 0x00010203;
		net::world_enter_response laid = enter;
		laid.map_name = "awarehouse2";
		laid.layout_name = "ewarehouse2";
		laid.map_id = own_map_id;
		net::world_enter_response skewed_laid = laid;
		skewed_laid.result = net::world_enter_result::clock_skew;
		skewed_laid.server_window = 0x01020304;
		const std::optional<net::world_enter_response> skewed_laid_back =
			net::world_enter_response::deserialize(skewed_laid.serialize());
		const std::optional<net::world_enter_response> laid_back = net::world_enter_response::deserialize(laid.serialize());
		net::world_warp warp;
		warp.map_name = "awarehouse2";
		const std::optional<net::world_warp> warp_empty = net::world_warp::deserialize(warp.serialize());
		warp.layout_name = "ewarehouse2";
		warp.map_id = own_map_id;
		const std::optional<net::world_warp> warp_set = net::world_warp::deserialize(warp.serialize());
		check(enter_back.has_value() && enter_back->layout_name.empty() && laid_back.has_value() &&
		          laid_back->layout_name == "ewarehouse2" && laid_back->map_name == "awarehouse2" &&
		          laid_back->holiday == enter.holiday && older_back.has_value() && older_back->layout_name.empty() &&
		          warp_empty.has_value() && warp_empty->layout_name.empty() && warp_empty->map_name == "awarehouse2" &&
		          warp_set.has_value() && warp_set->layout_name == "ewarehouse2" && warp_set->map_name == "awarehouse2",
		      "layout wire: world_enter_response and world_warp round-trip an empty and a set layout_name");
		net::message without_id = laid.serialize();
		without_id.payload.resize(without_id.payload.size() - sizeof(std::uint32_t));
		const std::optional<net::world_enter_response> without_id_back = net::world_enter_response::deserialize(without_id);
		check(without_id_back.has_value() && without_id_back->map_id == 0 && without_id_back->layout_name == "ewarehouse2",
		      "map id wire: a world_enter_response without the trailing id still parses, map_id 0");
		check(enter_back.has_value() && enter_back->map_id == 0 && warp_empty.has_value() && warp_empty->map_id == 0 &&
		          laid_back.has_value() && laid_back->map_id == own_map_id && warp_set.has_value() &&
		          warp_set->map_id == own_map_id && skewed_laid_back.has_value() &&
		          skewed_laid_back->map_id == own_map_id && skewed_laid_back->server_window == skewed_laid.server_window &&
		          skewed_laid_back->layout_name == "ewarehouse2" && skewed_laid_back->holiday == enter.holiday,
		      "map id wire: world_enter_response and world_warp carry the map's own id after layout_name (absent = 0), "
		      "also behind a clock_skew window");

		net::holiday_changed changed;
		changed.holiday = static_cast<std::uint8_t>(game::holiday::halloween);
		const net::message changed_wire = changed.serialize();
		const std::optional<net::holiday_changed> changed_back = net::holiday_changed::deserialize(changed_wire);
		net::message trailing = changed_wire;
		trailing.payload.push_back(0);
		net::message short_body = changed_wire;
		short_body.payload.pop_back();
		check(static_cast<std::uint16_t>(net::message_id::holiday_changed) == 0x0236 && changed_wire.payload.size() == net::message_id_size + 1 &&
		          changed_back.has_value() && changed_back->holiday == changed.holiday &&
		          !net::holiday_changed::deserialize(trailing).has_value() &&
		          !net::holiday_changed::deserialize(short_body).has_value(),
		      "holiday wire: holiday_changed is id 0x0236 + one byte, round-trips, refuses a trailing or short body");
		return check.ok();
	}

#endif

} // namespace hb::server
