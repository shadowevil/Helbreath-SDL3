#include "in_game_screen.h"

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "content_cache.h"
#include "lang.h"
#include "object_editor_dialog.h"
#include "object_footprint_overrides.h"
#include "object_shadows.h"
#include "world_colors.h"
#include "yes_no_dialog.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

// HB-0755: the Object Editor's glue (it absorbed the HB-0680 shadow editor) - picking, footprint toggles on the picked
// type, the clear confirm, the marks, and the watch that keeps the mode, the sky and the unsaved shadow edits honest.
// The dialog is object_editor_dialog and the footprint model object_footprint_overrides. Members in in_game_screen.h.
namespace hb::client
{

	namespace
	{
		namespace game = hb::shared::game;

		constexpr int anchor_mark_inset = 11; // px: the anchor's mark is a small square in the middle of its tile
	} // namespace

	std::unique_ptr<dialog> in_game_screen::make_object_editor_dialog()
	{
		auto editor = std::make_unique<object_editor_dialog>();
		editor->set_on_time(
			[this](double time01)
			{
				if (!m_object_editor_sky_touched)
				{
					m_object_editor_prior_sky = m_agent_sky_time_override; // what Close gives back
					m_object_editor_sky_touched = true;
				}
				static_cast<void>(agent_set_time_of_day(time01));
			});
		editor->set_footprint_actions([this]() { revert_footprint_type(); }, [this]() { ask_footprint_clear(); });
		wire_object_editor_place(*editor); // HB-0802: the Place and Pivot tabs
		return editor;
	}

