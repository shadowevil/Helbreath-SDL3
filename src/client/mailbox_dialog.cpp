#include "mailbox_dialog.h"

#include "asset_ids.h"
#include "content_cache.h" // gold_item_id - a dropped gold stack fills the gold field
#include "content_box.h"   // draw_kit_button, draw_hint_tooltip, checkbox_font
#include "emoji_store.h"   // emoji_face_height - the body's emoji face
#include "font.h"
#include "font_cache.h"
#include "item_text.h"     // grouped_number
#include "lang.h"
#include "panel.h"         // draw_outline
#include "screen.h"        // screen_context
#include "shop_dialog.h"   // draw_shop_item_icon + gold_price: an attachment reads as it does in the shop
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_icons.h"
#include "yes_no_dialog.h" // the delete confirm

#include "shared/game/item.h"   // item_bind - a soulbound item never travels
#include "shared/util/ascii.h"  // iequals - a "Re:" already there is not doubled

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <limits>
#include <utility>

namespace hb::client
{

	namespace
	{
		namespace net = hb::shared::net;

		// lang.json ids
		constexpr std::string_view id_title = "world.mailbox.title";
		constexpr std::string_view id_tab_inbox = "mail.tab.inbox";
		constexpr std::string_view id_tab_write = "mail.tab.write";
		constexpr std::string_view id_count_one = "mail.inbox.count_one";
		constexpr std::string_view id_count = "mail.inbox.count";
		constexpr std::string_view id_count_partial = "mail.inbox.count_partial";
		constexpr std::string_view id_empty = "mail.inbox.empty";
		constexpr std::string_view id_loading = "mail.inbox.loading";
		constexpr std::string_view id_choose = "mail.letter.choose";
		constexpr std::string_view id_opening = "mail.letter.opening";
		constexpr std::string_view id_left_days = "mail.inbox.left_days";
		constexpr std::string_view id_left_hours = "mail.inbox.left_hours";
		constexpr std::string_view id_left_soon = "mail.inbox.left_soon";
		constexpr std::string_view id_returned_mark = "mail.inbox.returned";
		constexpr std::string_view id_no_subject = "mail.inbox.no_subject";
		constexpr std::string_view id_sender_system = "mail.sender.system";
		constexpr std::string_view id_from_gm = "mail.letter.from_gm";
		constexpr std::string_view id_sent = "mail.letter.sent";
		constexpr std::string_view id_sent_now = "mail.letter.sent_now";
		constexpr std::string_view id_expires = "mail.letter.expires";
		constexpr std::string_view id_came_back = "mail.letter.came_back";
		constexpr std::string_view id_days = "mail.time.days";
		constexpr std::string_view id_day = "mail.time.day";
		constexpr std::string_view id_hours = "mail.time.hours";
		constexpr std::string_view id_hour = "mail.time.hour";
		constexpr std::string_view id_minutes = "mail.time.minutes";
		constexpr std::string_view id_minute = "mail.time.minute";
		constexpr std::string_view id_take_all = "mail.letter.take_all";
		constexpr std::string_view id_reply = "mail.letter.reply";
		constexpr std::string_view id_delete = "mail.letter.delete";
		constexpr std::string_view id_keep_first = "mail.letter.take_first";
		constexpr std::string_view id_delete_title = "mail.delete.title";
		constexpr std::string_view id_delete_message = "mail.delete.message";
		constexpr std::string_view id_delete_yes = "mail.delete.yes";
		constexpr std::string_view id_delete_no = "mail.delete.no";
		constexpr std::string_view id_to = "mail.write.to";
		constexpr std::string_view id_subject = "mail.write.subject";
		constexpr std::string_view id_body_placeholder = "mail.write.body_placeholder";
		constexpr std::string_view id_to_placeholder = "mail.write.to_placeholder";
		constexpr std::string_view id_counter = "mail.write.counter";
		constexpr std::string_view id_attach_empty = "mail.write.attach_empty";
		constexpr std::string_view id_attach_count = "mail.write.attach_count";
		constexpr std::string_view id_gold = "mail.write.gold";
		constexpr std::string_view id_have = "mail.write.have";
		constexpr std::string_view id_postage = "mail.write.postage";
		constexpr std::string_view id_total = "mail.write.total";
		constexpr std::string_view id_gm_free = "mail.write.gm_free";
		constexpr std::string_view id_as_gm = "mail.write.as_gm";
		constexpr std::string_view id_send = "mail.write.send";
		constexpr std::string_view id_clear = "mail.write.clear";
		constexpr std::string_view id_sending = "mail.write.sending";
		constexpr std::string_view id_refresh_hint = "mail.inbox.refresh_hint";
		constexpr std::string_view id_traveler_hint = "mail.result.traveler"; // the server's refusal, as the reason up front
		constexpr std::string_view id_drop_cue = "mail.write.drop_cue";
		constexpr std::string_view id_soulbound = "mail.write.soulbound";
		constexpr std::string_view id_already = "mail.write.already_attached";
		constexpr std::string_view id_full = "mail.write.full";
		constexpr std::string_view id_gold_attached = "mail.write.gold_attached";

		// the kit button frames the window uses (their own sizes are read once in on_open)
		constexpr std::size_t letter_button_frame = ui_widgets::kit_btn_m_normal;
		constexpr std::size_t write_button_frame = ui_widgets::kit_btn_l_normal;

		// a drop's veil over the inbox, and its cue text, while an item is dragged across the window
		constexpr color drop_veil{6, 6, 8, 150};

		// whether a typed name has no characters but spaces
		[[nodiscard]] std::string trimmed(std::string_view text)
		{
			const auto first = text.find_first_not_of(' ');
			if (first == std::string_view::npos)
			{
				return {};
			}
			const auto last = text.find_last_not_of(' ');
			return std::string(text.substr(first, last - first + 1));
		}

		[[nodiscard]] rect button_rect(screen_context& ctx, std::size_t frame, int x, int y)
		{
			const auto art = ctx.ui_widgets[ui_widgets::buttons].get_frame(frame);
			return rect{x, y, art.logical_width(), art.logical_height()};
		}

		[[nodiscard]] int button_width(screen_context& ctx, std::size_t frame)
		{
			return ctx.ui_widgets[ui_widgets::buttons].get_frame(frame).logical_width();
		}

		[[nodiscard]] int button_height(screen_context& ctx, std::size_t frame)
		{
			return ctx.ui_widgets[ui_widgets::buttons].get_frame(frame).logical_height();
		}

		void draw_button(renderer& target, screen_context& ctx, const rect& box, std::string_view label,
		                 std::size_t frame, bool hovered, bool enabled, kit_button_role role)
		{
			sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
			if (!enabled)
			{
				draw_kit_button_disabled(target, buttons, ctx.dialog_font_label, box, label, frame);
				return;
			}
			draw_kit_button(target, buttons, ctx.dialog_button_faces(), box, label, frame, hovered, false, role);
		}

		[[nodiscard]] bool left_press(const event& incoming)
		{
			return incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left;
		}
	} // namespace

	mailbox_dialog::mailbox_dialog(mail_book& book, mail_icons& icons, std::function<void()> on_close_request)
		: dialog(dialog_id::mailbox, std::string(lang::get(id_title)), dialog_tier::normal),
		  m_book(book), m_icons(icons), m_on_close_request(std::move(on_close_request))
	{
		two_pane_style style{};
		style.left_width = list_width;
		style.gutter = pane_gutter;
		m_panes.set_style(style);
		m_panes.set_scrollable(pane_side::left, true);
		m_panes.set_footer_height(pane_side::left, list_footer_height);
		m_refresh.set_icon(ui_icons::refresh);
	}

	//========================================================================
	// opening, closing, the draft
	//========================================================================

	void mailbox_dialog::on_open(screen_context& ctx)
	{
		set_content_size(content_width, content_height, ctx);
		center_in(ctx.target.ui_width(), dialog_view_height);
		build_fields(ctx);
		load_draft();
		m_answer_serial = m_book.last_answer().serial; // an answer from before the window opened is old news
		m_rows_revision = never_built;
		m_badge_shown = m_book.unread();
		set_tab_badge(page_inbox, m_badge_shown);
		m_book.request_inbox();
	}

	void mailbox_dialog::build_fields(screen_context& ctx)
	{
		font& face = ctx.dialog_font_regular;
		m_to = std::make_unique<text_box>(rect{}, face, false, net::character_name_size);
		m_subject = std::make_unique<text_box>(rect{}, face, false, net::mail_subject_wire_size);
		m_subject->set_syntax(rich_text::typed_syntax);
		m_subject->set_visible_limit(net::mail_subject_visible_size);
		m_subject->set_emoji_face(&emoji_face(ctx));
		m_gold = std::make_unique<text_box>(rect{}, face, false, gold_digits);
		m_gold->set_digits_only(true);
		m_body = std::make_unique<text_area>(face, net::mail_body_wire_size);
		m_body->set_syntax(rich_text::typed_syntax);
		m_body->set_visible_limit(net::mail_body_visible_size);
		m_body->set_line_break_limit(net::mail_body_max_line_breaks);
		m_body->set_emoji_face(&emoji_face(ctx));
		m_body->set_placeholder(std::string(lang::get(id_body_placeholder)));
		m_body->set_counter(&ctx.dialog_font_label, lang::localized(id_counter));
		m_picker_metrics = dropdown_metrics{};
		m_picker_metrics.row_height = std::max(m_picker_metrics.row_height, face.get_line_height() + 2 * small_gap);
		m_built = true;
	}

