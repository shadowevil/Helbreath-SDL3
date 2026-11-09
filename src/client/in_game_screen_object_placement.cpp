#include "in_game_screen.h"

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "content_cache.h"
#include "lang.h"
#include "object_animations.h"
#include "object_editor_dialog.h"
#include "object_art.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_math.h" // fit_inside
#include "world_colors.h"
#include "world_label.h"

#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h" // cache_resource

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

// HB-0802: the Object Editor's Place and Pivot tabs - the art catalog, the armed card's ghost, dev placements on the
// map (injected as map objects only this client has), their "not authored" labels, and live pivot edits through the
// pivot-reload primitive (sprite::set_pivots + shadow_caster::set_pivots). Members in in_game_screen.h.
namespace hb::client
{

	namespace
	{
		namespace game = hb::shared::game;

		constexpr int no_hover_inset = 0;            // the ghost's footprint outlines sit on the tile edge
		constexpr float not_authored_gap_px = 2.0f;  // the label hangs this far under its anchor tile (world px)
		// a cell key for the animation sweep: sheet in the high half, frame in the low
		constexpr int cell_key_shift = 16;
		// a card's small art grows by at most a whole 2x (nearest, so it stays crisp); large art only shrinks
		constexpr int card_art_enlarge = 2;

		std::uint32_t cell_key(std::size_t sheet, std::size_t frame)
		{
			return static_cast<std::uint32_t>(sheet << cell_key_shift) | static_cast<std::uint32_t>(frame);
		}

		std::int16_t nudged(std::int16_t value, int delta)
		{
			constexpr int low = std::numeric_limits<std::int16_t>::min();
			constexpr int high = std::numeric_limits<std::int16_t>::max();
			return static_cast<std::int16_t>(std::clamp(static_cast<int>(value) + delta, low, high));
		}
	} // namespace

	std::vector<std::uint16_t> in_game_screen::object_display_catalog()
	{
		// the later cells of an object-sheet animation are its frames, not objects of their own; a listed id's cycle
		// lives on its own sheet (object_art_of never reads past its stride cell), so the cells after it stand alone
		std::unordered_set<std::uint32_t> animation_cells;
		for (const object_animations::animation& anim : object_animations::all())
		{
			if (object_art::find(anim.display_id) != nullptr)
			{
				continue;
			}
			const game::object_sheet_cell own = game::object_sheet_cell_of(anim.display_id);
			for (std::size_t frame = own.frame + 1; frame < own.frame + static_cast<std::size_t>(anim.frame_count);
			     ++frame)
			{
				animation_cells.insert(cell_key(own.sprite, frame));
			}
		}
		std::vector<std::uint16_t> ids;
		const std::size_t sheets = m_context.object_sprites.slot_count();
		for (std::size_t sheet = 0; sheet < sheets; ++sheet)
		{
			sprite* art = m_context.object_sprites.find(sheet);
			if (art == nullptr)
			{
				continue;
			}
			const std::size_t cells = std::min(art->get_frame_count(), static_cast<std::size_t>(game::objects_per_sheet));
			for (std::size_t frame = 0; frame < cells; ++frame)
			{
				const hb::shared::sprite_sheet::sprite_frame cell = art->get_frame(frame);
				const std::size_t display_id = sheet * game::objects_per_sheet + frame + 1;
				if (cell.width == 0 || cell.height == 0 || animation_cells.contains(cell_key(sheet, frame)) ||
				    display_id > std::numeric_limits<std::uint16_t>::max())
				{
					continue;
				}
				ids.push_back(static_cast<std::uint16_t>(display_id));
			}
		}
		return ids;
	}

	void in_game_screen::wire_object_editor_place(object_editor_dialog& editor)
	{
		editor.set_catalog(object_display_catalog());
		editor.set_card_art(
			[this](renderer& target, std::uint16_t display_id, const rect& box)
			{
				const object_art_ref ref = object_art_of(display_id);
				const hb::shared::sprite_sheet::sprite_frame frame = ref.art->get_frame(ref.frame);
				// the object sheets load unsmoothed, so this scale samples nearest (the art-scaling rule)
				const rect fitted = fit_inside(frame.logical_width(), frame.logical_height(), box, card_art_enlarge);
				if (fitted.width > 0)
				{
					ref.art->draw_scaled(target, ref.frame, fitted);
				}
			});
		editor.set_place_actions([this](std::uint16_t display_id) { arm_dev_placement(display_id); },
		                         [this]() { remove_last_dev_placement(); });
		editor.set_pivot_actions([this](int dx, int dy) { nudge_pivot(dx, dy); }, [this]() { save_pivots(); },
		                         [this]() { revert_pivot(); });
		editor.set_ground_action([this](bool ground) { set_ground_layer(ground); });
		editor.set_pick_actions([this]() { begin_dev_move(); }, [this]() { remove_picked_object(); },
		                        [this]() { revert_picked_object(); });
	}

