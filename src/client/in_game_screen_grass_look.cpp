#include "in_game_screen.h"

#ifdef DEF_CLAUDE_TESTING

#include "dev_directory.h"
#include "grass_look_dialog.h"
#include "grass_tiles.h"
#include "lang.h"
#include "world_assets.h" // the grass table: its look is the presets' archive look
#include "yes_no_dialog.h"

#include "shared/util/log.h"

// The in-game screen's side of the Debug grass look menu (HB-0823): the presets file, the window the Debug row opens,
// the edited look handed to the grass field, and the once-a-second check for the painter (or anything else) changing
// the file. Members declared in in_game_screen.h.

namespace hb::client
{

	std::unique_ptr<dialog> in_game_screen::make_grass_look_dialog()
	{
		ensure_grass_look();
		auto menu = std::make_unique<grass_look_dialog>();
		grass_look_dialog::host wiring;
		wiring.presets = &m_grass_look;
		wiring.on_look = [this](bool rebake) { apply_grass_look(rebake); };
		wiring.on_discard_request = [this](std::size_t index)
		{
			m_grass_look_pending_pick = index;
			m_dialogs.open(dialog_id::grass_look_discard_confirm);
			if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::grass_look_discard_confirm))
			{
				confirm->set_message(lang::localized("grass_look.discard_message"));
			}
		};
		wiring.stale_chunks = [this]() { return m_grass.stale_chunks(); };
		menu->configure(std::move(wiring));
		return menu;
	}

	void in_game_screen::ensure_grass_look()
	{
		if (m_grass_look.is_loaded())
		{
			return;
		}
		m_context.world.ensure_grass_table(m_context.archives);
		m_grass_look.load(m_context.asset_root / dev_directory / grass_look_local_file,
		                  m_context.world.grass_table.look_source());
		if (m_grass_look.active().has_value())
		{
			// a saved active preset draws from the first bake (rebaked when the field is already up)
			apply_grass_look(m_grass.is_loaded());
		}
	}

	void in_game_screen::apply_grass_look(bool rebake)
	{
		grass_tiles::look_set parsed{};
		if (!grass_tiles::parse_look(m_grass_look.live(), parsed))
		{
			hb::log::warning("grass look: the edited look has no globals or passes - the grass keeps the last one");
			return;
		}
		if (m_grass.apply_look(parsed, rebake))
		{
			m_grass.clear(); // grass appears or goes: the next frame resets the field with this look
		}
	}

	void in_game_screen::on_grass_look_discard(bool confirmed)
	{
		if (!confirmed)
		{
			return;
		}
		if (auto* menu = m_dialogs.find_as<grass_look_dialog>(dialog_id::grass_look))
		{
			menu->pick_preset(m_grass_look_pending_pick);
			return;
		}
		std::string detail;
		const grass_look_presets::save_result result = m_grass_look.pick(m_grass_look_pending_pick, detail);
		if (result == grass_look_presets::save_result::saved)
		{
			apply_grass_look(true);
		}
		else if (result == grass_look_presets::save_result::write_failed)
		{
			hb::log::warning("grass look: save failed: {}", detail);
		}
	}

	void in_game_screen::grass_look_watch(double step_seconds)
	{
		const bool on = m_context.game.debug_grass_look;
		const bool open = m_dialogs.is_open(dialog_id::grass_look);
		if (on && !open && m_grass_look_was_open)
		{
			m_context.game.debug_grass_look = false; // closed by its X: the edits stay live, the row clears
		}
		else if (on && !open && m_phase == phase::entered)
		{
			m_dialogs.open(dialog_id::grass_look);
		}
		else if (!on && open)
		{
			m_dialogs.close_by_id(dialog_id::grass_look);
			m_dialogs.close_by_id(dialog_id::grass_look_discard_confirm);
		}
		m_grass_look_was_open = m_dialogs.is_open(dialog_id::grass_look);

		if (!m_grass_look.is_loaded())
		{
			return;
		}
		m_grass_look_poll_seconds += step_seconds;
		if (m_grass_look_poll_seconds < grass_look_poll_interval_seconds)
		{
			return;
		}
		m_grass_look_poll_seconds = 0.0;
		if (!m_grass_look.changed_on_disk())
		{
			return;
		}
		auto* menu = m_dialogs.find_as<grass_look_dialog>(dialog_id::grass_look);
		if (m_grass_look.unsaved())
		{
			if (menu != nullptr)
			{
				menu->note_external_change(false); // never over unsaved edits: Reload shows
			}
			return;
		}
		const nlohmann::json before = m_grass_look.live();
		if (m_grass_look.reload())
		{
			m_grass_look.revert();
			if (m_grass_look.live() != before)
			{
				apply_grass_look(true); // only a changed active look regrows the grass
			}
		}
		if (menu != nullptr)
		{
			menu->note_external_change(true);
		}
	}

} // namespace hb::client

#endif
