#include "settings_hotkeys_page.h"

#include "asset_ids.h"
#include "font.h"
#include "game_settings.h"
#include "lang.h"
#include "screen.h"
#include "sprite.h"

#include <algorithm>
#include <utility>

namespace hb::client
{
	namespace
	{
		// every binding shows in the widest kit frame, so "Ctrl+Shift+F12" fits
		constexpr ui_widgets::button_width binding_width = ui_widgets::button_width::xl;
	} // namespace

	settings_hotkeys_page::settings_hotkeys_page(const settings_row_style& style)
		: m_rows(style)
	{
		m_buttons.assign(input_action_count, kit_button{binding_width});
		m_texts.assign(input_action_count, std::string{});
	}

	settings_row_fonts settings_hotkeys_page::fonts_of(screen_context& ctx)
	{
		return settings_row_fonts{.label = ctx.dialog_font_regular, .icon = ctx.dialog_font_icon,
		                          .segment = ctx.dialog_font_label, .box = ctx.dialog_font_regular};
	}

	int settings_hotkeys_page::need_width(screen_context& ctx) const
	{
		font& body = ctx.dialog_font_regular;
		const int button_w = kit_button::frame_size(ctx.ui_widgets[ui_widgets::buttons], binding_width).width;
		int need = 0;
		for (const action_def& def : action_defs())
		{
			need = std::max({need, body.measure_text(lang::get(def.section)),
			                 m_rows.style().sections.indent + body.measure_text(lang::get(def.label)) +
			                     label_button_gap + button_w});
		}
		return need;
	}

	int settings_hotkeys_page::height() const
	{
		section_band_walk walk = m_rows.walk(0);
		for (const action_def& def : action_defs())
		{
			walk.next(def.section);
		}
		return m_rows.height(walk);
	}

	int settings_hotkeys_page::footer_need_width(screen_context& ctx) const
	{
		return m_reset.frame_size(ctx.ui_widgets[ui_widgets::buttons]).width + 2 * footer_pad;
	}

	int settings_hotkeys_page::footer_need_height(screen_context& ctx) const
	{
		return m_reset.frame_size(ctx.ui_widgets[ui_widgets::buttons]).height + 2 * footer_pad;
	}

	void settings_hotkeys_page::refresh_texts(screen_context& ctx)
	{
		const keybindings& bound = ctx.game.hotkeys;
		for (const action_def& def : action_defs())
		{
			m_texts[static_cast<std::size_t>(def.action)] = combo_text(bound.combo_of(def.action));
		}
		m_texts_built = true;
	}

	settings_row_view settings_hotkeys_page::view_of(std::size_t index, screen_context& ctx)
	{
		const action_def& def = action_defs()[index];
		const std::size_t slot = static_cast<std::size_t>(def.action);
		const bool capturing_this = m_capturing == def.action;
		return settings_row_view{.label = lang::get(def.label), .section = def.section,
		                         .button = &m_buttons[slot],
		                         .button_label = capturing_this ? lang::get("hotkeys.press_keys")
		                                                        : std::string_view(m_texts[slot]),
		                         .button_sheet = &ctx.ui_widgets[ui_widgets::buttons]};
	}

	void settings_hotkeys_page::layout(const rect& area, int top_y, screen_context& ctx)
	{
		if (!m_texts_built)
		{
			refresh_texts(ctx);
		}
		m_area = area;
		m_top_y = top_y;
		const settings_row_fonts fonts = fonts_of(ctx);
		const std::span<const action_def> defs = action_defs();
		m_rows.bind_rows(defs.data(), defs.size());
		section_band_walk walk = m_rows.walk(top_y);
		for (std::size_t index = 0; index < defs.size(); ++index)
		{
			m_rows.layout_row(index, view_of(index, ctx), fonts, area, walk.next(defs[index].section), 0);
		}
	}

	void settings_hotkeys_page::render(renderer& target, screen_context& ctx)
	{
		sprite& scrollbar = ctx.ui_widgets[ui_widgets::scrollbar];
		const settings_row_fonts fonts = fonts_of(ctx);
		const std::span<const action_def> defs = action_defs();
		section_band_walk walk = m_rows.walk(m_top_y);
		for (std::size_t index = 0; index < defs.size(); ++index)
		{
			const settings_row_view view = view_of(index, ctx);
			m_buttons[static_cast<std::size_t>(defs[index].action)].set_latched(m_capturing == defs[index].action);
			const section_band_walk::placement at = walk.next(defs[index].section);
			// m_area spans the page's viewport vertically, so a row it does not touch is clipped away whole
			if (m_rows.row_visible(at, m_area))
			{
				m_rows.draw_row(target, scrollbar, index, view, fonts, m_area, at);
			}
		}
	}

