#include "inventory_dialog.h"

#include "ui_slots.h"
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"        // the glyph-atlas size cache: the post-scaled stack badge takes its atlas here
#include "graphics_settings.h" // effective_ui_scale (the dialog scope the badge is drawn inside)
#include "item_art.h"
#include "item_catalog.h"
#include "item_text.h" // grouped_number (the stack count) + display_name (the name a slot row reports)
#include "item_ui_constants.h"
#include "item_use_state.h" // is_fishing_rod
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_item_row.h" // draw_stack_count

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
	inventory_dialog::inventory_dialog()
		: dialog(dialog_id::inventory, std::string{}, dialog_tier::normal)
	{
	}

	// (see .claude/design/decisions/inventory-interaction.md)
	void inventory_dialog::set_items(std::span<const panel_item> items)
	{
		// a dragged item's position is transient (not yet persisted), so it survives the per-frame re-feed
		if (m_drag_row_id == 0)
		{
			m_items.assign(items.begin(), items.end());
			return;
		}
		int drag_x = 0;
		int drag_y = 0;
		int drag_z = 1;
		bool found = false;
		for (const panel_item& item : m_items)
		{
			if (item.row_id == m_drag_row_id)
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
				if (item.row_id == m_drag_row_id)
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
		// size to the chest and centre the LOGICAL panel before the first render; it scales about its centre
		const hb::shared::sprite_sheet::sprite_frame frame =
			ctx.ui_widgets[ui_widgets::inventory].get_frame(only_frame);
		set_size(frame.logical_width(), frame.logical_height());
		center_in(ctx.target.ui_width(), dialog_view_height);
	}

	void inventory_dialog::layout_page(int /*page*/, const rect& /*area*/, int /*top_y*/, screen_context& ctx)
	{
		// on_open sizes the chest and the items free-float at panel-relative coords; every pass (render and event)
		// first pulls any out-of-range resting item back inside the margin, so it is always visible and clickable
		m_item_masks.ensure_loaded(ctx.archives);
		clamp_resting_items();
	}

	void inventory_dialog::item_art_bounds(const panel_item& item, int& left, int& top, int& right, int& bottom) const
	{
		left = 0;
		top = 0;
		right = missing_icon_size;
		bottom = missing_icon_size;
		const int frame = item_catalog::frame_for(item.display_id, m_wearer_sex, false);
		if (frame >= 0)
		{
			int content_left = 0, content_top = 0, content_right = 0, content_bottom = 0;
			if (m_item_masks.content_bounds(frame, content_left, content_top, content_right, content_bottom))
			{
				left = content_left;
				top = content_top;
				right = content_right;
				bottom = content_bottom;
			}
		}
	}

	void inventory_dialog::clamp_to_panel(const panel_item& item, int& pos_x, int& pos_y) const
	{
		int left = 0, top = 0, right = 0, bottom = 0;
		item_art_bounds(item, left, top, right, bottom);
		const int margin_x = static_cast<int>(static_cast<float>(m_panel.width) * item_margin_fraction);
		const int margin_y = static_cast<int>(static_cast<float>(m_panel.height) * item_margin_fraction);
		// the far edge first, then the near edge, so art larger than the inset area pins to the top-left margin
		pos_x = std::min(pos_x, m_panel.width - margin_x - right);
		pos_x = std::max(pos_x, margin_x - left);
		pos_y = std::min(pos_y, m_panel.height - margin_y - bottom);
		pos_y = std::max(pos_y, margin_y - top);
	}

	void inventory_dialog::clamp_resting_items()
	{
		if (m_panel.width <= 0 || m_panel.height <= 0)
		{
			return;
		}
		for (panel_item& item : m_items)
		{
			if (item.row_id == m_drag_row_id)
			{
				continue; // a held item tracks the cursor freely; it is clamped on release
			}
			int pos_x = item.pos_x;
			int pos_y = item.pos_y;
			clamp_to_panel(item, pos_x, pos_y);
			if (pos_x == item.pos_x && pos_y == item.pos_y)
			{
				continue;
			}
			item.pos_x = pos_x;
			item.pos_y = pos_y;
			const auto sent = std::find_if(m_sent_corrections.begin(), m_sent_corrections.end(),
			                               [&](const sent_correction& c) { return c.row_id == item.row_id; });
			if (sent != m_sent_corrections.end() && sent->pos_x == pos_x && sent->pos_y == pos_y)
			{
				continue; // already asked the server to save this; the owner's copy catches up on its reply
			}
			if (sent != m_sent_corrections.end())
			{
				sent->pos_x = pos_x;
				sent->pos_y = pos_y;
			}
			else
			{
				m_sent_corrections.push_back(sent_correction{item.row_id, pos_x, pos_y});
			}
			if (m_on_move)
			{
				m_on_move(item.row_id, pos_x, pos_y, item.pos_z);
			}
		}
	}

	void inventory_dialog::render_background(renderer& target, screen_context& ctx)
	{
		// the chest sprite IS the panel (drawn inside the base's scale-about-centre scope, like any dialog body)
		sprite& panel = ctx.ui_widgets[ui_widgets::inventory];
		panel.draw(target, only_frame, m_panel.x, m_panel.y);
	}

	// (see .claude/design/decisions/inventory-interaction.md)
	void inventory_dialog::draw_pack_item(renderer& target, screen_context& ctx, const panel_item& item, bool highlighted)
	{
		const int x = m_panel.x + item.pos_x;
		const int y = m_panel.y + item.pos_y;
		const int frame = item_catalog::frame_for(item.display_id, m_wearer_sex, false);
		if (frame < 0)
		{
			target.fill_rect(rect{x, y, missing_icon_size, missing_icon_size}, ui_colors::missing_icon_magenta);
			return;
		}
		// the icon, or its recolor when the item has a tint (HB-0441)
		const item_art::frame_ref art =
			item_art::resolve(target, ctx.item_atlases, item_catalog::inventory_atlas_sprite, item.display_id,
			                  frame, item_art::color_of_copy(ctx.content, item.item_id, item.color_id, item.affix_id));
		sprite& inventory_icons = *art.art;
		// held by a window (HB-0834): half see-through, as the 1999 bag drew a disabled item (PutTransSprite2)
		const bool reserved = bag_item_disabled(item.row_id, item.quantity);
		const bool broken = item.max_durability > 0 && item.current_durability == 0;
		if (broken || reserved)
		{
			// broken: the icon reads red until a blacksmith repairs it (equip/use are blocked meanwhile)
			const color ink = broken ? ui_colors::item_broken_tint : untinted_color;
			inventory_icons.draw_tinted(target, art.frame, x, y,
			                            reserved ? ui_colors::at_alpha(ink, ui_colors::item_reserved_alpha) : ink);
		}
		else
		{
			inventory_icons.draw(target, art.frame, x, y);
		}
		if (highlighted && !reserved)
		{
			inventory_icons.draw_tinted_additive(target, art.frame, x, y,
			                                ui_colors::item_hover_highlight);
		}
	}

	void inventory_dialog::draw_item_stack_badge(renderer& target, screen_context& ctx, const panel_item& item)
	{
		const int frame = item_catalog::frame_for(item.display_id, m_wearer_sex, false);
		if (item.quantity <= 1 || frame < 0)
		{
			return;
		}
		const int x = m_panel.x + item.pos_x;
		const int y = m_panel.y + item.pos_y;
		sprite& inventory_icons = ctx.item_atlases[item_catalog::inventory_atlas_sprite];
		const hb::shared::sprite_sheet::sprite_frame f = inventory_icons.get_frame(static_cast<std::size_t>(frame));
		const int icon_w = f.design_width != 0 ? f.design_width : f.width;
		const int icon_h = f.design_height != 0 ? f.design_height : f.height;
		// the units no window holds (HB-0834); a fully held, faded stack keeps showing its whole count
		const int shown = bag_item_disabled(item.row_id, item.quantity)
		                      ? item.quantity
		                      : bag_item_free_units(item.row_id, item.quantity);
		const std::string count = item_text::grouped_number(shown); // 100000 -> "100,000" (gold, big stacks)
		// drawn inside the dialog's UI scale AND post-scaled, so the atlas density is their PRODUCT (fonts-and-text.md);
		// the kit stack count takes the post-scale and draws the kit shadow
		font& count_font = ctx.fonts.at(font_face::general, ctx.font_label.get_pixel_height(),
		                                effective_ui_scale(ctx.graphics.ui_scale) * stack_count_font_scale);
		const float text_w = static_cast<float>(count_font.measure_text(count)) * stack_count_font_scale;
		// measured against the opaque art, not the design box, which can pad past or fall short of it (hit-testing.md)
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
		const float badge_y = static_cast<float>(art_bottom + stack_count_below_gap); // just below the art
		draw_stack_count(target, count_font, count, text_w, right_edge, badge_y, stack_count_font_scale);
	}

	void inventory_dialog::render_contents(renderer& target, int /*page*/, const rect& /*area*/, screen_context& ctx)
	{
		// the masks place the stack counts: load once per pass, not per stacked item
		m_item_masks.ensure_loaded(ctx.archives);
		// back-to-front (low pos_z first); the dragged item is skipped - the broker draws it unclipped
		std::vector<std::size_t> order;
		order.reserve(m_items.size());
		for (std::size_t i = 0; i < m_items.size(); ++i)
		{
			if (m_drag_row_id != 0 && m_items[i].row_id == m_drag_row_id)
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
			draw_pack_item(target, ctx, item, m_drag_row_id == 0 && item.row_id == m_hover_row_id);
		}
		// every count above every icon: a count belongs to its stack, never to whatever overlaps it
		for (const std::size_t idx : order)
		{
			draw_item_stack_badge(target, ctx, m_items[idx]);
		}
	}

	bool inventory_dialog::can_accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/) const
	{
		// a same-bag move is our own release's reposition, so refuse it; anything else (a worn item) the bag takes
		if (payload.source_dialog_id == id() && payload.source_kind == drag_source_kind::bag_slot)
		{
			return false;
		}
		return true;
	}

	bool inventory_dialog::accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/,
	                                   screen_context& ctx)
	{
		// a stored row from the warehouse: take it into the bag (the server picks the position and answers)
		if (payload.source_kind == drag_source_kind::warehouse_row)
		{
			if (m_on_warehouse_take)
			{
				m_on_warehouse_take(payload.row_id, ctx.shift_down);
			}
			return true;
		}
		// a worn item from the Character window: unequip it (the server returns it to its stored slot; row_id only)
		if (payload.source_kind == drag_source_kind::equip_slot)
		{
			if (m_on_unequip)
			{
				m_on_unequip(payload.row_id);
			}
			return true;
		}
		return false; // a future cross-bag move would land here
	}

	void inventory_dialog::cancel_drag()
	{
		// the broker hard-cancelled the drag (a modal stole focus, or closing): snap home, nothing was committed
		if (m_drag_row_id == 0)
		{
			return;
		}
		for (panel_item& item : m_items)
		{
			if (item.row_id == m_drag_row_id)
			{
				item.pos_x = m_drag_origin_x;
				item.pos_y = m_drag_origin_y;
				item.pos_z = m_drag_origin_z;
				break;
			}
		}
		m_drag_row_id = 0;
		m_item_moved = false;
		m_item_raised = false;
	}

	void inventory_dialog::render_cursor_overlay(renderer& target, screen_context& ctx, const tooltip_style::scope& tip)
	{
		// the held item's tooltip, drawn by the manager at this window's UI scale about the cursor - the shared look.
		inventory_panel::render_held_tooltip(target, ctx, tip, m_items, m_drag_row_id);
		// with nothing held, the bag item under the cursor shows its tooltip (HB-0493)
		if (m_drag_row_id != 0 || m_hover_row_id == 0)
		{
			return;
		}
		for (const panel_item& item : m_items)
		{
			if (item.row_id == m_hover_row_id)
			{
				inventory_panel::render_item_tooltip(target, ctx, tip, item);
				return;
			}
		}
	}

	std::uint64_t inventory_dialog::item_at(int local_x, int local_y, screen_context& ctx)
	{
		if (m_items.empty())
		{
			return 0;
		}
		m_item_masks.ensure_loaded(ctx.archives);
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
					return item.row_id;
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
				return item.row_id;
			}
		}
		return 0;
	}

	// (see .claude/design/decisions/inventory-interaction.md)
	bool inventory_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		switch (incoming.type)
		{
		case event_type::mouse_button_down:
			return handle_mouse_down(incoming, ctx);
		case event_type::mouse_move:
			return handle_mouse_move(incoming, ctx);
		case event_type::mouse_button_up:
			return handle_mouse_up(incoming, ctx);
		default:
			return false;
		}
	}

	bool inventory_dialog::handle_mouse_down(const event& incoming, screen_context& ctx)
	{
		if (incoming.button == mouse_button::right)
		{
			// right-click closes; abort a live drag FIRST, or the broker keeps drawing an icon for a destroyed bag
			if (m_drag_row_id != 0)
			{
				cancel_item_drag(); // clears the broker + our cancel_drag() snaps the item home + clears m_drag_row_id
			}
			request_close();
			return true;
		}
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		const int local_x = incoming.x - m_panel.x;
		const int local_y = incoming.y - m_panel.y;
		const std::uint64_t hit = item_at(local_x, local_y, ctx);
		if (hit == 0)
		{
			return false; // empty panel area: let the base drag the whole window
		}
		if (ctx.shift_down && ctx.insert_chat_item_link)
		{
			// HB-0844: Shift+click puts the copy's chat link in the open chat input (a stack has none)
			const auto linked = std::ranges::find(m_items, hit, &panel_item::row_id);
			if (linked != m_items.end() && linked->uiid != 0 && ctx.insert_chat_item_link(linked->uiid))
			{
				return true;
			}
		}
		const bool double_click = m_double_click_timer > 0.0 && m_double_click_row_id == hit &&
		                          std::abs(incoming.x - m_double_click_x) <= item_double_click_slop &&
		                          std::abs(incoming.y - m_double_click_y) <= item_double_click_slop;
		if (double_click)
		{
			m_double_click_timer = 0.0;
			// a fully held item takes no input at all, silently, until its window lets it go (HB-0834)
			if (!item_disabled(hit) && !offer_double_click(hit))
			{
				use_or_equip(hit, ctx);
			}
			m_drag_row_id = 0; // do not also start a drag from this press
			return true;
		}
		m_double_click_timer = item_double_click_window;
		m_double_click_row_id = hit;
		m_double_click_x = incoming.x;
		m_double_click_y = incoming.y;
		if (item_disabled(hit))
		{
			return true; // a held item takes no drag at all (HB-0834); the press is swallowed, the window does not move
		}
		begin_grab(hit, local_x, local_y);
		return true;
	}

	bool inventory_dialog::has_use_effect(const panel_item& item, screen_context& ctx)
	{
		for (const std::uint16_t effect_id : item.effect_ids)
		{
			const hb::shared::net::item_effect_cache_row* effect =
				effect_id != hb::shared::game::no_item_effect ? ctx.content.item_effect_of(effect_id) : nullptr;
			if (effect != nullptr && effect->trigger == static_cast<std::uint8_t>(hb::shared::game::effect_trigger::on_item_use))
			{
				return true;
			}
		}
		return false;
	}

	void inventory_dialog::use_or_equip(std::uint64_t row_id, screen_context& ctx)
	{
		// one gesture for the original's right-click-to-use and double-click-to-equip
		constexpr int consumable = static_cast<int>(hb::shared::game::item_type::consumable);
		for (const panel_item& item : m_items)
		{
			if (item.row_id != row_id)
			{
				continue;
			}
			// HB-0666: a non-equippable item whose effect fires on use (the cooking kit, a tool) is used too;
			// HB-0715: so is a fishing rod, which arms a cast
			if (item.item_type == consumable || (item.equip_position == 0 && has_use_effect(item, ctx))
			    || (item.equip_position == 0 && is_fishing_rod(item.item_sub_type)))
			{
				if (m_on_use)
				{
					m_on_use(row_id); // the owner sends the use_item_request
				}
			}
			else if (item.equip_position != 0)
			{
				if (m_on_equip)
				{
					m_on_equip(row_id); // the owner sends the equip request
				}
			}
			break;
		}
	}

	bool inventory_dialog::item_disabled(std::uint64_t row_id) const
	{
		const auto found = std::ranges::find(m_items, row_id, &panel_item::row_id);
		return found != m_items.end() && bag_item_disabled(row_id, found->quantity);
	}

	void inventory_dialog::begin_grab(std::uint64_t row_id, int local_x, int local_y)
	{
		m_drag_row_id = row_id;
		m_hover_row_id = row_id;
		m_item_moved = false;
		m_item_raised = false;
		int max_other_z = 0;
		panel_item* grabbed = nullptr;
		for (panel_item& item : m_items)
		{
			if (item.row_id == row_id)
			{
				grabbed = &item;
			}
			else
			{
				max_other_z = std::max(max_other_z, item.pos_z);
			}
		}
		if (grabbed == nullptr)
		{
			return;
		}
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
		// the broker owns the floating icon across windows; we keep the local grab for the reposition + snap
		begin_item_drag(make_payload(*grabbed), m_item_drag_dx, m_item_drag_dy);
	}

	drag_payload inventory_dialog::make_payload(const panel_item& item) const
	{
		drag_payload payload;
		payload.row_id = item.row_id;
		payload.display_id = item.display_id;
		payload.item_id = item.item_id;
		payload.color_id = item.color_id;
		payload.affix_id = item.affix_id;
		payload.inventory_frame = item_catalog::frame_for(item.display_id, m_wearer_sex, false);
		payload.equip_position = item.equip_position;
		payload.source_kind = drag_source_kind::bag_slot;
		payload.source_dialog_id = id();
		return payload;
	}

	bool inventory_dialog::offer_double_click(std::uint64_t row_id)
	{
		if (!m_on_double_click)
		{
			return false;
		}
		for (const panel_item& item : m_items)
		{
			if (item.row_id == row_id)
			{
				return m_on_double_click(make_payload(item));
			}
		}
		return false;
	}

	void inventory_dialog::refresh_hover(const event& incoming, screen_context& ctx)
	{
		// the item's own rect decides, so art overflowing the panel edge still hovers
		m_hover_row_id = item_at(incoming.x - m_panel.x, incoming.y - m_panel.y, ctx);
	}

	bool inventory_dialog::handle_mouse_move(const event& incoming, screen_context& ctx)
	{
		if (m_drag_row_id == 0)
		{
			refresh_hover(incoming, ctx);
			return false;
		}
		for (panel_item& item : m_items)
		{
			if (item.row_id != m_drag_row_id)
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

	bool inventory_dialog::handle_mouse_up(const event& incoming, screen_context& ctx)
	{
		if (m_drag_row_id == 0 || incoming.button != mouse_button::left)
		{
			return false;
		}
		// the broker resolves the drop; our own can_accept_drop refuses a same-bag move, so "rejected" is a local
		// reposition, "accepted" means another window (or the world) took it, and "referenced" means a window took
		// a reference (the cauldron) and the item snaps back to where it was
		const drag_broker::drop_result result = end_item_drag(ctx);
		const bool on_panel = m_panel.contains(incoming.x, incoming.y);
		for (panel_item& item : m_items)
		{
			if (item.row_id != m_drag_row_id)
			{
				continue;
			}
			if (result == drag_broker::drop_result::accepted)
			{
				break; // it left the bag; the authoritative snapshot repositions it
			}
			if (on_panel && (m_item_moved || m_item_raised) && result != drag_broker::drop_result::referenced)
			{
				clamp_to_panel(item, item.pos_x, item.pos_y); // a drop near the edge lands inside the margin
				if (m_on_move)
				{
					m_on_move(item.row_id, item.pos_x, item.pos_y, item.pos_z); // reposition in the bag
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
		m_drag_row_id = 0;
		m_item_moved = false;
		m_item_raised = false;
		refresh_hover(incoming, ctx); // the drag swallowed every move, so the hover still points at the dragged item
		return true;
	}

	void inventory_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		if (m_double_click_timer > 0.0)
		{
			m_double_click_timer = std::max(0.0, m_double_click_timer - step_seconds);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	// (see .claude/design/decisions/agent-test-harness.md)
	void inventory_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		// the bag has no fixed grid: each carried item floats at its own position, so one slot row per item, in the
		// order the owner fed them (the slot index), bounded by the opaque art a click's pick resolves against
		m_item_masks.ensure_loaded(ctx.archives);
		for (std::size_t i = 0; i < m_items.size(); ++i)
		{
			const panel_item& item = m_items[i];
			const int origin_x = m_panel.x + item.pos_x;
			const int origin_y = m_panel.y + item.pos_y;
			rect bounds{origin_x, origin_y, missing_icon_size, missing_icon_size};
			const int frame = item_catalog::frame_for(item.display_id, m_wearer_sex, false);
			int left = 0;
			int top = 0;
			int right = 0;
			int bottom = 0;
			if (frame >= 0 && m_item_masks.content_bounds(frame, left, top, right, bottom))
			{
				bounds = rect{origin_x + left, origin_y + top, right - left, bottom - top};
			}
			add_widget(out, "slot" + std::to_string(i), widget_kind::slot,
			           item_text::instance_name(ctx.content, item.name, item.affix_id), bounds);
			agent_widget& widget = out.back();
			widget.slot = static_cast<int>(i);
			// the press point on the art itself: the nearest solid pixel the real pick resolves to THIS item
			// (a lower item under another's art, or a pad of transparent pixels, would grab the wrong thing)
			int aim_x = 0;
			int aim_y = 0;
			const auto picks_this_item = [&](int rel_x, int rel_y)
			{
				return item_at(item.pos_x + rel_x, item.pos_y + rel_y, ctx) == item.row_id;
			};
			if (frame >= 0 && m_item_masks.find_solid_point(frame, picks_this_item, aim_x, aim_y))
			{
				widget.aim = rect{origin_x + aim_x, origin_y + aim_y, 1, 1};
			}
			widget.item_id = item.item_id;
			widget.quantity = item.quantity;
			if (bag_item_disabled(item.row_id, item.quantity))
			{
				widget.value = std::string(reserved_widget_value); // held by a window: faded, refused to every other use
			}
		}
	}
#endif

} // namespace hb::client
