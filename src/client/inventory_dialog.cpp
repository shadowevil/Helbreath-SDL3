#include "inventory_dialog.h"

#include "asset_ids.h"
#include "font.h"
#include "font_cache.h"        // the glyph-atlas size cache: the post-scaled stack badge takes its atlas here
#include "graphics_settings.h" // effective_ui_scale (the dialog scope the badge is drawn inside)
#include "item_catalog.h"
#include "item_text.h" // grouped_number (thousands separators on the stack count)
#include "item_ui_constants.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/item.h"
#include "shared/game/sprite_sheet.h"
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <string>
#include <vector>

namespace hb::client
{
	namespace
	{

		constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

		// placeholder for an item whose display_id the catalog cannot resolve: a small magenta square in its place.
		constexpr int missing_icon_size = 8;
		constexpr color missing_icon_color{255, 0, 255, 255};

		// hover/grab detection extends this many pixels (Chebyshev) past the icon's silhouette, so small items are
		// easier to grab (the broad-phase rect gate and the pixel mask both honour it).
		constexpr int item_hit_margin = 4;

		// the raise-to-front ceiling: pos_z rides the wire as a u8, so a grab's bump caps here.
		constexpr int item_pos_z_max = 255;

		// the stack-count badge sits JUST BELOW the icon art, right-aligned to this fraction of the art's width so
		// it tucks under the item and any longer count flows leftward. gap is the px between the art bottom and the
		// count's top.
		constexpr float stack_count_width_fraction = 0.8f;
		constexpr int stack_count_below_gap = 1;
		// the badge uses the 11px label font scaled up ~2px (to ~13px) for readability on the icon.
		constexpr float stack_count_font_scale = 13.0f / 11.0f;

	} // namespace

	inventory_dialog::inventory_dialog()
		: dialog(dialog_id::inventory, std::string{}, dialog_tier::normal)
	{
	}

	void inventory_dialog::set_items(std::span<const panel_item> items)
	{
		// the owner re-feeds the bag snapshot every frame; an item being dragged lives at a TRANSIENT position in
		// our copy (not yet persisted), so preserve it across the re-feed - otherwise the dragged icon snaps back
		// to its stored slot each frame and the drag appears dead. On release the move handler persists it and the
		// next snapshot carries the new position.
		if (m_drag_guid == 0)
		{
			m_items.assign(items.begin(), items.end());
			return;
		}
		int drag_x = 0, drag_y = 0, drag_z = 1;
		bool found = false;
		for (const panel_item& item : m_items)
		{
			if (item.guid == m_drag_guid)
			{
				drag_x = item.pos_x;
				drag_y = item.pos_y;
				drag_z = item.pos_z;
				found = true;
				break;
			}
		}
		m_items.assign(items.begin(), items.end());
		if (found)
		{
			for (panel_item& item : m_items)
			{
				if (item.guid == m_drag_guid)
				{
					item.pos_x = drag_x;
					item.pos_y = drag_y;
					item.pos_z = drag_z;
					break;
				}
			}
		}
	}

	void inventory_dialog::on_open(screen_context& ctx)
	{
		// size the panel to the chest sprite and centre it in the view, BEFORE the first render (no top-left
		// flash). After that the base owns the window position (dragging the whole chest moves m_panel), and the
		// manager restores where the user last left it. Centre the LOGICAL panel: the base scales it about its own
		// centre, so a centred logical panel stays centred on screen at any UI scale.
		const hb::shared::sprite_sheet::sprite_frame frame =
			ctx.ui_widgets[ui_widgets::inventory].get_frame(ui_widgets::inventory_background);
		set_size(frame.logical_width(), frame.logical_height());
		center_in(ctx.target.ui_width(), view_height);
	}

	void inventory_dialog::layout_page(int /*page*/, const rect& /*area*/, int /*top_y*/, screen_context& /*ctx*/)
	{
		// nothing to lay out: the chest panel is sized + placed in on_open, the items free-float at panel-relative
		// coords, and the base owns the window position thereafter.
	}

