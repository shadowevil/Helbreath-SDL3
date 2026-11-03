#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "content_box.h" // kit_button
#include "dialog.h"
#include "grass_look_presets.h" // save_result
#include "settings_controls.h" // settings_row_painter: the rows draw as the Settings window's
#include "text_box.h"
#include "ui_controls.h" // slider, toggle, segmented_control, dropdown

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The Debug grass look menu (HB-0823), a DEF_CLAUDE_TESTING authoring tool opened from the Settings Debug tab: every
// grass painter slider, toggle and choice over the look the game draws, applied live (the owner rebakes the grass
// for the keys the bake reads), and saved as presets in dev/grass_look.local.json (grass_look_presets). Tabs: Global,
// Pass (the pass picker and its set), High and Variation; the preset row is the header band, Revert / Reset to
// archive / Reload and the status line the footer band. Closing keeps the edits live for the session.
namespace hb::client
{

	struct screen_context;

	class grass_look_dialog : public closable_dialog
	{
	public:
		struct host
		{
			grass_look_presets* presets = nullptr;
			// the edited look changed; `rebake` when a key the bake reads moved (the rest show at once)
			std::function<void(bool rebake)> on_look;
			// a preset was picked with unsaved edits: the owner asks, then calls pick_preset on a yes
			std::function<void(std::size_t index)> on_discard_request;
			// the chunks on screen still showing an earlier look (their rebake is on its way), for the status line
			std::function<std::size_t()> stale_chunks;
		};

		grass_look_dialog();

		void configure(host wiring);
		// every control from the edited look and the presets (after a reload, a pick or a revert from outside)
		void sync_from_look();
		// makes preset `index` active and edits it (the owner's yes on the discard prompt lands here)
		void pick_preset(std::size_t index);
		// the file moved outside the game: with no unsaved edits the owner reloaded it; otherwise Reload shows
		void note_external_change(bool reloaded);

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		void on_press_outside() override;
		// the world stays clickable and undimmed: the grass is what is being judged
		[[nodiscard]] bool blocks_world_input() const override { return false; }
		[[nodiscard]] bool dims_world() const override { return false; }

		[[nodiscard]] std::string_view page_name() const;
		// the footer's status line, as drawn (the bridge's state block quotes it); rebuilt only when what it says moves
		[[nodiscard]] const std::string& status_text() const;

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
		[[nodiscard]] bool page_has_open_popup(int page) const override;
		[[nodiscard]] bool page_is_capturing() const override;
		[[nodiscard]] int page_header_height(int page) const override;
		void render_page_header(renderer& target, int page, const rect& header, screen_context& ctx) override;
		bool handle_page_header_event(const event& incoming, int page, const rect& header, screen_context& ctx) override;
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx) override;
		void cancel_page_press() override;
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;

	public:
		// which block of the look a slider writes
		enum class look_block : std::uint8_t
		{
			globals,
			pass, // the picked pass's block
			high,
			variation,
		};
		// one painter slider: where it writes, its painter range, and whether the bake reads it
		struct field
		{
			look_block block = look_block::globals;
			std::string_view key;     // the painter's key, and the bridge widget id
			std::string_view label;   // lang.json id
			std::string_view section; // lang.json id of the heading it opens, or empty
			float low = 0.0f;
			float high = 1.0f;
			float step = 0.01f;
			int decimals = 2;
			double fallback = 0.0; // a look without the key reads this (the painter's default)
			bool frame_only = false; // the draw reads it each frame: no rebake
		};

	private:
		// one row on a page: a slider (field index), a pass toggle, a pass choice, or the Reset variation button
		enum class row_kind : std::uint8_t
		{
			slider,
			pass_picker,
			pass_toggle,
			pass_mask,
			pass_bald_mode,
			reset_variation,
		};
		struct row
		{
			row_kind kind = row_kind::slider;
			std::size_t index = 0;      // the field (slider) or toggle it is
			std::string_view label;     // lang.json id
			std::string_view section;   // lang.json id of the heading it opens, or empty
		};
		static constexpr int global_page_index = 0;
		static constexpr int pass_page_index = 1;
		static constexpr int high_page_index = 2;
		static constexpr int variation_page_index = 3;
		static constexpr std::size_t page_count = 4;
		static constexpr std::size_t pass_flag_count = 4;

