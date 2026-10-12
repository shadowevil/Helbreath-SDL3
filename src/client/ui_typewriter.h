#pragma once

#include <algorithm>
#include <cstddef>

namespace hb::client
{

	// A typewriter reveal for UI text (the NPC dialogue bar): a silent HOLD, then a steady per-second reveal.
	// Pure timing - the owner draws and wraps the text.
	class ui_typewriter
	{
	public:
		ui_typewriter(double hold_seconds, double chars_per_second)
			: m_hold_seconds(hold_seconds), m_chars_per_second(chars_per_second)
		{
		}

		// arm a new message of `total_units` revealable units (rich_text::visible_units: markup costs none); the
		// hold restarts, then the reveal runs across them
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

	private:
		std::size_t m_total = 0;
		double m_hold_seconds = 0.0;
		double m_chars_per_second = 0.0;
		double m_elapsed_seconds = 0.0;
	};

} // namespace hb::client
