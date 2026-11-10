#pragma once

#include "chat_message_face.h"
#include "chat_messages_pane.h"
#include "chat_overlay.h"
#include "chat_social_pane.h"
#include "dialog.h"
#include "rich_text.h"
#include "ui_badges.h"
#include "ui_command_palette.h"
#include "ui_list_popup.h"
#include "ui_emoji_picker.h"
#include "ui_message_input.h"
#include "ui_return_pill.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	// THE CHAT DIALOG (HB-0561, design HB-0559): one resizable, non-modal window with Chat | Messages | Social bottom
	// tabs. The Chat section filters the overlay's single history by channel chips; its message input is attached to the
	// overlay (HB-0612), so it behaves exactly as the input line does - invokers, '/' commands with the palette, hint
	// strip and grey completion, the ':' emoji list, history, Enter and Escape - with its two lists opening UPWARD.
	// Messages is the whisper pane (HB-0562, chat_messages_pane); Social is the friends and ignore lists (HB-0563,
	// chat_social_pane).
	class chat_dialog final : public closable_dialog
	{
	public:
		chat_dialog(chat_overlay& chat, social_book& social);
		~chat_dialog() override; // detaches the input from the overlay
		// A left press anywhere outside the input (its field and send button) and its open lists - the world, the HUD,
		// another window, the log - blurs it, the text kept (PM ruling, HB-0612). The screen calls this for every press.
		void blur_on_outside_press(const screen_context& ctx, const event& press);

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		void clear_hover() override;
		// the Social tab's hover hints (a friend's buttons, a red name)
		void render_cursor_overlay(renderer& target, screen_context& ctx, const tooltip_style::scope& tip) override;
		// Escape, the X or a whitespace right-click: a focused Messages input is put down first, as the chat line is
		void dismiss() override;
		// HB-0633: the Social tab's page index, for the Friends hotkey
		[[nodiscard]] static constexpr int social_page_index() { return social_page; }
		[[nodiscard]] bool showing_social() const { return active_page() == social_page; }
		[[nodiscard]] std::optional<size_px> min_size() const override
		{
			return size_px{min_panel_width, min_panel_height};
		}

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
		// the chat font size is picked up here, before the base reads the footer band it sizes
		void before_page_bands(screen_context& ctx) override;
		[[nodiscard]] int page_header_height(int page) const override;
		[[nodiscard]] int page_header_rise(int page) const override;
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
		// an open emoji list or command palette takes the pointer before the log and the bands (never the HUD bar's)
		[[nodiscard]] bool page_has_open_list_popup(int page) const override;
		// the Social tab's privacy choice list, while open
		[[nodiscard]] bool page_has_open_popup(int page) const override;
		void render_page_header(renderer& target, int page, const rect& header, screen_context& ctx) override;
		bool handle_page_header_event(const event& incoming, int page, const rect& header, screen_context& ctx) override;
		[[nodiscard]] int page_footer_height(int page) const override;
		void render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx) override;
		bool handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		static constexpr int chat_page = 0;
		static constexpr int messages_page = 1;
		static constexpr int social_page = 2;

		// sizes in logical px; the panel may be resized down to the minimum
		static constexpr int default_content_width = 380;
		static constexpr int default_content_height = 250;
		static constexpr int min_panel_width = 300;
		static constexpr int min_panel_height = 220;

		// The send-channel chip beside the input is 115% of the kit's (user, 2026-10-15).
		static constexpr float chip_scale = 1.15f;
		// a chat-unit length in the dialog's own units: the dialog draws at ui_scale_reference of the screen scale, chat at
		// 1.0, so the input's lists and the palette's small face grow by the inverse to match the input line's on screen
		static constexpr float chat_to_dialog_units = 1.0f / ui_scale_reference;

		// THE TOP BAND (user, 2026-10-15): the filter chips fill the height from just under the frame border to the
		// log's top edge, with generous even gaps. Sizes are proportional to the chip, so they hold at every scale.
		static constexpr int band_rise = max_header_rise(); // from the border's inner edge, down to the content top
		static constexpr int band_inner = 10; // and runs this far below the content top, to the log's top edge
		static constexpr int band_height = band_rise + band_inner;
		static constexpr int chip_gap_divisor = 6; // the gap above and below a chip is a sixth of the band, so it never squeezes against the frame or the log
		static constexpr int chip_gap_y = band_height / chip_gap_divisor;
		static constexpr int filter_chip_height = band_height - 2 * chip_gap_y;
		// between two chips and from the panel's left inset: the label padding's size, chip_pad_share (0.4) as a ratio
		static constexpr int chip_spacing_numerator = 2;
		static constexpr int chip_spacing_denominator = 5;
		static constexpr int chip_spacing = filter_chip_height * chip_spacing_numerator / chip_spacing_denominator;
		static_assert(filter_chip_height > 0 && filter_chip_height + 2 * chip_gap_y <= band_height,
		              "the filter chips and their gaps must fit the band");
		static constexpr int recent_pill_margin = 8; // the floating button floats this far above the log's bottom edge, clear of the input line
		static constexpr float recent_pill_face_extra = 2.0f; // its face is a control, a little larger than the message text

		// the input row at the stock chat face; it floors here and grows with the live pitch by the room it has past the
		// stock pitch (m_footer_input_height, HB-0610)
		static constexpr int footer_input_stock_height = 20;
		static constexpr int footer_input_pitch_extra =
			footer_input_stock_height - chat_line_height_in_dialog_for(chat_font_offset_default);
		static constexpr int input_chip_gap = 4; // between the channel chip and the input
		static constexpr int log_pad_x = 2;
		static constexpr int log_pad_y = 2;
		// the general face's capital height as a share of its em, measured in game: a 12 px cap on a 20.25 px em
		static constexpr float cap_height_share = 0.59f;
		static constexpr float centre_share = 0.5f; // the middle of a gap
		static constexpr int time_gap = 4;       // between the HH:MM and the line it stamps
		static constexpr int scrollbar_reserve = 10; // the page scroll's rail + its gap (ui_controls.h scroll_view)
		static constexpr std::string_view time_sample = "00:00";
		// the sentinels of "nothing built yet": no revision and no width can equal them
		static constexpr std::uint64_t never_built = ~std::uint64_t{0};
		static constexpr int no_width = -1;

		// lang.json ids (client-authored text)
		static constexpr std::string_view id_title = "chat.dialog.title";
		static constexpr std::string_view id_tab_chat = "chat.dialog.tab.chat";
		static constexpr std::string_view id_tab_messages = "chat.dialog.tab.messages";
		static constexpr std::string_view id_tab_social = "chat.dialog.tab.social";
		static constexpr std::string_view id_placeholder = "chat.dialog.placeholder";
		static constexpr std::string_view id_recent = "chat.dialog.recent";
		static constexpr std::array<std::string_view, chat_history_file::line_channel_count> filter_label_ids{
			"chat.dialog.filter.local", "chat.dialog.filter.faction", "chat.dialog.filter.system",
			"chat.dialog.filter.whisper"};