	void settings_hotkeys_page::place_reset(const rect& footer, screen_context& ctx)
	{
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		const rect size = m_reset.frame_size(buttons);
		m_reset.place(buttons, footer.x + footer.width - footer_pad - size.width,
		              footer.y + (footer.height - size.height) / 2);
	}

	void settings_hotkeys_page::render_reset(renderer& target, screen_context& ctx)
	{
		m_reset.render(target, ctx.ui_widgets[ui_widgets::buttons], ctx.dialog_font_label,
		               lang::get("hotkeys.reset"));
	}

	void settings_hotkeys_page::begin_capture(input_action action)
	{
		m_capturing = action;
		m_pending_modifier.reset();
	}

	void settings_hotkeys_page::end_capture()
	{
		m_capturing.reset();
		m_pending_modifier.reset();
	}

	void settings_hotkeys_page::notice(std::string_view lang_id, std::vector<std::string> arguments) const
	{
		if (m_notice)
		{
			m_notice(lang_id, std::move(arguments));
		}
	}

	void settings_hotkeys_page::commit(const key_combo& combo, screen_context& ctx)
	{
		const input_action action = *m_capturing;
		end_capture();
		if (is_reserved_key(combo.key))
		{
			notice("hotkeys.notice_reserved");
			return;
		}
		keybindings& bound = ctx.game.hotkeys;
		if (const std::optional<input_action> holder = bound.holder_of(combo, action); holder.has_value())
		{
			// one combination, one action: refused, the old binding kept
			notice("hotkeys.notice_in_use", {combo_text(combo), std::string(lang::get(def_of(*holder).label))});
			return;
		}
		bound.bind(action, combo);
		refresh_texts(ctx);
		if (ctx.persist_game_settings)
		{
			ctx.persist_game_settings();
		}
	}

	bool settings_hotkeys_page::handle_capture_event(const event& incoming, screen_context& ctx)
	{
		switch (incoming.type)
		{
		case event_type::key_down:
			if (incoming.key == key_code::escape)
			{
				end_capture(); // Escape cancels and never binds
			}
			else if (is_modifier_key(incoming.key))
			{
				m_pending_modifier = combo_of_event(incoming); // binds on its release unless a key follows
			}
			else if (!incoming.repeat)
			{
				commit(combo_of_event(incoming), ctx);
			}
			return true;
		case event_type::key_up:
			if (m_pending_modifier.has_value() && incoming.key == m_pending_modifier->key)
			{
				commit(*m_pending_modifier, ctx); // a bare modifier (or modifiers): Shift, Ctrl, Ctrl+Shift
			}
			return true;
		case event_type::text_input:
			return true;
		case event_type::mouse_button_down:
			end_capture(); // a press anywhere cancels; it does nothing else
			return true;
		case event_type::mouse_button_up:
			return true;
		default:
			return false;
		}
	}

	bool settings_hotkeys_page::handle_event(const event& incoming, screen_context& ctx)
	{
		if (m_capturing.has_value())
		{
			return handle_capture_event(incoming, ctx);
		}
		for (const action_def& def : action_defs())
		{
			bool activated = false;
			if (m_buttons[static_cast<std::size_t>(def.action)].handle_event(incoming, ctx.audio, activated))
			{
				if (activated)
				{
					begin_capture(def.action);
				}
				return true;
			}
		}
		return false;
	}

	bool settings_hotkeys_page::handle_reset_event(const event& incoming, screen_context& ctx)
	{
		bool activated = false;
		if (!m_reset.handle_event(incoming, ctx.audio, activated))
		{
			return false;
		}
		if (activated)
		{
			end_capture();
			ctx.game.hotkeys.reset_defaults();
			refresh_texts(ctx);
			if (ctx.persist_game_settings)
			{
				ctx.persist_game_settings();
			}
			notice("hotkeys.notice_reset");
		}
		return true;
	}

	void settings_hotkeys_page::cancel_press()
	{
		end_capture(); // a modal took over: the capture lets go too
		for (kit_button& button : m_buttons)
		{
			button.cancel_press();
		}
		m_reset.cancel_press();
	}

#ifdef DEF_CLAUDE_TESTING
	void settings_hotkeys_page::report_widgets(std::vector<agent_widget>& out, const rect& viewport) const
	{
		for (const action_def& def : action_defs())
		{
			const std::size_t slot = static_cast<std::size_t>(def.action);
			const std::string value = m_capturing == def.action ? std::string(lang::get("hotkeys.press_keys"))
			                                                     : m_texts[slot];
			add_widget_value(out, "hotkey_" + std::string(def.name), widget_kind::button, lang::get(def.label),
			                 m_buttons[slot].bounds(), value);
			clip_widget_to(out.back(), viewport);
		}
		add_widget(out, "hotkeys_reset", widget_kind::button, lang::get("hotkeys.reset"), m_reset.bounds());
	}
#endif

} // namespace hb::client
