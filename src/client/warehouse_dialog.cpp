#include "warehouse_dialog.h"

#include "drag_broker.h" // bag_hold
#include "font.h"
#include "item_catalog.h"
#include "item_text.h"
#include "lang.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"
#include "ui_gold_price.h"
#include "ui_slots.h" // ui_widgets frames (the kit buttons)

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <numeric>
#include <span>
#include <utility>

namespace hb::client
{
	namespace
	{
		[[nodiscard]] std::string lowered(std::string text)
		{
			std::ranges::transform(text, text.begin(),
			                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return text;
		}
	}

	warehouse_dialog::warehouse_dialog(dialog_id id)
		: closable_dialog(id, std::string(lang::get("warehouse.title")), dialog_tier::normal)
	{
		set_size(panel_width, panel_height);
		allow_fit_down_to(panel_height - fit_rows_cut * row_pitch); // the list scrolls what a short panel cannot show
	}

	warehouse_dialog::~warehouse_dialog() = default;

	void warehouse_dialog::set_tab(int page, warehouse_tab_view view, int stage_bought)
	{
		if (page < 0 || page >= page_count)
		{
			return;
		}
		tab_state& state = tab(page);
		state.view = std::move(view);
		std::vector<int> slots;
		slots.reserve(state.view.stages.size());
		for (const warehouse_stage_view& stage : state.view.stages)
		{
			slots.push_back(stage.slots);
		}
		state.cells.set_stages(slots, state.view.bought_stage);
		if (stage_bought > 0)
		{
			state.cells.start_burst(stage_bought);
		}
		state.order_dirty = true;
		state.expand_dirty = true;
		m_pending_take_row_id = 0; // the snapshot answers any take sent
		m_press_row_id = 0; // a press never completes on a list that has been replaced under it
		m_hover_index = -1;
	}

	const warehouse_stage_view* warehouse_dialog::next_stage(int page) const
	{
		if (page < 0 || page >= page_count)
		{
			return nullptr;
		}
		const tab_state& state = tab(page);
		const auto next = static_cast<std::size_t>(state.view.bought_stage) + 1;
		return next < state.view.stages.size() ? &state.view.stages[next] : nullptr;
	}

	int warehouse_dialog::row_quantity(int page, std::uint64_t row_id) const
	{
		if (page < 0 || page >= page_count)
		{
			return 0;
		}
		const auto found = std::ranges::find(tab(page).view.rows, row_id, &panel_item::row_id);
		return found != tab(page).view.rows.end() ? found->quantity : 0;
	}

	void warehouse_dialog::set_prompt_hold(std::uint64_t bag_row_id, std::uint64_t warehouse_row_id)
	{
		m_held_bag_row_id = bag_row_id;
		m_held_warehouse_row_id = warehouse_row_id;
	}

	void warehouse_dialog::note_take_sent(std::uint64_t row_id)
	{
		m_pending_take_row_id = row_id;
		m_pending_take_left = pending_take_seconds;
	}

	void warehouse_dialog::on_open(screen_context& ctx)
	{
		m_button_h = kit_button::frame_size(ui_widgets::button_width::m).height;
		center_in(ctx.target.ui_width(), dialog_view_height); // the manager restores the user's last position over this
	}

	void warehouse_dialog::update(double step_seconds)
	{
		closable_dialog::update(step_seconds);
		if (m_pending_take_row_id != 0)
		{
			m_pending_take_left -= step_seconds;
			if (m_pending_take_left <= 0.0)
			{
				m_pending_take_row_id = 0; // no snapshot came: the server refused, the row is takeable again
			}
		}
		for (tab_state& state : m_tabs)
		{
			state.cells.update(step_seconds);
		}
		// the bag item an amount prompt is asking about fades and takes no input until the prompt is answered
		const bag_hold prompting{m_held_bag_row_id, bag_hold::whole_stack};
		hold_bag_items(std::span<const bag_hold>(&prompting, 1));
	}

	std::vector<std::string> warehouse_dialog::tab_labels() const
	{
		return {std::string(lang::get("warehouse.tab.character")), std::string(lang::get("warehouse.tab.shared"))};
	}

	int warehouse_dialog::page_content_height(int page) const
	{
		return static_cast<int>(tab(page).view.rows.size()) * row_pitch;
	}

	int warehouse_dialog::page_header_height(int page) const
	{
		return header_text_band + stage_cells::height(tab(page).view.stages.size()) + header_bottom_gap;
	}