	void mailbox_dialog::load_draft()
	{
		const mail_draft& draft = m_book.draft();
		m_draft_revision = draft.revision;
		if (!m_built)
		{
			return;
		}
		m_to->set_value(draft.recipient);
		m_subject->set_value(draft.subject);
		m_body->set_value(draft.body);
		m_gold->set_value(draft.gold > 0 ? std::to_string(draft.gold) : std::string{});
		m_as_gm.set_value(draft.as_gm);
		sync_write_slots();
	}

	void mailbox_dialog::store_draft()
	{
		if (!m_built)
		{
			return;
		}
		mail_draft& draft = m_book.draft();
		if (draft.revision != m_draft_revision)
		{
			load_draft(); // changed outside the window (a sent letter cleared it): the fields follow
			return;
		}
		draft.recipient = m_to->get_value();
		draft.subject = m_subject->get_value();
		draft.body = m_body->get_value();
		draft.gold = typed_gold();
		draft.as_gm = m_as_gm.value();
	}

	void mailbox_dialog::dismiss()
	{
		if (m_body && m_body->close_picker())
		{
			return; // Escape's first job: the open emoji list
		}
		if (m_close_requested)
		{
			return; // already asked; object_dialog_end closes the window
		}
		m_close_requested = true;
		store_draft();
		if (m_on_close_request)
		{
			m_on_close_request();
		}
	}

	std::vector<std::string> mailbox_dialog::tab_labels() const
	{
		return {std::string(lang::get(id_tab_inbox)), std::string(lang::get(id_tab_write))};
	}

	int mailbox_dialog::page_content_height(int /*page*/) const
	{
		return content_height; // both pages fit the window; their lists scroll inside it
	}

	//========================================================================
	// text
	//========================================================================

	std::string mailbox_dialog::format(std::string_view id, std::string_view first, std::string_view second)
	{
		std::string text = lang::localized(id);
		lang::inject(text, "{0}", first);
		lang::inject(text, "{1}", second);
		return text;
	}

	std::string mailbox_dialog::sender_name(const mail_inbox_entry& letter)
	{
		if (letter.sender_kind == mail_sender_kind::system || letter.sender_name.empty())
		{
			return std::string(lang::get(id_sender_system));
		}
		return letter.sender_name; // a player's name, shown raw
	}

	std::string mailbox_dialog::span_text(std::int64_t seconds, bool short_form, span_rounding rounding)
	{
		// Rounding down, a unit is used from one whole of it ("1 day" ago). Rounding up, from MORE than one whole, so
		// the count never reads below the truth and never jumps a unit: 25h left reads 2d, 24h reads 24h, 59m <1h.
		const bool up = rounding == span_rounding::up;
		const auto count = [seconds, up](std::int64_t unit) { return up ? (seconds + unit - 1) / unit : seconds / unit; };
		const bool in_days = up ? seconds > seconds_per_day : seconds >= seconds_per_day;
		const bool in_hours = up ? seconds > seconds_per_hour : seconds >= seconds_per_hour;
		const std::int64_t days = in_days ? count(seconds_per_day) : 0;
		const std::int64_t hours = in_hours ? count(seconds_per_hour) : 0;
		const std::int64_t minutes = std::max<std::int64_t>(1, count(seconds_per_minute));
		if (short_form)
		{
			if (days >= 1)
			{
				return format(id_left_days, std::to_string(days));
			}
			return hours >= 1 ? format(id_left_hours, std::to_string(hours)) : std::string(lang::get(id_left_soon));
		}
		if (days >= 1)
		{
			return days == 1 ? std::string(lang::get(id_day)) : format(id_days, std::to_string(days));
		}
		if (hours >= 1)
		{
			return hours == 1 ? std::string(lang::get(id_hour)) : format(id_hours, std::to_string(hours));
		}
		return minutes <= 1 ? std::string(lang::get(id_minute)) : format(id_minutes, std::to_string(minutes));
	}

	std::int64_t mailbox_dialog::now_seconds()
	{
		return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
		    .count();
	}

	void mailbox_dialog::show_note(std::string text, bool refused)
	{
		m_answer_text = std::move(text);
		m_answer_refused = refused;
		m_answer_left = answer_seconds;
	}

	font& mailbox_dialog::icon_face(screen_context& ctx) const
	{
		return ctx.fonts.pin(font_face::icons, icon_button_em, font_density::dialog);
	}

	font& mailbox_dialog::emoji_face(screen_context& ctx) const
	{
		return ctx.fonts.pin(font_face::emoji, emoji_store::emoji_face_height, font_density::dialog);
	}

	//========================================================================
	// the book -> the inbox rows and the letter
	//========================================================================

	void mailbox_dialog::sync_rows(screen_context& ctx)
	{
		if (m_book.revision() == m_rows_revision)
		{
			return;
		}
		m_rows_revision = m_book.revision();
		font& regular = ctx.dialog_font_regular;
		font& bold = ctx.dialog_font_bold;
		font& small = ctx.dialog_font_label;
		const std::int64_t now = now_seconds();
		m_row_text.clear();
		// newest first: the wire sends the oldest first
		const std::vector<mail_inbox_entry>& letters = m_book.letters();
		for (auto letter = letters.rbegin(); letter != letters.rend(); ++letter)
		{
			row_text row;
			row.letter_id = letter->letter_id;
			row.unread = (letter->flags & net::mail_flag_read) == 0;
			row.attachments = letter->attachment_count > 0;
			row.icon = mail_icons::for_letter(letter->sender_kind, !row.unread);
			row.sender = sender_name(*letter);
			if ((letter->flags & net::mail_flag_returned) != 0)
			{
				row.when = std::string(lang::get(id_returned_mark));
			}
			else if (letter->expires_at > 0)
			{
				row.when = span_text(std::max<std::int64_t>(0, letter->expires_at - now), true, span_rounding::up);
			}
			row.when_width = row.when.empty() ? 0 : small.measure_text(row.when);
			// one row, never wrapped: a long subject is clipped where the row ends
			const std::string_view subject = letter->subject.empty() ? lang::get(id_no_subject)
			                                                         : std::string_view(letter->subject);
			const rich_text::allowed_syntax allowed = letter->subject.empty() ? rich_text::no_syntax
			                                                                  : rich_text::typed_syntax;
			row.subject = rich_text::layout(rich_text::parse(subject, {}, allowed),
			                                rich_text::faces{row.unread ? bold : regular, nullptr, nullptr,
			                                                 &emoji_face(ctx)},
			                                std::numeric_limits<int>::max() / 2);
			m_row_text.push_back(std::move(row));
		}
		const int line = regular.get_line_height();
		m_rows.set_item_height(std::max(row_icon_size, 2 * line + row_line_gap) + 2 * row_pad_y);
		m_rows.set_items(static_cast<int>(m_row_text.size()));
		const auto shown = static_cast<int>(letters.size());
		if (m_book.total_count() > shown)
		{
			m_list_count = format(id_count_partial, std::to_string(shown), std::to_string(m_book.total_count()));
		}
		else
		{
			m_list_count = shown == 1 ? std::string(lang::get(id_count_one)) : format(id_count, std::to_string(shown));
		}
		// the chosen letter keeps its row; one that left the inbox is no longer chosen
		int selected = no_item;
		for (std::size_t index = 0; index < m_row_text.size(); ++index)
		{
			if (m_row_text[index].letter_id == m_selected_letter)
			{
				selected = static_cast<int>(index);
			}
		}
		if (selected == no_item)
		{
			m_selected_letter = 0;
			m_take_queue.clear();
		}
		m_rows.set_selected(selected);
		m_letter_revision = never_built;
	}

	void mailbox_dialog::select_letter(std::uint64_t letter_id)
	{
		if (letter_id == m_selected_letter)
		{
			return;
		}
		m_selected_letter = letter_id;
		m_take_queue.clear();
		m_letter_revision = never_built;
		m_body_scroll.snap_to_top();
		// opening marks it read; the letter shows when the server's mail_letter arrives
		if (m_book.letter(letter_id) == nullptr || m_opened_letter != letter_id)
		{
			m_opened_letter = letter_id;
			m_book.request_open(letter_id);
		}
	}

