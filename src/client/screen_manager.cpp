#include "screen_manager.h"
#include "ui_colors.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace hb::client
{

	bool screen_manager::apply_screen(std::unique_ptr<screen> next, bool force)
	{
		// a committed swap (fading out toward a successor) rejects rivals; a request during fade-IN is
		// legitimate - the live screen may navigate away while still brightening
		if ((m_phase == fade_phase::out || m_pending != nullptr) && !force)
		{
			log::warning("screen transition already in progress - request ignored "
			             "(set_screen_forced is reserved for specific scenarios)");
			return false;
		}

		// boot / forced-replace with no live screen: enter immediately, fade in only
		if (m_current == nullptr)
		{
			m_current = std::move(next);
			m_pending.reset();
#ifdef DEF_CLAUDE_TESTING
			record_screen_change(no_screen_id);
#endif
			begin_fade_in();
			return true;
		}

		// leaving mid-fade-in: start the fade-out at the current darkness so the brightness never pops
		double initial_darkness = 0.0;
		if (m_phase == fade_phase::in && m_phase_duration > 0.0)
		{
			initial_darkness = 1.0 - std::clamp(m_phase_elapsed / m_phase_duration, 0.0, 1.0);
		}

		m_pending = std::move(next);
		m_phase = fade_phase::out;
		m_phase_duration = m_current->fade_out_duration();
		m_phase_elapsed = initial_darkness * m_phase_duration;
		return true;
	}

#ifdef DEF_CLAUDE_TESTING
	void screen_manager::record_screen_change(std::string_view previous_screen)
	{
		journal_record(journal_channel::ui_screen, "screen_changed", [&](journal_fields& fields)
		{
			fields.add("from", previous_screen).add("to", current_screen_id());
		});
		m_present_pending = true;
	}

	void screen_manager::note_frame_presented()
	{
		if (!m_present_pending || m_current == nullptr)
		{
			return;
		}
		m_present_pending = false;
		journal_record(journal_channel::ui_screen, "first_frame_presented", [&](journal_fields& fields)
		{
			fields.add("screen", current_screen_id());
		});
	}
#endif

	void screen_manager::begin_fade_in()
	{
		m_phase = fade_phase::in;
		m_phase_elapsed = 0.0;
		m_phase_duration = (m_current != nullptr) ? m_current->fade_in_duration() : 0.0;
	}

	void screen_manager::handle_event(const event& incoming)
	{
		if (m_current != nullptr)
		{
			m_current->handle_event(incoming);
		}
	}

	void screen_manager::update(double step_seconds)
	{
		if (m_current == nullptr)
		{
			return;
		}

		m_current->update(step_seconds);

		if (m_phase == fade_phase::none)
		{
			return;
		}
		m_phase_elapsed += step_seconds;
		if (m_phase_elapsed < m_phase_duration)
		{
			return;
		}

		if (m_phase == fade_phase::out)
		{
#ifdef DEF_CLAUDE_TESTING
			// the bridge's screen changes HERE, at the fade-out midpoint, so the event matches get_state
			const std::string previous_screen = current_screen_id();
#endif
			// old screen exits here (destructor = screen exit), successor enters
			m_current = std::move(m_pending);
#ifdef DEF_CLAUDE_TESTING
			record_screen_change(previous_screen);
#endif
			begin_fade_in();
		}
		else
		{
			m_phase = fade_phase::none;
#ifdef DEF_CLAUDE_TESTING
			// the fade-in is over: the screen is fully shown and is what get_state's `transitioning:false` means
			journal_record(journal_channel::ui_screen, "screen_active", [&](journal_fields& fields)
			{
				fields.add("screen", current_screen_id());
			});
#endif
		}
	}

	void screen_manager::poll_network()
	{
		if (m_current != nullptr)
		{
			m_current->poll_network();
		}
		// the successor reads its own socket under the fade-out, so a reply already here is not held behind it
		if (m_phase == fade_phase::out && m_pending != nullptr)
		{
			m_pending->poll_network();
		}
	}

	void screen_manager::close_network()
	{
		if (m_current != nullptr)
		{
			m_current->close_network();
		}
		if (m_pending != nullptr)
		{
			m_pending->close_network();
		}
	}

	void screen_manager::render(renderer& target)
	{
		if (m_current == nullptr)
		{
			return;
		}

		// the UI presentation follows the active screen: in-game fills the window, menus keep the 4:3 view
		target.set_ui_fill(m_current->fills_ui());

		m_current->render(target);

		if (m_phase == fade_phase::none || m_phase_duration <= 0.0)
		{
			return;
		}
		const double progress = std::clamp(m_phase_elapsed / m_phase_duration, 0.0, 1.0);
		const double darkness = (m_phase == fade_phase::out) ? progress : 1.0 - progress;
		const auto overlay = static_cast<std::uint8_t>(darkness * full_alpha);
		if (overlay > 0)
		{
			// the whole window (incl. widescreen side strips), not just the 4:3 view, so the fade is total
			target.fill_output(ui_colors::at_alpha(ui_colors::fade_black, overlay));
		}
	}

} // namespace hb::client
