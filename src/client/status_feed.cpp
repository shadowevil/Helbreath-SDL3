#include "status_feed.h"

#include "font.h"
#include "game_settings.h"
#include "lang.h"
#include "ui_colors.h"

#include <algorithm>
#include <utility>

namespace hb::client
{
	status_feed::status_feed(screen_context& context)
		: m_context(context)
	{
	}

	void status_feed::push(status_kind kind, std::string_view lang_id, std::vector<std::string> arguments)
	{
		add(kind, rich_text::parse(lang::get(lang_id), arguments));
	}

	void status_feed::push_inked(status_kind kind, std::string_view lang_id, std::vector<std::string> arguments,
	                             std::size_t inked_argument, const std::optional<color>& ink)
	{
		std::vector<std::optional<color>> inks(inked_argument + 1);
		inks[inked_argument] = ink;
		add(kind, rich_text::parse(lang::get(lang_id), arguments, inks));
	}

	void status_feed::push_plain(status_kind kind, std::string text)
	{
		add(kind, rich_text::parse(text, {}, rich_text::no_syntax));
	}

	void status_feed::add(status_kind kind, std::vector<rich_text::span> spans, face_family family)
	{
		if (spans.empty())
		{
			return;
		}
		entry line;
		line.kind = kind;
		line.family = family;
		line.spans = std::move(spans);
		line.life_seconds = life_setting();
		m_wrap_width = area().width;
		line.laid = rich_text::layout(line.spans, face_set(family), m_wrap_width);
		m_entries.push_back(std::move(line));
		while (m_entries.size() > max_entries)
		{
			m_entries.pop_front();
		}
	}

	void status_feed::clear()
	{
		m_entries.clear();
	}

	void status_feed::update(double step_seconds)
	{
		for (entry& line : m_entries)
		{
			line.age_seconds += step_seconds;
		}
		std::erase_if(m_entries, [](const entry& line) { return line.age_seconds >= line.life_seconds; });
		settle(step_seconds);
	}

	void status_feed::render(renderer& target)
	{
		if (m_entries.empty())
		{
			return;
		}
		const rect bounds = area();
		if (bounds.width != m_wrap_width)
		{
			// the window resized: rewrap once at the new width, never per frame
			m_wrap_width = bounds.width;
			for (entry& line : m_entries)
			{
				line.laid = rich_text::layout(line.spans, face_set(line.family), m_wrap_width);
			}
			settle(0.0);
		}
		for (const entry& line : m_entries)
		{
			const double alpha = alpha_of(line);
			if (alpha <= 0.0)
			{
				continue;
			}
			rich_text::draw(target, line.laid, face_set(line.family), bounds.x, bounds.width, line.top,
			                rich_text::align::centre,
			                ink_of(line.kind), ui_colors::status_feed_shadow, alpha);
		}
	}

	rect status_feed::area() const
	{
		const int ui_width = m_context.target.ui_width();
		const int ui_height = m_context.target.ui_height();
		const int width = ui_width / area_width_divisor;
		return rect{(ui_width - width) / 2, area_top_margin, width, ui_height / area_height_divisor - area_top_margin};
	}

	rich_text::faces status_feed::face_set(face_family family) const
	{
		if (family == face_family::title)
		{
			return rich_text::faces{m_context.font_title, nullptr, nullptr, &m_context.font_emoji};
		}
		// the general label pair (10px, two steps under the 14px body with a real bold twin: 14 -> 13 -> 10), so the
		// feed reads as a quiet layer over the windows it crosses
		return rich_text::faces{m_context.font_general_label, &m_context.font_general_label_bold, nullptr,
		                        &m_context.font_emoji};
	}

	void status_feed::settle(double step_seconds)
	{
		const rect bounds = area();
		const float area_top = static_cast<float>(bounds.y);
		float bottom = static_cast<float>(bounds.y + bounds.height);
		const double closing = std::clamp(step_seconds * slide_rate, 0.0, 1.0);
		// newest at the bottom: walk back from it, each line sitting its own height plus the gap above the last
		for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it)
		{
			const float place = bottom - static_cast<float>(it->laid.height);
			bottom = place - static_cast<float>(entry_gap);
			if (!it->placed)
			{
				it->top = place;
				it->placed = true;
			}
			else
			{
				it->top += static_cast<float>((place - it->top) * closing);
			}
			// no room left for it: an overflowing line starts its fade now rather than at its full life
			const double fade_now = it->age_seconds + fade_out_seconds;
			if (place < area_top && fade_now < it->life_seconds)
			{
				it->life_seconds = fade_now;
			}
		}
	}

	double status_feed::life_setting() const
	{
		return std::max(m_context.game.status_feed_seconds, min_life_seconds);
	}

	double status_feed::alpha_of(const entry& line)
	{
		const double in = std::clamp(line.age_seconds / fade_in_seconds, 0.0, 1.0);
		const double out = std::clamp((line.life_seconds - line.age_seconds) / fade_out_seconds, 0.0, 1.0);
		return std::min(in, out);
	}

	color status_feed::ink_of(status_kind kind)
	{
		switch (kind)
		{
		case status_kind::loot:
			return ui_colors::status_feed_loot;
		case status_kind::warning:
			return ui_colors::status_feed_warning;
		case status_kind::alert:
			return ui_colors::status_feed_alert;
		case status_kind::progress:
			return ui_colors::status_feed_progress;
		case status_kind::world:
			return ui_colors::status_feed_world;
		case status_kind::info:
		default:
			return ui_colors::status_feed_info;
		}
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<status_feed::line_snapshot> status_feed::snapshot() const
	{
		std::vector<line_snapshot> lines;
		for (const entry& line : m_entries)
		{
			line_snapshot shot{line.kind, rich_text::plain_text(line.spans), {},
			                   static_cast<int>(line.laid.rows.size()), line.top, alpha_of(line)};
			for (const rich_text::span& part : line.spans)
			{
				if (part.face == rich_text::weight::bold)
				{
					shot.bold.push_back(part.text);
				}
			}
			lines.push_back(std::move(shot));
		}
		return lines;
	}

	std::string_view status_feed::kind_name(status_kind kind)
	{
		switch (kind)
		{
		case status_kind::loot:
			return "loot";
		case status_kind::warning:
			return "warning";
		case status_kind::alert:
			return "alert";
		case status_kind::progress:
			return "progress";
		case status_kind::world:
			return "world";
		case status_kind::info:
		default:
			return "info";
		}
	}

	bool status_feed::push_markup_for_test(std::string_view kind, std::string_view text, std::string_view face_name)
	{
		constexpr std::string_view title_name = "title";
		constexpr std::string_view body_name = "body";
		if (face_name != title_name && face_name != body_name)
		{
			return false;
		}
		const face_family family = face_name == title_name ? face_family::title : face_family::body;
		for (const status_kind candidate : {status_kind::info, status_kind::loot, status_kind::warning,
		                                    status_kind::alert, status_kind::progress, status_kind::world})
		{
			if (kind_name(candidate) == kind)
			{
				add(candidate, rich_text::parse(text, {}), family);
				return true;
			}
		}
		return false;
	}
#endif

} // namespace hb::client