	void in_game_screen::arm_dev_placement(std::uint16_t display_id)
	{
		// a card press arms it and makes it the Pivot tab's target; Stop (display_id 0) clears both
		if (display_id != 0 && m_dev_moving_object != 0)
		{
			cancel_dev_move(); // one thing follows the cursor at a time
		}
		m_dev_armed_display_id = display_id;
		m_pivot_card_display_id = display_id;
		push_pivot_view();
	}

	bool in_game_screen::handle_dev_place_event(const event& incoming)
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr || !editor->place_page())
		{
			return false; // only the Place tab places: a Shadow / Footprint pick must reach the editor's own click
		}
		// the HUD and the windows keep their own clicks; only the world places or disarms by right-click
		const bool over_ui = m_dialogs.point_over_any_open_window(m_context) ||
		                     hud_scale_rect(hud_bar_rect()).contains(incoming.x, incoming.y);
		const bool escape = incoming.type == event_type::key_down && incoming.key == key_code::escape;
		const bool right_click = incoming.type == event_type::mouse_button_down &&
		                         incoming.button == mouse_button::right && !over_ui;
		if ((escape || right_click) && m_dev_moving_object != 0)
		{
			cancel_dev_move();
			say_place_status(std::string(lang::get("object_editor.move_cancelled")));
			return true;
		}
		if (escape || right_click)
		{
			disarm_dev_placement(false);
			return true;
		}
		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left || over_ui)
		{
			return false;
		}
		if (m_dev_moving_object != 0)
		{
			finish_dev_move(tile_at_screen(incoming.x, incoming.y));
			return true;
		}
		place_dev_object(incoming);
		return true;
	}

	void in_game_screen::disarm_dev_placement(bool keep_pivot_target)
	{
		m_dev_armed_display_id = 0;
		if (!keep_pivot_target)
		{
			m_pivot_card_display_id = 0;
		}
		if (auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor))
		{
			editor->disarm();
		}
		push_pivot_view();
	}

	void in_game_screen::place_dev_object(const event& incoming)
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		const game::tile_coord tile = tile_at_screen(incoming.x, incoming.y);
		if (!m_map_ready || !m_map.in_bounds(tile.x, tile.y))
		{
			if (editor != nullptr)
			{
				editor->set_place_status(std::string(lang::get("object_editor.place_off_map")));
			}
			return;
		}
		dev_placement placement;
		placement.map_id = m_map_id;
		if (const std::string* name = m_context.content.map_name_of(m_map_id))
		{
			placement.map_name = *name;
		}
		placement.display_id = m_dev_armed_display_id;
		placement.x = tile.x;
		placement.y = tile.y;
		placement.gameobject_id_hint = known_type_of(m_dev_armed_display_id);
		m_dev_placements.add(std::move(placement));
		const bool saved = save_dev_placements();
		reinject_dev_placements();
		if (editor != nullptr && saved) // otherwise the status line keeps the save failure
		{
			editor->set_place_status(lang::format("object_editor.placed", {std::to_string(m_dev_armed_display_id),
			                                                               std::to_string(tile.x), std::to_string(tile.y)}));
		}
	}

	void in_game_screen::remove_last_dev_placement()
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		const bool removed = m_dev_placements.remove_last_on(m_map_id);
		bool saved = true;
		if (removed)
		{
			saved = save_dev_placements();
			// the later placements' ids shift: a placement picked or being moved may now be another one, so both go
			if (is_dev_object(m_debug_target_object))
			{
				m_debug_target_object = 0;
				if (editor != nullptr)
				{
					editor->clear_target();
				}
			}
			if (is_dev_object(m_dev_moving_object))
			{
				m_dev_moving_object = 0;
			}
			reinject_dev_placements();
			push_pick_view();
		}
		if (editor != nullptr && saved) // otherwise the status line keeps the save failure
		{
			editor->set_place_status(std::string(lang::get(removed ? "object_editor.removed_last"
			                                                       : "object_editor.nothing_to_remove")));
		}
	}

	bool in_game_screen::save_dev_placements()
	{
		std::string error;
		if (!m_dev_placements.save(error))
		{
			say_place_status(lang::format("object_editor.place_save_failed", {error}));
			return false;
		}
		return true;
	}

	void in_game_screen::say_place_status(std::string text)
	{
		if (auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor))
		{
			editor->set_place_status(std::move(text));
		}
	}

	std::optional<std::uint32_t> in_game_screen::known_type_of(std::uint16_t display_id) const
	{
		const auto found = m_seen_object_types.find(display_id);
		if (found == m_seen_object_types.end())
		{
			return std::nullopt;
		}
		return found->second;
	}

	void in_game_screen::note_seen_object_type(std::uint16_t display_id, std::uint32_t gameobject_id)
	{
		if (display_id == 0 || gameobject_id == 0)
		{
			return;
		}
		const auto found = m_seen_object_types.find(display_id);
		// display ids are not unique across types: the first one that blocks anything wins (its footprint is used)
		if (found == m_seen_object_types.end() ||
		    (type_footprint(found->second).empty() && !type_footprint(gameobject_id).empty()))
		{
			m_seen_object_types.insert_or_assign(display_id, gameobject_id);
		}
	}

	void in_game_screen::reinject_dev_placements()
	{
		for (const std::uint32_t object_id : m_dev_object_ids)
		{
			if (const auto found = m_map_objects.find(object_id); found != m_map_objects.end())
			{
				unblock_object_tiles(object_id, found->second);
				m_map_objects.erase(found);
			}
		}
		m_dev_object_ids.clear();
		const std::vector<dev_placement>& placements = m_dev_placements.entries();
		for (std::size_t index = 0; index < placements.size(); ++index)
		{
			const dev_placement& placement = placements[index];
			if (placement.map_id != m_map_id || placement.authored)
			{
				continue; // another map's, or the server streams it now (it would draw twice)
			}
			const std::uint32_t object_id = dev_object_id_base + static_cast<std::uint32_t>(index);
			map_object& object = m_map_objects[object_id];
			object = map_object{placement.display_id, placement.x, placement.y, placement.gameobject_id_hint.value_or(0),
			                    {}};
			object.dev_placed = true; // its art's display-id footprint, if any, before the hinted type's
			block_object_tiles(object_id, object);
			m_dev_object_ids.push_back(object_id);
		}
		m_dev_injected_map = m_map_id;
		// this frame's draw items and occluders may point at the erased objects: rebuilt next render
		m_walk_behind_occluders.clear();
		m_draw_items.clear();
		push_place_view();
	}

	void in_game_screen::dev_placements_watch()
	{
		if (!m_map_ready)
		{
			return;
		}
		if (m_dev_injected_map != m_map_id)
		{
			reinject_dev_placements();
		}
		// a resource node is told apart by its interactions-cache row: until that cache is here every match is undecided,
		// so nothing is marked authored (a later frame decides)
		if (m_context.content.generation_of({hb::shared::net::cache_resource::gameobject_interactions}) == 0)
		{
			return;
		}
		// a placement the server now streams (same art, same tile) is authored, for good: the PM migrated it. Only a
		// fixed world spawn counts: a player's placed object (a campfire) and a resource node (a spawn area's rock,
		// which comes and goes) never do
		bool changed = false;
		for (dev_placement& placement : m_dev_placements.entries())
		{
			if (placement.map_id != m_map_id || placement.authored)
			{
				continue;
			}
			const bool streamed = std::ranges::any_of(m_map_objects, [this, &placement](const auto& entry)
			{
				const map_object& object = entry.second;
				return !is_dev_object(entry.first) && !object.placed && !object.depleted && !object_is_resource(object) &&
				       object.display_id == placement.display_id && object.tile_x == placement.x &&
				       object.tile_y == placement.y;
			});
			if (streamed)
			{
				placement.authored = true;
				changed = true;
			}
		}
		if (changed)
		{
			save_dev_placements();
			reinject_dev_placements();
		}
	}

	void in_game_screen::push_place_view()
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr)
		{
			return;
		}
		object_editor_dialog::place_view view;
		for (const dev_placement& placement : m_dev_placements.entries())
		{
			if (placement.map_id != m_map_id)
			{
				continue;
			}
			++view.on_map;
			view.not_authored += placement.authored ? 0 : 1;
		}
		view.overrides = m_spawn_overrides.count_on(m_map_id);
		editor->set_place_view(view);
	}

	void in_game_screen::draw_dev_placement_ghost(renderer& target, double extra_seconds)
	{
		if (!m_map_ready || !m_dialogs.is_open(dialog_id::object_editor))
		{
			return;
		}
		// the armed card's art and the tiles a placement of it blocks (its display-id footprint, else its known type's),
		// or the object being moved and its own
		std::uint16_t display_id = m_dev_armed_display_id;
		std::span<const game::footprint_offset> footprint =
			display_footprint(display_id, known_type_of(display_id).value_or(0));
		if (const auto moving = m_map_objects.find(m_dev_moving_object); m_dev_moving_object != 0 && moving != m_map_objects.end())
		{
			display_id = moving->second.display_id;
			footprint = object_footprint(moving->second);
		}
		const game::tile_coord tile = tile_at_screen(m_context.mouse_x, m_context.mouse_y);
		if (display_id == 0 || !m_map.in_bounds(tile.x, tile.y))
		{
			return;
		}
		draw_object_ghost(target, display_id, tile, world_colors::placement_ghost_valid, extra_seconds);
		for (const game::footprint_offset& offset : footprint)
		{
			draw_tile_outline(target, tile.x + offset.dx, tile.y + offset.dy, world_colors::debug_footprint_tile,
			                  no_hover_inset);
		}
	}

	void in_game_screen::draw_withheld_ghosts(renderer& target, double extra_seconds)
	{
		if (!m_context.game.debug_object_editor)
		{
			return; // with the editor off a removed object is simply gone; only its label stays
		}
		for (const auto& [object_id, object] : m_dev_withheld_objects)
		{
			draw_object_ghost(target, object.display_id, game::tile_coord{object.tile_x, object.tile_y},
			                  world_colors::dev_removed_ghost, extra_seconds);
		}
	}

	void in_game_screen::draw_not_authored_labels(renderer& target)
	{
		for (const std::uint32_t object_id : m_dev_object_ids)
		{
			if (const auto found = m_map_objects.find(object_id); found != m_map_objects.end())
			{
				draw_not_authored_label(target, not_authored_kind::placed, found->second.tile_x, found->second.tile_y);
			}
		}
		for (const auto& [object_id, origin] : m_dev_moved_origins)
		{
			if (const auto found = m_map_objects.find(object_id); found != m_map_objects.end())
			{
				draw_not_authored_label(target, not_authored_kind::moved, found->second.tile_x, found->second.tile_y);
			}
		}
		for (const auto& [object_id, object] : m_dev_withheld_objects)
		{
			draw_not_authored_label(target, not_authored_kind::removed, object.tile_x, object.tile_y);
		}
	}

	void in_game_screen::draw_not_authored_label(renderer& target, not_authored_kind kind, int tile_x, int tile_y)
	{
		static constexpr std::array<std::string_view, static_cast<std::size_t>(not_authored_kind::count)> keys{
			"object_editor.not_authored", "object_editor.moved_not_authored", "object_editor.removed_not_authored"};
		const std::size_t slot = static_cast<std::size_t>(kind);
		const float world_scale = world_text_scale();
		font& face = world_label_font(world_scale);
		const std::string_view text = lang::get(keys[slot]);
		measured_label& measured = m_not_authored_labels[slot];
		if (world_scale != measured.scale || text != measured.source)
		{
			measured.scale = world_scale;
			measured.source = std::string(text);
			measured.width = static_cast<float>(face.measure_text(text)) * world_scale;
		}
		const world_label_style style = world_label_style_at(world_scale, ui_colors::ground_label_plate);
		const float text_h = static_cast<float>(face.get_line_height()) * world_scale;
		// under the anchor tile, centred on it: the one spot every object has, whatever its art
		const label_point anchor = world_label_anchor(tile_x * tile_pixels + tile_pixels / 2, (tile_y + 1) * tile_pixels);
		const world_label_box box = world_label_box_at(anchor.x, anchor.y + not_authored_gap_px * world_scale,
		                                               measured.width, text_h, style);
		if (box.left + box.width < 0.0f || box.top + box.height < 0.0f || box.left > static_cast<float>(target.ui_width()) ||
		    box.top > static_cast<float>(ui_view_height))
		{
			return;
		}
		draw_world_label(target, face, text, box, style);
	}

	// --- Move / Remove / Revert on the picked object ---

	void in_game_screen::apply_spawn_override(std::uint32_t object_id)
	{
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end() || is_dev_object(object_id))
		{
			return;
		}
		// a felled re-send keeps the object as it stood (object_appeared does not replace it): a moved one is still on
		// its new tile, and its override stays applied
		if (const auto origin = m_dev_moved_origins.find(object_id); origin != m_dev_moved_origins.end() &&
		    (found->second.tile_x != origin->second.x || found->second.tile_y != origin->second.y))
		{
			return;
		}
		// a replaced object arrives at its streamed tile again: whatever was applied before is applied afresh
		m_dev_moved_origins.erase(object_id);
		m_dev_withheld_objects.erase(object_id);
		const map_object& object = found->second;
		const spawn_override* entry = m_spawn_overrides.find(m_map_id, object.display_id, object.tile_x, object.tile_y);
		if (entry == nullptr || spawn_override_claimed(object.display_id, object.tile_x, object.tile_y, object_id))
		{
			return;
		}
		if (entry->removed)
		{
			withhold_object(object_id);
			return;
		}
		const game::tile_coord origin{object.tile_x, object.tile_y};
		set_object_tile(object_id, found->second, entry->to_x, entry->to_y);
		m_dev_moved_origins.insert_or_assign(object_id, origin);
	}

	bool in_game_screen::spawn_override_claimed(std::uint16_t display_id, int x, int y, std::uint32_t self) const
	{
		// one override moves or removes ONE object: the first streamed object with its art on its tile. A second one
		// with the same art on the same tile stays as the server has it, and Move / Remove refuse it.
		const bool moved = std::ranges::any_of(m_dev_moved_origins, [&](const auto& entry)
		{
			const auto standing = m_map_objects.find(entry.first);
			return entry.first != self && standing != m_map_objects.end() && standing->second.display_id == display_id &&
			       entry.second.x == x && entry.second.y == y;
		});
		const bool withheld = std::ranges::any_of(m_dev_withheld_objects, [&](const auto& entry)
		{
			return entry.first != self && entry.second.display_id == display_id && entry.second.tile_x == x &&
			       entry.second.tile_y == y;
		});
		return moved || withheld;
	}

	bool in_game_screen::override_refused(std::uint32_t object_id, const map_object& object)
	{
		if (is_dev_object(object_id))
		{
			return false; // a placement's own entry, never an override
		}
		const game::tile_coord origin = streamed_tile_of(object_id, object);
		if (!spawn_override_claimed(object.display_id, origin.x, origin.y, object_id))
		{
			return false;
		}
		say_place_status(std::string(lang::get("object_editor.override_taken")));
		return true;
	}

	void in_game_screen::forget_spawn_override_state(std::uint32_t object_id)
	{
		m_dev_moved_origins.erase(object_id);
		if (m_dev_withheld_objects.erase(object_id) > 0 && object_id == m_debug_target_object)
		{
			m_debug_target_object = 0; // the removed pick streamed out
			if (auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor))
			{
				editor->clear_target();
			}
			push_pick_view();
		}
	}

	game::tile_coord in_game_screen::streamed_tile_of(std::uint32_t object_id, const map_object& object) const
	{
		if (const auto origin = m_dev_moved_origins.find(object_id); origin != m_dev_moved_origins.end())
		{
			return origin->second;
		}
		return game::tile_coord{object.tile_x, object.tile_y};
	}

	void in_game_screen::set_object_tile(std::uint32_t object_id, map_object& object, int x, int y)
	{
		unblock_object_tiles(object_id, object); // exactly the tiles it held
		object.tile_x = x;
		object.tile_y = y;
		block_object_tiles(object_id, object);
		// this frame's draw items and occluders hold the old spot: rebuilt next render
		m_walk_behind_occluders.clear();
		m_draw_items.clear();
	}

	void in_game_screen::withhold_object(std::uint32_t object_id)
	{
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end())
		{
			return;
		}
		unblock_object_tiles(object_id, found->second);
		map_object withheld = std::move(found->second);
		const game::tile_coord origin = streamed_tile_of(object_id, withheld);
		withheld.tile_x = origin.x; // its ghost and label stand where the server has it
		withheld.tile_y = origin.y;
		m_map_objects.erase(found);
		m_dev_moved_origins.erase(object_id);
		m_dev_withheld_objects.insert_or_assign(object_id, std::move(withheld));
		m_walk_behind_occluders.clear();
		m_draw_items.clear();
	}

	void in_game_screen::restore_withheld_object(std::uint32_t object_id)
	{
		const auto found = m_dev_withheld_objects.find(object_id);
		if (found == m_dev_withheld_objects.end())
		{
			return;
		}
		map_object& object = m_map_objects[object_id];
		object = std::move(found->second);
		m_dev_withheld_objects.erase(found);
		block_object_tiles(object_id, object);
		m_walk_behind_occluders.clear();
		m_draw_items.clear();
	}

	void in_game_screen::begin_dev_move()
	{
		const auto found = m_map_objects.find(m_debug_target_object);
		if (found == m_map_objects.end() || override_refused(m_debug_target_object, found->second))
		{
			return;
		}
		if (m_dev_armed_display_id != 0)
		{
			disarm_dev_placement(true); // one thing follows the cursor at a time
		}
		m_dev_moving_object = m_debug_target_object;
		say_place_status(lang::format("object_editor.moving", {std::to_string(found->second.display_id)}));
		push_pick_view();
	}

	void in_game_screen::cancel_dev_move()
	{
		m_dev_moving_object = 0;
		push_pick_view();
	}

	void in_game_screen::finish_dev_move(game::tile_coord tile)
	{
		const std::uint32_t object_id = m_dev_moving_object;
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end())
		{
			cancel_dev_move();
			return;
		}
		if (!m_map.in_bounds(tile.x, tile.y))
		{
			say_place_status(std::string(lang::get("object_editor.place_off_map")));
			return; // still moving: another click may land on the map
		}
		m_dev_moving_object = 0;
		const std::uint16_t display_id = found->second.display_id;
		bool saved = false;
		if (is_dev_object(object_id))
		{
			// a placement's own entry moves (its index, so its id, stays)
			dev_placement& placement = m_dev_placements.entries()[object_id - dev_object_id_base];
			placement.x = tile.x;
			placement.y = tile.y;
			saved = save_dev_placements();
			reinject_dev_placements();
		}
		else
		{
			const game::tile_coord origin = streamed_tile_of(object_id, found->second);
			if (origin.x == tile.x && origin.y == tile.y)
			{
				// back where the server has it: no override at all
				static_cast<void>(m_spawn_overrides.revert(m_map_id, display_id, origin.x, origin.y));
				m_dev_moved_origins.erase(object_id);
			}
			else
			{
				spawn_override entry;
				entry.map_id = m_map_id;
				if (const std::string* name = m_context.content.map_name_of(m_map_id))
				{
					entry.map_name = *name;
				}
				entry.display_id = display_id;
				entry.x = origin.x;
				entry.y = origin.y;
				entry.to_x = tile.x;
				entry.to_y = tile.y;
				m_spawn_overrides.set(std::move(entry));
				m_dev_moved_origins.insert_or_assign(object_id, origin);
			}
			set_object_tile(object_id, found->second, tile.x, tile.y);
			saved = save_spawn_overrides();
			push_place_view();
		}
		if (saved) // otherwise the status line keeps the save failure
		{
			say_place_status(lang::format("object_editor.moved_to",
			                              {std::to_string(display_id), std::to_string(tile.x), std::to_string(tile.y)}));
		}
		push_pick_view();
	}

	void in_game_screen::remove_picked_object()
	{
		const std::uint32_t object_id = m_debug_target_object;
		const auto found = m_map_objects.find(object_id);
		if (found == m_map_objects.end() || override_refused(object_id, found->second))
		{
			return;
		}
		if (m_dev_moving_object == object_id)
		{
			m_dev_moving_object = 0;
		}
		const std::uint16_t display_id = found->second.display_id;
		const game::tile_coord at{found->second.tile_x, found->second.tile_y};
		bool saved = false;
		if (is_dev_object(object_id))
		{
			// the placement's entry goes; the later ones' ids shift, so the pick goes with it
			static_cast<void>(m_dev_placements.remove_at(object_id - dev_object_id_base));
			saved = save_dev_placements();
			m_debug_target_object = 0;
			if (auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor))
			{
				editor->clear_target();
			}
			reinject_dev_placements();
		}
		else
		{
			spawn_override entry;
			entry.map_id = m_map_id;
			if (const std::string* name = m_context.content.map_name_of(m_map_id))
			{
				entry.map_name = *name;
			}
			const game::tile_coord origin = streamed_tile_of(object_id, found->second);
			entry.display_id = display_id;
			entry.x = origin.x;
			entry.y = origin.y;
			entry.removed = true;
			m_spawn_overrides.set(std::move(entry));
			withhold_object(object_id); // still the pick: Revert brings it back
			saved = save_spawn_overrides();
			push_place_view();
		}
		if (saved) // otherwise the status line keeps the save failure
		{
			say_place_status(lang::format("object_editor.removed_object",
			                              {std::to_string(display_id), std::to_string(at.x), std::to_string(at.y)}));
		}
		push_pick_view();
	}

	void in_game_screen::revert_picked_object()
	{
		const std::uint32_t object_id = m_debug_target_object;
		if (object_id == 0 || is_dev_object(object_id))
		{
			return;
		}
		const map_object* object = nullptr;
		if (const auto withheld = m_dev_withheld_objects.find(object_id); withheld != m_dev_withheld_objects.end())
		{
			object = &withheld->second;
		}
		else if (const auto standing = m_map_objects.find(object_id); standing != m_map_objects.end())
		{
			object = &standing->second;
		}
		if (object == nullptr)
		{
			return;
		}
		const std::uint16_t display_id = object->display_id;
		const game::tile_coord origin = streamed_tile_of(object_id, *object);
		const bool carries = m_dev_withheld_objects.contains(object_id) || m_dev_moved_origins.contains(object_id);
		if (!carries || !m_spawn_overrides.revert(m_map_id, display_id, origin.x, origin.y))
		{
			return;
		}
		if (m_dev_moving_object == object_id)
		{
			m_dev_moving_object = 0;
		}
		if (m_dev_withheld_objects.contains(object_id))
		{
			restore_withheld_object(object_id);
		}
		else if (const auto standing = m_map_objects.find(object_id); standing != m_map_objects.end())
		{
			set_object_tile(object_id, standing->second, origin.x, origin.y);
			m_dev_moved_origins.erase(object_id);
		}
		const bool saved = save_spawn_overrides();
		push_place_view();
		if (saved) // otherwise the status line keeps the save failure
		{
			say_place_status(lang::format("object_editor.reverted_object",
			                              {std::to_string(display_id), std::to_string(origin.x), std::to_string(origin.y)}));
		}
		push_pick_view();
	}

	bool in_game_screen::save_spawn_overrides()
	{
		std::string error;
		if (!m_spawn_overrides.save(error))
		{
			say_place_status(lang::format("object_editor.override_save_failed", {error}));
			return false;
		}
		return true;
	}

	void in_game_screen::push_pick_view()
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr)
		{
			return;
		}
		object_editor_dialog::pick_view view;
		const std::uint32_t object_id = m_debug_target_object;
		if (const auto withheld = m_dev_withheld_objects.find(object_id); withheld != m_dev_withheld_objects.end())
		{
			view.display_id = withheld->second.display_id;
			view.x = withheld->second.tile_x;
			view.y = withheld->second.tile_y;
			view.removed = true;
		}
		else if (const auto standing = m_map_objects.find(object_id); object_id != 0 && standing != m_map_objects.end())
		{
			view.display_id = standing->second.display_id;
			view.x = standing->second.tile_x;
			view.y = standing->second.tile_y;
			view.placement = is_dev_object(object_id);
			view.moved = m_dev_moved_origins.contains(object_id);
			view.moving = m_dev_moving_object == object_id;
		}
		editor->set_pick_view(view);
	}

	std::uint16_t in_game_screen::pivot_target()
	{
		if (m_pivot_card_display_id != 0)
		{
			return m_pivot_card_display_id; // the last card armed, kept through the switch to the Pivot tab
		}
		const auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		return editor != nullptr && editor->has_target() ? editor->display_id() : std::uint16_t{0};
	}

	pivot_override in_game_screen::pivot_entry_for(std::uint16_t display_id)
	{
		if (const pivot_override* live = m_pivot_overrides.find(display_id))
		{
			return *live;
		}
		// a fresh entry from the live art: its own cell, or the whole cycle of an animation, each frame's base its own
		const object_art_ref ref = object_art_of(display_id);
		pivot_override entry;
		entry.display_id = display_id;
		const object_art::entry* own = object_art::find(display_id);
		if (own != nullptr && ref.shadows == &m_context.dynamic_shadows)
		{
			// an own sheet is named, not numbered: the group is its whole entry path
			const object_art::sheet& listed = object_art::sheets()[own->sheet_index];
			entry.group = listed.folder + "/" + listed.names.front();
			entry.sheet = 0;
		}
		else
		{
			entry.group = std::string(object_frames_group);
			entry.sheet = ref.sheet;
		}
		const std::size_t count = ref.animation != nullptr ? static_cast<std::size_t>(ref.animation->frame_count) : 1;
		for (std::size_t offset = 0; offset < count; ++offset)
		{
			const std::size_t frame_index = ref.frame + offset;
			if (frame_index >= ref.art->get_frame_count())
			{
				break;
			}
			const hb::shared::sprite_sheet::sprite_frame frame = ref.art->get_frame(frame_index);
			entry.frames.push_back({frame_index, frame.pivot_x, frame.pivot_y, frame.pivot_x, frame.pivot_y});
		}
		return entry;
	}

	void in_game_screen::apply_pivot_entry(const pivot_override& entry, bool to_base)
	{
		const object_art_ref ref = object_art_of(entry.display_id);
		const std::size_t count = ref.art->get_frame_count();
		if (count == 0)
		{
			return; // no art loaded for it: nothing to move
		}
		std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
		frames.reserve(count);
		for (std::size_t index = 0; index < count; ++index)
		{
			frames.push_back(ref.art->get_frame(index));
		}
		for (const pivot_frame_override& frame : entry.frames)
		{
			if (frame.frame < count)
			{
				frames[frame.frame].pivot_x = to_base ? frame.base_x : frame.pivot_x;
				frames[frame.frame].pivot_y = to_base ? frame.base_y : frame.pivot_y;
			}
		}
		static_cast<void>(ref.art->set_pivots(frames));
		if (ref.shadows != nullptr && ref.shadows->is_loaded())
		{
			static_cast<void>(ref.shadows->set_pivots(ref.sheet, frames)); // the shadow bakes sit in the same anchor space
		}
		ref.art->drop_recolored(); // a tinted copy carries the pivot it was made with
	}

	void in_game_screen::apply_pivot_overrides()
	{
		for (const pivot_override& entry : m_pivot_overrides.entries())
		{
			apply_pivot_entry(entry, false);
		}
		object_pivots_moved();
	}

	void in_game_screen::object_pivots_moved()
	{
		// everything measured from the old pivots; the next frame re-measures on sight
		m_object_art_extents.clear();
		m_ground_covers.clear(); // HB-0803: the tiles a ground-layer art covers moved with it
		m_object_depth_columns.clear();
		m_walk_behind_occluders.clear();
		m_draw_items.clear();
	}

	void in_game_screen::nudge_pivot(int dx, int dy)
	{
		const std::uint16_t display_id = pivot_target();
		if (display_id == 0 || (dx == 0 && dy == 0))
		{
			return;
		}
		pivot_override entry = pivot_entry_for(display_id);
		for (pivot_frame_override& frame : entry.frames)
		{
			frame.pivot_x = nudged(frame.pivot_x, dx);
			frame.pivot_y = nudged(frame.pivot_y, dy);
		}
		apply_pivot_entry(entry, false);
		m_pivot_overrides.set(std::move(entry)); // dropped when every frame is back on its base
		m_unsaved_pivots.insert(display_id);
		object_pivots_moved();
		push_pivot_view();
	}

	void in_game_screen::save_pivots()
	{
		std::string error;
		const bool saved = m_pivot_overrides.save(error);
		if (saved)
		{
			m_unsaved_pivots.clear();
			m_saved_pivot_ids.clear();
			for (const pivot_override& entry : m_pivot_overrides.entries())
			{
				m_saved_pivot_ids.insert(entry.display_id);
			}
		}
		push_pivot_view();
		if (auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor))
		{
			editor->set_pivot_status(saved ? std::string(lang::get("object_editor.pivot_saved"))
			                               : lang::format("object_editor.pivot_save_failed", {error}));
		}
	}

	void in_game_screen::revert_pivot()
	{
		const std::uint16_t display_id = pivot_target();
		const pivot_override* live = m_pivot_overrides.find(display_id);
		if (display_id == 0 || live == nullptr)
		{
			return;
		}
		apply_pivot_entry(*live, true); // the archive's pivots back
		static_cast<void>(m_pivot_overrides.revert(display_id));
		// unsaved only while the file still holds the dropped entry (Save writes it out)
		if (m_saved_pivot_ids.contains(display_id))
		{
			m_unsaved_pivots.insert(display_id);
		}
		else
		{
			m_unsaved_pivots.erase(display_id);
		}
		object_pivots_moved();
		push_pivot_view();
		if (auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor))
		{
			editor->set_pivot_status(std::string(lang::get("object_editor.pivot_reverted")));
		}
	}

	void in_game_screen::discard_unsaved_pivots()
	{
		if (m_unsaved_pivots.empty())
		{
			return;
		}
		for (const std::uint16_t display_id : m_unsaved_pivots)
		{
			if (const pivot_override* live = m_pivot_overrides.find(display_id))
			{
				apply_pivot_entry(*live, true);
			}
		}
		const std::unordered_set<std::uint16_t> dropped = std::move(m_unsaved_pivots);
		m_unsaved_pivots.clear();
		const std::filesystem::path file = m_pivot_overrides.file(); // a copy: load() resets the set it reads into
		m_pivot_overrides.load(file);
		for (const pivot_override& entry : m_pivot_overrides.entries())
		{
			if (dropped.contains(entry.display_id))
			{
				apply_pivot_entry(entry, false); // the saved edit back
			}
		}
		object_pivots_moved();
	}

	void in_game_screen::push_pivot_view()
	{
		auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor);
		if (editor == nullptr)
		{
			return;
		}
		object_editor_dialog::pivot_view view;
		view.display_id = pivot_target();
		if (view.display_id != 0)
		{
			const pivot_override entry = pivot_entry_for(view.display_id);
			view.frames = entry.frames.size();
			if (!entry.frames.empty())
			{
				view.pivot_x = entry.frames.front().pivot_x;
				view.pivot_y = entry.frames.front().pivot_y;
			}
			view.edited = m_pivot_overrides.find(view.display_id) != nullptr;
			view.unsaved = m_unsaved_pivots.contains(view.display_id);
			view.ground = object_draw_layers::is_ground(view.display_id);
		}
		editor->set_pivot_view(view);
	}

	void in_game_screen::set_ground_layer(bool ground)
	{
		const std::uint16_t display_id = pivot_target();
		if (display_id == 0)
		{
			return;
		}
		std::string error;
		const object_draw_layers::draw_layer layer =
			ground ? object_draw_layers::draw_layer::ground : object_draw_layers::draw_layer::sorted;
		const bool saved = object_draw_layers::set_and_save(display_id, layer, error);
		push_pivot_view(); // the box shows the live table: unchanged when the save failed
		if (auto* editor = m_dialogs.find_as<object_editor_dialog>(dialog_id::object_editor))
		{
			editor->set_pivot_status(saved ? std::string(lang::get("object_editor.ground_saved"))
			                               : lang::format("object_editor.ground_save_failed", {error}));
		}
	}

} // namespace hb::client

#endif