	void inventory_dialog::render_background(renderer& target, screen_context& ctx)
	{
		// the chest sprite IS the panel (drawn inside the base's scale-about-centre scope, like any dialog body)
		sprite& panel = ctx.ui_widgets[ui_widgets::inventory];
		panel.draw(target, ui_widgets::inventory_background, m_panel.x, m_panel.y);
	}

	void inventory_dialog::draw_pack_item(renderer& target, screen_context& ctx, const panel_item& item, bool highlighted)
	{
		const int x = m_panel.x + item.pos_x;
		const int y = m_panel.y + item.pos_y;
		const int frame = item_catalog::frame_for(item.display_id, m_wearer_sex, false);
		if (frame < 0)
		{
			target.fill_rect(rect{x, y, missing_icon_size, missing_icon_size}, missing_icon_color);
			return;
		}
		sprite& pack_icons = ctx.item_atlases[item_catalog::pack_atlas_sprite];
		if (item.max_durability > 0 && item.current_durability == 0)
		{
			// broken: the icon reads red until a blacksmith repairs it (equip/use are blocked meanwhile)
			pack_icons.draw_tinted(target, static_cast<std::size_t>(frame), x, y, ui_colors::item_broken_tint);
		}
		else
		{
			pack_icons.draw(target, static_cast<std::size_t>(frame), x, y);
		}
		if (highlighted)
		{
			pack_icons.draw_tinted_additive(target, static_cast<std::size_t>(frame), x, y,
			                                ui_colors::item_hover_highlight);
		}
		// a stack of more than one shows its count in the icon's bottom-right corner (Diablo-style). Drawn in the
		// same panel-scaled space as the icon so it tracks the icon size; the logical footprint is design_* (the
		// HD-bake on-screen size), falling back to the atlas rect when unset.
		if (item.quantity > 1)
		{
			const hb::shared::sprite_sheet::sprite_frame f = pack_icons.get_frame(static_cast<std::size_t>(frame));
			const int icon_w = f.design_width != 0 ? f.design_width : f.width;
			const int icon_h = f.design_height != 0 ? f.design_height : f.height;
			const std::string count = item_text::grouped_number(item.quantity); // 100000 -> "100,000" (gold, big stacks)
			// the 11px label font reads a touch small on the icon, so scale it up ~2px; the shadowed helper is
			// unscaled, so hand-draw the one-px drop shadow under the scaled glyphs.
			//
			// A double density fault, so the atlas comes from the size cache rather than the screen-pinned face:
			// this badge is drawn INSIDE the dialog's UI-scale scope AND then post-scaled, so its true draw density
			// is the PRODUCT of the two - which is why effective_ui_scale belongs in the chain here (unlike the HUD
			// and the world, which sit outside any scope). The logical height stays the pinned face's own, so
			// font_cache reports LOGICAL metrics and the measurement below - and the badge placement it drives - is
			// unchanged; only sharpness moves. The reference is used and dropped within this block (font_cache.h).
			font& count_font = ctx.fonts.at(font_face::body, ctx.font_label.get_pixel_height(),
			                                effective_ui_scale(ctx.graphics.ui_scale) * stack_count_font_scale);
			const float text_w = static_cast<float>(count_font.measure_text(count)) * stack_count_font_scale;
			// measure against the icon's ACTUAL OPAQUE art (the pixel silhouette), not the frame/design box: the
			// atlas is baked 1:1 so the mask's pixel space maps straight to on-screen, and the design box can pad
			// past OR fall short of the silhouette (meat, bread, jelly). The count sits JUST BELOW the art and is
			// right-aligned to 80% of the art's width, so it tucks under the item and a long number flows left.
			// (The mask is loaded once per render pass in render_contents, not here per item.)
			int content_left = 0, content_top = 0, content_right = 0, content_bottom = 0;
			int art_left = 0;
			int art_right = 0;
			int art_bottom = 0;
			if (m_item_masks.content_bounds(frame, content_left, content_top, content_right, content_bottom))
			{
				art_left = x + content_left;
				art_right = x + content_right;
				art_bottom = y + content_bottom;
			}
			else
			{
				// no mask: fall back to the drawn content box (origin + pivot spans [pivot, pivot + icon])
				art_left = x + f.pivot_x;
				art_right = x + f.pivot_x + icon_w;
				art_bottom = y + f.pivot_y + icon_h;
			}
			const float right_edge =
				static_cast<float>(art_left) + stack_count_width_fraction * static_cast<float>(art_right - art_left);
			const float badge_x = right_edge - text_w;                                  // right-aligned, flows left
			const float badge_y = static_cast<float>(art_bottom + stack_count_below_gap); // just below the art
			count_font.draw_text_scaled(target, count, badge_x + 1.0f, badge_y + 1.0f, stack_count_font_scale,
			                            ui_colors::text_shadow);
			count_font.draw_text_scaled(target, count, badge_x, badge_y, stack_count_font_scale,
			                            ui_colors::gold_label);
		}
	}