		// the panel: the content width, the control column, the most a page shows before it scrolls, and the header
		// and footer bands; the rows take the Settings window's style (window_row_style)
		static constexpr int content_w = 470;
		static constexpr int control_w = 210;
		static constexpr int pad = 8;
		static constexpr int line_gap = 4;
		static constexpr int max_scroll_h = 380;
		static constexpr int dropdown_h = 20;
		static constexpr int name_box_h = 20;
		static constexpr int dropdown_visible_rows = 10;
		static constexpr int window_margin = 16; // the window's gap from the UI view's right and top edges

		[[nodiscard]] std::vector<row>& rows_of(int page) { return m_rows[static_cast<std::size_t>(page)]; }
		[[nodiscard]] const std::vector<row>& rows_of(int page) const { return m_rows[static_cast<std::size_t>(page)]; }
		[[nodiscard]] settings_row_view view_of(const row& entry, screen_context& ctx);
		[[nodiscard]] settings_row_fonts row_fonts(screen_context& ctx) const;
		void layout_rows(int page, const rect& area, int top_y, screen_context& ctx);
		void build_rows();

		// the look block a field writes (created when missing), and its value
		[[nodiscard]] nlohmann::json* block_of(look_block block, bool create);
		[[nodiscard]] double value_of(const field& entry);
		void write_field(std::size_t index, float value);
		[[nodiscard]] bool pass_flag_value(std::string_view key, bool fallback);
		void write_pass(std::string_view key, nlohmann::json value);
		void edited(bool rebake);
		void reset_variation();
		void sync_pass_controls();
		void sync_preset_list();

		void save();
		void begin_save_as();
		void confirm_save_as();
		void cancel_save_as();
		void revert();
		void reset_to_archive();
		void reload();
		void say_result(grass_look_presets::save_result result, std::string_view name);
		// a failed write's system reason, to the console log (the status line names the file)
		static void log_write_failure(grass_look_presets::save_result result, const std::string& detail);

		void place_header(const rect& header);
		void place_footer(const rect& footer);

		host m_host;
		std::array<std::vector<row>, page_count> m_rows;
		std::array<settings_row_painter, page_count> m_painters{
			settings_row_painter{window_row_style}, settings_row_painter{window_row_style},
			settings_row_painter{window_row_style}, settings_row_painter{window_row_style}};
		std::array<int, page_count> m_page_h{};
		int m_layout_top = 0; // the page's scrolled top, from layout_page for the render pass
		std::vector<slider> m_sliders;
		std::array<toggle, pass_flag_count> m_flags;
		segmented_control m_pass_picker;
		segmented_control m_mask;
		segmented_control m_bald_mode;
		kit_button m_reset_variation{ui_widgets::button_width::l};
		std::size_t m_pass = 0; // the pass the Pass tab edits

		// the header: the preset list, Save, Save as new; naming swaps in the name box with Confirm / Cancel
		dropdown m_preset_list;
		kit_button m_save{ui_widgets::button_width::m};
		kit_button m_save_as{ui_widgets::button_width::l};
		kit_button m_confirm{ui_widgets::button_width::m, kit_button_role::primary};
		kit_button m_cancel{ui_widgets::button_width::m};
		std::unique_ptr<text_box> m_name_box;
		bool m_naming = false;
		int m_header_h = 0;
		int m_preset_label_w = 0; // "Preset", measured once in on_open

		// the footer: the status line over Revert, Reset to archive and (after an outside change) Reload
		kit_button m_revert{ui_widgets::button_width::m};
		kit_button m_reset_archive{ui_widgets::button_width::xl};
		kit_button m_reload{ui_widgets::button_width::m};
		bool m_external = false;
		int m_footer_h = 0;
		std::string m_message; // the last action's line; empty = the look's state
		// what the status line said last, and the inputs it was built from (a change rebuilds it)
		struct status_inputs
		{
			bool unreadable = false;
			bool external = false;
			std::string message;
			std::size_t stale = 0;
			bool drifted = false;
			bool unsaved = false;
			bool has_active = false;
			[[nodiscard]] bool operator==(const status_inputs&) const = default;
		};
		mutable std::optional<status_inputs> m_status_inputs;
		mutable std::string m_status;
	};

} // namespace hb::client

#endif
