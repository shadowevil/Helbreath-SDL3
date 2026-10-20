#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_box.h"       // kit_button: each row's binding and the footer's Reset
#include "keybindings.h"
#include "settings_controls.h" // the shared row painter

#include "shared/util/claude_testing.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	struct screen_context;
	class renderer;
	class sprite;

	// HB-0633: the Settings window's Hotkeys page. One row per action - its label and a kit button showing the
	// combination; pressing the button captures the next combination (Escape or a click elsewhere cancels), a
	// combination another action holds is refused with a status line, and the footer's Reset restores the
	// defaults. Every change persists at once (client.json "hotkeys").
	class settings_hotkeys_page
	{
	public:
		// a status-feed line by lang id, with its "{}" arguments (the window wires it to the in-game feed)
		using notice_sink = std::function<void(std::string_view lang_id, std::vector<std::string> arguments)>;

		explicit settings_hotkeys_page(const settings_row_style& style);

		void set_notice_sink(notice_sink sink) { m_notice = std::move(sink); }

		// the narrowest page that seats every row: indent, label, gap, the binding button
		[[nodiscard]] int need_width(screen_context& ctx) const;
		// the rows' scroll height, from the page's top padding to its last row
		[[nodiscard]] int height() const;
		// the footer's need: the Reset button and its pad
		[[nodiscard]] int footer_need_width(screen_context& ctx) const;
		[[nodiscard]] int footer_need_height(screen_context& ctx) const;

		void layout(const rect& area, int top_y, screen_context& ctx);
		void render(renderer& target, screen_context& ctx);
		void place_reset(const rect& footer, screen_context& ctx);
		void render_reset(renderer& target, screen_context& ctx);

		// a capture takes every key and the next press anywhere (a press off the buttons cancels it)
		bool handle_event(const event& incoming, screen_context& ctx);
		bool handle_reset_event(const event& incoming, screen_context& ctx);
		[[nodiscard]] bool capturing() const { return m_capturing.has_value(); }
		void cancel_press();

#ifdef DEF_CLAUDE_TESTING
		// "hotkey_<action name>" valued with the combination's text, then "hotkeys_reset"
		void report_widgets(std::vector<agent_widget>& out, const rect& viewport) const;
#endif

	private:
		[[nodiscard]] settings_row_view view_of(std::size_t index, screen_context& ctx);
		[[nodiscard]] static settings_row_fonts fonts_of(screen_context& ctx);
		void begin_capture(input_action action);
		void end_capture();
		bool handle_capture_event(const event& incoming, screen_context& ctx);
		// binds, refuses (in use / reserved) and persists; ends the capture either way
		void commit(const key_combo& combo, screen_context& ctx);
		void notice(std::string_view lang_id, std::vector<std::string> arguments = {}) const;
		// each binding button's label, rebuilt when a binding changes (never per frame)
		void refresh_texts(screen_context& ctx);

		static constexpr int label_button_gap = 12; // the least air between a label and its button
		static constexpr int footer_pad = 6;        // padding around the Reset button

		settings_row_painter m_rows;
		std::vector<kit_button> m_buttons;  // indexed by input_action
		std::vector<std::string> m_texts;   // each button's label, indexed by input_action
		bool m_texts_built = false;
		kit_button m_reset{ui_widgets::kit_btn_xl_normal};
		rect m_area{};
		int m_top_y = 0;
		std::optional<input_action> m_capturing;
		// a bare modifier pressed during a capture: it binds on its release unless a key follows it
		std::optional<key_combo> m_pending_modifier;
		notice_sink m_notice;
	};

} // namespace hb::client
