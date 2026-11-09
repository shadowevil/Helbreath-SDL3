#include "chat_item_links.h"

#include "content_cache.h"
#include "inventory_panel.h" // panel_item: an own copy
#include "item_text.h"
#include "lang.h"

#include "shared/game/chat_item_link.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <set>

namespace hb::client
{
	namespace game = hb::shared::game;

	namespace
	{
		// lang.json: the name a link wears until the server answers
		constexpr std::string_view id_placeholder = "chat.item_link.placeholder";

		// The links this book draws: the first max_chat_item_links distinct uiids (the server's own cap), each repeat
		// of one of those too. Anything past the cap stays literal text.
		std::vector<game::chat_item_link> drawn_links(std::string_view text)
		{
			std::vector<game::chat_item_link> found = game::find_chat_item_links(text);
			std::set<std::uint32_t> distinct;
			std::erase_if(found,
			              [&distinct](const game::chat_item_link& link)
			              {
				              if (distinct.size() >= game::max_chat_item_links && !distinct.contains(link.uiid))
				              {
					              return true;
				              }
				              distinct.insert(link.uiid);
				              return false;
			              });
			return found;
		}

		struct copy_parts
		{
			int item_id = 0;
			int affix_id = 0;
			std::uint16_t color_id = 0;
		};
	} // namespace

	void chat_link_book::update(double step_seconds)
	{
		m_clock += step_seconds;
		m_send_tokens = std::min(lookup_burst, m_send_tokens + step_seconds * lookup_per_second);
		m_hover_ticks = std::max(0, m_hover_ticks - 1);
		send_wanted(); // hover asks (a frame later) share the same gate
	}

	void chat_link_book::clear()
	{
		m_entries.clear();
		m_wanted.clear();
		m_hover_uiid = 0;
		m_hover_ticks = 0;
		m_send_tokens = lookup_burst;
		++m_revision;
	}

	void chat_link_book::receive(const lookup_result& answer)
	{
		const auto found = m_entries.find(answer.uiid);
		if (found == m_entries.end())
		{
			return; // nothing was asked (the book was cleared, or the link left): drop it
		}
		entry& held_entry = found->second;
		using status = hb::shared::net::chat_item_lookup_status;
		const phase before = held_entry.state;
		const lookup_result previous = held_entry.answer;
		switch (answer.status)
		{
		case status::ok:
			held_entry.answer = answer;
			held_entry.has_answer = true;
			held_entry.state = phase::ready;
			held_entry.next_ask_at = m_clock + ready_ttl_seconds;
			break;
		case status::gone:
			held_entry.has_answer = false;
			held_entry.state = phase::gone;
			held_entry.next_ask_at = m_clock + failed_ttl_seconds;
			break;
		case status::unavailable:
			held_entry.has_answer = false;
			held_entry.state = phase::unavailable;
			held_entry.next_ask_at = m_clock + failed_ttl_seconds;
			break;
		case status::not_seen:
			held_entry.has_answer = false;
			held_entry.state = phase::not_seen;
			held_entry.next_ask_at = m_clock + failed_ttl_seconds;
			break;
		case status::rate_limited:
			held_entry.next_ask_at = m_clock + rate_retry_seconds; // ask again shortly; a held answer keeps showing
			if (!held_entry.has_answer)
			{
				held_entry.state = phase::rate_limited;
			}
			return;
		}
		const bool name_changed = before != held_entry.state || previous.item_id != held_entry.answer.item_id
		                          || previous.affix_id != held_entry.answer.affix_id
		                          || previous.color_id != held_entry.answer.color_id;
		if (name_changed)
		{
			++m_revision;
		}
	}

	void chat_link_book::hover(std::uint32_t uiid)
	{
		m_hover_uiid = uiid;
		m_hover_ticks = hover_hold_ticks;
		if (m_own_copy && m_own_copy(uiid) != nullptr)
		{
			return; // the viewer's own copy: the bag knows it
		}
		static_cast<void>(try_ask(uiid)); // a held, fresh answer is read as it is; an expired one is asked again
	}

	bool chat_link_book::try_ask(std::uint32_t uiid)
	{
		if (m_entries.size() >= entry_limit && !m_entries.contains(uiid))
		{
			// drop what is settled; an ask still waiting for its answer stays, so it is not asked twice
			std::erase_if(m_entries, [this](const auto& each)
			              { return each.second.next_ask_at <= m_clock; });
		}
		entry& held_entry = m_entries[uiid];
		if (m_clock < held_entry.next_ask_at || m_send_tokens < 1.0)
		{
			return false; // not due, or the shared send gate is empty: tried again next frame
		}
		m_send_tokens -= 1.0;
		held_entry.next_ask_at = m_clock + pending_timeout_seconds;
		if (held_entry.state == phase::rate_limited)
		{
			held_entry.state = phase::looking_up;
		}
		if (m_on_lookup)
		{
			m_on_lookup(uiid);
		}
		return true;
	}

	void chat_link_book::want_links_of(std::string_view text)
	{
		const std::vector<game::chat_item_link> links = drawn_links(text);
		// pushed last-first, so this line's first link is at the very front: the newest line resolves first
		for (auto link = links.rbegin(); link != links.rend(); ++link)
		{
			if (std::ranges::find(m_wanted, link->uiid) == m_wanted.end())
			{
				m_wanted.push_front(link->uiid);
			}
		}
		while (m_wanted.size() > wanted_limit)
		{
			m_wanted.pop_back(); // the oldest lines give way; hovering one still asks
		}
	}

