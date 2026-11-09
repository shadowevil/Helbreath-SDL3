#include "mail_book.h"

#include "lang.h"

#include <algorithm>
#include <utility>

namespace hb::client
{

	void mail_draft::clear()
	{
		recipient.clear();
		subject.clear();
		body.clear();
		gold = 0;
		item_row_ids.clear();
		as_gm = false;
		++revision;
	}

	void mail_book::set_inbox(std::uint16_t total_count, std::vector<mail_inbox_entry> letters)
	{
		m_total_count = total_count;
		m_letters = std::move(letters);
		m_inbox_received = true;
		// the server sends the inbox after a take's answer and its letter: anything still queued went unanswered
		m_pending_takes.clear();
		if (m_held_take)
		{
			release_held_take(nullptr);
		}
		// a letter taken, deleted or returned meanwhile is no longer open
		if (m_letter && find(m_letter->letter_id) == nullptr)
		{
			m_letter.reset();
		}
		++m_revision;
	}

	void mail_book::set_letter(letter_view letter)
	{
		const bool answers_take = m_held_take && m_held_take->letter_id == letter.letter_id;
		m_letter = std::move(letter);
		if (answers_take)
		{
			release_held_take(&*m_letter);
		}
		// opening marks it read: the list follows at once, the server's next inbox confirms it
		for (mail_inbox_entry& listed : m_letters)
		{
			if (listed.letter_id == m_letter->letter_id)
			{
				listed.flags |= hb::shared::net::mail_flag_read;
				listed.gold = m_letter->gold;
				listed.attachment_count =
					static_cast<std::uint8_t>(m_letter->items.size() + (m_letter->gold > 0 ? 1 : 0));
			}
		}
		++m_revision;
	}

	bool mail_book::set_unread(int count)
	{
		const bool rose = count > m_unread;
		m_unread = std::max(0, count);
		return rose;
	}

	void mail_book::set_answer(mail_operation operation, mail_reason reason, std::uint64_t letter_id,
	                           std::string recipient)
	{
		if (m_held_take)
		{
			release_held_take(nullptr); // its letter never came between: it reads as a whole take
		}
		answer said;
		said.operation = operation;
		said.reason = reason;
		said.letter_id = letter_id;
		said.recipient = std::move(recipient);
		if (operation == mail_operation::take)
		{
			const auto same_letter = [letter_id](const pending_take& queued) { return queued.letter_id == letter_id; };
			const auto newest = std::ranges::find_if(m_pending_takes.rbegin(), m_pending_takes.rend(), same_letter);
			if (newest != m_pending_takes.rend())
			{
				const pending_take took = *newest;
				// the answered entry and every older one for the same letter go; other letters' entries stay
				const auto last = newest.base();
				const auto kept = std::remove_if(m_pending_takes.begin(), last, same_letter);
				m_pending_takes.erase(kept, last);
				if (reason == mail_reason::ok)
				{
					m_held_take = std::move(said);
					m_held_row_id = took.item_row_id;
					return;
				}
			}
		}
		publish(std::move(said));
	}

	void mail_book::release_held_take(const letter_view* resent)
	{
		answer said = std::move(*m_held_take);
		m_held_take.reset();
		if (resent != nullptr)
		{
			const bool gold = m_held_row_id == hb::shared::net::mail_take_gold;
			said.partial = gold ? resent->gold > 0
			                    : std::ranges::any_of(resent->items, [this](const panel_item& item)
			                                          { return item.row_id == m_held_row_id; });
		}
		publish(std::move(said));
	}

	void mail_book::publish(answer said)
	{
		const mail_operation operation = said.operation;
		const mail_reason reason = said.reason;
		said.serial = m_answer.serial + 1;
		m_answer = std::move(said);
		if (operation == mail_operation::send)
		{
			m_sending = false;
			if (reason == mail_reason::ok)
			{
				m_draft.clear(); // stored by the server: the next letter starts blank
			}
		}
	}

	void mail_book::forget_takes()
	{
		m_pending_takes.clear();
		m_held_take.reset(); // an answer from before the entry is old news: it is not shown
	}

	void mail_book::prune_draft()
	{
		const auto gone = [this](std::uint64_t row_id) { return bag_item(row_id) == nullptr; };
		const auto before = m_draft.item_row_ids.size();
		std::erase_if(m_draft.item_row_ids, gone);
		if (m_draft.item_row_ids.size() != before)
		{
			++m_draft.revision;
		}
	}

	const mail_inbox_entry* mail_book::find(std::uint64_t letter_id) const
	{
		const auto found = std::ranges::find(m_letters, letter_id, &mail_inbox_entry::letter_id);
		return found == m_letters.end() ? nullptr : &*found;
	}

	const mail_book::letter_view* mail_book::letter(std::uint64_t letter_id) const
	{
		return m_letter && m_letter->letter_id == letter_id ? &*m_letter : nullptr;
	}

	std::string mail_book::answer_text(const answer& said) const
	{
		std::string_view id = id_unknown;
		std::string_view name = said.recipient;
		if (said.reason == mail_reason::ok)
		{
			switch (said.operation)
			{
			case mail_operation::send:
				id = id_sent;
				break;
			case mail_operation::take:
				id = said.partial ? id_taken_part : id_taken;
				break;
			case mail_operation::delete_letter:
			{
				const bool returned = m_pending_delete.returns && m_pending_delete.letter_id == said.letter_id;
				id = returned ? id_returned : id_deleted;
				name = m_pending_delete.sender;
				break;
			}
			case mail_operation::open:
			default:
				return {}; // the opened letter is the answer
			}
		}
		else if (static_cast<std::size_t>(said.reason) < reason_count)
		{
			id = id_reasons[static_cast<std::size_t>(said.reason)];
		}
		std::string text = lang::localized(id);
		lang::inject(text, "{0}", name); // a name is data, inserted as plain text
		return text;
	}

	void mail_book::request_inbox() const
	{
		if (m_on_inbox)
		{
			m_on_inbox();
		}
	}

	void mail_book::request_open(std::uint64_t letter_id) const
	{
		if (m_on_open)
		{
			m_on_open(letter_id);
		}
	}

	void mail_book::request_take(std::uint64_t letter_id, std::uint64_t item_row_id)
	{
		if (m_on_take && m_on_take(letter_id, item_row_id))
		{
			m_pending_takes.push_back(pending_take{letter_id, item_row_id});
		}
	}

	void mail_book::request_delete(std::uint64_t letter_id, bool returns, std::string sender)
	{
		m_pending_delete = pending_delete{letter_id, returns, std::move(sender)};
		if (m_on_delete)
		{
			m_on_delete(letter_id);
		}
	}

	void mail_book::request_send()
	{
		if (m_sending || !m_on_send)
		{
			return;
		}
		m_sending = m_on_send(m_draft);
	}

} // namespace hb::client
