#pragma once

#include "inventory_panel.h" // panel_item - a letter's attachments, drawn and tooltipped like bag items

#include "shared/net/protocol.h" // the mail wire types (HB-0605)

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// THE MAILBOX (HB-0605): the inbox as the server last sent it, the letter being read, the unread count the HUD icon
// shows, the last answer to a mail request, and the letter being written (kept while the mailbox is shut, so a walk
// away loses nothing). The mailbox dialog reads it; the world screen fills it from the wire and sends what the dialog
// asks for through the callbacks. Nothing here moves an item or gold: the server answers every request.
namespace hb::client
{

	using hb::shared::net::mail_inbox_entry;
	using hb::shared::net::mail_operation;
	using hb::shared::net::mail_reason;
	using hb::shared::net::mail_sender_kind;

	// The letter being written: the fields as typed, the gold and the bag items (by row_id) it will carry.
	struct mail_draft
	{
		std::string recipient;
		std::string subject;
		std::string body;
		std::int64_t gold = 0;
		std::vector<std::uint64_t> item_row_ids;
		bool as_gm = false;
		// moves with every change made outside the dialog (a reply, a clear after a send), so the open fields reload
		std::uint64_t revision = 0;

		void clear();
	};

	class mail_book
	{
	public:
		// One opened letter: its body and what it still carries.
		struct letter_view
		{
			std::uint64_t letter_id = 0;
			std::string body;
			std::int64_t gold = 0;
			std::vector<panel_item> items;
		};

		// The last answer to a send, take, delete or open, for the dialog's inline line.
		struct answer
		{
			mail_operation operation = mail_operation::send;
			mail_reason reason = mail_reason::ok;
			std::uint64_t letter_id = 0;
			std::string recipient;
			bool partial = false;     // an ok take that topped up a full stack: the rest stays in the letter
			std::uint64_t serial = 0; // moves with every answer, so the dialog sees a repeat of the same one
		};

		// The delete in flight: a letter with attachments goes back to its sender, and its ok line says so.
		struct pending_delete
		{
			std::uint64_t letter_id = 0;
			bool returns = false;
			std::string sender;
		};

		// --- from the wire ---
		void set_inbox(std::uint16_t total_count, std::vector<mail_inbox_entry> letters);
		void set_letter(letter_view letter);
		// true when the count rose (a letter arrived): the HUD icon flashes
		bool set_unread(int count);
		void set_answer(mail_operation operation, mail_reason reason, std::uint64_t letter_id, std::string recipient);
		// the bag moved: a draft attachment that left it is dropped
		void prune_draft();
		// world entry: no take in flight before it will be answered, and a held answer is dropped unshown
		void forget_takes();

		// --- what the dialog reads ---
		[[nodiscard]] const std::vector<mail_inbox_entry>& letters() const { return m_letters; }
		[[nodiscard]] int total_count() const { return m_total_count; }
		[[nodiscard]] bool inbox_received() const { return m_inbox_received; }
		[[nodiscard]] const mail_inbox_entry* find(std::uint64_t letter_id) const;
		// the opened letter, while it is still in the inbox
		[[nodiscard]] const letter_view* letter(std::uint64_t letter_id) const;
		[[nodiscard]] int unread() const { return m_unread; }
		[[nodiscard]] const answer& last_answer() const { return m_answer; }
		// The line an answer reads as, localized: one per reason, an ok per operation, a fallback for a reason newer
		// than this client; empty for an ok open (the letter itself is the answer).
		[[nodiscard]] std::string answer_text(const answer& said) const;
		// moves on any change the inbox or the letter shows
		[[nodiscard]] std::uint64_t revision() const { return m_revision; }
		[[nodiscard]] mail_draft& draft() { return m_draft; }
		[[nodiscard]] const mail_draft& draft() const { return m_draft; }

		// --- the viewer, read live ---
		[[nodiscard]] bool viewer_gm_mode() const { return m_viewer_gm_mode && m_viewer_gm_mode(); }
		[[nodiscard]] std::int64_t viewer_gold() const { return m_viewer_gold ? m_viewer_gold() : 0; }
		// a traveler sends no player mail; a GM in GM mode still sends GM mail
		[[nodiscard]] bool viewer_traveler() const { return m_viewer_traveler && m_viewer_traveler(); }
		[[nodiscard]] bool viewer_may_write() const { return !viewer_traveler() || viewer_gm_mode(); }
		[[nodiscard]] const panel_item* bag_item(std::uint64_t row_id) const
		{
			return m_find_bag_item ? m_find_bag_item(row_id) : nullptr;
		}
		// the gold item, `amount` of it, drawn and tooltipped like any attachment (nullopt while the cache lacks it)
		[[nodiscard]] std::optional<panel_item> gold_item(std::int64_t amount) const
		{
			return m_gold_item ? m_gold_item(amount) : std::nullopt;
		}
		[[nodiscard]] int wearer_sex() const { return m_wearer_sex ? m_wearer_sex() : 0; }

