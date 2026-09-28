#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace hb::client
{

	// A reusable typewriter reveal for UI text (first consumer: the NPC dialogue bar): begin() arms a new
	// message, update() advances the clock, and visible_count() says how many characters may be shown this
	// frame - an initial silent HOLD, then a steady reveal at a chosen characters-per-second rate. Pure
	// timing; the owner draws the text (it knows its own wrapping), so this stays reusable by any widget
	// that wants the same beat.
	class ui_typewriter
	{
	public:
		ui_typewriter(double hold_seconds, double chars_per_second)
			: m_hold_seconds(hold_seconds), m_chars_per_second(chars_per_second)
		{
		}

		// arm a new message: the hold restarts, then the reveal runs across `text`
		void begin(std::string text)
		{
			m_text = std::move(text);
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
			return std::min(m_text.size(), static_cast<std::size_t>(revealed));
		}

		// the reveal has parked: the whole message is visible
		[[nodiscard]] bool done() const { return visible_count() >= m_text.size(); }

	private:
		std::string m_text;
		double m_hold_seconds;
		double m_chars_per_second;
		double m_elapsed_seconds = 0.0;
	};

} // namespace hb::client