	object_editor_dialog* in_game_screen::open_object_editor_window(bool on_place_page)
	{
		const bool was_open = m_dialogs.is_open(dialog_id::object_editor);
		if (!was_open)
		{
			m_dialogs.open(dialog_id::object_editor);
		}
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor != nullptr && !was_open)
		{
			if (on_place_page)
			{
				editor->show_place_page(); // no pick yet: the tab that needs none
			}
			push_place_view();
			push_pivot_view();
			push_pick_view();
		}
		return editor;
	}

	void in_game_screen::open_object_editor(std::uint32_t object_id)
	{
		auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end())
		{
			found = m_dev_withheld_objects.find(object_id); // HB-0802: a removed server object, picked by its ghost
			if (found == m_dev_withheld_objects.end())
			{
				return;
			}
		}
		m_debug_target_object = object_id; // the debug overlay outlines it
		if (auto* editor = open_object_editor_window(false))
		{
			const std::uint32_t type = found->second.gameobject_id;
			const std::uint16_t display_id = found->second.display_id;
			// HB-0802: a not-authored placement's footprint is its art's, so it counts the placements of that art
			const bool by_display = picked_footprint_by_display();
			const auto placements = static_cast<std::size_t>(std::ranges::count_if(
				m_map_objects, [type, display_id, by_display](const auto& entry)
				{
					return by_display ? entry.second.dev_placed && entry.second.display_id == display_id
					                  : entry.second.gameobject_id == type;
				}));
			editor->configure(display_id, type, placements, m_sky_time01, by_display);
			push_footprint_view();
			m_pivot_card_display_id = 0; // a new pick replaces the card as the Pivot tab's target
			push_pivot_view();
			push_pick_view();
			say_place_status(std::string()); // the last Move / Remove line was about another object
		}
	}

	bool in_game_screen::object_editor_click(const event& incoming)
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		const bool shift = incoming.shift || m_context.shift_down;
		const bool footprint = editor != nullptr && editor->footprint_page();
		if (shift || !footprint)
		{
			std::uint32_t picked = object_at(incoming.x, incoming.y, object_pick_filter::opaque);
			// HB-0802: a removed server object's ghost too, so it can be reverted; of the two hits the one drawn later
			// wins, as among standing objects (greater tile y, then x)
			const std::uint32_t ghost =
				topmost_object_at(m_dev_withheld_objects, incoming.x, incoming.y, object_pick_filter::opaque);
			if (ghost != 0)
			{
				const map_object& under = m_dev_withheld_objects.at(ghost);
				const auto standing = m_map_objects.find(picked);
				if (standing == m_map_objects.end() || under.tile_y > standing->second.tile_y ||
				    (under.tile_y == standing->second.tile_y && under.tile_x > standing->second.tile_x))
				{
					picked = ghost;
				}
			}
			if (picked == 0 && shift)
			{
				// with the editor on a Shift+click is always the editor's: a miss never walks, dialog open or not; with
				// the window shut it opens it on the Place tab (HB-0802), which needs no pick
				if (editor != nullptr)
				{
					editor->set_status(std::string(lang::get("object_editor.no_object")));
				}
				else
				{
					static_cast<void>(open_object_editor_window(true));
				}
				return true;
			}
			if (picked == 0)
			{
				return false; // the ground: the world takes it as usual
			}
			open_object_editor(picked);
			return true;
		}
		const game::tile_coord tile = tile_at_screen(incoming.x, incoming.y);
		if (!m_map.in_bounds(tile.x, tile.y))
		{
			return false;
		}
		toggle_footprint_tile(tile.x, tile.y);
		return true; // on the Footprint tab every plain world click is the editor's, so the player stays put
	}

	void in_game_screen::toggle_footprint_tile(int x, int y)
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr)
		{
			return;
		}
		const auto found = m_map_objects.find(m_debug_target_object);
		if (found == m_map_objects.end())
		{
			editor->set_status(std::string(lang::get("object_editor.footprint_no_pick")));
			return;
		}
		if (m_context.content.generation_of({hb::shared::net::cache_resource::object_footprints}) == 0)
		{
			editor->set_status(std::string(lang::get("object_editor.footprint_no_cache")));
			return; // the cache's footprint is the base an edit starts from; without it the base would be wrong
		}
		const int dx = x - found->second.tile_x;
		const int dy = y - found->second.tile_y;
		if (!object_footprint_overrides::in_reach(dx, dy))
		{
			const int reach = footprint_reach;
			editor->set_status(lang::format("object_editor.footprint_out_of_reach", {std::to_string(reach)}));
			return;
		}
		const game::footprint_offset tile{static_cast<std::int8_t>(dx), static_cast<std::int8_t>(dy)};
		const std::uint32_t type = found->second.gameobject_id;
		std::string error;
		if (picked_footprint_by_display())
		{
			// HB-0802: a not-authored placement edits its art's footprint; one not edited starts from its seen type's
			const std::uint16_t display_id = found->second.display_id;
			m_display_footprints.toggle(display_id, tile, type != 0 ? type_footprint(type)
			                                                         : std::span<const game::footprint_offset>{});
			reapply_display_footprint(display_id);
			say_footprint_saved(m_display_footprints.save(error), error);
		}
		else
		{
			m_footprint_overrides.toggle(type, tile, m_context.content.object_footprint_of(type));
			reapply_type_footprint(type);
			say_footprint_saved(m_footprint_overrides.save(error), error);
		}
		push_footprint_view();
	}

	bool in_game_screen::picked_footprint_by_display() const
	{
		const auto found = m_map_objects.find(m_debug_target_object);
		return found != m_map_objects.end() && found->second.dev_placed;
	}

	void in_game_screen::reapply_display_footprint(std::uint16_t display_id)
	{
		for (auto& [object_id, object] : m_map_objects)
		{
			if (!object.dev_placed || object.display_id != display_id)
			{
				continue;
			}
			unblock_object_tiles(object_id, object);
			block_object_tiles(object_id, object);
		}
		// the art's dev columns derive from the footprint (the low bits of the key are the display id)
		constexpr std::uint64_t display_mask = (std::uint64_t{1} << depth_column_key_display_bits) - 1;
		std::erase_if(m_object_depth_columns, [display_id, display_mask](const auto& entry)
		              {
			              return (entry.first & depth_column_key_dev_flag) != 0 &&
			                     (entry.first & display_mask) == display_id;
		              });
		m_walk_behind_occluders.clear();
		m_draw_items.clear();
	}

	void in_game_screen::reapply_type_footprint(std::uint32_t gameobject_id)
	{
		for (auto& [object_id, object] : m_map_objects)
		{
			if (object.gameobject_id != gameobject_id)
			{
				continue;
			}
			unblock_object_tiles(object_id, object); // exactly the copy it holds
			block_object_tiles(object_id, object);   // the type's footprint as it is now
		}
		// the walk-behind columns derive from the footprint: the type's go, the rest stay (re-derived on next sight)
		// (a dev placement that falls back to the type included)
		std::erase_if(m_object_depth_columns, [gameobject_id](const auto& entry)
		              {
			              return ((entry.first & ~depth_column_key_dev_flag) >> depth_column_key_display_bits) ==
			                     gameobject_id;
		              });
		// this frame's occluders and draw items point into the erased columns: dropped too, rebuilt next render
		m_walk_behind_occluders.clear();
		m_draw_items.clear();
	}

	void in_game_screen::say_footprint_saved(bool saved, const std::string& error)
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr)
		{
			return;
		}
		editor->set_status(saved ? std::string(lang::get("object_editor.footprint_saved"))
		                         : lang::format("object_editor.footprint_save_failed", {error}));
	}

	void in_game_screen::push_footprint_view()
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr)
		{
			return;
		}
		object_editor_dialog::footprint_view view;
		view.cache_held = m_context.content.generation_of({hb::shared::net::cache_resource::object_footprints}) != 0;
		const auto picked = m_map_objects.find(m_debug_target_object);
		const bool by_display = picked_footprint_by_display();
		view.tiles = picked != m_map_objects.end() ? object_footprint(picked->second).size()
		                                           : type_footprint(editor->gameobject_id()).size();
		view.edited = by_display ? m_display_footprints.find(editor->display_id()) != nullptr
		                         : m_footprint_overrides.find(editor->gameobject_id()) != nullptr;
		view.edited_types = m_footprint_overrides.count() + m_display_footprints.count();
		editor->set_footprint_view(view);
	}

	void in_game_screen::revert_footprint_type()
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr)
		{
			return;
		}
		// HB-0802: a not-authored placement reverts its art's footprint, a server object its type's
		const bool by_display = picked_footprint_by_display();
		object_footprint_overrides& set = by_display ? m_display_footprints : m_footprint_overrides;
		if (!set.revert(by_display ? editor->display_id() : editor->gameobject_id()))
		{
			return;
		}
		const std::uint32_t target = m_debug_target_object; // the pick survives the revert
		if (by_display)
		{
			reapply_display_footprint(editor->display_id());
		}
		else
		{
			reapply_type_footprint(editor->gameobject_id());
		}
		std::string error;
		const bool saved = set.save(error);
		if (m_map_objects.contains(target))
		{
			open_object_editor(target); // re-picks and refreshes the dialog (configure clears the status line)
		}
		say_footprint_saved(saved, error);
		if (saved)
		{
			editor->set_status(std::string(
				lang::get(by_display ? "object_editor.footprint_reverted_art" : "object_editor.footprint_reverted")));
		}
		push_footprint_view();
	}

	void in_game_screen::ask_footprint_clear()
	{
		m_dialogs.open(dialog_id::footprint_clear_confirm);
		if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::footprint_clear_confirm))
		{
			confirm->set_message(lang::localized("object_editor.clear_message"),
			                     {std::to_string(m_footprint_overrides.count() + m_display_footprints.count())});
		}
	}

	void in_game_screen::on_footprint_clear_confirm(bool confirmed)
	{
		if (!confirmed)
		{
			return;
		}
		std::vector<std::uint32_t> types;
		types.reserve(m_footprint_overrides.count());
		for (const footprint_override& entry : m_footprint_overrides.entries())
		{
			types.push_back(entry.id);
		}
		std::vector<std::uint16_t> displays; // HB-0802: the not-authored placements' art goes too
		displays.reserve(m_display_footprints.count());
		for (const footprint_override& entry : m_display_footprints.entries())
		{
			displays.push_back(static_cast<std::uint16_t>(entry.id)); // the set holds u16 ids only (load checks it)
		}
		const std::uint32_t target = m_debug_target_object; // the pick survives the clear
		m_footprint_overrides.clear();
		m_display_footprints.clear();
		for (const std::uint32_t type : types)
		{
			reapply_type_footprint(type);
		}
		for (const std::uint16_t display_id : displays)
		{
			reapply_display_footprint(display_id);
		}
		std::string error;
		std::string display_error;
		const bool type_saved = m_footprint_overrides.save(error);
		const bool display_saved = m_display_footprints.save(display_error); // tried even when the other failed
		const bool saved = type_saved && display_saved;
		if (type_saved)
		{
			error = display_error;
		}
		if (m_map_objects.contains(target) && m_dialogs.is_open(dialog_id::object_editor))
		{
			open_object_editor(target);
		}
		say_footprint_saved(saved, error);
		if (auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor); editor != nullptr && saved)
		{
			editor->set_status(std::string(lang::get("object_editor.footprint_cleared")));
		}
		push_footprint_view();
	}

	bool in_game_screen::object_editor_selected()
	{
		return m_debug_target_object != 0 && m_map_objects.contains(m_debug_target_object) &&
		       m_dialogs.is_open(dialog_id::object_editor);
	}

	void in_game_screen::draw_object_footprint_marks(renderer& target)
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr || !editor->footprint_page())
		{
			return;
		}
		const auto found = m_map_objects.find(m_debug_target_object);
		if (found == m_map_objects.end())
		{
			return;
		}
		const map_object& object = found->second;
		for (const game::footprint_offset& tile : object_footprint(object))
		{
			draw_tile_outline(target, object.tile_x + tile.dx, object.tile_y + tile.dy, world_colors::debug_footprint_tile, 0);
		}
		const int left = m_camera.origin_x() + object.tile_x * tile_pixels + anchor_mark_inset;
		const int top = m_camera.origin_y() + object.tile_y * tile_pixels + anchor_mark_inset;
		const int side = tile_pixels - 2 * anchor_mark_inset;
		target.fill_rect(rect{left, top, side, side}, world_colors::debug_footprint_anchor);
	}

	void in_game_screen::object_editor_watch()
	{
		const bool on = m_context.game.debug_object_editor;
		if (!on && m_object_editor_was_on)
		{
			// the mode went off: unsaved shadow and pivot edits are discarded and the windows go (footprints and
			// placements save at once)
			if (!object_shadows::session_edited_ids().empty())
			{
				static_cast<void>(object_shadows::reload());
			}
			discard_unsaved_pivots();
			m_dialogs.close_by_id(dialog_id::object_editor);
			m_dialogs.close_by_id(dialog_id::footprint_clear_confirm);
		}
		else if (on && !m_object_editor_was_on && m_phase == phase::entered)
		{
			static_cast<void>(open_object_editor_window(true)); // HB-0802: the mode opens the window, on Place
		}
		m_object_editor_was_on = on;

		const bool open = m_dialogs.is_open(dialog_id::object_editor);
		if (!open && m_object_editor_dialog_was_open)
		{
			m_debug_target_object = 0; // closed: the outline goes with it
			m_dev_armed_display_id = 0; // and an armed card, and the card the Pivot tab was editing
			m_pivot_card_display_id = 0;
			m_dev_moving_object = 0; // and a move in progress
		}
		m_object_editor_dialog_was_open = open;
		// HB-0802: a card is armed only while the Place tab shows, so a Shadow / Footprint click is never a placement;
		// it stays the Pivot tab's target
		if (m_dev_armed_display_id != 0)
		{
			const auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
			if (editor != nullptr && !editor->place_page())
			{
				disarm_dev_placement(true);
			}
		}
		if (m_dev_moving_object != 0)
		{
			// a move, too, lives on the Place tab, and ends when its object streams out
			const auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
			if ((editor != nullptr && !editor->place_page()) || !m_map_objects.contains(m_dev_moving_object))
			{
				cancel_dev_move();
			}
		}
		if (!open && m_object_editor_sky_touched)
		{
			static_cast<void>(agent_set_time_of_day(m_object_editor_prior_sky)); // the sky as it was before the slider
			m_object_editor_sky_touched = false;
		}
		dev_placements_watch(); // HB-0802: placements live whether the window is open or not
	}

} // namespace hb::client

#endif
