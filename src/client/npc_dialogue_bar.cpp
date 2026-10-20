#include "npc_dialogue_bar.h"

#include "asset_archives.h"
#include "asset_ids.h"
#include "client_config.h"
#include "sound_manager.h"
#include "content_box.h"
#include "content_cache.h"
#include "font.h"
#include "lang.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_layout.h" // draw_pane_box (the portrait frame)

#include "shared/game/dialogue.h"
#include "shared/game/localization.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <string>
#include <string_view>
#include <utility>

namespace hb::client
{
	namespace loc = hb::shared::game::localization;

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
		if (!m_portrait_slots_read)
		{
			m_portrait_slots_read = true;
			load_portrait_slots();
		}
		// dense art drawn at UI size: each face resampled sharp to its exact pixels, never filtered LINEAR (HB-0295)
		m_portraits_loaded = m_portraits.load_sharp_group(m_context.target, m_context.archives, portraits_group, 0,
		                                                  portrait_bake_density, m_context.resampler, nullptr);
		if (!m_portraits_loaded)
		{
			hb::log::warning("npc dialogue: npc_portraits.pak failed to load - conversations show no face");
			return;
		}
		drop_slots_without_art();
	}

	void npc_dialogue_bar::drop_slots_without_art()
	{
		for (auto entry = m_portrait_slots.begin(); entry != m_portrait_slots.end();)
		{
			if (m_portraits.find(face_sprite_of(entry->second)) == nullptr)
			{
				hb::log::warning("npc dialogue: portrait slot {} for '{}' has no art, shows no face", entry->second,
				                 entry->first);
				entry = m_portrait_slots.erase(entry);
				continue;
			}
			++entry;
		}
	}

	void npc_dialogue_bar::load_portrait_slots()
	{
		const std::vector<std::uint8_t> bytes = m_context.archives.read_data(portrait_slots_path);
		if (bytes.empty())
		{
			hb::log::warning("npc dialogue: no {} in the archive set - conversations show no face", portrait_slots_path);
			return;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			const auto table = document.find("portraits");
			if (table == document.end() || !table->is_object())
			{
				hb::log::warning("npc dialogue: {} has no \"portraits\" object", portrait_slots_path);
				return;
			}
			for (const auto& [internal_name, slot] : table->items())
			{
				if (!slot.is_number_integer() || slot.get<std::int64_t>() < 0 ||
				    slot.get<std::int64_t>() > max_portrait_slot)
				{
					hb::log::warning("npc dialogue: portrait slot for '{}' is not a slot number, skipped", internal_name);
					continue;
				}
				m_portrait_slots[internal_name] = slot.get<int>();
			}
		}
		catch (const std::exception& error)
		{
			hb::log::error("npc dialogue: {} parse failed: {}", portrait_slots_path, error.what());
		}
	}

	int npc_dialogue_bar::face_slot_of(const std::string& internal_name) const
	{
		const auto found = m_portrait_slots.find(internal_name);
		if (found == m_portrait_slots.end())
		{
			return no_face_slot;
		}
		return found->second;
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
		release_buttons();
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
		release_buttons();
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
		release_buttons();
	}

	void npc_dialogue_bar::refresh_content()
	{
		if (m_state == state::inactive)
		{
			return;
		}
		const content_cache& content = m_context.content;
		m_last_content_generation = content_revision(); // strings below are resolved against this revision
		m_last_combatant = m_is_combatant && m_is_combatant();
		const content_localization& strings = content.localization();

		// name + role resolve through loc_creature ('creature.<internal>.name/.role'); the raw internal
		// name is the fallback so un-localized content stays visibly raw (the project-wide interim rule)
		const hb::shared::net::creature_cache_row* creature = content.creature_of(m_creature_id);
		std::string npc_internal = creature != nullptr ? creature->internal_name : std::string{};
		std::string name_text = strings.resolve(loc::ns_creature, npc_internal, loc::field_name, npc_internal);
		std::string role_text = strings.resolve(loc::ns_creature, npc_internal, loc::field_role, {}); // untitled: name only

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

		std::vector<bar_button> specs = resolve_button_specs();

		// adopt + mark the layout dirty only on an actual change, so the once-measured layout survives the
		// per-update refresh; a NEW body (state change or live localization push) re-arms the typewriter
		if (body_text != m_body_text)
		{
			// authored dialogue may be formatted (all_syntax); the reveal counts what reads, never the markup
			m_typewriter.begin(rich_text::visible_units(rich_text::parse(body_text, {}, rich_text::all_syntax)));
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

	rich_text::faces npc_dialogue_bar::body_faces() const
	{
		return rich_text::faces{m_context.font_regular, nullptr, nullptr, &m_context.font_emoji};
	}

	std::string_view npc_dialogue_bar::offering_label_id(hb::shared::game::offering_kind kind, bool combatant)
	{
		// hidden kinds (quest) wait for their slices rather than show dead buttons; repair is a shop flag now
		switch (kind)
		{
		case hb::shared::game::offering_kind::talk:
			return "npc.action.talk";
		case hb::shared::game::offering_kind::shop:
			return "npc.action.shop";
		case hb::shared::game::offering_kind::spell_shop:
			return "npc.action.spell_shop";
		case hb::shared::game::offering_kind::citizenship:
			return "npc.offering.citizenship";
		case hb::shared::game::offering_kind::engagement:
			return combatant ? "npc.offering.engagement_return" : "npc.offering.engagement_enlist";
		case hb::shared::game::offering_kind::path_choice:
			return "npc.offering.path_choice";
		case hb::shared::game::offering_kind::profession_trainer:
			return "npc.offering.profession_learn"; // HB-0645: "Learn {0}", the profession named by the offering
		default:
			return {};
		}
	}

	std::uint64_t npc_dialogue_bar::content_revision() const
	{
		using resource = hb::shared::net::cache_resource;
		return m_context.content.generation_of({resource::creatures, resource::npc_dialogue, resource::loc_creature,
		                                        resource::loc_dialogue, resource::professions,
		                                        resource::loc_profession});
	}

	std::vector<npc_dialogue_bar::bar_button> npc_dialogue_bar::resolve_button_specs() const
	{
		// offering labels are client chrome (lang.json); choice labels are server content (the cache)
		const content_cache& content = m_context.content;
		const content_localization& strings = content.localization();
		std::vector<bar_button> specs;
		if (m_state == state::menu)
		{
			for (const hb::shared::net::npc_offering_row& offering : content.offerings_of(m_creature_id))
			{
				const auto kind = static_cast<hb::shared::game::offering_kind>(offering.kind);
				const std::string_view label_id = offering_label_id(kind, m_last_combatant);
				if (label_id.empty() || (m_offering_shown && !m_offering_shown(offering)))
				{
					continue;
				}
				bar_button button;
				// a trainer's button names its profession (server content, from the cache); the rest are fixed labels
				button.label = kind == hb::shared::game::offering_kind::profession_trainer
				                   ? lang::format(label_id, {content.profession_name(
				                                                static_cast<std::uint16_t>(offering.ref_id))})
				                   : std::string(lang::get(label_id));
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
			// answer nodes carry their own data-authored "(back)" to the root; the root climbs to the menu here
			if (at_talk_root())
			{
				bar_button back;
				back.label = std::string(lang::get(back_label_id));
				back.action = button_action::back;
				specs.push_back(std::move(back));
			}
		}
		bar_button leave;
		leave.label = std::string(lang::get(leave_label_id));
		leave.action = button_action::leave;
		specs.push_back(std::move(leave));
		return specs;
	}

	bool npc_dialogue_bar::at_talk_root() const
	{
		return m_state == state::node && is_talk_root(m_node_id);
	}

	bool npc_dialogue_bar::is_talk_root(std::uint32_t node_id) const
	{
		const auto talk_kind = static_cast<std::uint8_t>(hb::shared::game::offering_kind::talk);
		for (const hb::shared::net::npc_offering_row& offering : m_context.content.offerings_of(m_creature_id))
		{
			if (offering.kind == talk_kind && offering.ref_id == node_id)
			{
				return true;
			}
		}
		return false;
	}

	void npc_dialogue_bar::return_to_menu()
	{
		// the server keeps the conversation at the root node; Talk, Shop and Leave are all valid from there
		m_state = state::menu;
		m_node_id = 0;
		release_buttons();
		refresh_content();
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
		const auto thick_tl = box.get_frame(
			ui_widgets::content_border_frame(ui_widgets::border_weight::thick, ui_widgets::eight_slice::tl));
		const auto thick_br = box.get_frame(
			ui_widgets::content_border_frame(ui_widgets::border_weight::thick, ui_widgets::eight_slice::br));
		const int border_l = thick_tl.logical_width();
		const int border_t = thick_tl.logical_height();
		const int border_r = thick_br.logical_width();
		const int border_b = thick_br.logical_height();

		// the medallion takes the face's OWN aspect so the contain-fit fills it with no empty space; an
		// NPC without portrait art gets a square well so the layout never collapses
		const int face_slot = face_slot_of(m_npc_internal);
		layout.face_slot = face_slot; // cached so render() need not re-scan the name->slot table each frame
		const int med_h = bar_medallion_h;
		int med_w = med_h;
		if (m_portraits_loaded && face_slot >= 0)
		{
			const hb::shared::sprite_sheet::sprite_frame face =
				m_portraits[face_sprite_of(face_slot)].get_frame(0);
			if (face.logical_height() > 0)
			{
				med_w = static_cast<int>(std::lround(static_cast<float>(med_h) * face.logical_width()
				                                     / face.logical_height()));
			}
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
		layout.body = rich_text::layout(rich_text::parse(m_body_text, {}, rich_text::all_syntax), body_faces(),
		                                layout.msg_w);
		const int name_h = m_context.font_title.get_line_height();
		const int line_h = body.get_line_height();

		// each button is the smallest kit frame (m -> l -> xl) that fits its label: the art draws at native size
		layout.buttons = m_button_specs;
		static constexpr std::array<ui_widgets::button_width, 3> kit_widths = {
			ui_widgets::button_width::m, ui_widgets::button_width::l, ui_widgets::button_width::xl};
		int row_w = 0;
		int btn_h_max = 0;
		for (bar_button& button : layout.buttons)
		{
			const int label_w = m_context.font_label.measure_text(button.label);
			button.width = kit_widths.back(); // widest as the fallback for very long labels
			for (const ui_widgets::button_width width : kit_widths)
			{
				const auto candidate = buttons.get_frame(ui_widgets::button_frame(width, ui_widgets::widget_state::normal));
				if (candidate.logical_width() >= label_w + 2 * button_label_pad)
				{
					button.width = width;
					break;
				}
			}
			const auto chosen = buttons.get_frame(ui_widgets::button_frame(button.width, ui_widgets::widget_state::normal));
			button.area.width = chosen.logical_width();
			button.area.height = chosen.logical_height();
			btn_h_max = std::max(btn_h_max, button.area.height);
		}
		// the buttons start at the text column and wrap to further rows when they overrun it: none is dropped
		// and none runs under the portrait (HB-0522)
		std::vector<int> row_of(layout.buttons.size(), 0);
		int row_count = layout.buttons.empty() ? 0 : 1;
		for (std::size_t i = 0; i < layout.buttons.size(); ++i)
		{
			const int w = layout.buttons[i].area.width;
			if (i > 0 && row_w > 0 && row_w + bar_btn_gap + w > layout.msg_w)
			{
				++row_count;
				row_w = 0;
			}
			row_w += (row_w > 0 ? bar_btn_gap : 0) + w;
			row_of[i] = row_count - 1;
		}
		const int rows_h = row_count > 0 ? row_count * btn_h_max + (row_count - 1) * bar_btn_gap : 0;

		// the interior grows to hold whichever is taller: the medallion or name + dialogue + buttons
		const int text_block_h = name_h + bar_name_gap + static_cast<int>(layout.body.rows.size()) * line_h
		                         + bar_text_button_gap + rows_h;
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

		// rows from the text column, the last row on the interior bottom (bottoms aligned: the kit frames differ
		// by a pixel)
		const int rows_top = interior_y + content_h - rows_h;
		int bx = layout.text_x;
		int current_row = 0;
		for (std::size_t i = 0; i < layout.buttons.size(); ++i)
		{
			bar_button& button = layout.buttons[i];
			if (row_of[i] != current_row)
			{
				current_row = row_of[i];
				bx = layout.text_x;
			}
			button.area.x = bx;
			button.area.y = rows_top + current_row * (btn_h_max + bar_btn_gap) + btn_h_max - button.area.height;
			bx += button.area.width + bar_btn_gap;
		}
		layout.controls.reserve(layout.buttons.size());
		for (const bar_button& button : layout.buttons)
		{
			kit_button& control = layout.controls.emplace_back(button.width);
			control.place(buttons, button.area.x, button.area.y);
			control.track_pointer(m_pointer_x, m_pointer_y); // a re-list under a resting cursor keeps its hover
		}
		m_layout = std::move(layout);
	}

	void npc_dialogue_bar::release_buttons()
	{
		for (kit_button& control : m_layout.controls)
		{
			control.clear_hover();
		}
	}

	void npc_dialogue_bar::cancel_press()
	{
		for (kit_button& control : m_layout.controls)
		{
			control.cancel_press();
		}
	}

	bool npc_dialogue_bar::covers_point(int point_x, int point_y) const
	{
		if (!active())
		{
			return false;
		}
		const auto over = [&](const rect& area) { return area.width > 0 && area.height > 0 && area.contains(point_x, point_y); };
		return over(m_layout.panel) || over(m_layout.medallion);
	}

	bool npc_dialogue_bar::handle_event(const event& incoming)
	{
		if (!active())
		{
			return false;
		}
		if (incoming.type == event_type::mouse_move || incoming.type == event_type::mouse_button_down ||
		    incoming.type == event_type::mouse_button_up)
		{
			m_pointer_x = incoming.x;
			m_pointer_y = incoming.y;
		}
		// every button hears every pointer event: hover, the press that arms it, the release that fires it (inside a
		// press that began inside) and the release that lets a stale press go
		for (std::size_t i = 0; i < m_layout.controls.size(); ++i)
		{
			bool activated = false;
			m_layout.controls[i].handle_event(incoming, m_context.audio, activated);
			if (activated)
			{
				activate(m_layout.buttons[i]); // may close or re-list the bar: nothing below reads the old row
				return true;
			}
		}
		switch (incoming.type)
		{
		case event_type::mouse_button_down:
		case event_type::mouse_button_up:
			return true; // every world click is consumed while open (the HUD and dialogs were offered it first)
		case event_type::mouse_wheel:
			return covers_point(incoming.x, incoming.y); // a wheel over the bar never reaches a window beneath it
		default:
			return false; // hover never blocks other hover tracking; keys pass through (the owner handles Escape)
		}
	}

	void npc_dialogue_bar::activate(const bar_button& button)
	{
		switch (button.action)
		{
		case button_action::offering:
			if (m_on_offering)
			{
				m_on_offering(m_npc_guid, button.id);
			}
			break;
		case button_action::choice:
			if (m_on_choice)
			{
				m_on_choice(m_npc_guid, button.id);
			}
			break;
		case button_action::back:
			return_to_menu();
			break;
		case button_action::leave:
			if (m_on_leave)
			{
				m_on_leave(m_npc_guid);
			}
			close(); // snappy local close; the server's npc_interact_end is then a no-op
			break;
		default:
			break;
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
		// re-resolve only when a live cache push bumped the generation, not every frame
		const bool combatant = m_is_combatant && m_is_combatant();
		if (content_revision() != m_last_content_generation || combatant != m_last_combatant)
		{
			refresh_content();
		}
	}

	void npc_dialogue_bar::draw_portrait_frame(renderer& target, const rect& inner) const
	{
		// a simple two-line bronze frame just outside the portrait rect (ported from the test screen)
		const rect outer{inner.x - portrait_frame_px, inner.y - portrait_frame_px,
		                 inner.width + 2 * portrait_frame_px, inner.height + 2 * portrait_frame_px};
		draw_pane_box(target, outer, ui_colors::npc_portrait_well, ui_colors::npc_portrait_frame);
	}

	void npc_dialogue_bar::draw_portrait_contained(renderer& target, std::size_t sprite_index,
	                                               const rect& dest)
	{
		sprite& portrait = m_portraits[sprite_index];
		const hb::shared::sprite_sheet::sprite_frame frame = portrait.get_frame(0);
		if (frame.logical_width() <= 0 || frame.logical_height() <= 0)
		{
			return; // no art: the bronze well stays empty rather than dividing by zero
		}
		// contain-fit, centred: the whole face always shows (a cover-crop sliced heads off)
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
			draw_portrait_contained(target, face_sprite_of(m_layout.face_slot), m_layout.medallion);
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
		const rich_text::reveal_head head =
			rich_text::draw_revealed(target, m_layout.body, body_faces(), static_cast<float>(m_layout.text_x),
			                         static_cast<float>(m_layout.msg_y), ui_colors::panel_body, ui_colors::text_shadow,
			                         m_typewriter.visible_count());
		const int caret_x = static_cast<int>(head.x) + (m_typewriter.visible_count() > 0 ? portrait_frame_px : 0);
		const int caret_y = static_cast<int>(head.y);
		const int caret_ms = static_cast<int>(m_caret_seconds * hb::shared::units::milliseconds_per_second);
		const bool caret_on = (caret_ms % (2 * caret_blink_ms)) < caret_blink_ms;
		if (caret_on)
		{
			target.fill_rect(rect{caret_x, caret_y, caret_width, line_h - caret_height_inset},
			                 ui_colors::gold_title);
		}

		// the buttons (offerings / choices + Leave), inside the panel along the interior bottom
		sprite& buttons_sprite = m_context.ui_widgets[ui_widgets::buttons];
		for (std::size_t i = 0; i < m_layout.controls.size(); ++i)
		{
			m_layout.controls[i].render(target, buttons_sprite, m_context.font_label, m_layout.buttons[i].label);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	bool npc_dialogue_bar::is_back_choice(std::uint32_t choice_id) const
	{
		const auto branch = static_cast<std::uint8_t>(hb::shared::game::talk_action::branch);
		for (const hb::shared::net::npc_talk_choice_row& choice : m_context.content.choices_of(m_node_id))
		{
			if (choice.id == choice_id)
			{
				return choice.action == branch && is_talk_root(choice.next_node_id);
			}
		}
		return false;
	}

	void npc_dialogue_bar::agent_widgets(std::vector<agent_widget>& out, bool live) const
	{
		if (!active())
		{
			return; // no conversation: nothing is drawn, so nothing is reported
		}
		// named by action + ordinal, never row position (the server's order shifts with the node); Leave is bare.
		// Every way back - the root's local Back or an answer node's authored "(back)" - is `back`, never a choice
		int offerings = 0;
		int choices = 0;
		int backs = 0;
		const auto back_id = [&backs]()
		{
			const int ordinal = backs++;
			return ordinal == 0 ? std::string("back") : "back" + std::to_string(ordinal);
		};
		for (const bar_button& button : m_layout.buttons)
		{
			std::string id = "npc_dialogue.";
			switch (button.action)
			{
			case button_action::offering:
				id += "offering" + std::to_string(offerings++);
				break;
			case button_action::choice:
				id += is_back_choice(button.id) ? back_id() : "choice" + std::to_string(choices++);
				break;
			case button_action::back:
				id += back_id();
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
