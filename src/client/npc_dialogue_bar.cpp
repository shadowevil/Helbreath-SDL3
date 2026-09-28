#include "npc_dialogue_bar.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h"
#include "content_cache.h"
#include "font.h"
#include "lang.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/game/dialogue.h"
#include "shared/game/localization.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{

	namespace
	{

		namespace loc = hb::shared::game::localization;

		// the portraits pak is baked HD (npc_portraits.json "bake_density"); load_pak must be told the same
		// density so each frame's on-screen footprint is recovered as atlas / density
		constexpr float portrait_bake_density = 2.0f;

		// A constant whitespace gap between the content_box frame border and any content inside it, so nothing
		// hugs the border. The border SLICE thickness itself comes from the kit frames (queried per layout),
		// not hard-coded here - this is only the extra breathing room past it. (Ported from the dialog test
		// screen's polished bar treatment; see .claude/design/decisions/npc-dialogue.md section 2a.)
		constexpr int content_pad = 5;
		constexpr int portrait_frame_px = 2; // the bronze portrait frame's line thickness

		// bar geometry (the test screen's polished values, unchanged)
		constexpr int bar_edge_margin = 14;     // gap from the window's left/right edges
		constexpr float bar_width_fraction = 0.75f; // 25% narrower than the full view width, then centred
		constexpr int bar_medallion_h = 84;     // fixed headshot height; the WIDTH follows the face aspect
		constexpr int bar_name_gap = 6;         // name/role line -> first dialogue line
		constexpr int bar_text_button_gap = 10; // last dialogue line -> button row
		constexpr int bar_btn_gap = 7;          // gap between the buttons (their size comes from the kit)
		constexpr int bar_role_gap = 10;        // gap between the name and the role text on the shared line
		constexpr int bar_role_baseline_nudge = 4; // the smaller role font sits this far below the name's top

		// typewriter beat (.claude/design/decisions/npc-dialogue.md section 9b): a silent hold, then a quick reveal; the
		// caret blinks SLOWLY (1000ms on / 1000ms off - deliberately calmer than the test screen's 560).
		constexpr double typewriter_hold_seconds = 0.5;
		constexpr double typewriter_chars_per_second = 60.0;
		constexpr int caret_blink_ms = 1000;
		constexpr int caret_width = 6;
		constexpr int caret_height_inset = 2; // the caret block is the line height minus this

		// a kit button label keeps at least this much air on each side of its frame's edge
		constexpr int button_label_pad = 8;

		constexpr color role_color = ui_colors::gold_label;
		constexpr color frame_bronze{125, 92, 52, 255};
		constexpr color frame_dark{34, 24, 14, 255};

		// The face medallion art slots inside npc_portraits.pak, keyed by the creature template's INTERNAL
		// name (body at slot*2, face at slot*2+1 - the pak's baked cast order). A pure client art mapping:
		// which creature IS interactable comes from the server's dialogue cache, this only picks its picture.
		struct portrait_entry
		{
			std::string_view internal_name;
			int slot;
		};
		constexpr std::array<portrait_entry, 7> portrait_slots = {{
			{"gail", 0},
			{"gandalf", 1},
			{"howard", 2},
			{"kennedy", 3},
			{"shopkeeper_weapon", 4}, // Marta
			{"tom", 5},
			{"william", 6},
		}};

	} // namespace

	npc_dialogue_bar::npc_dialogue_bar(screen_context& context)
		: m_context(context), m_typewriter(typewriter_hold_seconds, typewriter_chars_per_second)
	{
	}

	void npc_dialogue_bar::ensure_portraits()
	{
		if (m_portraits_loaded)
		{
			return;
		}
		// LINEAR HD: dense art, UI-sized frames (same load the dialog test screen uses)
		m_portraits_loaded = m_portraits.load_group(m_context.target, m_context.archives,
		                                            "sprites/npc_portraits", 0, true, portrait_bake_density);
		if (!m_portraits_loaded)
		{
			hb::log::warning("npc dialogue: npc_portraits.pak failed to load - conversations show no face");
		}
	}

	int npc_dialogue_bar::face_slot_of(const std::string& internal_name) const
	{
		for (const portrait_entry& entry : portrait_slots)
		{
			if (internal_name == entry.internal_name)
			{
				return entry.slot;
			}
		}
		return -1;
	}

	void npc_dialogue_bar::open_menu(std::uint32_t npc_guid, std::uint16_t creature_id,
	                                 std::uint32_t greeting_id)
	{
		ensure_portraits();
		m_state = state::menu;
		m_npc_guid = npc_guid;
		m_creature_id = creature_id;
		m_greeting_id = greeting_id;
		m_node_id = 0;
		m_hover_button = -1;
		m_pressed_button = -1;
		m_body_text.clear(); // force refresh_content to re-arm the typewriter for the new message
		refresh_content();
	}

	void npc_dialogue_bar::show_node(std::uint32_t npc_guid, std::uint32_t node_id)
	{
		if (m_state == state::inactive || npc_guid != m_npc_guid)
		{
			return; // a stale state for a conversation we no longer hold
		}
		m_state = state::node;
		m_node_id = node_id;
		m_hover_button = -1;
		m_pressed_button = -1;
		m_body_text.clear();
		refresh_content();
	}

	void npc_dialogue_bar::close()
	{
		m_state = state::inactive;
		m_npc_guid = 0;
		m_creature_id = 0;
		m_greeting_id = 0;
		m_node_id = 0;
		m_hover_button = -1;
		m_pressed_button = -1;
	}

	void npc_dialogue_bar::refresh_content()
	{
		if (m_state == state::inactive)
		{
			return;
		}
		const content_cache& content = m_context.content;
		m_last_content_generation = content.generation(); // strings below are resolved against this revision
		const content_localization& strings = content.localization();

		// name + role resolve through loc_creature ('creature.<internal>.name/.role'); the raw internal
		// name is the fallback so un-localized content stays visibly raw (the project-wide interim rule)
		const hb::shared::net::creature_cache_row* creature = content.creature_of(m_creature_id);
		std::string npc_internal = creature != nullptr ? creature->internal_name : std::string{};
		std::string name_text = strings.resolve(loc::ns_creature, npc_internal, loc::field_name, npc_internal);
		std::string role_text = strings.resolve(loc::ns_creature, npc_internal, loc::field_role, npc_internal);

		// the message body: the rolled greeting (menu) or the current node (talk), by cache id
		std::string body_entity;
		if (m_state == state::menu)
		{
			const hb::shared::net::npc_greeting_row* greeting = content.greeting_of(m_greeting_id);
			if (greeting != nullptr)
			{
				body_entity = greeting->internal_name;
			}
		}
		else
		{
			const hb::shared::net::npc_talk_node_row* node = content.talk_node(m_node_id);
			if (node != nullptr)
			{
				body_entity = node->internal_name;
			}
		}
		std::string body_text =
			body_entity.empty() ? std::string{}
			                    : strings.resolve(loc::ns_dialogue, body_entity, loc::field_body, body_entity);

		// the button row: the offerings (menu) or the node's choices, PLUS the always-present client Leave.
		// Offering CATEGORY labels are client chrome (lang.json); choice labels are server content (cache).
		std::vector<bar_button> specs;
		if (m_state == state::menu)
		{
			for (const hb::shared::net::npc_offering_row& offering : content.offerings_of(m_creature_id))
			{
				// talk, shop and spell_shop are the functional offering kinds; the rest (quest) stay hidden
				// until their slices land, rather than showing dead buttons. (offering_kind::repair is retired -
				// repair is a SHOP capability flag now, .claude/design/plans/completed/shop-dialog.md.) A spell shop opens the
				// player's own spell book in its study mode (.claude/design/plans/completed/magic-shop.md sect. 5c.1).
				const auto kind = static_cast<hb::shared::game::offering_kind>(offering.kind);
				std::string_view label_id;
				switch (kind)
				{
				case hb::shared::game::offering_kind::talk:
					label_id = "npc.action.talk";
					break;
				case hb::shared::game::offering_kind::shop:
					label_id = "npc.action.shop";
					break;
				case hb::shared::game::offering_kind::spell_shop:
					label_id = "npc.action.spell_shop";
					break;
				default:
					break;
				}
				if (label_id.empty())
				{
					continue;
				}
				bar_button button;
				button.label = std::string(lang::get(label_id));
				button.action = button_action::offering;
				button.id = offering.id;
				specs.push_back(std::move(button));
			}
		}
		else
		{
			for (const hb::shared::net::npc_talk_choice_row& choice : content.choices_of(m_node_id))
			{
				bar_button button;
				button.label = strings.resolve(loc::ns_dialogue, choice.internal_name, loc::field_label,
				                               choice.internal_name);
				button.action = button_action::choice;
				button.id = choice.id;
				specs.push_back(std::move(button));
			}
		}
		bar_button leave;
		leave.label = std::string(lang::get("npc.action.leave"));
		leave.action = button_action::leave;
		specs.push_back(std::move(leave));

		// adopt + mark the layout dirty only on an actual change, so the once-measured layout survives the
		// per-update refresh; a NEW body (state change or live localization push) re-arms the typewriter
		if (body_text != m_body_text)
		{
			m_typewriter.begin(body_text);
			m_caret_seconds = 0.0;
			m_layout_dirty = true;
		}
		const bool buttons_changed =
			specs.size() != m_button_specs.size() ||
			!std::equal(specs.begin(), specs.end(), m_button_specs.begin(),
		                [](const bar_button& a, const bar_button& b)
		                { return a.label == b.label && a.action == b.action && a.id == b.id; });
		if (npc_internal != m_npc_internal || name_text != m_name_text || role_text != m_role_text ||
		    buttons_changed)
		{
			m_layout_dirty = true;
		}
		m_npc_internal = std::move(npc_internal);
		m_name_text = std::move(name_text);
		m_role_text = std::move(role_text);
		m_body_text = std::move(body_text);
		if (buttons_changed)
		{
			m_button_specs = std::move(specs);
		}
	}

	void npc_dialogue_bar::ensure_layout(renderer& target, int anchor_bottom)
	{
		if (!m_layout_dirty && m_layout_width == target.ui_width() && m_layout_anchor == anchor_bottom)
		{
			return; // measured once already; hover/typewriter never re-measure
		}
		rebuild_layout(target, anchor_bottom);
		m_layout_dirty = false;
		m_layout_width = target.ui_width();
		m_layout_anchor = anchor_bottom;
	}

	void npc_dialogue_bar::rebuild_layout(renderer& target, int anchor_bottom)
	{
		bar_layout layout;
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];

		// the kit owns the border slice thickness; the interior is inset past it, then content_pad
		const int border_l = box.get_frame(ui_widgets::cb_thick_tl).logical_width();
		const int border_t = box.get_frame(ui_widgets::cb_thick_tl).logical_height();
		const int border_r = box.get_frame(ui_widgets::cb_thick_br).logical_width();
		const int border_b = box.get_frame(ui_widgets::cb_thick_br).logical_height();

		// the medallion takes the face's OWN aspect so the contain-fit fills it with no empty space; an
		// NPC without portrait art gets a square well so the layout never collapses
		const int face_slot = face_slot_of(m_npc_internal);
		layout.face_slot = face_slot; // cached so render() need not re-scan the name->slot table each frame
		const int med_h = bar_medallion_h;
		int med_w = med_h;
		if (m_portraits_loaded && face_slot >= 0)
		{
			const hb::shared::sprite_sheet::sprite_frame face =
				m_portraits[static_cast<std::size_t>(face_slot * 2 + 1)].get_frame(0);
			med_w = static_cast<int>(std::lround(static_cast<float>(med_h) * face.logical_width()
			                                     / face.logical_height()));
		}

		const int available_w = target.ui_width() - 2 * bar_edge_margin;
		const int panel_w = static_cast<int>(std::lround(available_w * bar_width_fraction));
		const int panel_x = (target.ui_width() - panel_w) / 2; // centred, 25% narrower than the full view
		const int interior_x = panel_x + border_l + content_pad;
		const int interior_right = panel_x + panel_w - border_r - content_pad;

		// the text column sits right of the medallion (past its bronze frame + one pad)
		layout.text_x = interior_x + med_w + 2 * portrait_frame_px + content_pad;
		layout.msg_w = interior_right - layout.text_x;

		font& body = m_context.font_regular;
		layout.lines = body.wrap_text(m_body_text, layout.msg_w);
		const int name_h = m_context.font_title.get_line_height();
		const int line_h = body.get_line_height();

		// size each button to the smallest kit frame that fits its label (the art draws at NATIVE size and
		// draw_kit_button centres the label on the rect, so the rect MUST be a frame's own size - never a
		// stretched one). Long choice labels climb m -> l -> xl.
		layout.buttons = m_button_specs;
		static constexpr std::array<std::size_t, 3> kit_frames = {
			ui_widgets::kit_btn_m_normal, ui_widgets::kit_btn_l_normal, ui_widgets::kit_btn_xl_normal};
		int row_w = 0;
		int btn_h_max = 0;
		for (bar_button& button : layout.buttons)
		{
			const int label_w = m_context.font_label.measure_text(button.label);
			button.base_frame = kit_frames.back(); // widest as the fallback for very long labels
			for (const std::size_t frame : kit_frames)
			{
				if (buttons.get_frame(frame).logical_width() >= label_w + 2 * button_label_pad)
				{
					button.base_frame = frame;
					break;
				}
			}
			const auto chosen = buttons.get_frame(button.base_frame);
			button.area.width = chosen.logical_width();
			button.area.height = chosen.logical_height();
			row_w += button.area.width;
			btn_h_max = std::max(btn_h_max, button.area.height);
		}
		if (!layout.buttons.empty())
		{
			row_w += bar_btn_gap * (static_cast<int>(layout.buttons.size()) - 1);
		}

		// the interior grows to hold whichever is taller: the medallion or name + dialogue + buttons
		const int text_block_h = name_h + bar_name_gap + static_cast<int>(layout.lines.size()) * line_h
		                         + bar_text_button_gap + btn_h_max;
		const int medallion_row_h = med_h + 2 * portrait_frame_px;
		const int content_h = std::max(medallion_row_h, text_block_h);
		const int panel_h = border_t + content_pad + content_h + content_pad + border_b;
		const int panel_y = anchor_bottom - panel_h;
		const int interior_y = panel_y + border_t + content_pad;

		layout.panel = rect{panel_x, panel_y, panel_w, panel_h};
		// the medallion face rect, its bronze frame landing on the padded interior; vertically centred
		const int medallion_y = interior_y + (content_h - medallion_row_h) / 2 + portrait_frame_px;
		layout.medallion = rect{interior_x + portrait_frame_px, medallion_y, med_w, med_h};
		layout.name_y = interior_y;
		layout.msg_y = layout.name_y + name_h + bar_name_gap;

		// the buttons on one row, right-aligned along the bottom of the interior (bottoms aligned - the kit
		// frames differ by a pixel in height)
		int bx = interior_right - row_w;
		const int row_bottom = interior_y + content_h;
		for (bar_button& button : layout.buttons)
		{
			button.area.x = bx;
			button.area.y = row_bottom - button.area.height;
			bx += button.area.width + bar_btn_gap;
		}
		m_layout = std::move(layout);
	}

	int npc_dialogue_bar::button_index_at(int x, int y) const
	{
		for (std::size_t i = 0; i < m_layout.buttons.size(); ++i)
		{
			if (m_layout.buttons[i].area.contains(x, y))
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	bool npc_dialogue_bar::handle_event(const event& incoming)
	{
		if (!active())
		{
			return false;
		}
		switch (incoming.type)
		{
		case event_type::mouse_move:
			m_hover_button = button_index_at(incoming.x, incoming.y);
			return false; // hover only - never blocks other hover tracking
		case event_type::mouse_button_down:
			if (incoming.button == mouse_button::left)
			{
				m_pressed_button = button_index_at(incoming.x, incoming.y);
			}
			// every world click is consumed while the conversation is open (the world stays visible but
			// not clickable; the HUD and dialogs were offered the event before us)
			return true;
		case event_type::mouse_button_up:
		{
			if (incoming.button != mouse_button::left)
			{
				return true;
			}
			const int released = m_pressed_button;
			m_pressed_button = -1;
			if (released < 0 || released != button_index_at(incoming.x, incoming.y))
			{
				return true; // pressed elsewhere, or dragged off the button before release
			}
			const bar_button& button = m_layout.buttons[static_cast<std::size_t>(released)];
			m_context.audio.play_ui_click();
			switch (button.action)
			{
			case button_action::offering:
				if (on_offering)
				{
					on_offering(m_npc_guid, button.id);
				}
				break;
			case button_action::choice:
				if (on_choice)
				{
					on_choice(m_npc_guid, button.id);
				}
				break;
			case button_action::leave:
				if (on_leave)
				{
					on_leave(m_npc_guid);
				}
				close(); // snappy local close; the server's npc_interact_end is then a no-op
				break;
			default:
				break;
			}
			return true;
		}
		default:
			return false; // keys pass through (the owner handles Escape-to-leave)
		}
	}

	void npc_dialogue_bar::update(double step_seconds)
	{
		if (!active())
		{
			return;
		}
		m_typewriter.update(step_seconds);
		m_caret_seconds += step_seconds;
		// re-resolve the displayed strings only when the content cache actually changed (a live localization
		// push bumps its generation), so an open conversation still re-localizes without rebuilding every
		// string and button every frame.
		if (m_context.content.generation() != m_last_content_generation)
		{
			refresh_content();
		}
	}

	void npc_dialogue_bar::draw_portrait_frame(renderer& target, const rect& inner) const
	{
		// a simple two-line bronze frame just outside the portrait rect (ported from the test screen)
		const rect outer{inner.x - portrait_frame_px, inner.y - portrait_frame_px,
		                 inner.width + 2 * portrait_frame_px, inner.height + 2 * portrait_frame_px};
		target.fill_rect(outer, frame_dark);
		target.fill_rect(rect{outer.x, outer.y, outer.width, 1}, frame_bronze);
		target.fill_rect(rect{outer.x, outer.y + outer.height - 1, outer.width, 1}, frame_bronze);
		target.fill_rect(rect{outer.x, outer.y, 1, outer.height}, frame_bronze);
		target.fill_rect(rect{outer.x + outer.width - 1, outer.y, 1, outer.height}, frame_bronze);
	}

	void npc_dialogue_bar::draw_portrait_contained(renderer& target, std::size_t sprite_index,
	                                               const rect& dest)
	{
		sprite& portrait = m_portraits[sprite_index];
		const hb::shared::sprite_sheet::sprite_frame frame = portrait.get_frame(0);
		// contain-fit: scale by the more constraining axis so the WHOLE face fits inside dest, then centre
		// it - nothing is ever cropped (the cover-crop alternative sliced heads off)
		const float fit_x = static_cast<float>(dest.width) / static_cast<float>(frame.logical_width());
		const float fit_y = static_cast<float>(dest.height) / static_cast<float>(frame.logical_height());
		const float scale = std::min(fit_x, fit_y);
		const int draw_w = static_cast<int>(std::lround(frame.logical_width() * scale));
		const int draw_h = static_cast<int>(std::lround(frame.logical_height() * scale));
		const rect draw_dest{dest.x + (dest.width - draw_w) / 2, dest.y + (dest.height - draw_h) / 2, draw_w,
		                     draw_h};
		target.push_clip(dest);
		portrait.draw_scaled(target, 0, draw_dest);
		target.pop_clip();
	}

	void npc_dialogue_bar::render(renderer& target, int anchor_bottom)
	{
		if (!active())
		{
			return;
		}
		ensure_layout(target, anchor_bottom);

		// a plain framed kit panel (no header / ornament) riding just above the HUD action bar
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		draw_content_box(target, box, m_layout.panel,
		                 content_box_style{.thick_frame = true, .header = 0, .show_label = false,
		                                   .bottom_ornament = false});

		// the face medallion down the left (a dark well when this NPC has no portrait art)
		draw_portrait_frame(target, m_layout.medallion);
		if (m_portraits_loaded && m_layout.face_slot >= 0)
		{
			draw_portrait_contained(target, static_cast<std::size_t>(m_layout.face_slot * 2 + 1),
			                        m_layout.medallion);
		}

		// name + role share the first line
		m_context.font_title.draw_text_shadowed(target, m_name_text, m_layout.text_x, m_layout.name_y,
		                                           ui_colors::gold_title, ui_colors::text_shadow);
		m_context.font_label.draw_text_shadowed(
			target, m_role_text,
			m_layout.text_x + m_context.font_title.measure_text(m_name_text) + bar_role_gap,
			m_layout.name_y + bar_role_baseline_nudge, role_color, ui_colors::text_shadow);

		// the message, wrapped, revealed by the typewriter; the caret block trails the reveal head and
		// parks at the end, blinking slowly throughout
		font& body = m_context.font_regular;
		const int line_h = body.get_line_height();
		std::size_t reveal_budget = m_typewriter.visible_count();
		int caret_x = m_layout.text_x;
		int caret_y = m_layout.msg_y;
		int msg_y = m_layout.msg_y;
		for (const std::string& line : m_layout.lines)
		{
			if (reveal_budget == 0)
			{
				break;
			}
			const std::size_t shown = std::min(reveal_budget, line.size());
			const std::string_view visible(line.data(), shown);
			body.draw_text_shadowed(target, visible, m_layout.text_x, msg_y, ui_colors::panel_body,
			                        ui_colors::text_shadow);
			caret_x = m_layout.text_x + body.measure_text(visible) + portrait_frame_px;
			caret_y = msg_y;
			reveal_budget -= shown;
			msg_y += line_h;
		}
		const bool caret_on =
			(static_cast<int>(m_caret_seconds * 1000.0) % (2 * caret_blink_ms)) < caret_blink_ms;
		if (caret_on)
		{
			target.fill_rect(rect{caret_x, caret_y, caret_width, line_h - caret_height_inset},
			                 ui_colors::gold_title);
		}

		// the buttons (offerings / choices + Leave), inside the panel along the interior bottom
		sprite& buttons_sprite = m_context.ui_widgets[ui_widgets::buttons];
		for (std::size_t i = 0; i < m_layout.buttons.size(); ++i)
		{
			const bar_button& button = m_layout.buttons[i];
			draw_kit_button(target, buttons_sprite, m_context.font_label, button.area, button.label,
			                button.base_frame, m_hover_button == static_cast<int>(i),
			                m_pressed_button == static_cast<int>(i));
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void npc_dialogue_bar::agent_widgets(std::vector<agent_widget>& out, bool live) const
	{
		if (!active())
		{
			return; // no conversation: nothing is drawn, so nothing is reported
		}
		// Named by WHAT THE BUTTON DOES plus its ordinal within that action, never by its row position: the
		// row order comes from the server's offering / choice list and shifts with the node, while
		// "the second offering" is what a script actually means. The Leave button is a client fixture and
		// takes the bare name.
		int offerings = 0;
		int choices = 0;
		for (const bar_button& button : m_layout.buttons)
		{
			std::string id = "npc_dialogue.";
			switch (button.action)
			{
			case button_action::offering:
				id += "offering" + std::to_string(offerings++);
				break;
			case button_action::choice:
				id += "choice" + std::to_string(choices++);
				break;
			case button_action::leave:
			default:
				id += "leave";
				break;
			}
			// the label is the drawn one - already resolved through the content cache / lang by
			// refresh_content, so a report reads exactly as the screen does
			add_widget(out, std::move(id), widget_kind::button, button.label, button.area, live);
		}
	}
#endif

} // namespace hb::client