	void mailbox_dialog::sync_letter(screen_context& ctx, int width)
	{
		if (m_letter_revision == m_book.revision() && m_letter_width == width)
		{
			return;
		}
		m_letter_revision = m_book.revision();
		m_letter_width = width;
		m_paragraphs.clear();
		m_letter_slots.clear();
		m_body_height = 0;
		const mail_inbox_entry* listed = m_book.find(m_selected_letter);
		if (listed == nullptr)
		{
			return;
		}
		m_letter_sender = sender_name(*listed);
		if (listed->sender_kind == mail_sender_kind::gm)
		{
			m_letter_sender = format(id_from_gm, m_letter_sender);
		}
		const std::int64_t now = now_seconds();
		const std::int64_t age = std::max<std::int64_t>(0, now - listed->sent_at);
		m_letter_sent = age < seconds_per_minute ? std::string(lang::get(id_sent_now))
		                                         : format(id_sent, span_text(age, false, span_rounding::down));
		m_letter_expiry.clear();
		if ((listed->flags & net::mail_flag_returned) != 0)
		{
			m_letter_expiry = std::string(lang::get(id_came_back));
		}
		else if (listed->expires_at > 0)
		{
			m_letter_expiry = format(id_expires, span_text(std::max<std::int64_t>(0, listed->expires_at - now), false,
			                                               span_rounding::up));
		}
		const std::string_view subject = listed->subject.empty() ? lang::get(id_no_subject)
		                                                         : std::string_view(listed->subject);
		m_letter_subject = rich_text::layout(
			rich_text::parse(subject, {}, listed->subject.empty() ? rich_text::no_syntax : rich_text::typed_syntax),
			rich_text::faces{ctx.dialog_font_bold, nullptr, nullptr, &emoji_face(ctx)}, width);

		const mail_book::letter_view* letter = m_book.letter(m_selected_letter);
		if (letter == nullptr)
		{
			return; // still opening
		}
		// a letter's paragraphs are its '\n' breaks (the layout wraps, it never breaks a line itself); a style
		// does not carry across a break
		const rich_text::faces body_faces{ctx.dialog_font_regular, nullptr, nullptr, &emoji_face(ctx)};
		const int body_width = std::max(1, width - scroll_view::scrollbar_width);
		std::string_view rest = letter->body;
		while (true)
		{
			const std::size_t cut = rest.find('\n');
			const std::string_view line = rest.substr(0, cut);
			rich_text::block laid = rich_text::layout(rich_text::parse(line, {}, rich_text::typed_syntax), body_faces,
			                                          body_width);
			if (laid.rows.empty())
			{
				laid.height = laid.line_height; // an empty line still takes its row
			}
			m_body_height += laid.height + (m_paragraphs.empty() ? 0 : paragraph_gap);
			m_paragraphs.push_back(std::move(laid));
			if (cut == std::string_view::npos)
			{
				break;
			}
			rest.remove_prefix(cut + 1);
		}
		if (letter->gold > 0)
		{
			if (std::optional<panel_item> coin = m_book.gold_item(letter->gold))
			{
				m_letter_slots.push_back(slot_view{*coin, true, rect{}});
			}
		}
		for (const panel_item& item : letter->items)
		{
			m_letter_slots.push_back(slot_view{item, false, rect{}});
		}
	}

	void mailbox_dialog::sync_write_slots()
	{
		m_write_slots.clear();
		for (const std::uint64_t guid : m_book.draft().item_guids)
		{
			if (const panel_item* item = m_book.bag_item(guid))
			{
				m_write_slots.push_back(slot_view{*item, false, rect{}});
			}
		}
	}

	//========================================================================
	// layout
	//========================================================================

	void mailbox_dialog::layout_page(int page, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		if (page == page_write)
		{
			layout_write(area, ctx);
		}
		else
		{
			layout_inbox(area, ctx);
		}
	}

	void mailbox_dialog::layout_inbox(const rect& area, screen_context& ctx)
	{
		sync_rows(ctx);
		m_panes.layout(area);
		scroll_view& list_scroll = m_panes.scroll(pane_side::left);
		m_panes.set_content_height(pane_side::left, m_rows.content_height());
		m_rows.layout(m_panes.content_rect(pane_side::left), list_scroll.viewport().y - list_scroll.scroll_offset());
		m_list_footer = m_panes.footer_rect(pane_side::left);
		m_refresh.set_bounds(rect{m_list_footer.x + m_list_footer.width - icon_button_size,
		                          m_list_footer.y + (m_list_footer.height - icon_button_size) / 2, icon_button_size,
		                          icon_button_size});

		const rect& box = m_panes.box(pane_side::right);
		m_letter_box = rect{box.x + pad, box.y + pad, std::max(1, box.width - 2 * pad), std::max(1, box.height - 2 * pad)};
		sync_letter(ctx, m_letter_box.width);

		// from the foot up: the buttons, the answer line, the attachments; the body takes what is left
		const int button_h = button_height(ctx, letter_button_frame);
		const int button_w = button_width(ctx, letter_button_frame);
		const int bottom = m_letter_box.y + m_letter_box.height;
		const int buttons_y = bottom - button_h;
		m_delete = rect{m_letter_box.x + m_letter_box.width - button_w, buttons_y, button_w, button_h};
		m_reply = rect{m_delete.x - small_gap - button_w, buttons_y, button_w, button_h};
		const int label_line = ctx.dialog_font_label.get_line_height();
		m_inbox_answer = rect{m_letter_box.x, buttons_y - small_gap - label_line, m_letter_box.width, label_line};
		int body_bottom = m_inbox_answer.y - small_gap;
		if (!m_letter_slots.empty())
		{
			const int slots_y = body_bottom - slot_size;
			int x = m_letter_box.x;
			for (slot_view& slot : m_letter_slots)
			{
				slot.box = rect{x, slots_y, slot_size, slot_size};
				x += slot_size + slot_gap;
			}
			const int take_w = button_width(ctx, write_button_frame);
			const int take_h = button_height(ctx, write_button_frame);
			m_take_all = rect{m_letter_box.x + m_letter_box.width - take_w, slots_y + (slot_size - take_h) / 2, take_w,
			                  take_h};
			body_bottom = slots_y - pad;
		}
		else
		{
			m_take_all = rect{};
		}

		// the header: the icon, the sender over the sent line, then the subject and the expiry line
		const int regular_line = ctx.dialog_font_regular.get_line_height();
		const int header_h = std::max(letter_icon_size, ctx.dialog_font_bold.get_line_height() + label_line);
		int y = m_letter_box.y + header_h + small_gap + m_letter_subject.height;
		if (!m_letter_expiry.empty())
		{
			y += small_gap + label_line;
		}
		m_letter_header = rect{m_letter_box.x, m_letter_box.y, m_letter_box.width, y - m_letter_box.y};
		const int body_top = y + pad;
		m_body_view = rect{m_letter_box.x, body_top, m_letter_box.width, std::max(regular_line, body_bottom - body_top)};
		m_body_scroll.set_viewport(m_body_view);
		m_body_scroll.set_content_height(m_body_height);
	}

	void mailbox_dialog::layout_write(const rect& area, screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		const int left = area.x + pad;
		const int right = area.x + area.width - pad;
		const int label_w = std::max({label.measure_text(lang::get(id_to)), label.measure_text(lang::get(id_subject))});
		const int field_x = left + label_w + label_gap;
		const int label_dy = (field_height - label.get_line_height()) / 2;
		int y = area.y + pad;

		m_to_label = rect{left, y + label_dy, label_w, label.get_line_height()};
		m_to->set_bounds(rect{field_x, y, to_field_width, field_height});
		if (m_book.viewer_gm_mode())
		{
			const int toggle_w = checkbox_size + checkbox_label_gap + label.measure_text(lang::get(id_as_gm));
			m_as_gm.set_bounds(rect{right - toggle_w, y, toggle_w, field_height});
		}
		else
		{
			m_as_gm.set_bounds(rect{});
		}
		y += field_height + 2 * small_gap;

		m_subject_label = rect{left, y + label_dy, label_w, label.get_line_height()};
		m_subject->set_bounds(rect{field_x, y, std::max(1, right - field_x), field_height});
		y += field_height + 2 * small_gap;

		m_body->set_bounds(rect{left, y, std::max(1, right - left), body_height});
		y += body_height + 2 * small_gap;

		// the attachments: the heading line, then the slots, with the gold on the right
		m_attach_label = rect{left, y, std::max(1, right - left), label.get_line_height()};
		y += label.get_line_height() + small_gap;
		int x = left;
		for (rect& slot : m_write_slot_boxes)
		{
			slot = rect{x, y, slot_size, slot_size};
			x += slot_size + slot_gap;
		}
		for (std::size_t index = 0; index < m_write_slots.size() && index < m_write_slot_boxes.size(); ++index)
		{
			m_write_slots[index].box = m_write_slot_boxes[index];
		}
		const rect gold_field{right - gold_field_width, y, gold_field_width, field_height};
		m_gold->set_bounds(gold_field);
		const int gold_label_w = label.measure_text(lang::get(id_gold));
		m_gold_label = rect{gold_field.x - label_gap - gold_label_w, y + label_dy, gold_label_w, label.get_line_height()};

		// from the foot up: the buttons (Clear, Send) with the postage on their left, the answer line over them
		const int button_h = button_height(ctx, write_button_frame);
		const int button_w = button_width(ctx, write_button_frame);
		const int buttons_y = area.y + area.height - pad - button_h;
		m_send = rect{right - button_w, buttons_y, button_w, button_h};
		m_clear = rect{m_send.x - small_gap - button_w, buttons_y, button_w, button_h};
		m_postage_line = rect{left, buttons_y + (button_h - label.get_line_height()) / 2, std::max(1, m_clear.x - left),
		                      label.get_line_height()};
		m_write_answer = rect{left, buttons_y - small_gap - label.get_line_height(), std::max(1, right - left),
		                      label.get_line_height()};
	}