	void warehouse_dialog::render_page_header(renderer& target, int page, const rect& header, screen_context& ctx)
	{
		tab_state& state = tab(page);
		const int stored = static_cast<int>(state.view.rows.size());
		const int owned = state.cells.owned_shown();
		if (stored != state.stored_seen || owned != state.owned_seen)
		{
			state.stored_seen = stored;
			state.owned_seen = owned;
			state.stored_text = lang::format("warehouse.stored", {item_text::grouped_number(stored),
			                                                       item_text::grouped_number(owned)});
		}
		font& face = ctx.dialog_font_regular;
		face.draw_text_shadowed(target, state.stored_text, header.x, header.y + (header_text_band - face.get_line_height()) / 2,
		                        state.cells.count_lit() ? ui_colors::gold_title : ui_colors::panel_body,
		                        ui_colors::text_shadow);
		state.cells.draw(target, ctx,
		                 rect{header.x, header.y + header_text_band, header.width,
		                      stage_cells::height(state.view.stages.size())});
	}

	int warehouse_dialog::page_footer_height(int /*page*/) const
	{
		return footer_band_height(m_button_h);
	}

	bool warehouse_dialog::place_footer_controls(int page, const rect& footer, screen_context& ctx, kit_button_cost& cost)
	{
		m_sort.place_in_footer(footer, footer_edge::left);
		m_sort.set_latched(m_sort_on);
		tab_state& state = tab(page);
		const warehouse_stage_view* next = next_stage(page);
		const bool costed = next != nullptr && next->cost.item_id != 0;
		if (costed)
		{
			font& face = ctx.dialog_font_label;
			cost.currency_item_id = static_cast<std::uint32_t>(next->cost.item_id);
			cost.affordable = (m_held_of ? m_held_of(cost.currency_item_id) : 0) >= next->cost.quantity;
			if (state.expand_dirty || !state.expand_stamp.current(face))
			{
				// the amount text and the preset that holds it: rebuilt on a new snapshot or a new face bake only
				state.expand_amount = item_text::grouped_number(next->cost.quantity);
				cost.amount = state.expand_amount;
				state.expand_width = kit_button::costed_width(ctx, face, lang::get("warehouse.expand"), cost);
				state.expand_stamp.take(face);
				state.expand_dirty = false;
			}
			cost.amount = state.expand_amount;
			m_expand.set_width(state.expand_width);
		}
		m_expand.place_in_footer(footer, footer_edge::right);
		m_expand.set_enabled(costed); // the last stage bought: Expand is greyed, no price
		return costed;
	}

	void warehouse_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
	{
		draw_footer_rule(target, footer);
		kit_button_cost cost;
		const bool costed = place_footer_controls(page, footer, ctx, cost);
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		font& face = ctx.dialog_font_label;
		m_sort.render(target, buttons, face, lang::get("warehouse.sort"));
		// Expand carries the next stage's price inside its frame (the kit button's cost property); greyed with none
		if (costed)
		{
			m_expand.render_with_cost(target, ctx, buttons, face, lang::get("warehouse.expand"), cost);
			return;
		}
		m_expand.render(target, buttons, face, lang::get("warehouse.expand"));
	}