	void inventory_dialog::render_contents(renderer& target, int /*page*/, const rect& /*area*/, screen_context& ctx)
	{
		// the pixel masks back the stack-count badge placement (opaque art bounds); load them once per render pass
		// rather than rebuilding the pak path for every stacked item in draw_pack_item (the load itself is one-shot).
		m_item_masks.ensure_loaded(ctx.archives, "sprites/item_atlases");
		// items free-float on the chest at panel-relative logical coords (the base scale transforms them). Draw
		// back-to-front (low pos_z first). The actively-dragged item is SKIPPED here and drawn instead in
		// render_page_overlay (outside the scroll clip) so it stays visible when dragged off the panel. The hovered
		// item (only when not dragging) gets a faint additive highlight.
		std::vector<std::size_t> order;
		order.reserve(m_items.size());
		for (std::size_t i = 0; i < m_items.size(); ++i)
		{
			if (m_drag_guid != 0 && m_items[i].guid == m_drag_guid)
			{
				continue; // the dragged icon draws unclipped in the overlay, on top of everything
			}
			order.push_back(i);
		}
		std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
		          {
			          if (m_items[a].pos_z != m_items[b].pos_z)
			          {
				          return m_items[a].pos_z < m_items[b].pos_z;
			          }
			          return a < b;
		          });

