#pragma once

#include "renderer.h" // the caret block

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace hb::client
{

	// A typewriter reveal for UI text (the NPC dialogue bar): a silent HOLD, then a steady per-second reveal, and the
	// caret block that trails the reveal head, blinking slowly on the same clock. The owner draws and wraps the text.
	class ui_typewriter
	{
	public:
		static constexpr double caret_blink_seconds = 1.0; // on this long, then off this long
		static constexpr double caret_period_seconds = 2.0 * caret_blink_seconds; // one on phase plus one off phase
		static constexpr int caret_width = 6;
		static constexpr int caret_height_inset = 2; // the caret block is the line height minus this

		ui_typewriter(double hold_seconds, double chars_per_second)
			: m_hold_seconds(hold_seconds), m_chars_per_second(chars_per_second)
		{
		}

		// arm a new message of `total_units` revealable units (rich_text::visible_units: markup costs none); the
		// hold and the caret's blink restart, then the reveal runs across them
		void begin(std::size_t total_units)
		{
			m_total = total_units;
			m_elapsed_seconds = 0.0;
		}

		void update(double step_seconds) { m_elapsed_seconds += step_seconds; }

		// how many characters of the message may be shown right now (0 during the hold)
		[[nodiscard]] std::size_t visible_count() const
		{
			if (m_elapsed_seconds <= m_hold_seconds)
			{
				return 0;
			}
			const double revealed = (m_elapsed_seconds - m_hold_seconds) * m_chars_per_second;
			return std::min(m_total, static_cast<std::size_t>(revealed));
		}

		// the reveal has parked: the whole message is visible
		[[nodiscard]] bool done() const { return visible_count() >= m_total; }

		// HB-0772: the caret block at the reveal head (`x`, `y` = the head's line top), drawn in its on phase only
		void draw_caret(renderer& target, int x, int y, int line_height, const color& ink) const
		{
			if (std::fmod(m_elapsed_seconds, caret_period_seconds) >= caret_blink_seconds)
			{
				return;
			}
			target.fill_rect(rect{x, y, caret_width, line_height - caret_height_inset}, ink);
		}

	private:
		std::size_t m_total = 0;
		double m_hold_seconds = 0.0;
		double m_chars_per_second = 0.0;
		double m_elapsed_seconds = 0.0;
	};

} // namespace hb::client