		// --- what the dialog asks for (the world screen sends them) ---
		void request_inbox() const;
		void request_open(std::uint64_t letter_id) const;
		void request_take(std::uint64_t letter_id, std::uint64_t item_row_id);
		// `returns`: the letter still carries attachments and goes back to `sender` (the dialog confirmed it)
		void request_delete(std::uint64_t letter_id, bool returns, std::string sender);
		// The draft as it stands. The server answers only once the letter is stored, so the draft stays whole and
		// sending() holds until that answer: an ok clears the draft, a refusal (try_again included) leaves it as typed.
		void request_send();
		[[nodiscard]] bool sending() const { return m_sending; }
		// a take is queued or its answer is held for the re-sent letter
		[[nodiscard]] bool take_in_flight() const { return !m_pending_takes.empty() || m_held_take.has_value(); }

		std::function<void()> m_on_inbox;
		std::function<void(std::uint64_t letter_id)> m_on_open;
		std::function<bool(std::uint64_t letter_id, std::uint64_t item_row_id)> m_on_take; // false = not sent
		std::function<void(std::uint64_t letter_id)> m_on_delete;
		std::function<bool(const mail_draft& draft)> m_on_send; // false = not sent (offline): nothing waits
		std::function<bool()> m_viewer_gm_mode;
		std::function<std::int64_t()> m_viewer_gold;
		std::function<bool()> m_viewer_traveler;
		std::function<const panel_item*(std::uint64_t row_id)> m_find_bag_item;
		std::function<std::optional<panel_item>(std::int64_t amount)> m_gold_item;
		std::function<int()> m_wearer_sex;

	private:
		// the reasons a mail_result carries, in mail_reason order (an ok reads per operation instead)
		static constexpr std::size_t reason_count = static_cast<std::size_t>(mail_reason::unique_held) + 1;
		static constexpr std::array<std::string_view, reason_count> id_reasons{
			"mail.result.ok",             "mail.result.not_at_mailbox", "mail.result.no_such_character",
			"mail.result.self",           "mail.result.other_faction",  "mail.result.traveler",
			"mail.result.cannot_receive", "mail.result.inbox_full",     "mail.result.too_many_attachments",
			"mail.result.item_bound",     "mail.result.item_missing",   "mail.result.not_enough_gold",
			"mail.result.text_too_long",  "mail.result.text_invalid",   "mail.result.letter_gone",
			"mail.result.bag_full",       "mail.result.take_attachments_first", "mail.result.not_gm",
			"mail.result.try_again",      "mail.result.stack_full",
			"mail.result.unique_held"};
		static constexpr std::string_view id_sent = "mail.result.sent";
		static constexpr std::string_view id_taken = "mail.result.taken";
		static constexpr std::string_view id_taken_part = "mail.result.taken_part";
		static constexpr std::string_view id_deleted = "mail.result.deleted";
		static constexpr std::string_view id_returned = "mail.result.returned";
		static constexpr std::string_view id_unknown = "mail.result.unknown";

		std::vector<mail_inbox_entry> m_letters;
		int m_total_count = 0;
		bool m_inbox_received = false;
		std::optional<letter_view> m_letter;
		int m_unread = 0;
		answer m_answer;
		mail_draft m_draft;
		pending_delete m_pending_delete;
		bool m_sending = false; // a send is in flight (kept here, so closing the mailbox cannot send twice)
		// The takes in flight, oldest first. An answer is paired by its letter id with the NEWEST entry for that letter
		// (the dialog sends one take at a time, so an older entry is a request the server dropped unanswered, and it
		// goes with it); a replaced inbox or a world entry forgets them all. An ok take's answer is HELD until the
		// letter the server re-sends right after it, which shows whether the attachment left whole or in part.
		struct pending_take
		{
			std::uint64_t letter_id = 0;
			std::uint64_t item_row_id = 0; // mail_take_gold for the gold
		};
		std::deque<pending_take> m_pending_takes;
		std::optional<answer> m_held_take;
		std::uint64_t m_held_row_id = 0;
		void publish(answer said); // the answer the dialog and the status feed see
		void release_held_take(const letter_view* resent);
		std::uint64_t m_revision = 0;
	};

} // namespace hb::client
