#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "item_text.h" // ability_time_text
#include "sound_bindings.h"

#include "shared/net/protocol.h"
#include "shared/util/units.h"

#include <chrono>
#include <cmath>
#include <string>

// HB-0857: the special-ability key, the server's ability state and the status-feed lines around it.
namespace hb::client
{
	namespace net = hb::shared::net;

	void in_game_screen::request_special_ability()
	{
		if (!m_networked || m_phase != phase::entered)
		{
			return;
		}
		m_connection.queue(net::special_ability_request{}.serialize());
	}

	void in_game_screen::handle_special_ability_state(const net::message& incoming)
	{
		const std::optional<net::special_ability_state> state = net::special_ability_state::deserialize(incoming);
		if (!state.has_value())
		{
			return;
		}
		// the bar is measured against the effect's own window: its lifetime while on, its cooldown while cooling
		double span_seconds = 0.0;
		if (const net::item_effect_cache_row* effect = m_context.content.item_effect_of(state->effect_id);
		    effect != nullptr)
		{
			span_seconds = state->phase == net::special_ability_phase::active
			                   ? static_cast<double>(effect->lifetime_seconds)
			                   : static_cast<double>(effect->cooldown_ms) / hb::shared::units::milliseconds_per_second;
		}
		const double remaining_seconds = static_cast<double>(state->remaining_ms) / hb::shared::units::milliseconds_per_second;
		m_special_ability.apply(*state, std::chrono::steady_clock::now(), span_seconds);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_player, "special_ability_state", [&](journal_fields& fields)
		               {
			               fields.add("phase", static_cast<int>(state->phase))
				               .add("cause", static_cast<int>(state->cause))
				               .add("effect_id", static_cast<int>(state->effect_id))
				               .add("item_id", static_cast<int>(state->item_id))
				               .add("remaining_ms", static_cast<int>(state->remaining_ms));
		               });
#endif
		// 1999's three sounds (Client/Game.cpp:27043-27130), own client only: E35 on use, E34 when the item is worn,
		// E30 when it becomes ready. The ids live in event_sounds.json.
		switch (state->cause)
		{
		case net::special_ability_cause::activated:
			m_context.audio.play(sound_bindings::event("special_ability_activated"));
			break;
		case net::special_ability_cause::worn: // a real equip; entry and reload arrive as `restored`, silent
			if (state->phase == net::special_ability_phase::cooling || state->phase == net::special_ability_phase::ready)
			{
				m_context.audio.play(sound_bindings::event("special_ability_worn"));
			}
			break;
		case net::special_ability_cause::ready:
		case net::special_ability_cause::gm_ready:
			m_context.audio.play(sound_bindings::event("special_ability_ready"));
			break;
		default:
			break;
		}
		const std::string name = cached_item_name(state->item_id);
		const std::string time = item_text::ability_time_text(remaining_seconds);
		switch (state->cause)
		{
		case net::special_ability_cause::worn:
		case net::special_ability_cause::restored: // the same feed lines as a fresh equip
			switch (state->phase)
			{
			case net::special_ability_phase::cooling:
				m_status_feed.push(status_kind::progress, "feed.special_ability_worn", {name, time});
				break;
			case net::special_ability_phase::ready:
				m_status_feed.push(status_kind::progress, "feed.special_ability_ready", {name});
				break;
			case net::special_ability_phase::active:
				m_status_feed.push(status_kind::progress, "feed.special_ability_activated", {name, time});
				break;
			default:
				break;
			}
			break;
		case net::special_ability_cause::activated:
			m_status_feed.push(status_kind::progress, "feed.special_ability_activated", {name, time});
			break;
		case net::special_ability_cause::expired:
			m_status_feed.push(status_kind::progress, "feed.special_ability_expired", {name, time});
			break;
		case net::special_ability_cause::ready:
		case net::special_ability_cause::gm_ready:
			m_status_feed.push(status_kind::progress, "feed.special_ability_ready", {name});
			break;
		default:
			break; // removed: the notice (84) says why, and a plain unequip needs no line
		}
	}

	bool in_game_screen::show_special_ability_notice(net::notice_code code, std::uint32_t item_id,
	                                                 std::uint16_t required_value)
	{
		switch (code)
		{
		case net::notice_code::special_ability_none:
			show_local_notice("world.notice.special_ability_none", status_kind::warning);
			return true;
		case net::notice_code::special_ability_cooling:
			m_status_feed.push(status_kind::warning, "world.notice.special_ability_cooling",
			                   {cached_item_name(item_id), item_text::ability_time_text(required_value)});
			return true;
		case net::notice_code::special_ability_already_active:
			m_status_feed.push(status_kind::warning, "world.notice.special_ability_already_active",
			                   {cached_item_name(item_id), item_text::ability_time_text(required_value)});
			return true;
		default:
			return show_unique_notice(code, item_id, required_value);
		}
	}

	bool in_game_screen::show_unique_notice(net::notice_code code, std::uint32_t item_id, std::uint16_t group_id)
	{
		// HB-0843: 29 / 30 refuse, 91 / 92 report a move; required_value is the group id (0 = a gate naming none)
		std::string_view group_key;
		std::string_view generic_key;
		switch (code)
		{
		case net::notice_code::item_equip_limit:
			group_key = "world.notice.item_equip_limit_group";
			generic_key = "world.notice.item_equip_limit";
			break;
		case net::notice_code::item_unique_held:
			group_key = "world.notice.item_unique_held_group";
			generic_key = "world.notice.item_unique_held";
			break;
		case net::notice_code::unique_unequipped:
			group_key = "world.notice.unique_unequipped";
			generic_key = "world.notice.unique_unequipped_generic";
			break;
		case net::notice_code::unique_mailed:
			group_key = "world.notice.unique_mailed";
			generic_key = "world.notice.unique_mailed_generic";
			break;
		default:
			return false;
		}
		const net::unique_group_cache_row* group = group_id != 0 ? m_context.content.unique_group_of(group_id) : nullptr;
		if (group == nullptr)
		{
			m_status_feed.push(status_kind::warning, generic_key, {cached_item_name(item_id)});
			return true;
		}
		m_status_feed.push(status_kind::warning, group_key,
		                   {cached_item_name(item_id), item_text::unique_group_name(m_context.content, *group),
		                    std::to_string(group->max_count)});
		return true;
	}

} // namespace hb::client