		for (const std::size_t idx : order)
		{
			const panel_item& item = m_items[idx];
			draw_pack_item(target, ctx, item, m_drag_guid == 0 && item.guid == m_hover_guid);
		}
	}

	bool inventory_dialog::can_accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/) const
	{
		// a bag-to-SAME-bag move is a local reposition (handled in our own release), NOT an accept - refuse it so
		// the broker leaves it to us. Everything else (a worn item dragged off the doll) the bag takes.
		if (payload.source_dialog_id == id() && payload.source_kind == drag_source_kind::bag_slot)
		{
			return false;
		}
		return true;
	}

	bool inventory_dialog::accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/,
	                                   screen_context& /*ctx*/)
	{
		// a worn item dropped here from the Character window: unequip it (the server returns it to its stored bag
		// slot and resnapshots). unequip carries only the guid - no position rides along.
		if (payload.source_kind == drag_source_kind::equip_slot)
		{
			if (m_on_unequip)
			{
				m_on_unequip(payload.guid);
			}
			return true;
		}
		return false; // a future cross-bag move would land here
	}

	void inventory_dialog::cancel_drag()
	{
		// the broker hard-cancelled our drag (a modal stole focus, or we are closing): snap the grabbed item home
		// and drop the grab. No owner callback - nothing was committed.
		if (m_drag_guid == 0)
		{
			return;
		}
		for (panel_item& item : m_items)
		{
			if (item.guid == m_drag_guid)
			{
				item.pos_x = m_drag_origin_x;
				item.pos_y = m_drag_origin_y;
				item.pos_z = m_drag_origin_z;
				break;
			}
		}
		m_drag_guid = 0;
		m_item_moved = false;
		m_item_raised = false;
	}

	void inventory_dialog::render_cursor_overlay(renderer& target, screen_context& ctx)
	{
		// the held item's tooltip, drawn by the manager at this window's UI scale about the cursor - the shared look.
		inventory_panel::render_held_tooltip(target, ctx, m_items, m_drag_guid);
	}

	std::uint64_t inventory_dialog::item_at(int local_x, int local_y, screen_context& ctx)
	{
		if (m_items.empty())
		{
			return 0;
		}
		m_item_masks.ensure_loaded(ctx.archives, "sprites/item_atlases");
		std::vector<std::size_t> order(m_items.size());
		std::iota(order.begin(), order.end(), static_cast<std::size_t>(0));
		std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
		          {
			          if (m_items[a].pos_z != m_items[b].pos_z)
			          {
				          return m_items[a].pos_z > m_items[b].pos_z;
			          }
			          return a > b;
		          });

		for (const std::size_t idx : order)
		{
			const panel_item& item = m_items[idx];
			const int rel_x = local_x - item.pos_x;
			const int rel_y = local_y - item.pos_y;
			const int frame = item_catalog::frame_for(item.display_id, m_wearer_sex, false);
			if (frame < 0)
			{
				if (rel_x >= -item_hit_margin && rel_x < missing_icon_size + item_hit_margin &&
				    rel_y >= -item_hit_margin && rel_y < missing_icon_size + item_hit_margin)
				{
					return item.guid;
				}
				continue;
			}
			int pivot_x = 0, pivot_y = 0, width = 0, height = 0;
			if (!m_item_masks.frame_bounds(frame, pivot_x, pivot_y, width, height))
			{
				continue;
			}
			if (rel_x < pivot_x - item_hit_margin || rel_x >= pivot_x + width + item_hit_margin ||
			    rel_y < pivot_y - item_hit_margin || rel_y >= pivot_y + height + item_hit_margin)
			{
				continue;
			}
			if (m_item_masks.hit_test(frame, rel_x, rel_y, item_hit_margin))
			{
				return item.guid;
			}
		}
		return 0;
	}

	bool inventory_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		switch (incoming.type)
		{
		case event_type::mouse_button_down:
			if (incoming.button == mouse_button::right)
			{
				// right-click closes (the base routes right-presses inside the panel here). Abort any live drag
				// FIRST, or the broker keeps drawing a floating icon for this (now-destroyed) bag forever.
				if (m_drag_guid != 0)
				{
					cancel_item_drag(); // clears the broker + our cancel_drag() snaps the item home + clears m_drag_guid
				}
				request_close();
				return true;
			}
			if (incoming.button != mouse_button::left || !m_panel.contains(incoming.x, incoming.y))
			{
				return false;
			}
			{
				const int local_x = incoming.x - m_panel.x;
				const int local_y = incoming.y - m_panel.y;
				const std::uint64_t hit = item_at(local_x, local_y, ctx);
				if (hit == 0)
				{
					return false; // empty panel area: let the base drag the whole window
				}
				const bool double_click = m_double_click_timer > 0.0 && m_double_click_guid == hit &&
				                          std::abs(incoming.x - m_double_click_x) <= item_double_click_slop &&
				                          std::abs(incoming.y - m_double_click_y) <= item_double_click_slop;
				if (double_click)
				{
					m_double_click_timer = 0.0;
					// context-aware double-click: a consumable is USED, an equippable is EQUIPPED (mirrors the
					// original's right-click-to-use / double-click-to-equip split, folded onto one gesture here)
					constexpr int consumable = static_cast<int>(hb::shared::game::item_type::consumable);
					for (const panel_item& item : m_items)
					{
						if (item.guid != hit)
						{
							continue;
						}
						if (item.item_type == consumable)
						{
							if (m_on_use)
							{
								m_on_use(hit); // the owner sends the use_item_request
							}
						}
						else if (item.equip_position != 0)
						{
							if (m_on_equip)
							{
								m_on_equip(hit); // the owner sends the equip request
							}
						}
						break;
					}
					m_drag_guid = 0; // do not also start a drag from this press
					return true;
				}
				m_double_click_timer = item_double_click_window;
				m_double_click_guid = hit;
				m_double_click_x = incoming.x;
				m_double_click_y = incoming.y;
				m_drag_guid = hit;
				m_hover_guid = hit;
				m_item_moved = false;
				m_item_raised = false;
				int max_other_z = 0;
				panel_item* grabbed = nullptr;
				for (panel_item& item : m_items)
				{
					if (item.guid == hit)
					{
						grabbed = &item;
					}
					else
					{
						max_other_z = std::max(max_other_z, item.pos_z);
					}
				}
				if (grabbed != nullptr)
				{
					m_item_drag_dx = local_x - grabbed->pos_x;
					m_item_drag_dy = local_y - grabbed->pos_y;
					m_drag_origin_x = grabbed->pos_x;
					m_drag_origin_y = grabbed->pos_y;
					m_drag_origin_z = grabbed->pos_z;
					const int target_z = std::min(max_other_z + 1, item_pos_z_max);
					if (grabbed->pos_z < target_z)
					{
						grabbed->pos_z = target_z;
						m_item_raised = true;
					}
					// populate the broker so it owns the floating icon across windows (the icon leaves our clip
					// when dragged off the panel); we keep the local m_drag_guid/origin for the reposition + snap.
					drag_payload payload;
					payload.guid = grabbed->guid;
					payload.display_id = grabbed->display_id;
					payload.pack_frame = item_catalog::frame_for(grabbed->display_id, m_wearer_sex, false);
					payload.equip_position = grabbed->equip_position;
					payload.source_kind = drag_source_kind::bag_slot;
					payload.source_dialog_id = id();
					begin_item_drag(payload, m_item_drag_dx, m_item_drag_dy);
				}
				return true;
			}
		case event_type::mouse_move:
			if (m_drag_guid != 0)
			{
				for (panel_item& item : m_items)
				{
					if (item.guid != m_drag_guid)
					{
						continue;
					}
					// the icon tracks the cursor freely (NOT clamped) so it can be dragged out of the bag
					const int new_x = (incoming.x - m_panel.x) - m_item_drag_dx;
					const int new_y = (incoming.y - m_panel.y) - m_item_drag_dy;
					if (item.pos_x != new_x || item.pos_y != new_y)
					{
						item.pos_x = new_x;
						item.pos_y = new_y;
						m_item_moved = true;
					}
					break;
				}
				return true;
			}
			m_hover_guid = m_panel.contains(incoming.x, incoming.y)
			                   ? item_at(incoming.x - m_panel.x, incoming.y - m_panel.y, ctx)
			                   : 0;
			return false;
		case event_type::mouse_button_up:
			if (m_drag_guid != 0 && incoming.button == mouse_button::left)
			{
				// the broker resolves the drop against any opted-in target under the cursor (or the world seam).
				// A same-bag move is refused by our own can_accept_drop, so it comes back as "rejected" and is a
				// local reposition - exactly today's behaviour. Accepted means another window (or the world) took
				// the item; the server snapshot will move it, so we just clear our transient grab.
				const drag_broker::drop_result result = end_item_drag(ctx);
				const bool on_panel = m_panel.contains(incoming.x, incoming.y);
				for (panel_item& item : m_items)
				{
					if (item.guid != m_drag_guid)
					{
						continue;
					}
					if (result == drag_broker::drop_result::accepted)
					{
						break; // it left the bag; the authoritative snapshot repositions it
					}
					if (on_panel && (m_item_moved || m_item_raised))
					{
						if (m_on_move)
						{
							m_on_move(item.guid, item.pos_x, item.pos_y, item.pos_z); // reposition in the bag
						}
					}
					else
					{
						item.pos_x = m_drag_origin_x;
						item.pos_y = m_drag_origin_y;
						item.pos_z = m_drag_origin_z; // off-panel, nothing took it: snap back (incl. the grab's raise)
					}
					break;
				}
				m_drag_guid = 0;
				m_item_moved = false;
				m_item_raised = false;
				// the drag swallowed every move, so the hover is stale (it still points at the dragged item); refresh
				// it from where the cursor actually landed, or the released item stays lit until the next move.
				m_hover_guid = m_panel.contains(incoming.x, incoming.y)
				                   ? item_at(incoming.x - m_panel.x, incoming.y - m_panel.y, ctx)
				                   : 0;
				return true;
			}
			return false;
		default:
			return false;
		}
	}

	void inventory_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		if (m_double_click_timer > 0.0)
		{
			m_double_click_timer = std::max(0.0, m_double_click_timer - step_seconds);
		}
	}

} // namespace hb::client