	void chat_link_book::send_wanted()
	{
		while (!m_wanted.empty() && m_send_tokens >= 1.0)
		{
			const std::uint32_t uiid = m_wanted.front();
			m_wanted.pop_front();
			const auto known = m_entries.find(uiid);
			const bool asked = known != m_entries.end() && known->second.next_ask_at > 0.0;
			if (asked || (m_own_copy && m_own_copy(uiid) != nullptr))
			{
				continue; // pending, answered or the viewer's own: never asked twice
			}
			static_cast<void>(try_ask(uiid));
		}
	}

	chat_link_book::phase chat_link_book::phase_of(std::uint32_t uiid) const
	{
		if (m_own_copy && m_own_copy(uiid) != nullptr)
		{
			return phase::ready;
		}
		const auto found = m_entries.find(uiid);
		return found != m_entries.end() ? found->second.state : phase::looking_up;
	}

	const chat_link_book::lookup_result* chat_link_book::held(std::uint32_t uiid) const
	{
		const auto found = m_entries.find(uiid);
		return found != m_entries.end() && found->second.has_answer ? &found->second.answer : nullptr;
	}

	chat_link_book::shown_link chat_link_book::shown_of(std::uint32_t uiid) const
	{
		copy_parts parts;
		if (const panel_item* own = m_own_copy ? m_own_copy(uiid) : nullptr; own != nullptr)
		{
			parts = copy_parts{own->item_id, own->affix_id, own->color_id};
		}
		else if (const lookup_result* answer = held(uiid); answer != nullptr)
		{
			parts = copy_parts{static_cast<int>(answer->item_id), static_cast<int>(answer->affix_id), answer->color_id};
		}
		const hb::shared::net::item_cache_row* row =
			m_content != nullptr && parts.item_id > 0 && parts.item_id <= std::numeric_limits<std::uint16_t>::max()
				? m_content->item_of(static_cast<std::uint16_t>(parts.item_id))
				: nullptr;
		shown_link shown;
		if (row == nullptr)
		{
			shown.name = std::string(lang::get(id_placeholder)); // neutral until the copy is known
			return shown;
		}
		shown.name = item_text::instance_name(*m_content, row->item_name, parts.affix_id);
		if (const std::optional<color> ink =
		        item_text::copy_tint_name_ink(*m_content, parts.item_id, parts.color_id, parts.affix_id);
		    ink.has_value())
		{
			shown.ink = rich_text::markup_colour{ink->r, ink->g, ink->b};
		}
		return shown;
	}

	std::vector<rich_text::span> chat_link_book::parse_text(std::string_view text,
	                                                        rich_text::allowed_syntax allowed) const
	{
		const std::vector<game::chat_item_link> links = drawn_links(text);
		if (links.empty())
		{
			return rich_text::parse(text, {}, allowed);
		}
		std::vector<rich_text::span> composed;
		const auto append_text = [&](std::size_t begin, std::size_t end)
		{
			if (end <= begin)
			{
				return;
			}
			// each stretch parses alone, so its markup cannot reach across a link; its sources stay in the raw line
			std::vector<rich_text::span> part = rich_text::parse(text.substr(begin, end - begin), {}, allowed);
			for (rich_text::span& piece : part)
			{
				for (game::rich_text::source_range& source : piece.sources)
				{
					source.begin += static_cast<std::uint32_t>(begin);
					source.end += static_cast<std::uint32_t>(begin);
				}
			}
			composed.insert(composed.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
		};
		std::size_t cursor = 0;
		for (const game::chat_item_link& link : links)
		{
			append_text(cursor, link.begin);
			shown_link shown = shown_of(link.uiid);
			rich_text::span piece;
			piece.text = std::move(shown.name);
			piece.underline = true; // the link's affordance, and how the hit test knows a link run
			piece.ink = shown.ink;
			piece.sources.assign(piece.text.size(), game::rich_text::source_range{
				                                        static_cast<std::uint32_t>(link.begin),
				                                        static_cast<std::uint32_t>(link.end)});
			composed.push_back(std::move(piece));
			cursor = link.end;
		}
		append_text(cursor, text.size());
		return composed;
	}

	bool chat_link_book::has_room_for(std::string_view text, std::uint32_t uiid)
	{
		std::set<std::uint32_t> distinct;
		for (const game::chat_item_link& link : game::find_chat_item_links(text))
		{
			distinct.insert(link.uiid);
		}
		return distinct.contains(uiid) || distinct.size() < game::max_chat_item_links;
	}

	bool chat_link_book::has_link(std::string_view text)
	{
		return !drawn_links(text).empty();
	}

	std::uint32_t chat_link_book::link_at(std::string_view text, const rich_text::block& laid, std::size_t row,
	                                      int local_x)
	{
		if (row >= laid.rows.size())
		{
			return 0;
		}
		for (const rich_text::run& piece : laid.rows[row].runs)
		{
			if (!piece.underline || piece.sources.empty() || local_x < piece.x || local_x >= piece.x + piece.width)
			{
				continue;
			}
			for (const game::chat_item_link& link : drawn_links(text))
			{
				if (piece.sources.front().begin == link.begin && piece.sources.front().end == link.end)
				{
					return link.uiid;
				}
			}
		}
		return 0;
	}

} // namespace hb::client