	bool warehouse_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx)
	{
		kit_button_cost cost;
		place_footer_controls(page, footer, ctx, cost);
		bool activated = false;
		if (m_sort.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				m_sort_on = !m_sort_on;
				for (tab_state& state : m_tabs)
				{
					state.order_dirty = true;
				}
			}
			return true;
		}
		if (m_expand.handle_event(incoming, ctx.audio, activated))
		{
			if (activated && m_on_expand)
			{
				m_on_expand(page);
			}
			return true;
		}
		return false;
	}

	void warehouse_dialog::cancel_page_press()
	{
		m_sort.cancel_press();
		m_expand.cancel_press();
		m_press_row_id = 0;
		m_dragging = false;
	}

	void warehouse_dialog::cancel_drag()
	{
		m_dragging = false;
		m_press_row_id = 0;
	}

	void warehouse_dialog::clear_hover()
	{
		m_hover_index = -1;
		for (tab_state& state : m_tabs)
		{
			state.rows.clear_hover();
		}
		m_sort.clear_hover();
		m_expand.clear_hover();
	}

	void warehouse_dialog::rebuild_order(tab_state& state, screen_context& ctx)
	{
		const std::size_t count = state.view.rows.size();
		state.order.resize(count);
		std::iota(state.order.begin(), state.order.end(), static_cast<std::size_t>(0)); // arrival order
		if (m_sort_on)
		{
			// Sort is a view order only: item type, then the localized name; equal rows keep their arrival order
			struct sort_key
			{
				int item_type = 0;
				std::string name;
			};
			std::vector<sort_key> keys(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				const panel_item& item = state.view.rows[i];
				keys[i] = sort_key{item.item_type, lowered(item_text::instance_name(ctx.content, item.name, item.affix_id))};
			}
			std::ranges::stable_sort(state.order,
			                         [&keys](std::size_t a, std::size_t b)
			                         {
				                         if (keys[a].item_type != keys[b].item_type)
				                         {
					                         return keys[a].item_type < keys[b].item_type;
				                         }
				                         return keys[a].name < keys[b].name;
			                         });
		}
		state.rows.set_item_height(row_pitch, card_gap);
		state.rows.set_items(static_cast<int>(count)); // a data change, never a per-frame rebuild
		state.order_dirty = false;
	}

	void warehouse_dialog::refresh_hover(tab_state& state, screen_context& ctx)
	{
		// hover follows the cards, not only the mouse: a wheel scroll moves a card off the cursor without a move event
		if (item_drag_active() || m_dragging)
		{
			state.rows.clear_hover();
			m_hover_index = -1;
			return;
		}
		if (m_hover_index < 0)
		{
			return;
		}
		int local_x = 0;
		int local_y = 0;
		cursor_local_point(ctx, local_x, local_y);
		m_hover_index = state.rows.item_at(local_x, local_y);
	}

	void warehouse_dialog::layout_page(int page, const rect& area, int top_y, screen_context& ctx)
	{
		tab_state& state = tab(page);
		if (state.order_dirty)
		{
			rebuild_order(state, ctx);
		}
		const bool overflowing = page_content_height(page) > area.height;
		state.rows.layout(area, top_y, area.width - (overflowing ? 0 : scroll_view::rail_reserve));
		refresh_hover(state, ctx);
	}

	void warehouse_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		tab_state& state = tab(page);
		if (state.view.rows.empty())
		{
			draw_empty_notice(target, m_empty_notice, lang::get("warehouse.empty"), ctx, area);
			return;
		}
		font& count_face = ctx.dialog_font_regular;
		const row_list::item_range shown = state.rows.visible_items(); // only the rows the viewport shows
		for (int i = shown.first; i < shown.end; ++i)
		{
			const panel_item& item = state.view.rows[state.order[static_cast<std::size_t>(i)]];
			const rect card = state.rows.item_rect(i);
			const bool held = item.row_id == m_held_warehouse_row_id;
			// the count rides the card's right edge in the kit gold label ink; the name stops short of it
			int name_right = item_row::inner_right(card, row_density);
			std::string count_text;
			int count_x = 0;
			if (item.quantity > 1)
			{
				count_text = item_text::grouped_number(item.quantity);
				count_x = item_row::inner_right(card, row_density) - gold_price::amount_width(count_face, count_text);
				name_right = count_x - name_count_gap;
			}
			m_item_row.draw(target, ctx, card, item, m_wearer_sex, i == m_hover_index && !held && !m_dragging, name_right);
			if (!count_text.empty())
			{
				count_face.draw_text_shadowed(target, count_text, count_x,
				                              card.y + (card.height - count_face.get_line_height()) / 2,
				                              ui_colors::gold_label, ui_colors::text_shadow);
			}
			if (held)
			{
				target.fill_rect(card, ui_colors::held_row_veil); // its amount prompt is open: faded, no input
			}
		}
		// while a bag item is dragged over the window, the list names the drop
		const drag_payload* carried = item_drag_payload();
		if (carried != nullptr && carried->source_kind == drag_source_kind::bag_slot && cursor_over_panel(ctx))
		{
			draw_drop_cue(target, m_drop_cue, lang::get("warehouse.drop_cue"), ctx, area);
		}
	}

	int warehouse_dialog::row_at(const tab_state& state, int x, int y) const
	{
		const int index = state.rows.item_at(x, y);
		return index >= 0 && static_cast<std::size_t>(index) < state.order.size() ? index : -1;
	}

	drag_payload warehouse_dialog::make_row_payload(const panel_item& item) const
	{
		drag_payload payload;
		payload.row_id = item.row_id;
		payload.display_id = item.display_id;
		payload.item_id = item.item_id;
		payload.color_id = item.color_id;
		payload.affix_id = item.affix_id;
		payload.inventory_frame = item_catalog::frame_for(item.display_id, m_wearer_sex, false);
		payload.source_kind = drag_source_kind::warehouse_row;
		payload.source_dialog_id = id();
		return payload;
	}

	bool warehouse_dialog::handle_press(tab_state& state, const event& incoming)
	{
		const int index = row_at(state, incoming.x, incoming.y);
		if (index < 0)
		{
			return false; // empty list area: the window drags
		}
		const panel_item& item = state.view.rows[state.order[static_cast<std::size_t>(index)]];
		if (item.row_id == m_held_warehouse_row_id)
		{
			return true; // a held row takes no input at all; the press is swallowed
		}
		m_press_row_id = item.row_id;
		m_press_x = incoming.x;
		m_press_y = incoming.y;
		m_dragging = false;
		return true;
	}

	bool warehouse_dialog::handle_drag_move(tab_state& state, const event& incoming)
	{
		if (m_press_row_id == 0)
		{
			return false;
		}
		if (m_dragging)
		{
			return true;
		}
		if (std::max(std::abs(incoming.x - m_press_x), std::abs(incoming.y - m_press_y)) < drag_slop)
		{
			return true; // still a click-in-waiting
		}
		const auto found = std::ranges::find(state.view.rows, m_press_row_id, &panel_item::row_id);
		if (found == state.view.rows.end())
		{
			m_press_row_id = 0;
			return false;
		}
		begin_item_drag(make_row_payload(*found), 0, 0);
		m_dragging = true;
		return true;
	}

	bool warehouse_dialog::handle_release(tab_state& state, int page, const event& incoming, screen_context& ctx)
	{
		if (m_dragging)
		{
			static_cast<void>(end_item_drag(ctx)); // the bag takes it (-> a take) or nothing does and it stays put
			m_dragging = false;
			m_press_row_id = 0;
			return true;
		}
		if (m_press_row_id == 0)
		{
			return false;
		}
		const std::uint64_t pressed = m_press_row_id;
		m_press_row_id = 0;
		const int index = row_at(state, incoming.x, incoming.y);
		const bool same_row = index >= 0 && state.view.rows[state.order[static_cast<std::size_t>(index)]].row_id == pressed;
		if (same_row && m_on_take)
		{
			m_on_take(page, pressed, ctx.shift_down); // a click on a row takes it out (Shift: the whole stack, no prompt)
		}
		return true;
	}

	bool warehouse_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		tab_state& state = tab(page);
		switch (incoming.type)
		{
		case event_type::mouse_move:
			state.rows.track_hover(incoming);
			m_hover_index = state.rows.hovered();
			return handle_drag_move(state, incoming);
		case event_type::mouse_button_down:
			return incoming.button == mouse_button::left && handle_press(state, incoming);
		case event_type::mouse_button_up:
			return incoming.button == mouse_button::left && handle_release(state, page, incoming, ctx);
		default:
			return false;
		}
	}

	void warehouse_dialog::render_cursor_overlay(renderer& target, screen_context& ctx, const tooltip_style::scope& tip)
	{
		if (m_dragging || m_hover_index < 0)
		{
			return;
		}
		const tab_state& state = tab(active_page());
		if (static_cast<std::size_t>(m_hover_index) < state.order.size())
		{
			const panel_item& hovered = state.view.rows[state.order[static_cast<std::size_t>(m_hover_index)]];
			if (hovered.row_id != m_held_warehouse_row_id) // a held row shows no tooltip: it takes no input
			{
				inventory_panel::render_item_tooltip(target, ctx, tip, hovered);
			}
		}
	}

	bool warehouse_dialog::can_accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/) const
	{
		return payload.source_kind == drag_source_kind::bag_slot;
	}

	bool warehouse_dialog::accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/, screen_context& ctx)
	{
		if (m_on_store)
		{
			m_on_store(payload.row_id, ctx.shift_down); // the owner asks the amount of a stack unless Shift is held
		}
		return true;
	}

	bool warehouse_dialog::accept_bag_double_click(const drag_payload& payload, screen_context& ctx)
	{
		// while the warehouse is open a bag double-click is always a store: it never falls through to use or equip
		return accept_drop(payload, 0, 0, ctx);
	}

#ifdef DEF_CLAUDE_TESTING
	void warehouse_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		const int page = active_page();
		const rect footer = agent_footer_rect(ctx);
		if (footer.height > 0)
		{
			kit_button_cost cost;
			place_footer_controls(page, footer, ctx, cost);
			add_widget(out, "sort", widget_kind::button, lang::get("warehouse.sort"), m_sort.bounds());
			add_widget(out, "expand", widget_kind::button, lang::get("warehouse.expand"), m_expand.bounds(),
			           m_expand.enabled());
		}
		// the rows inside the viewport only (the list's own cull), named by their list index
		const tab_state& state = tab(page);
		const row_list::item_range shown = state.rows.visible_items();
		for (int i = shown.first; i < shown.end && static_cast<std::size_t>(i) < state.order.size(); ++i)
		{
			const panel_item& item = state.view.rows[state.order[static_cast<std::size_t>(i)]];
			add_widget(out, "row_" + std::to_string(i), widget_kind::slot,
			           item_text::instance_name(ctx.content, item.name, item.affix_id), state.rows.item_rect(i),
			           item.row_id != m_held_warehouse_row_id);
		}
	}
#endif

} // namespace hb::client