	//========================================================================
	// drawing
	//========================================================================

	void mailbox_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		if (!m_built)
		{
			return;
		}
		if (page == page_write)
		{
			render_write(target, ctx);
		}
		else
		{
			render_inbox(target, ctx);
		}
		render_drag_cue(target, ctx, area);
	}

	void mailbox_dialog::render_inbox(renderer& target, screen_context& ctx)
	{
		m_panes.draw_box(target, pane_side::left);
		m_panes.begin(target, pane_side::left);
		if (m_row_text.empty())
		{
			const rect list = m_panes.content_rect(pane_side::left);
			const std::string_view hint = m_book.inbox_received() ? lang::get(id_empty) : lang::get(id_loading);
			const rich_text::faces faces{ctx.dialog_font_regular};
			const rich_text::block laid = rich_text::make(hint, {}, faces, std::max(1, list.width - 2 * pad));
			rich_text::draw(target, laid, faces, list.x + pad, std::max(1, list.width - 2 * pad),
			                static_cast<float>(list.y + pad), rich_text::align::centre, ui_colors::input_placeholder,
			                rich_text::no_shadow, 1.0);
		}
		else
		{
			render_rows(target, ctx);
		}
		m_panes.end(target, pane_side::left, ctx.ui_widgets[ui_widgets::content_box]);

		// the list's footer: how many letters, and the refresh
		font& small = ctx.dialog_font_label;
		target.push_clip(rect{m_list_footer.x, m_list_footer.y, std::max(0, m_refresh.bounds().x - m_list_footer.x),
		                      m_list_footer.height});
		small.draw_text(target, m_list_count, m_list_footer.x + row_pad_x,
		                m_list_footer.y + (m_list_footer.height - small.get_line_height()) / 2, ui_colors::bubble_time);
		target.pop_clip();
		m_refresh.render(target, icon_face(ctx));

		m_panes.draw_box(target, pane_side::right);
		render_letter(target, ctx);
	}

	void mailbox_dialog::render_rows(renderer& target, screen_context& ctx)
	{
		m_rows.draw_washes(target);
		m_rows.draw_dividers(target);
		font& regular = ctx.dialog_font_regular;
		font& bold = ctx.dialog_font_bold;
		font& small = ctx.dialog_font_label;
		font& glyphs = icon_face(ctx);
		const int attach_w = glyphs.measure_icon(ui_icons::attach_file);
		for (int item = 0; item < m_rows.item_count(); ++item)
		{
			if (!m_rows.item_visible(item))
			{
				continue;
			}
			const row_text& row = m_row_text[static_cast<std::size_t>(item)];
			const rect box = m_rows.item_rect(item);
			m_icons.draw(target, row.icon,
			             rect{box.x + row_pad_x, box.y + (box.height - row_icon_size) / 2, row_icon_size, row_icon_size});
			const int text_x = box.x + row_pad_x + row_icon_size + label_gap;
			const int right = box.x + box.width - row_pad_x;
			const int line1 = box.y + row_pad_y;
			const int line2 = line1 + regular.get_line_height() + row_line_gap;
			font& name_face = row.unread ? bold : regular;
			const color ink = row.unread ? ui_colors::gold_title : ui_colors::panel_body;
			// the time left at the top right; the sender takes the rest of the line
			int name_right = right;
			if (row.when_width > 0)
			{
				small.draw_text(target, row.when, right - row.when_width,
				                line1 + (regular.get_line_height() - small.get_line_height()) / 2, ui_colors::bubble_time);
				name_right = right - row.when_width - small_gap;
			}
			target.push_clip(rect{text_x, box.y, std::max(0, name_right - text_x), box.height});
			name_face.draw_text_shadowed(target, row.sender, text_x, line1, ink, ui_colors::text_shadow);
			target.pop_clip();
			// the subject under it, with the attachment mark at its right end
			int subject_right = right;
			if (row.attachments)
			{
				glyphs.draw_icon(target, ui_icons::attach_file, right - attach_w,
				                 line2 + (regular.get_line_height() - glyphs.get_line_height()) / 2, ui_colors::gold_label);
				subject_right = right - attach_w - small_gap;
			}
			const int subject_w = std::max(0, subject_right - text_x);
			target.push_clip(rect{text_x, box.y, subject_w, box.height});
			rich_text::draw(target, row.subject,
			                rich_text::faces{row.unread ? bold : regular, nullptr, nullptr, &emoji_face(ctx)}, text_x,
			                std::max(1, row.subject.wrap_width), static_cast<float>(line2), rich_text::align::left,
			                row.unread ? ui_colors::panel_body : ui_colors::bubble_time, rich_text::no_shadow, 1.0);
			target.pop_clip();
		}
	}

	void mailbox_dialog::render_letter(renderer& target, screen_context& ctx)
	{
		const mail_inbox_entry* listed = m_book.find(m_selected_letter);
		const rich_text::faces hint_faces{ctx.dialog_font_regular};
		if (listed == nullptr)
		{
			if (!m_row_text.empty())
			{
				const rich_text::block laid = rich_text::make(lang::get(id_choose), {}, hint_faces, m_letter_box.width);
				rich_text::draw(target, laid, hint_faces, m_letter_box.x, m_letter_box.width,
				                static_cast<float>(m_letter_box.y + (m_letter_box.height - laid.height) / 2),
				                rich_text::align::centre, ui_colors::input_placeholder, rich_text::no_shadow, 1.0);
			}
			render_answer(target, ctx, m_inbox_answer);
			return;
		}
		font& bold = ctx.dialog_font_bold;
		font& small = ctx.dialog_font_label;
		const bool read = (listed->flags & net::mail_flag_read) != 0;
		m_icons.draw(target, mail_icons::for_letter(listed->sender_kind, read),
		             rect{m_letter_box.x, m_letter_box.y, letter_icon_size, letter_icon_size});
		const int text_x = m_letter_box.x + letter_icon_size + label_gap;
		const int text_w = std::max(1, m_letter_box.width - letter_icon_size - label_gap);
		target.push_clip(rect{text_x, m_letter_box.y, text_w, m_letter_header.height});
		bold.draw_text_shadowed(target, m_letter_sender, text_x, m_letter_box.y, ui_colors::gold_title,
		                        ui_colors::text_shadow);
		small.draw_text(target, m_letter_sent, text_x, m_letter_box.y + bold.get_line_height(), ui_colors::bubble_time);
		target.pop_clip();
		const int header_h = std::max(letter_icon_size, bold.get_line_height() + small.get_line_height());
		int y = m_letter_box.y + header_h + small_gap;
		rich_text::draw(target, m_letter_subject, rich_text::faces{bold, nullptr, nullptr, &emoji_face(ctx)},
		                m_letter_box.x, m_letter_box.width, static_cast<float>(y), rich_text::align::left,
		                ui_colors::panel_body, rich_text::no_shadow, 1.0);
		y += m_letter_subject.height;
		if (!m_letter_expiry.empty())
		{
			small.draw_text(target, m_letter_expiry, m_letter_box.x, y + small_gap, ui_colors::bubble_time);
		}
		target.fill_rect(rect{m_letter_box.x, m_body_view.y - pad / 2 - section_rule_thickness, m_letter_box.width,
		                      section_rule_thickness},
		                 ui_colors::section_rule);

		const mail_book::letter_view* letter = m_book.letter(m_selected_letter);
		if (letter == nullptr)
		{
			const rich_text::block laid = rich_text::make(lang::get(id_opening), {}, hint_faces, m_body_view.width);
			rich_text::draw(target, laid, hint_faces, m_body_view.x, m_body_view.width, static_cast<float>(m_body_view.y),
			                rich_text::align::left, ui_colors::input_placeholder, rich_text::no_shadow, 1.0);
		}
		else
		{
			m_body_scroll.begin(target);
			const rich_text::faces body_faces{ctx.dialog_font_regular, nullptr, nullptr, &emoji_face(ctx)};
			int top = m_body_view.y - m_body_scroll.scroll_offset();
			for (const rich_text::block& paragraph : m_paragraphs)
			{
				if (top + paragraph.height >= m_body_view.y && top <= m_body_view.y + m_body_view.height)
				{
					rich_text::draw(target, paragraph, body_faces, m_body_view.x,
					                std::max(1, m_body_view.width - scroll_view::scrollbar_width),
					                static_cast<float>(top), rich_text::align::left, ui_colors::panel_body,
					                rich_text::no_shadow, 1.0);
				}
				top += paragraph.height + paragraph_gap;
			}
			m_body_scroll.end(target, ctx.ui_widgets[ui_widgets::content_box]);

			for (std::size_t index = 0; index < m_letter_slots.size(); ++index)
			{
				const bool hot = m_hover == hover_kind::letter_slot && m_hover_slot == static_cast<int>(index);
				render_slot(target, ctx, m_letter_slots[index], hot);
			}
			if (!m_letter_slots.empty())
			{
				draw_button(target, ctx, m_take_all, lang::get(id_take_all), write_button_frame, m_take_all_hover,
				            m_take_queue.empty(), kit_button_role::primary);
			}
		}
		render_answer(target, ctx, m_inbox_answer);
		if (has_reply_address(*listed))
		{
			draw_button(target, ctx, m_reply, lang::get(id_reply), letter_button_frame, m_reply_hover,
			            can_reply(*listed), kit_button_role::secondary);
		}
		draw_button(target, ctx, m_delete, lang::get(id_delete), letter_button_frame, m_delete_hover, true,
		            kit_button_role::secondary);
	}

	void mailbox_dialog::render_slot(renderer& target, screen_context& ctx, const slot_view& slot, bool hot) const
	{
		target.fill_rect(slot.box, ui_colors::mail_slot_fill);
		draw_outline(target, slot.box, hot ? ui_colors::mail_slot_border_hot : ui_colors::mail_slot_border);
		const rect inner{slot.box.x + slot_icon_inset, slot.box.y + slot_icon_inset, slot.box.width - 2 * slot_icon_inset,
		                 slot.box.height - 2 * slot_icon_inset};
		draw_shop_item_icon(target, ctx, inner, slot.item, m_book.wearer_sex());
		if (slot.item.quantity > 1)
		{
			// the stack's count at the slot's foot, right-aligned like the bag's
			font& small = ctx.dialog_font_label;
			const std::string count = item_text::grouped_number(slot.item.quantity);
			small.draw_text_shadowed(target, count, slot.box.x + slot.box.width - small_gap - small.measure_text(count),
			                         slot.box.y + slot.box.height - small.get_line_height(), ui_colors::panel_body,
			                         ui_colors::text_shadow);
		}
	}

	void mailbox_dialog::sync_write_text(screen_context& ctx)
	{
		// the attachments heading: what to do while there are none, the count once there are
		const std::size_t used = attachment_count();
		if (used != m_heading_used)
		{
			m_heading_used = used;
			m_attach_heading = used == 0 ? std::string(lang::get(id_attach_empty))
			                             : format(id_attach_count, std::to_string(used),
			                                      std::to_string(net::max_mail_attachments));
		}
		const std::int64_t held = m_book.viewer_gold();
		if (held != m_have_gold)
		{
			m_have_gold = held;
			m_have_text = format(id_have, item_text::grouped_number(held));
			m_have_width = ctx.dialog_font_label.measure_text(m_have_text);
		}
		if (m_to->get_value() != m_recipient_seen)
		{
			m_recipient_seen = m_to->get_value();
			m_recipient_ready = !trimmed(m_recipient_seen).empty();
		}
	}

	void mailbox_dialog::render_write(renderer& target, screen_context& ctx)
	{
		sync_write_text(ctx);
		font& label = ctx.dialog_font_label;
		label.draw_text_shadowed(target, lang::get(id_to), m_to_label.x, m_to_label.y, ui_colors::gold_label,
		                         ui_colors::text_shadow);
		label.draw_text_shadowed(target, lang::get(id_subject), m_subject_label.x, m_subject_label.y,
		                         ui_colors::gold_label, ui_colors::text_shadow);
		m_to->render(target);
		if (m_to->get_value().empty() && !m_to->is_active())
		{
			const rect& field = m_to->bounds();
			label.draw_text(target, lang::get(id_to_placeholder), field.x + text_box::text_pad_x,
			                field.y + (field.height - label.get_line_height()) / 2, ui_colors::input_placeholder);
		}
		if (m_book.viewer_gm_mode())
		{
			m_as_gm.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), label, lang::get(id_as_gm),
			               ui_colors::gold_label);
		}
		m_subject->render(target);
		m_body->render(target, ctx.ui_widgets[ui_widgets::content_box], ctx.dialog_font_regular);

		label.draw_text_shadowed(target, m_attach_heading, m_attach_label.x, m_attach_label.y,
		                         m_heading_used == 0 ? ui_colors::input_placeholder : ui_colors::gold_label,
		                         ui_colors::text_shadow);
		// a slot gold takes is shown as taken: gold counts as one of the five
		const std::size_t item_room = net::max_mail_attachments - (typed_gold() > 0 ? 1 : 0);
		for (std::size_t index = 0; index < m_write_slot_boxes.size(); ++index)
		{
			if (index < m_write_slots.size())
			{
				const bool hot = m_hover == hover_kind::write_slot && m_hover_slot == static_cast<int>(index);
				render_slot(target, ctx, m_write_slots[index], hot);
				continue;
			}
			const rect& box = m_write_slot_boxes[index];
			const bool open = index < item_room;
			target.fill_rect(box, open ? ui_colors::mail_slot_fill : ui_colors::pane_fill);
			draw_outline(target, box, open && m_drag_over ? ui_colors::mail_slot_border_hot : ui_colors::mail_slot_border);
			if (!open)
			{
				// the slot the gold uses
				gold_price::draw_currency(target, ctx, box.x + small_gap,
				                          box.y + (box.height - label.get_line_height()) / 2, ctx.content.gold_item_id(),
				                          {}, ui_colors::gold_label);
			}
		}
		// the gold: the field, and what the bag holds under it (red when the letter asks for more)
		label.draw_text_shadowed(target, lang::get(id_gold), m_gold_label.x, m_gold_label.y, ui_colors::gold_label,
		                         ui_colors::text_shadow);
		m_gold->render(target);
		const std::int64_t held = m_have_gold;
		const rect& gold_field = m_gold->bounds();
		label.draw_text(target, m_have_text, gold_field.x + gold_field.width - m_have_width,
		                gold_field.y + gold_field.height + small_gap,
		                typed_gold() + postage() > held ? ui_colors::requirement_unmet : ui_colors::bubble_time);

		// the postage and the total on the buttons' row
		int x = m_postage_line.x;
		const int y = m_postage_line.y;
		if (sends_as_gm())
		{
			label.draw_text(target, lang::get(id_gm_free), x, y, ui_colors::bubble_time);
		}
		else
		{
			const std::string_view postage_label = lang::get(id_postage);
			label.draw_text_shadowed(target, postage_label, x, y, ui_colors::gold_label, ui_colors::text_shadow);
			x += label.measure_text(postage_label) + small_gap;
			const int postage_gold = static_cast<int>(postage());
			gold_price::draw(target, ctx, x, y, postage_gold, postage() <= held);
			x += gold_price::width(ctx, postage_gold) + 2 * label_gap;
		}
		if (typed_gold() > 0)
		{
			const std::string_view total_label = lang::get(id_total);
			label.draw_text_shadowed(target, total_label, x, y, ui_colors::gold_label, ui_colors::text_shadow);
			x += label.measure_text(total_label) + small_gap;
			const std::int64_t total = typed_gold() + postage();
			gold_price::draw(target, ctx, x, y, static_cast<int>(total), total <= held);
		}

		render_answer(target, ctx, m_write_answer);
		const bool sending = m_book.sending();
		const bool can_send = !sending && m_recipient_ready && viewer_may_send();
		const bool can_clear = !sending && (!m_to->get_value().empty() || !m_subject->get_value().empty() || !m_body->empty() ||
		                                    !m_gold->get_value().empty() || !m_write_slots.empty());
		draw_button(target, ctx, m_clear, lang::get(id_clear), write_button_frame, m_clear_hover, can_clear,
		            kit_button_role::secondary);
		draw_button(target, ctx, m_send, sending ? lang::get(id_sending) : lang::get(id_send), write_button_frame,
		            m_send_hover, can_send, kit_button_role::primary);
	}

	void mailbox_dialog::render_answer(renderer& target, screen_context& ctx, const rect& line)
	{
		if (m_answer_left <= 0.0 || m_answer_text.empty())
		{
			return;
		}
		// the answer carries a player's name, so it is plain text; one line, clipped
		if (m_answer_laid_text != m_answer_text || m_answer_width != line.width)
		{
			m_answer_laid_text = m_answer_text;
			m_answer_width = line.width;
			m_answer_laid = rich_text::layout(rich_text::parse(m_answer_text, {}, rich_text::no_syntax),
			                                  rich_text::faces{ctx.dialog_font_label}, std::numeric_limits<int>::max() / 2);
		}
		target.push_clip(line);
		rich_text::draw(target, m_answer_laid, rich_text::faces{ctx.dialog_font_label}, line.x, line.width,
		                static_cast<float>(line.y), rich_text::align::left,
		                m_answer_refused ? ui_colors::dialog_bad : ui_colors::dialog_good, rich_text::no_shadow, 1.0);
		target.pop_clip();
	}

	void mailbox_dialog::render_drag_cue(renderer& target, screen_context& ctx, const rect& area)
	{
		m_drag_over = item_drag_active() && cursor_over_panel(ctx);
		if (!m_drag_over || active_page() == page_write)
		{
			return; // on Write the open slots light instead
		}
		// over the inbox: a veil and one line saying where the item will go
		target.fill_rect(area, drop_veil);
		const rich_text::faces faces{ctx.dialog_font_bold};
		const rich_text::block laid = rich_text::make(lang::get(id_drop_cue), {}, faces, area.width - 2 * pad);
		rich_text::draw(target, laid, faces, area.x + pad, area.width - 2 * pad,
		                static_cast<float>(area.y + (area.height - laid.height) / 2), rich_text::align::centre,
		                ui_colors::gold_title, ui_colors::text_shadow, 1.0);
	}

	void mailbox_dialog::render_page_overlay(renderer& target, int page, screen_context& /*ctx*/)
	{
		if (page == page_write && m_body)
		{
			m_body->render_overlay(target, m_picker_metrics);
		}
	}

	bool mailbox_dialog::page_has_open_dropdown(int page) const
	{
		return page == page_write && m_body && m_body->picker_open();
	}

	void mailbox_dialog::render_cursor_overlay(renderer& target, screen_context& ctx)
	{
		const std::vector<slot_view>* slots = nullptr;
		if (m_hover == hover_kind::letter_slot && active_page() == page_inbox)
		{
			slots = &m_letter_slots;
		}
		else if (m_hover == hover_kind::write_slot && active_page() == page_write)
		{
			slots = &m_write_slots;
		}
		if (slots != nullptr && m_hover_slot >= 0 && m_hover_slot < static_cast<int>(slots->size()))
		{
			inventory_panel::render_item_tooltip(target, ctx, (*slots)[static_cast<std::size_t>(m_hover_slot)].item);
			return;
		}
		if (m_hover == hover_kind::refresh)
		{
			draw_hint_tooltip(target, ctx.dialog_font_regular, lang::get(id_refresh_hint), ctx.mouse_x, ctx.mouse_y,
			                  ctx.target.ui_width(), dialog_view_height);
		}
		const bool blocked_reply = m_hover == hover_kind::reply_blocked && active_page() == page_inbox;
		const bool blocked_send = m_hover == hover_kind::send_blocked && active_page() == page_write;
		if (blocked_reply || blocked_send)
		{
			draw_hint_tooltip(target, ctx.dialog_font_regular, lang::get(id_traveler_hint), ctx.mouse_x, ctx.mouse_y,
			                  ctx.target.ui_width(), dialog_view_height);
		}
	}

	//========================================================================
	// the inbox's actions
	//========================================================================

	bool mailbox_dialog::has_reply_address(const mail_inbox_entry& letter)
	{
		return letter.sender_kind != mail_sender_kind::system && !letter.sender_name.empty();
	}

	bool mailbox_dialog::can_reply(const mail_inbox_entry& letter) const
	{
		return has_reply_address(letter) && m_book.viewer_may_write();
	}

	bool mailbox_dialog::viewer_may_send() const
	{
		return !m_book.viewer_traveler() || sends_as_gm();
	}

	void mailbox_dialog::reply()
	{
		const mail_inbox_entry* listed = m_book.find(m_selected_letter);
		if (listed == nullptr || !can_reply(*listed))
		{
			return;
		}
		m_to->set_value(listed->sender_name);
		// "Re: <subject>", once: a reply to a reply keeps one prefix; cut to the subject's caps
		const std::string_view prefix = reply_prefix;
		std::string subject = listed->subject;
		const bool prefixed = subject.size() >= prefix.size() - 1 &&
		                      hb::shared::ascii::iequals(std::string_view(subject).substr(0, prefix.size() - 1),
		                                                prefix.substr(0, prefix.size() - 1));
		if (!prefixed)
		{
			subject = std::string(prefix) + subject;
		}
		while (!subject.empty() &&
		       (subject.size() > net::mail_subject_wire_size ||
		        rich_text::visible_length(subject, rich_text::typed_syntax) > net::mail_subject_visible_size))
		{
			subject.pop_back();
		}
		m_subject->set_value(subject);
		m_as_gm.set_value(m_book.viewer_traveler()); // a traveler here is a GM in GM mode: it answers as the GM
		select_tab(page_write);
		m_last_page = page_write;
		set_focus(focus::body); // the body is what is left to write
		store_draft();
	}

	void mailbox_dialog::delete_selected(screen_context& /*ctx*/)
	{
		const mail_inbox_entry* listed = m_book.find(m_selected_letter);
		if (listed == nullptr)
		{
			return;
		}
		const std::uint64_t letter_id = listed->letter_id;
		if (listed->attachment_count == 0)
		{
			m_book.request_delete(letter_id, false, {});
			return;
		}
		// a letter that still carries something either goes back to its sender (after a confirm) or keeps it
		const bool returnable = listed->sender_kind == mail_sender_kind::player &&
		                        (listed->flags & net::mail_flag_returned) == 0 && !listed->sender_name.empty();
		if (!returnable)
		{
			show_note(std::string(lang::get(id_keep_first)), true);
			return;
		}
		const std::string sender = listed->sender_name;
		auto confirm = std::make_unique<yes_no_dialog>(
			yes_no_spec{dialog_id::mail_delete_confirm, id_delete_title, id_delete_yes, id_delete_no, {}},
			// the book outlives this window, so the answer still lands if the mailbox closed meanwhile
			[book = &m_book, letter_id, sender](bool confirmed, bool /*dont_ask*/)
			{
				if (confirmed)
				{
					book->request_delete(letter_id, true, sender);
				}
			});
		confirm->set_message(lang::localized(id_delete_message), {sender});
		spawn(std::move(confirm));
	}

	void mailbox_dialog::take(std::vector<std::uint64_t> guids)
	{
		if (guids.empty() || m_selected_letter == 0)
		{
			return;
		}
		m_take_letter = m_selected_letter;
		m_take_queue = std::move(guids);
		m_book.request_take(m_take_letter, m_take_queue.front());
	}

	void mailbox_dialog::advance_takes(const mail_book::answer& said)
	{
		if (m_take_queue.empty() || said.letter_id != m_take_letter)
		{
			return;
		}
		m_take_queue.erase(m_take_queue.begin());
		if (said.reason != mail_reason::ok)
		{
			m_take_queue.clear(); // a full bag or a gone letter stops the rest; the answer says why
			return;
		}
		if (!m_take_queue.empty())
		{
			m_book.request_take(m_take_letter, m_take_queue.front());
		}
	}

	bool mailbox_dialog::handle_inbox(const event& incoming, screen_context& ctx)
	{
		if (m_panes.handle_event(incoming))
		{
			return true;
		}
		if (m_body_scroll.handle_event(incoming))
		{
			return true;
		}
		bool activated = false;
		const bool refresh_consumed = m_refresh.handle_event(incoming, activated);
		if (activated)
		{
			ctx.audio.play_ui_click();
			m_book.request_inbox();
			return true;
		}
		if (refresh_consumed)
		{
			return true;
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_rows.track_hover(incoming);
			m_take_all_hover = m_take_all.contains(incoming.x, incoming.y);
			m_reply_hover = m_reply.contains(incoming.x, incoming.y);
			m_delete_hover = m_delete.contains(incoming.x, incoming.y);
			m_hover = hover_kind::none;
			m_hover_slot = no_item;
			if (m_refresh.bounds().contains(incoming.x, incoming.y))
			{
				m_hover = hover_kind::refresh;
			}
			const mail_inbox_entry* shown = m_book.find(m_selected_letter);
			if (m_reply_hover && shown != nullptr && has_reply_address(*shown) && !can_reply(*shown))
			{
				m_hover = hover_kind::reply_blocked;
			}
			for (std::size_t index = 0; index < m_letter_slots.size(); ++index)
			{
				if (m_letter_slots[index].box.contains(incoming.x, incoming.y))
				{
					m_hover = hover_kind::letter_slot;
					m_hover_slot = static_cast<int>(index);
				}
			}
			return false;
		}
		if (!left_press(incoming))
		{
			return false;
		}
		if (const int pressed = m_rows.pressed_item(incoming);
		    pressed >= 0 && pressed < static_cast<int>(m_row_text.size()))
		{
			ctx.audio.play_ui_click();
			m_rows.set_selected(pressed);
			select_letter(m_row_text[static_cast<std::size_t>(pressed)].letter_id);
			return true;
		}
		const mail_inbox_entry* listed = m_book.find(m_selected_letter);
		if (listed == nullptr)
		{
			return false;
		}
		for (const slot_view& slot : m_letter_slots)
		{
			if (slot.box.contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				if (m_take_queue.empty())
				{
					take({slot.gold ? net::mail_take_gold : slot.item.guid});
				}
				return true;
			}
		}
		if (!m_letter_slots.empty() && m_take_all.contains(incoming.x, incoming.y) && m_take_queue.empty())
		{
			ctx.audio.play_ui_click();
			std::vector<std::uint64_t> all;
			for (const slot_view& slot : m_letter_slots)
			{
				all.push_back(slot.gold ? net::mail_take_gold : slot.item.guid);
			}
			take(std::move(all));
			return true;
		}
		if (m_reply.contains(incoming.x, incoming.y) && has_reply_address(*listed))
		{
			if (can_reply(*listed))
			{
				ctx.audio.play_ui_click();
				reply();
			}
			return true;
		}
		if (m_delete.contains(incoming.x, incoming.y))
		{
			ctx.audio.play_ui_click();
			delete_selected(ctx);
			return true;
		}
		return false;
	}

	//========================================================================
	// the Write tab's actions
	//========================================================================

	std::int64_t mailbox_dialog::typed_gold() const
	{
		if (!m_gold || m_gold->get_value().empty())
		{
			return 0;
		}
		std::int64_t value = 0;
		for (const char digit : m_gold->get_value())
		{
			value = value * 10 + (digit - '0'); // digits only, at most gold_digits of them
		}
		return value;
	}

	bool mailbox_dialog::sends_as_gm() const
	{
		return m_book.viewer_gm_mode() && m_as_gm.value();
	}

	std::int64_t mailbox_dialog::postage() const
	{
		return sends_as_gm() ? 0 : net::mail_postage_gold; // GM mail costs nothing
	}

	std::size_t mailbox_dialog::attachment_count() const
	{
		return m_write_slots.size() + (typed_gold() > 0 ? 1 : 0);
	}

	void mailbox_dialog::set_focus(focus target)
	{
		m_focus = target;
		m_to->set_active(target == focus::to);
		m_subject->set_active(target == focus::subject);
		m_body->set_active(target == focus::body);
		m_gold->set_active(target == focus::gold);
	}

	void mailbox_dialog::cycle_focus(bool backward)
	{
		static constexpr std::array<focus, 4> order{focus::to, focus::subject, focus::body, focus::gold};
		const auto found = std::ranges::find(order, m_focus);
		std::ptrdiff_t index = found == order.end() ? -1 : found - order.begin();
		const auto count = static_cast<std::ptrdiff_t>(order.size());
		index = backward ? (index <= 0 ? count - 1 : index - 1) : (index + 1) % count;
		set_focus(order[static_cast<std::size_t>(index)]);
	}

	void mailbox_dialog::send(screen_context& ctx)
	{
		const std::string recipient = trimmed(m_to->get_value());
		if (m_book.sending() || recipient.empty() || !viewer_may_send())
		{
			return;
		}
		ctx.audio.play_ui_click();
		m_to->set_value(recipient);
		store_draft();
		set_focus(focus::none); // the letter is locked until the answer: the server replies once it is stored
		m_book.request_send();
	}

	void mailbox_dialog::clear_draft()
	{
		m_book.draft().clear();
		load_draft();
		set_focus(focus::none);
	}

	bool mailbox_dialog::handle_write_keys(const event& incoming, screen_context& ctx)
	{
		if (m_focus == focus::none)
		{
			return false; // no field holds the keyboard: the world's hotkeys work
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::tab &&
		    !(m_focus == focus::body && m_body->picker_open()))
		{
			cycle_focus(incoming.shift);
			return true;
		}
		if (m_focus == focus::body)
		{
			m_body->handle_event(incoming);
			return true;
		}
		text_box* field = m_focus == focus::to ? m_to.get() : m_focus == focus::subject ? m_subject.get() : m_gold.get();
		if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
		{
			// Enter moves on: To -> Subject -> the body; in the gold field it sends
			if (m_focus == focus::gold)
			{
				send(ctx);
			}
			else
			{
				set_focus(m_focus == focus::to ? focus::subject : focus::body);
			}
			return true;
		}
		field->handle_event(incoming);
		if (m_focus == focus::gold && typed_gold() > m_book.viewer_gold())
		{
			// never more than the bag holds: the field settles on all of it
			m_gold->set_value(std::to_string(m_book.viewer_gold()));
		}
		return true;
	}

	bool mailbox_dialog::locked_input(const event& incoming) const
	{
		if (!m_book.sending())
		{
			return false;
		}
		if (incoming.type == event_type::key_down || incoming.type == event_type::text_input)
		{
			return m_focus != focus::none; // unfocused, the world's hotkeys still work
		}
		if (incoming.type != event_type::mouse_button_down)
		{
			return false; // hover and the body's scroll still work
		}
		// a press that would edit: a field, a slot, the GM toggle or Clear
		const bool on_slot = std::ranges::any_of(m_write_slots, [&incoming](const slot_view& slot)
		                                         { return slot.box.contains(incoming.x, incoming.y); });
		return on_slot || m_to->contains(incoming.x, incoming.y) || m_subject->contains(incoming.x, incoming.y) ||
		       m_gold->contains(incoming.x, incoming.y) || m_body->field_bounds().contains(incoming.x, incoming.y) ||
		       m_as_gm.bounds().contains(incoming.x, incoming.y) || m_clear.contains(incoming.x, incoming.y);
	}

	bool mailbox_dialog::handle_write(const event& incoming, screen_context& ctx)
	{
		if (locked_input(incoming))
		{
			return true;
		}
		if (incoming.type == event_type::key_down || incoming.type == event_type::text_input)
		{
			return handle_write_keys(incoming, ctx);
		}
		// the body first: its emoji list, its scrollbar and its own focus on a press
		const bool body_had_focus = m_body->is_active();
		if (m_body->handle_event(incoming))
		{
			if (left_press(incoming) && !body_had_focus)
			{
				set_focus(focus::body);
			}
			return true;
		}
		if (m_book.viewer_gm_mode())
		{
			bool changed = false;
			if (m_as_gm.handle_event(incoming, changed))
			{
				if (changed)
				{
					ctx.audio.play_ui_click();
				}
				return true;
			}
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_send_hover = m_send.contains(incoming.x, incoming.y);
			m_clear_hover = m_clear.contains(incoming.x, incoming.y);
			m_hover = m_send_hover && !viewer_may_send() ? hover_kind::send_blocked : hover_kind::none;
			m_hover_slot = no_item;
			for (std::size_t index = 0; index < m_write_slots.size(); ++index)
			{
				if (m_write_slots[index].box.contains(incoming.x, incoming.y))
				{
					m_hover = hover_kind::write_slot;
					m_hover_slot = static_cast<int>(index);
				}
			}
			m_to->handle_event(incoming); // a drag selection in an active field
			m_subject->handle_event(incoming);
			m_gold->handle_event(incoming);
			return false;
		}
		if (incoming.type == event_type::mouse_button_up)
		{
			m_to->handle_event(incoming);
			m_subject->handle_event(incoming);
			m_gold->handle_event(incoming);
			return false;
		}
		const bool press = incoming.type == event_type::mouse_button_down;
		if (!press)
		{
			return false;
		}
		// a filled slot: a click (either button) takes the item back off the letter
		for (std::size_t index = 0; index < m_write_slots.size(); ++index)
		{
			if (m_write_slots[index].box.contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				std::vector<std::uint64_t>& guids = m_book.draft().item_guids;
				std::erase(guids, m_write_slots[index].item.guid);
				sync_write_slots();
				m_hover = hover_kind::none;
				return true;
			}
		}
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		const std::array<std::pair<text_box*, focus>, 3> fields{
			{{m_to.get(), focus::to}, {m_subject.get(), focus::subject}, {m_gold.get(), focus::gold}}};
		for (const auto& [field, which] : fields)
		{
			if (field->contains(incoming.x, incoming.y))
			{
				set_focus(which);
				field->begin_mouse_selection(incoming.x);
				return true;
			}
		}
		if (m_send.contains(incoming.x, incoming.y))
		{
			send(ctx);
			return true;
		}
		if (m_clear.contains(incoming.x, incoming.y))
		{
			ctx.audio.play_ui_click();
			clear_draft();
			return true;
		}
		set_focus(focus::none); // a press on nothing lets go of the keyboard
		return false;
	}

	//========================================================================
	// events, drops and the clock
	//========================================================================

	bool mailbox_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		if (!m_built)
		{
			return false;
		}
		return page == page_write ? handle_write(incoming, ctx) : handle_inbox(incoming, ctx);
	}

	bool mailbox_dialog::can_accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/) const
	{
		return payload.source_kind == drag_source_kind::bag_slot && m_built;
	}

	bool mailbox_dialog::accept_drop(const drag_payload& payload, int /*local_x*/, int /*local_y*/,
	                                 screen_context& ctx)
	{
		const panel_item* item = m_book.bag_item(payload.guid);
		if (item == nullptr)
		{
			return true; // it left the bag meanwhile: nothing to attach
		}
		select_tab(page_write); // a drop always lands on the letter being written
		m_last_page = page_write;
		if (m_book.sending())
		{
			return true; // the letter is locked until the server answers its send
		}
		const std::uint32_t gold_item_id = ctx.content.gold_item_id();
		if (gold_item_id != 0 && item->item_id == static_cast<int>(gold_item_id))
		{
			// gold is the gold field, not a slot: the whole dragged stack, at most what the bag holds
			if (attachment_count() >= net::max_mail_attachments && typed_gold() == 0)
			{
				show_note(std::string(lang::get(id_full)), true);
				return true;
			}
			m_gold->set_value(std::to_string(std::min<std::int64_t>(item->quantity, m_book.viewer_gold())));
			show_note(std::string(lang::get(id_gold_attached)), false);
			store_draft();
			return true;
		}
		// soulbound never travels (the server says so too, but there is no point in trying)
		const bool soulbound = item->is_soulbound ||
		                       item->bind_type == static_cast<int>(hb::shared::game::item_bind::soulbound_on_pickup);
		if (soulbound)
		{
			show_note(std::string(lang::get(id_soulbound)), true);
			return true;
		}
		std::vector<std::uint64_t>& guids = m_book.draft().item_guids;
		if (std::ranges::find(guids, payload.guid) != guids.end())
		{
			show_note(std::string(lang::get(id_already)), true);
			return true;
		}
		if (attachment_count() >= net::max_mail_attachments)
		{
			show_note(std::string(lang::get(id_full)), true);
			return true;
		}
		guids.push_back(payload.guid);
		sync_write_slots();
		return true;
	}

	void mailbox_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		if (!m_built)
		{
			return;
		}
		m_panes.update(step_seconds);
		m_body_scroll.update(step_seconds);
		m_to->update(step_seconds);
		m_subject->update(step_seconds);
		m_gold->update(step_seconds);
		m_body->update(step_seconds);

		// a tab switched away from Write lets go of the keyboard
		const int page = active_page();
		if (page != m_last_page)
		{
			m_last_page = page;
			if (page != page_write)
			{
				set_focus(focus::none);
			}
		}
		const std::int64_t minute = now_seconds() / seconds_per_minute;
		if (minute != m_clock_minute)
		{
			m_clock_minute = minute;
			m_rows_revision = never_built;
			m_letter_revision = never_built;
		}
		if (m_book.unread() != m_badge_shown)
		{
			m_badge_shown = m_book.unread();
			set_tab_badge(page_inbox, m_badge_shown);
		}

		// the bag moved: an attachment that left it leaves the letter
		const std::size_t before = m_book.draft().item_guids.size();
		m_book.prune_draft();
		if (m_book.draft().item_guids.size() != before || m_write_slots.size() != before)
		{
			sync_write_slots();
		}
		store_draft();

		// a fresh answer to show (and a send or a take chain to move on)
		const mail_book::answer& said = m_book.last_answer();
		if (said.serial != m_answer_serial)
		{
			m_answer_serial = said.serial;
			if (said.operation == mail_operation::take)
			{
				advance_takes(said);
			}
			std::string text = m_book.answer_text(said);
			if (!text.empty())
			{
				show_note(std::move(text), said.reason != mail_reason::ok);
			}
		}
		// a take the server never answered (forgotten by a fresh inbox, e.g. Refresh) lets the slots take again
		if (!m_take_queue.empty() && !m_book.take_in_flight())
		{
			m_take_queue.clear();
		}
		m_answer_left = std::max(0.0, m_answer_left - step_seconds);
	}

	void mailbox_dialog::clear_hover()
	{
		m_rows.clear_hover();
		m_hover = hover_kind::none;
		m_hover_slot = no_item;
		m_take_all_hover = false;
		m_reply_hover = false;
		m_delete_hover = false;
		m_send_hover = false;
		m_clear_hover = false;
	}

	//========================================================================
	// the agent bridge
	//========================================================================

