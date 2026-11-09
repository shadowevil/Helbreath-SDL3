#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"
#include "item_drop_target.h" // the window takes a bag item dropped on it (-> an attachment of the letter being written)
#include "mail_book.h"
#include "mail_icons.h"
#include "renderer.h"
#include "rich_text.h"
#include "text_box.h"
#include "ui_controls.h"     // toggle - the "Send as GM" checkbox
#include "ui_list_popup.h"     // list_popup_metrics - the body's emoji list
#include "ui_icon_button.h"
#include "ui_layout.h"       // two_pane + row_list - the inbox
#include "ui_text_area.h"
#include "ui_text_memo.h" // face_stamp - the label and count widths, measured once per bake

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// THE MAILBOX WINDOW (HB-0605; the window itself HB-0326). Two tabs. Inbox: the letters on the left (sender icon,
	// sender, subject, time left or "Returned", an attachment mark; unread in bold), the chosen letter on the right
	// (its rich-text body, its attachments to take one by one or all at once, Reply and Delete). Write: To, Subject, a
	// multi-line body, up to five attachment slots fed by dragging items from the bag, a gold amount, the postage and
	// the total, "Send as GM" for a GM in GM mode, and Send. Every request answers on an inline line. The SERVER owns
	// the window: the X, a right-click and Escape ask it to close (object_dialog_close_request), and the window goes
	// when object_dialog_end arrives. The letter being written lives in the mail_book, so walking away loses nothing.
	class mailbox_dialog : public dialog, public item_drop_target
	{
	public:
		static constexpr int page_inbox = 0;
		static constexpr int page_write = 1;

		mailbox_dialog(mail_book& book, mail_icons& icons, std::function<void()> on_close_request);

		void on_open(screen_context& ctx) override; // builds the fields, sizes and centres, asks for the inbox
		void dismiss() override;                    // an open emoji list closes first; else ask the server
		void update(double step_seconds) override;
		void clear_hover() override;

		// item_drop_target: a bag item dropped anywhere on the window is attached to the letter being written
		[[nodiscard]] bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const override;
		bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) override;

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		void render_page_overlay(renderer& target, int page, screen_context& ctx) override;
		[[nodiscard]] bool page_has_open_list_popup(int page) const override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
		void render_cursor_overlay(renderer& target, screen_context& ctx,
		                           const tooltip_style::scope& tip) override; // item tooltip and hints
		[[nodiscard]] item_drop_target* as_drop_target() override { return this; }
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// --- the panel ---
		static constexpr int content_width = 480;
		static constexpr int content_height = 300;
		static constexpr int fit_min_content_height = 240; // the view fit's floor: the Write body gives the difference
		static constexpr int pad = 5;          // air inside a pane, and between stacked blocks
		static constexpr int small_gap = 3;
		static constexpr int label_gap = 6;    // between a field's label and the field

		// --- the inbox list ---
		static constexpr int list_width = 196;
		static constexpr int row_pad_x = 4;
		static constexpr int row_pad_y = 3;
		static constexpr int row_icon_size = 20; // the sender icon's square: the bake's 90 px at 1440p UI 150%
		static constexpr int row_line_gap = 1;
		static constexpr int list_footer_height = 22;

		// --- the letter view ---
		static constexpr int letter_icon_size = 26;
		static constexpr std::size_t letter_header_lines = 2; // the sender, the sent line
		static constexpr int slot_size = 32;   // an attachment slot, inbox and Write alike
		static constexpr int slot_gap = 4;
		static constexpr int slot_icon_inset = 3;
		static constexpr int paragraph_gap = 4; // between two body paragraphs (a '\n' in the letter)

		// --- the Write tab ---
		static constexpr int field_height = 18;
		static constexpr int to_field_width = 150;
		static constexpr int gold_field_width = 78;
		static constexpr int body_height = 118; // the body field and its counter row
		static constexpr int min_body_height = body_height - (content_height - fit_min_content_height); // fully cut
		static constexpr std::size_t gold_digits = 9; // the most gold one letter's field takes (under a billion)

		// --- answers and hints ---
		static constexpr double answer_seconds = 7.0; // how long an answer stays on its line
		static constexpr int no_item = -1;
		static constexpr std::uint64_t never_built = ~std::uint64_t{0};
		static constexpr std::int64_t seconds_per_minute = 60;
		static constexpr std::int64_t seconds_per_hour = 60 * seconds_per_minute;
		static constexpr std::int64_t seconds_per_day = 24 * seconds_per_hour;

		// What a hover hint is about, so its text is formatted once per control rather than per frame.
		enum class hover_kind : std::uint8_t
		{
			none,
			letter_slot, // an attachment of the letter being read: its tooltip
			write_slot,  // an attachment of the letter being written: its tooltip
			refresh,
			reply_blocked, // Reply, for a reader who may not send (a traveler): why
			send_blocked,  // Send, likewise
		};

		// Which Write field holds the keyboard.
		enum class focus : std::uint8_t
		{
			none,
			to,
			subject,
			body,
			gold,
		};

		// One inbox row, rebuilt when the book moves rather than per frame.
		struct row_text
		{
			std::uint64_t letter_id = 0;
			mail_icons::icon icon = mail_icons::icon::player_unread;
			std::string sender;
			std::string when;          // "6d", "Returned", or empty
			rich_text::block subject;  // laid out on one row, clipped at draw
			bool unread = false;
			bool attachments = false;
			int when_width = 0;
		};

		// One attachment slot as drawn: the item (gold is the gold item), its rect.
		struct slot_view
		{
			panel_item item;
			bool gold = false;
			rect box{};
			std::string count_text;                 // the stack's grouped count, formatted once (empty: a single item)
			mutable face_stamp count_stamp;          // the face bake count_width was measured in
			mutable int count_width = 0;
		};
		[[nodiscard]] static slot_view make_slot(const panel_item& item, bool gold);

		// The write page's fixed label widths, measured once per label face bake
		struct write_label_widths
		{
			face_stamp stamp;
			int to_subject = 0; // the wider of To and Subject: the fields line up past it
			int as_gm = 0;
			int gold = 0;
			int postage = 0;
			int total = 0;
		};
		void measure_write_labels(font& label);

		// --- syncing the book into what draws ---
		void build_fields(screen_context& ctx);
		void load_draft();  // the book's draft -> the fields
		void store_draft(); // the fields -> the book's draft
		void sync_rows(screen_context& ctx);
		void sync_letter(screen_context& ctx, int width);
		void select_letter(std::uint64_t letter_id);
		void sync_write_slots();

		// --- text ---
		[[nodiscard]] static std::string sender_name(const mail_inbox_entry& letter);
		// How a span of time reads: an age rounds DOWN ("Sent 3 days ago" until the 4th day is whole), time left rounds
		// UP (6.99 days left reads 7 days), so a letter never reads as nearer its return than it is.
		enum class span_rounding : std::uint8_t
		{
			down,
			up,
		};
		[[nodiscard]] static std::string span_text(std::int64_t seconds, bool short_form, span_rounding rounding);
		void show_note(std::string text, bool refused); // a local line (a refused drop, a delete that must wait)

		// --- the inbox ---
		void layout_inbox(const rect& area, screen_context& ctx);
		void render_inbox(renderer& target, screen_context& ctx);
		void render_rows(renderer& target, screen_context& ctx);
		void render_letter(renderer& target, screen_context& ctx);
		void render_slot(renderer& target, screen_context& ctx, const slot_view& slot, bool hot) const;
		bool handle_inbox(const event& incoming, screen_context& ctx);
		void reply();
		void delete_selected();
		void take(std::vector<std::uint64_t> row_ids);
		void advance_takes(const mail_book::answer& said);

		// --- the Write tab ---
		void layout_write(const rect& area, screen_context& ctx);
		void render_write(renderer& target, screen_context& ctx);
		bool handle_write(const event& incoming, screen_context& ctx);
		bool handle_write_keys(const event& incoming, screen_context& ctx);
		void set_focus(focus target);
		void cycle_focus(bool backward);
		[[nodiscard]] std::int64_t typed_gold() const;
		[[nodiscard]] bool sends_as_gm() const;
		[[nodiscard]] std::int64_t postage() const;
		[[nodiscard]] std::size_t attachment_count() const;
		// Reply shows for a letter with a player or GM sender; it works only for a reader who may write
		[[nodiscard]] static bool has_reply_address(const mail_inbox_entry& letter);
		[[nodiscard]] bool can_reply(const mail_inbox_entry& letter) const;
		// the shown letter's Take all, Reply and Delete: hover, the press and the release that fires one
		bool handle_letter_buttons(const event& incoming, const mail_inbox_entry& listed, screen_context& ctx);
		// a traveler sends only as a GM in GM mode, with Send as GM ticked
		[[nodiscard]] bool viewer_may_send() const;
		// sends the draft when it may go; true when it went out
		bool send();
		// what the buttons may do right now: render and events read the same answer
		void sync_buttons();
		[[nodiscard]] bool can_send_now() const;
		[[nodiscard]] bool can_clear_now() const;
		void clear_draft();
		// the Write tab's derived lines: compared each frame, rebuilt (and measured) only when what they show changes
		void sync_write_text(screen_context& ctx);
		// while a send is in flight the letter is locked: an input that would change it is taken and ignored
		[[nodiscard]] bool locked_input(const event& incoming) const;

		// --- shared ---
		void render_answer(renderer& target, screen_context& ctx, const rect& line);
		void render_drag_cue(renderer& target, screen_context& ctx, const rect& area);
		[[nodiscard]] font& emoji_face(screen_context& ctx) const;

		mail_book& m_book;
		mail_icons& m_icons;
		std::function<void()> m_on_close_request;
		bool m_close_requested = false; // one request per window: the server's object_dialog_end closes it
		bool m_built = false;
		int m_last_page = page_inbox;
		int m_badge_shown = 0; // the unread count the Inbox tab badge shows

		// --- the inbox ---
		two_pane m_panes;
		row_list m_rows;
		std::vector<row_text> m_row_text;
		std::uint64_t m_rows_revision = never_built;
		std::int64_t m_clock_minute = 0; // the times shown ("6d", "Sent 3 hours ago") re-read once a minute
		std::uint64_t m_selected_letter = 0;
		std::uint64_t m_opened_letter = 0; // the letter an open request went out for
		std::string m_list_count;          // "12 letters", "Showing 100 of 120"
		icon_button m_refresh;
		rect m_list_footer{};

		// the letter being read, laid out once per letter and width
		std::uint64_t m_letter_revision = never_built;
		int m_letter_width = 0;
		std::string m_letter_sender;
		std::string m_letter_sent;     // "Sent 3 days ago"
		std::string m_letter_expiry;   // "Goes back to the sender in 6 days.", "This letter came back to you."
		rich_text::block m_letter_subject;
		std::vector<rich_text::block> m_paragraphs;
		int m_body_height = 0;
		scroll_view m_body_scroll;
		rect m_letter_box{};       // the right pane's inner box
		rect m_body_view{};
		std::vector<slot_view> m_letter_slots;
		// the letter's buttons: Take all (button_width::l, beside the attachments), Reply and Delete (button_width::m, at the foot)
		kit_button m_take_all{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_reply{ui_widgets::button_width::m};
		kit_button m_delete{ui_widgets::button_width::m};
		rect m_inbox_answer{};
		// Take all goes one attachment at a time: each ok answer sends the next, a refusal stops the rest
		std::uint64_t m_take_letter = 0;
		std::vector<std::uint64_t> m_take_queue;

		// --- the Write tab ---
		std::unique_ptr<text_box> m_to;
		std::unique_ptr<text_box> m_subject;
		std::unique_ptr<text_area> m_body;
		std::unique_ptr<text_box> m_gold;
		focus m_focus = focus::none;
		toggle m_as_gm;
		std::uint64_t m_draft_revision = never_built;
		std::vector<slot_view> m_write_slots; // the attached bag items, in order
		std::array<rect, hb::shared::net::max_mail_attachments> m_write_slot_boxes{};
		rect m_to_label{};
		rect m_subject_label{};
		rect m_gold_label{};
		rect m_attach_label{};
		rect m_postage_line{};
		rect m_write_answer{};
		kit_button m_send{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_clear{ui_widgets::button_width::l};
		// the Write tab's derived lines (sync_write_text)
		std::size_t m_heading_used = ~std::size_t{0};
		std::string m_attach_heading;
		std::int64_t m_have_gold = -1;
		std::string m_have_text;
		int m_have_width = 0;
		write_label_widths m_write_widths;
		std::string m_recipient_seen;
		bool m_recipient_ready = false; // To holds more than spaces
		list_popup_metrics m_picker_metrics{};

		// --- the inline answer line ---
		std::uint64_t m_answer_serial = 0;
		std::string m_answer_text;
		bool m_answer_refused = false;
		double m_answer_left = 0.0;
		rich_text::paragraph m_answer_line; // the answer, laid out once per text
		// the pane hint shown (empty list, choose a letter, opening: one at a time) and the drop cue, laid out once
		rich_text::paragraph m_pane_hint;
		rich_text::paragraph m_drop_cue;

		// --- hover ---
		hover_kind m_hover = hover_kind::none;
		int m_hover_slot = no_item;
		bool m_drag_over = false; // an item is being dragged over the window: the slots light
	};

} // namespace hb::client
