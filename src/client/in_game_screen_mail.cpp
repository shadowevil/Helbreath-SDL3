#include "in_game_screen.h"

#include "content_cache.h"
#include "dialogs.h"
#include "mail_widget.h" // pulse_period_seconds

#include "shared/game/entity.h" // game::faction - a traveler sends no player mail
#include "shared/net/protocol.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The in-game screen's mail (HB-0605): the mailbox's requests out, the inbox, letters, answers and the unread count
// from the wire into the mail book the mailbox dialog reads, and the minimap envelope's breath clock. Members in
// in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace net = hb::shared::net;

	namespace
	{
		constexpr std::string_view id_arrived = "mail.notice.arrived";
	} // namespace

	void in_game_screen::wire_mail()
	{
		m_mail.m_on_inbox = [this]()
		{
			if (m_networked)
			{
				m_connection.queue(net::mail_inbox_request{}.serialize());
			}
		};
		m_mail.m_on_open = [this](std::uint64_t letter_id)
		{
			if (m_networked)
			{
				net::mail_open_request request;
				request.letter_id = letter_id;
				m_connection.queue(request.serialize());
			}
		};
		m_mail.m_on_take = [this](std::uint64_t letter_id, std::uint64_t item_row_id)
		{
			if (!m_networked)
			{
				return false;
			}
			net::mail_take_request request;
			request.letter_id = letter_id;
			request.item_row_id = item_row_id;
			m_connection.queue(request.serialize());
			return true;
		};
		m_mail.m_on_delete = [this](std::uint64_t letter_id)
		{
			if (m_networked)
			{
				net::mail_delete_request request;
				request.letter_id = letter_id;
				m_connection.queue(request.serialize());
			}
		};
		m_mail.m_on_send = [this](const mail_draft& draft)
		{
			if (!m_networked)
			{
				return false;
			}
			// the text and gold go RAW: the server checks every cap and answers with mail_result
			net::mail_send_request request;
			request.recipient_name = draft.recipient;
			request.subject = draft.subject;
			request.body = draft.body;
			request.gold = draft.gold;
			request.item_row_ids = draft.item_row_ids;
			request.as_gm = draft.as_gm && m_self_gm_mode ? 1 : 0;
			m_connection.queue(request.serialize());
			return true;
		};
		m_mail.m_viewer_gm_mode = [this]() { return m_self_gm_mode; };
		m_mail.m_viewer_gold = [this]() { return bag_gold(); };
		m_mail.m_viewer_traveler = [this]()
		{ return m_context.wearer_faction == static_cast<int>(game::faction::traveler); };
		m_mail.m_find_bag_item = [this](std::uint64_t row_id) -> const panel_item*
		{
			// a bag item only: a worn piece is taken off before it can be sent
			const auto found = std::ranges::find(m_owned_items, row_id, &panel_item::row_id);
			return found == m_owned_items.end() ? nullptr : &*found;
		};
		m_mail.m_gold_item = [this](std::int64_t amount) -> std::optional<panel_item>
		{
			const std::uint32_t gold_id = m_context.content.gold_item_id();
			const net::item_cache_row* def = gold_id != 0 ? m_context.content.item_of(static_cast<std::uint16_t>(gold_id))
			                                              : nullptr;
			if (def == nullptr)
			{
				return std::nullopt;
			}
			panel_item coin;
			coin.item_id = static_cast<int>(gold_id);
			apply_item_definition(coin, *def);
			coin.quantity = static_cast<int>(std::min<std::int64_t>(amount, std::numeric_limits<int>::max()));
			return coin;
		};
		m_mail.m_wearer_sex = [this]() { return static_cast<int>(m_player.look().sex); };
	}

	std::int64_t in_game_screen::bag_gold() const
	{
		const std::uint32_t gold_id = m_context.content.gold_item_id();
		std::int64_t gold = 0;
		for (const panel_item& owned : m_owned_items)
		{
			if (gold_id != 0 && owned.item_id == static_cast<int>(gold_id))
			{
				gold += owned.quantity;
			}
		}
		return gold;
	}

	panel_item in_game_screen::mail_item_from_wire(const net::inventory_item& owned) const
	{
		// the same per-instance state a bag row carries; the definition resolves from the items cache
		panel_item entry;
		entry.row_id = owned.id;
		entry.uiid = owned.uiid;
		entry.item_id = static_cast<int>(owned.item_id);
		entry.location = owned.location;
		entry.quantity = static_cast<int>(owned.quantity);
		entry.current_durability = static_cast<int>(owned.current_durability);
		entry.max_durability = static_cast<int>(owned.max_durability);
		entry.is_soulbound = owned.is_soulbound != 0;
		entry.color_id = owned.color_id;
		entry.apply_affix_block(owned.affix, owned.unit_value);
		if (const net::item_cache_row* def = m_context.content.item_of(static_cast<std::uint16_t>(owned.item_id)))
		{
			apply_item_definition(entry, *def);
		}
		return entry;
	}

	void in_game_screen::handle_mail_inbox(const net::mail_inbox& inbox)
	{
		m_mail.set_inbox(inbox.total_count, inbox.letters);
		feed_mail_answer(); // a take still held when the inbox replaces the list goes out as whole
	}

	void in_game_screen::handle_mail_letter(const net::mail_letter& letter)
	{
		mail_book::letter_view view;
		view.letter_id = letter.letter_id;
		view.body = letter.body;
		view.gold = letter.gold;
		view.items.reserve(letter.items.size());
		for (const net::inventory_item& owned : letter.items)
		{
			view.items.push_back(mail_item_from_wire(owned));
		}
		m_mail.set_letter(std::move(view));
		feed_mail_answer(); // a take's answer waits for this letter (whole or in part)
	}

	void in_game_screen::handle_mail_result(const net::mail_result& result)
	{
		m_mail.set_answer(result.operation, result.reason, result.letter_id, result.recipient_name);
		feed_mail_answer();
	}

	void in_game_screen::feed_mail_answer()
	{
		const mail_book::answer& said = m_mail.last_answer();
		if (said.serial == m_mail_answer_fed)
		{
			return; // nothing new (an ok take is held until its letter comes back)
		}
		m_mail_answer_fed = said.serial;
		// the mailbox shows the answer on its own line; with the window shut it goes to the status feed
		if (m_dialogs.is_open(dialog_id::mailbox))
		{
			return;
		}
		std::string text = m_mail.answer_text(said);
		if (!text.empty())
		{
			m_status_feed.push_plain(said.reason == net::mail_reason::ok ? status_kind::info : status_kind::warning,
			                         std::move(text));
		}
	}

	void in_game_screen::handle_mail_unread(const net::mail_unread& unread)
	{
		const bool was_empty = m_mail.unread() <= 0;
		const bool rose = m_mail.set_unread(unread.unread_count);
		if (was_empty && m_mail.unread() > 0)
		{
			m_mail_pulse_seconds = 0.0; // a new letter's envelope starts dim
		}
		// the count at world entry is not an arrival; a rise after it is
		if (rose && m_mail_unread_received)
		{
			m_status_feed.push(status_kind::info, id_arrived);
		}
		m_mail_unread_received = true;
	}

	void in_game_screen::update_mail_pulse(double step_seconds)
	{
		m_mail_pulse_seconds = std::fmod(m_mail_pulse_seconds + step_seconds, mail_widget::pulse_period_seconds);
	}

} // namespace hb::client