#ifdef DEF_CLAUDE_TESTING
		static constexpr std::array<std::string_view, chat_history_file::line_channel_count> filter_widget_ids{
			"filter.local", "filter.faction", "filter.system", "filter.whisper"};
#endif
		// Party, Guild and Town chips plug in here (one label id, one widget id and one colour in filter_ink) when
		// those channels exist; line_channel and the overlay's filter set grow with them.

		// The faces the dialog draws with, fetched together so none is re-baked under another (font_cache.h).
		struct dialog_faces
		{
			font& body;        // the chat message face: the log's stamp, name and text, and the typed line
			font& label;       // the dialog's ordinary label face: the input's placeholder
			font& pill;        // the Recent Conversations button's face
			font& chip;        // the send-channel chip's face
			font& filter_chip; // the filter chips' face
			font& emoji;
			font& icons;       // the return pill's arrow
			font& palette_small; // the command palette's headers and descriptions: the input line's chip face, on screen
		};

		// A line's layout, kept while the line is in the history (keyed by chat_line::serial): a new line lays out
		// once, and only a width or scale change lays every line out again.
		struct cached_line
		{
			rich_text::block laid;
			std::uint64_t generation = 0; // the last rebuild that saw the line; older entries are pruned
		};

		// One history line as shown: its stamp and colour beside its cached layout.
		struct shown_line
		{
			std::uint64_t serial = 0;
			std::string time;
#ifdef DEF_CLAUDE_TESTING
			std::string label; // the bridge's reading of the line: "[name]: text"
#endif
			chat_history_file::line_channel channel = chat_history_file::line_channel::faction;
			bool own = false;
			bool notice = false;
			const cached_line* cached = nullptr; // stable until the next rebuild prunes it
			const std::string* text = nullptr;   // HB-0844: the line's raw text (its links), as stable as the history
			int top = 0;    // from the log's top
			int height = 0; // rows x pitch
		};

		// the faces, pinned once (font_cache re-bakes a pin in place on a scale change)
		[[nodiscard]] const dialog_faces& faces(screen_context& ctx) const;
		[[nodiscard]] static color filter_ink(std::size_t channel);
		// True when the cache was rebuilt (history, filters or width moved).
		bool ensure_built(int viewport_width, screen_context& ctx);
		void rebuild(int viewport_width, screen_context& ctx);
		// HB-0610: a changed chat font offset drops the faces and every cached layout, once per change
		void sync_face(screen_context& ctx);
		void place_header(const rect& header, screen_context& ctx);
		void place_footer(const rect& footer, screen_context& ctx);
		void pin_to_end();
		// --- the attached input (HB-0612) ---
		// the field's focus and the overlay's open line agree: a click focuses or blurs the field, the overlay follows
		void sync_focus();
		// the list popups' measures in the dialog's units, from the live chat face
		void measure_list_popups();
		// rebuilds the palette for the typed line when anything moved (the faces must be fetched already)
		void refresh_palette();
		// where both lists hang: over the input row, the footer's width, clamped to the log's top
		[[nodiscard]] list_popup_anchor list_popup_anchor_now() const;
		void render_list_popups(renderer& target, const dialog_faces& face_set);
		// seats (or hides) the floating "Recent Conversations" button over the log's bottom edge
		void place_recent_pill(const rect& area, screen_context& ctx);
		[[nodiscard]] chat_overlay::channel_chip input_chip() const;
		void sync_chips_from_filter();

		chat_overlay& m_chat;
		chat_messages_pane m_messages; // the Messages tab (HB-0562)
		int m_messages_badge = 0;      // the unread count the Messages tab's badge shows
		chat_social_pane m_social;     // the Social tab (HB-0563)
		// 115% of the kit chip's SCREEN size: the dialog draws at ui_scale_reference, so the metrics grow by its inverse
		chip_metrics m_chip_metrics = scaled_chip_metrics(chip_scale / ui_scale_reference);
		chip_metrics m_filter_metrics = fitted_chip_metrics(filter_chip_height);
		float m_chips_scale = 0.0f; // the UI scale the chips and the channel chip were measured at
		mutable std::optional<dialog_faces> m_faces;
		int m_face_offset = chat_font_offset_default; // the chat font offset m_faces and the cache were built for
		// where the header chips and the footer were last seated: re-seated only when the band moves or the scale does
		rect m_placed_header{};
		rect m_placed_footer{};
		float m_placed_footer_scale = 0.0f;

		std::array<toggle_chip, chat_history_file::line_channel_count> m_chips;
		std::unique_ptr<message_input> m_input; // built at open: the field needs a face
		emoji_picker m_picker;                  // the input's own ':' list, opening upward
		command_palette m_palette;              // the input's own '/' palette and hint strip, opening upward
		list_popup_metrics m_list_popup_metrics{}; // the overlay's measures in the dialog's units (measure_list_popups)
		int m_palette_width = 0;                // the column the palette was last laid out to
		float m_palette_scale = 0.0f;           // and the UI scale
		std::string m_chip_word;                // the channel chip's word the width was measured for
		int m_chip_width = 0;
		rect m_channel_chip{};

		std::vector<shown_line> m_shown;
		int m_content_height = 0;
		int m_time_width = 0;
		int m_row_pitch = chat_line_height_in_dialog_for(chat_font_offset_default);
		int m_footer_input_height = footer_input_stock_height; // derived from m_row_pitch in sync_face
		std::uint64_t m_built_revision = never_built;
		chat_overlay::filter_set m_built_filter{};
		int m_built_width = no_width;
		float m_built_scale = 0.0f;
		std::unordered_map<std::uint64_t, cached_line> m_cache;
		std::uint64_t m_generation = 0;
		bool m_overflowing = false;
		[[nodiscard]] bool built_for(int viewport_width, const screen_context& ctx) const;
		// Auto-follow is the default: every new line keeps the view at the newest. A manual scroll away from the
		// bottom turns it off (and shows the return pill); scrolling back down by hand, or the pill, turns it on.
		bool m_following = true;
		bool m_settle = true; // a rebuild or a viewport change just moved the content: the scroll sees it one pass later
		int m_pinned_target = 0; // the scroll target we last pinned to the end: a different one means the reader moved it
		int m_viewport_height = -1;
		int m_pending_shift = 0; // content height evicted above the reader, to subtract from the scroll when not following
		return_pill m_recent_pill;
		float m_pill_scale = 0.0f;
		rect m_log_area{};
		int m_log_top = 0;
	};

} // namespace hb::client