#ifdef DEF_CLAUDE_TESTING
	void mailbox_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& /*ctx*/)
	{
		if (!m_built)
		{
			return;
		}
		const auto add_slot = [&out](std::string id, const slot_view& slot)
		{
			add_widget_value(out, std::move(id), widget_kind::slot, slot.item.name, slot.box,
			                 slot.gold ? std::string("gold") : std::to_string(slot.item.guid));
			out.back().item_id = slot.item.item_id;
			out.back().quantity = slot.item.quantity;
		};
		if (active_page() == page_write)
		{
			add_widget_value(out, "write.to", widget_kind::text_field, lang::get(id_to), m_to->bounds(), m_to->get_value());
			add_widget_value(out, "write.subject", widget_kind::text_field, lang::get(id_subject), m_subject->bounds(),
			                 m_subject->get_value());
			add_widget_value(out, "write.body", widget_kind::text_field, m_body->counter_text(), m_body->field_bounds(),
			                 m_body->get_value());
			add_widget_value(out, "write.gold", widget_kind::text_field, lang::get(id_gold), m_gold->bounds(),
			                 m_gold->get_value());
			for (std::size_t index = 0; index < m_write_slot_boxes.size(); ++index)
			{
				if (index < m_write_slots.size())
				{
					add_slot(std::format("write.slot{}", index), m_write_slots[index]);
				}
				else
				{
					add_widget_value(out, std::format("write.slot{}", index), widget_kind::slot, {},
					                 m_write_slot_boxes[index], "empty");
				}
				out.back().slot = static_cast<int>(index);
			}
			if (m_book.viewer_gm_mode())
			{
				add_widget_value(out, "write.as_gm", widget_kind::checkbox, lang::get(id_as_gm), m_as_gm.bounds(),
				                 std::string(checkbox_value(m_as_gm.value())));
			}
			add_widget_value(out, "write.postage", widget_kind::list_item, lang::get(id_postage), m_postage_line,
			                 std::format("postage={} gold={} total={} held={}", postage(), typed_gold(),
			                             postage() + typed_gold(), m_book.viewer_gold()));
			add_widget(out, "write.clear", widget_kind::button, lang::get(id_clear), m_clear);
			add_widget(out, "write.send", widget_kind::button, lang::get(id_send), m_send,
			           !m_book.sending() && !trimmed(m_to->get_value()).empty() && viewer_may_send());
			m_body->agent_picker_widgets(out, "write.body.emoji.");
		}
		else
		{
			for (int item = 0; item < m_rows.item_count(); ++item)
			{
				const row_text& row = m_row_text[static_cast<std::size_t>(item)];
				const mail_inbox_entry* listed = m_book.find(row.letter_id);
				const std::string subject = listed != nullptr ? listed->subject : std::string{};
				add_widget_value(out, std::format("inbox.row{}", item), widget_kind::list_item, row.sender,
				                 m_rows.item_rect(item),
				                 std::format("id={} {}{} when={} subject={}{}", row.letter_id,
				                             row.unread ? "unread" : "read", row.attachments ? " attachments" : "",
				                             row.when, subject, m_rows.selected() == item ? " selected" : ""));
				out.back().visible = m_rows.item_visible(item);
			}
			add_widget_value(out, "inbox.count", widget_kind::list_item, m_list_count, m_list_footer,
			                 std::format("shown={} total={} unread={}", m_book.letters().size(), m_book.total_count(),
			                             m_book.unread()));
			add_widget(out, "inbox.refresh", widget_kind::button, lang::get(id_refresh_hint), m_refresh.bounds());
			if (const mail_inbox_entry* listed = m_book.find(m_selected_letter))
			{
				const mail_book::letter_view* letter = m_book.letter(m_selected_letter);
				add_widget_value(out, "letter.body", widget_kind::list_item, m_letter_sender, m_body_view,
				                 letter != nullptr ? letter->body : std::string("opening"));
				for (std::size_t index = 0; index < m_letter_slots.size(); ++index)
				{
					add_slot(std::format("letter.slot{}", index), m_letter_slots[index]);
					out.back().slot = static_cast<int>(index);
				}
				if (!m_letter_slots.empty())
				{
					add_widget(out, "letter.take_all", widget_kind::button, lang::get(id_take_all), m_take_all,
					           m_take_queue.empty());
				}
				if (has_reply_address(*listed))
				{
					add_widget(out, "letter.reply", widget_kind::button, lang::get(id_reply), m_reply, can_reply(*listed));
				}
				add_widget(out, "letter.delete", widget_kind::button, lang::get(id_delete), m_delete);
			}
		}
		if (m_answer_left > 0.0 && !m_answer_text.empty())
		{
			add_widget_value(out, "answer", widget_kind::list_item, m_answer_text,
			                 active_page() == page_write ? m_write_answer : m_inbox_answer,
			                 m_answer_refused ? "refused" : "ok");
		}
	}
#endif

} // namespace hb::client
