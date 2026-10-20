#include "in_game_screen.h"

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "object_shadows.h"
#include "shadow_editor_dialog.h"

#include <memory>
#include <optional>

// HB-0680: the in-game shadow editor's glue - picking, opening, and the watch that keeps the mode, the sky and the
// unsaved edits honest. The dialog itself is shadow_editor_dialog. Members declared in in_game_screen.h.
namespace hb::client
{

	std::unique_ptr<dialog> in_game_screen::make_shadow_editor_dialog()
	{
		auto editor = std::make_unique<shadow_editor_dialog>();
		editor->set_on_time(
			[this](double time01)
			{
				if (!m_shadow_editor_sky_touched)
				{
					m_shadow_editor_prior_sky = m_agent_sky_time_override; // what Close gives back
					m_shadow_editor_sky_touched = true;
				}
				static_cast<void>(agent_set_time_of_day(time01));
			});
		return editor;
	}

	void in_game_screen::open_shadow_editor(std::uint32_t object_id)
	{
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end())
		{
			return;
		}
		m_debug_target_object = object_id; // the debug overlay outlines it
		if (!m_dialogs.is_open(dialog_id::shadow_editor))
		{
			m_dialogs.open(dialog_id::shadow_editor);
		}
		if (auto* editor = m_dialogs.find_as<shadow_editor_dialog>(dialog_id::shadow_editor))
		{
			editor->configure(found->second.display_id, m_sky_time01);
		}
	}

	void in_game_screen::shadow_editor_watch()
	{
		const bool on = m_context.game.debug_shadow_editor;
		if (!on && m_shadow_editor_was_on)
		{
			// the mode went off: unsaved edits are discarded and the window goes
			if (!object_shadows::session_edited_ids().empty())
			{
				static_cast<void>(object_shadows::reload());
			}
			m_dialogs.close_by_id(dialog_id::shadow_editor);
		}
		m_shadow_editor_was_on = on;

		const bool open = m_dialogs.is_open(dialog_id::shadow_editor);
		if (!open && m_shadow_editor_dialog_was_open)
		{
			m_debug_target_object = 0; // closed: the outline goes with it
		}
		m_shadow_editor_dialog_was_open = open;
		if (!open && m_shadow_editor_sky_touched)
		{
			static_cast<void>(agent_set_time_of_day(m_shadow_editor_prior_sky)); // the sky as it was before the slider
			m_shadow_editor_sky_touched = false;
		}
	}

} // namespace hb::client

#endif
