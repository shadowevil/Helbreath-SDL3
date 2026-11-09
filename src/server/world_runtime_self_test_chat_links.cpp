#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_character.h"
#include "persistence_player.h"

#include "shared/game/chat_item_link.h"
#include "shared/util/self_test.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// HB-0844: chat item links - the token, the two lookup messages, a forged link stripped, the delivery record and its
// bound, the scope refusal, the rate limit, a gone and a frozen copy, and the offline owner's read, cache, expiry and
// login eviction. Debug builds only.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_chat_links(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::uint32_t speaker_object = 9441;
		constexpr std::uint32_t listener_object = 9442;
		constexpr std::uint32_t outsider_object = 9443;
		constexpr std::int64_t speaker_character = 9441;
		constexpr std::int64_t listener_character = 9442;
		constexpr std::int64_t outsider_character = 9443;
		constexpr std::size_t sessions = 3;
		constexpr std::uint32_t held_uiid = 844001;
		constexpr std::uint32_t stored_uiid = 844002;
		constexpr std::uint32_t forged_uiid = 844999;
		constexpr std::uint32_t uiid_max = 4294967295U;
		// above any seeded row; defined in the rig below
		constexpr auto linked_item_id = static_cast<std::uint32_t>(self_test_ids::chat_links_linked_item_id);
		constexpr std::uint16_t linked_affix = 3;
		constexpr std::uint16_t linked_dye = 5;
		constexpr std::uint16_t durability_now = 40;
		constexpr std::uint16_t durability_max = 50;
		constexpr std::int32_t linked_value = 1234;
		constexpr std::uint64_t held_row = 8440001;
		constexpr std::uint64_t stored_row = 8440002;
		constexpr double later_seconds = 100.0;
		constexpr double half_refill = 0.25;
		// the token sample: "a [item:12] ..." holds two good tokens among the malformed
		constexpr std::uint32_t sample_uiid = 12;
		constexpr std::size_t sample_begin = 2;
		constexpr std::size_t sample_end = 11;
		constexpr std::size_t sample_good = 2;
		// the record sample: uiids 1..129 noted, then 2 again
		constexpr std::uint32_t refreshed_uiid = 2;
		constexpr std::uint32_t oldest_kept_uiid = 3;

		// --- the token ---
		const std::vector<game::chat_item_link> tokens = game::find_chat_item_links(
			"a [item:12] b [item:0] [item:012] [item:4294967296] [item:12345678901] [item:x] [item:4294967295] [item:7");
		check(tokens.size() == sample_good && tokens[0].uiid == sample_uiid && tokens[0].begin == sample_begin &&
		          tokens[0].end == sample_end && tokens[1].uiid == uiid_max &&
		          game::chat_item_link_token(held_uiid) == "[item:844001]" &&
		          game::find_chat_item_links("[item:[item:9]").size() == 1,
		      "chat links: the token is [item:<1..4294967295>], no leading zero, no overflow, unclosed is text");

		// --- the wire ---
		net::chat_item_lookup_request ask;
		ask.uiid = held_uiid;
		const net::message ask_wire = ask.serialize();
		net::message ask_trailing = ask_wire;
		ask_trailing.payload.push_back(0);
		const std::optional<net::chat_item_lookup_request> ask_back = net::chat_item_lookup_request::deserialize(ask_wire);
		net::chat_item_lookup_result full;
		full.uiid = held_uiid;
		full.status = net::chat_item_lookup_status::ok;
		full.item_id = linked_item_id;
		full.affix_id = linked_affix;
		full.color_id = linked_dye;
		full.current_durability = durability_now;
		full.max_durability = durability_max;
		full.unit_value = linked_value;
		full.is_soulbound = 1;
		const net::message full_wire = full.serialize();
		net::message full_short = full_wire;
		full_short.payload.pop_back();
		const std::optional<net::chat_item_lookup_result> full_back = net::chat_item_lookup_result::deserialize(full_wire);
		check(static_cast<int>(net::message_id::chat_item_lookup_request) == 0x0251 &&
		          static_cast<int>(net::message_id::chat_item_lookup_result) == 0x0252 &&
		          ask_wire.payload.size() == net::chat_item_lookup_request_wire_size && ask_back.has_value() &&
		          ask_back->uiid == held_uiid && !net::chat_item_lookup_request::deserialize(ask_trailing).has_value() &&
		          full_wire.payload.size() == net::chat_item_lookup_result_wire_size && full_back.has_value() &&
		          full_back->uiid == held_uiid && full_back->status == net::chat_item_lookup_status::ok &&
		          full_back->item_id == linked_item_id && full_back->affix_id == linked_affix &&
		          full_back->color_id == linked_dye && full_back->current_durability == durability_now &&
		          full_back->max_durability == durability_max && full_back->unit_value == linked_value &&
		          full_back->is_soulbound == 1 && !net::chat_item_lookup_result::deserialize(full_short).has_value(),
		      "chat links wire: ids 0x0251/0x0252, 6 and 24 bytes, every field round-trips, short or trailing refused");

		// --- the world ---
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "chat links: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		item_definition linked_def;
		linked_def.id = static_cast<int>(linked_item_id);
		linked_def.item_name = "self_test_linked_item";
		linked_def.max_durability = durability_max;
		rig.items.self_test_define(linked_def);
		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(sessions);
		client_session& speaker = sim.self_test_enter_player(speaker_object, speaker_character, field->identity,
		                                                     field->centre.x, field->centre.y);
		client_session& listener = sim.self_test_enter_player(listener_object, listener_character, field->identity,
		                                                      field->centre.x + 1, field->centre.y);
		client_session& outsider = sim.self_test_enter_player(outsider_object, outsider_character, field->identity,
		                                                      field->centre.x - 1, field->centre.y);
		speaker.name = "Linker";
		listener.name = "Looker";
		outsider.name = "Outsider";
		listener.known_ids.push_back(speaker.entity.id()); // the listener sees the speaker; the outsider does not
		std::erase(outsider.known_ids, speaker.entity.id());
		net::inventory_item held;
		held.id = held_row;
		held.item_id = linked_item_id;
		held.location = static_cast<std::uint8_t>(game::item_location::inventory);
		held.current_durability = durability_now;
		held.max_durability = durability_max;
		held.color_id = linked_dye;
		held.affix.affix_id = linked_affix;
		held.unit_value = linked_value;
		held.uiid = held_uiid;
		net::inventory_item stored = held;
		stored.id = stored_row;
		stored.location = static_cast<std::uint8_t>(game::item_location::storage);
		stored.uiid = stored_uiid;
		speaker.inventory = {held, stored};

		const auto heard = [](const client_session& session, std::size_t mark)
		{
			std::vector<net::chat_message> lines;
			for (const net::message& sent : self_test_queued_messages(session, mark))
			{
				if (net::peek_message_id(sent) == net::message_id::chat_message)
				{
					if (const std::optional<net::chat_message> line = net::chat_message::deserialize(sent))
					{
						lines.push_back(*line);
					}
				}
			}
			return lines;
		};
		const auto lookup = [&sim](client_session& asker, std::uint32_t uiid, double at)
		{
			const std::size_t mark = asker.conn.queued_bytes().size();
			sim.handle_chat_item_lookup(asker, net::chat_item_lookup_request{uiid}, at);
			std::optional<net::chat_item_lookup_result> answer;
			for (const net::message& sent : self_test_queued_messages(asker, mark))
			{
				if (net::peek_message_id(sent) == net::message_id::chat_item_lookup_result)
				{
					answer = net::chat_item_lookup_result::deserialize(sent);
				}
			}
			return answer;
		};
		const auto status_of = [](const std::optional<net::chat_item_lookup_result>& answer)
		{
			return answer.has_value() ? std::optional<net::chat_item_lookup_status>(answer->status) : std::nullopt;
		};
		double now = 1.0;

		// a forged link (not held), a stored copy's and one past nothing: stripped; the held one survives
		std::size_t listener_mark = listener.conn.queued_bytes().size();
		net::chat_send_request said;
		said.channel = net::chat_channel::say;
		said.text = "see " + game::chat_item_link_token(held_uiid) + " and " + game::chat_item_link_token(forged_uiid) +
		            game::chat_item_link_token(stored_uiid);
		sim.m_now_seconds = now;
		sim.handle_chat(speaker, said, now);
		const std::vector<net::chat_message> got = heard(listener, listener_mark);
		check(got.size() == 1 && got[0].text == "see " + game::chat_item_link_token(held_uiid) + " and",
		      "chat links: a forged link and a stored copy's link are stripped; the held copy's link is delivered");
		check(listener.chat_links_seen.size() == 1 && listener.chat_links_seen[0].uiid == held_uiid &&
		          listener.chat_links_seen[0].owner_character_id == speaker_character &&
		          speaker.chat_links_seen.size() == 1 && outsider.chat_links_seen.empty(),
		      "chat links: delivery is recorded for the listener and the speaker's own copy, never a non-listener");

		// --- the precache (user, 2026-11-09: 15 s at delivery, 30 min once someone looks) ---
		const linked_copy_key held_key{speaker_character, held_uiid};
		const auto precached = sim.m_linked_copy_cache.find(held_key);
		check(sim.m_linked_copy_cache.size() == 1 && precached != sim.m_linked_copy_cache.end() &&
		          precached->second.precached &&
		          precached->second.expires_at_seconds == now + sim.m_chat_tuning.link_precache_seconds &&
		          precached->second.answer.status == net::chat_item_lookup_status::ok &&
		          precached->second.answer.item_id == linked_item_id &&
		          precached->second.answer.current_durability == durability_now,
		      "chat links: delivery precaches each linked copy from the sender's live copy, for chat.link_precache_seconds");
		sim.sweep_linked_copy_cache(now + link_cache_sweep_seconds); // past the 15 s with no lookup
		check(sim.m_linked_copy_cache.empty(), "chat links: a precached copy nobody looked at is dropped by the sweep");

		now += later_seconds;
		sim.m_now_seconds = now;
		net::chat_send_request again_said;
		again_said.channel = net::chat_channel::say;
		again_said.text = game::chat_item_link_token(held_uiid);
		sim.handle_chat(speaker, again_said, now);
		constexpr double hover_after_seconds = 1.0; // inside the precache life
		const double looked_at = now + hover_after_seconds;
		const bool looked_ok = status_of(lookup(listener, held_uiid, looked_at)) == net::chat_item_lookup_status::ok;
		const auto extended = sim.m_linked_copy_cache.find(held_key);
		check(looked_ok && extended != sim.m_linked_copy_cache.end() && !extended->second.precached &&
		          extended->second.expires_at_seconds == looked_at + sim.m_chat_tuning.link_cache_seconds,
		      "chat links: a lookup of a precached copy extends its life to chat.link_cache_seconds");
		speaker.inventory.front().location = static_cast<std::uint8_t>(game::item_location::storage);
		sim.refresh_linked_copies(speaker);
		const bool refreshed_gone = extended->second.answer.status == net::chat_item_lookup_status::gone;
		speaker.inventory.front().location = static_cast<std::uint8_t>(game::item_location::inventory);
		sim.refresh_linked_copies(speaker);
		check(refreshed_gone && extended->second.answer.status == net::chat_item_lookup_status::ok,
		      "chat links: at logout a cached copy takes the owner's last live state (gone once moved off them)");
		sim.m_linked_copy_cache.clear(); // the offline tests below start from an empty cache

		// a line of nothing but forged links is refused empty, and records nothing
		now += later_seconds;
		listener_mark = listener.conn.queued_bytes().size();
		net::chat_send_request forged_only;
		forged_only.channel = net::chat_channel::say;
		forged_only.text = game::chat_item_link_token(forged_uiid);
		sim.handle_chat(speaker, forged_only, now);
		check(heard(listener, listener_mark).empty() && listener.chat_links_seen.size() == 1,
		      "chat links: a line of only forged links is refused and delivers nothing");

		// the lookup: ok, then the scope refusal for the outsider and for an unseen uiid
		now += later_seconds;
		const std::optional<net::chat_item_lookup_result> seen_answer = lookup(listener, held_uiid, now);
		check(seen_answer.has_value() && seen_answer->status == net::chat_item_lookup_status::ok &&
		          seen_answer->uiid == held_uiid && seen_answer->item_id == linked_item_id &&
		          seen_answer->affix_id == linked_affix && seen_answer->color_id == linked_dye &&
		          seen_answer->current_durability == durability_now && seen_answer->unit_value == linked_value,
		      "chat links: a delivered link looks up the owner's live copy");
		check(status_of(lookup(outsider, held_uiid, now)) == net::chat_item_lookup_status::not_seen &&
		          status_of(lookup(listener, forged_uiid, now)) == net::chat_item_lookup_status::not_seen,
		      "chat links: a uiid the asker was never delivered is refused not_seen (the scope rule)");

		// the rate: two a second, then refused, then one back after half a second
		now += later_seconds;
		const bool first_two = status_of(lookup(listener, held_uiid, now)) == net::chat_item_lookup_status::ok &&
		                       status_of(lookup(listener, held_uiid, now)) == net::chat_item_lookup_status::ok;
		const bool third_refused =
			status_of(lookup(listener, held_uiid, now + half_refill)) == net::chat_item_lookup_status::rate_limited;
		const bool back_after =
			status_of(lookup(listener, held_uiid, now + half_refill + item_lookup_refill_seconds)) ==
			net::chat_item_lookup_status::ok;
		check(first_two && third_refused && back_after,
		      "chat links: 2 lookups a second per player; the next is rate_limited until a token refills");

		// frozen by a verdict, the owner out of the world, the copy gone
		now += later_seconds;
		sim.m_frozen_item_uiids.insert(static_cast<item_uiid>(held_uiid));
		const bool frozen_unavailable =
			status_of(lookup(listener, held_uiid, now)) == net::chat_item_lookup_status::unavailable;
		sim.m_frozen_item_uiids.erase(static_cast<item_uiid>(held_uiid));
		now += later_seconds;
		speaker.inventory.front().location = static_cast<std::uint8_t>(game::item_location::storage);
		const std::optional<net::chat_item_lookup_result> gone_answer = lookup(listener, held_uiid, now);
		speaker.inventory.front().location = static_cast<std::uint8_t>(game::item_location::inventory);
		check(frozen_unavailable && gone_answer.has_value() &&
		          gone_answer->status == net::chat_item_lookup_status::gone && gone_answer->item_id == 0 &&
		          gone_answer->unit_value == 0,
		      "chat links: a frozen copy is unavailable; a copy the online owner moved off them is gone");

		// --- the offline owner: one read on the writer, cached chat.link_cache_seconds (user, 2026-11-09) ---
		const auto reads = [&rig]() { return rig.writer.self_test_outgoing_reads(job_chat_link_read).size(); };
		speaker.entered = false; // out of the world: find_session_by_character no longer answers for them
		now += later_seconds;
		sim.m_now_seconds = now;
		const std::size_t reads_before = reads();
		const std::optional<net::chat_item_lookup_result> waiting = lookup(listener, held_uiid, now);
		now += later_seconds;
		const std::optional<net::chat_item_lookup_result> joined = lookup(listener, held_uiid, now);
		check(!waiting.has_value() && !joined.has_value() && reads() == reads_before + 1 &&
		          sim.m_linked_copy_reads.size() == 1,
		      "chat links: an offline owner's copy is read once on the writer, the answer waiting; a second hover joins it");

		// the read itself, over rows in memory: the bag row answers, a stored row reads as no row
		memory_row_store store;
		const auto put_row = [&store](std::uint64_t row_id, std::uint32_t uiid, game::item_location where)
		{
			store.apply(item_row_insert(static_cast<std::int64_t>(row_id), static_cast<item_uiid>(uiid),
			                            {{"character_id", speaker_character},
			                             {"item_id", std::int64_t{linked_item_id}},
			                             {"quantity", std::int64_t{1}},
			                             {"location", static_cast<std::int64_t>(where)},
			                             {"worn_slot", std::int64_t{0}},
			                             {"pos_x", std::int64_t{0}},
			                             {"pos_y", std::int64_t{0}},
			                             {"pos_z", std::int64_t{1}},
			                             {"current_durability", std::int64_t{durability_now}},
			                             {"usage_count", std::int64_t{0}},
			                             {"is_soulbound", std::int64_t{0}},
			                             {"color_id", std::int64_t{linked_dye}}}));
		};
		put_row(held_row, held_uiid, game::item_location::inventory);
		put_row(stored_row, stored_uiid, game::item_location::storage);
		const stored_linked_item read_held = load_linked_item(store, speaker_character, static_cast<item_uiid>(held_uiid));
		const stored_linked_item read_stored =
			load_linked_item(store, speaker_character, static_cast<item_uiid>(stored_uiid));
		check(read_held.loaded && read_held.item.has_value() && read_stored.loaded && !read_stored.item.has_value() &&
		          sim.linked_copy_answer_of(read_stored, stored_uiid).status == net::chat_item_lookup_status::gone,
		      "chat links: the read finds the owner's bag row by uiid; a stored copy has no linkable row and is gone");

		const std::size_t answered_mark = listener.conn.queued_bytes().size();
		sim.finish_linked_copy_read(speaker_character, held_uiid, read_held);
		std::optional<net::chat_item_lookup_result> landed;
		std::size_t landed_count = 0;
		for (const net::message& sent : self_test_queued_messages(listener, answered_mark))
		{
			if (net::peek_message_id(sent) == net::message_id::chat_item_lookup_result)
			{
				landed = net::chat_item_lookup_result::deserialize(sent);
				++landed_count;
			}
		}
		check(landed_count == 1 && landed.has_value() && landed->status == net::chat_item_lookup_status::ok &&
		          landed->item_id == linked_item_id && landed->color_id == linked_dye &&
		          landed->current_durability == durability_now && landed->max_durability == durability_max &&
		          sim.m_linked_copy_reads.empty() && sim.m_linked_copy_cache.size() == 1,
		      "chat links: the landed read answers the waiting asker once with the stored copy, and is cached");

		now += later_seconds;
		const std::optional<net::chat_item_lookup_result> hit = lookup(listener, held_uiid, now);
		check(hit.has_value() && hit->status == net::chat_item_lookup_status::ok && hit->item_id == linked_item_id &&
		          reads() == reads_before + 1,
		      "chat links: within chat.link_cache_seconds a hover answers from the cache with no second read");

		now += sim.m_chat_tuning.link_cache_seconds;
		sim.m_now_seconds = now;
		const std::optional<net::chat_item_lookup_result> expired = lookup(listener, held_uiid, now);
		check(!expired.has_value() && reads() == reads_before + 2,
		      "chat links: past chat.link_cache_seconds the cached copy is read again");
		sim.sweep_linked_copy_cache(now + link_cache_sweep_seconds);
		check(sim.m_linked_copy_cache.empty(), "chat links: the sweep discards a cached copy past its time");

		// the owner enters the world while that read is in flight: it lands uncached and the live copy answers
		sim.finish_linked_copy_read(speaker_character, held_uiid, read_held); // cached again for the eviction below
		check(sim.m_linked_copy_cache.size() == 1, "chat links: a landed read with the owner still away is cached");
		now += sim.m_chat_tuning.link_cache_seconds;
		sim.m_now_seconds = now;
		const bool reread_started = !lookup(listener, held_uiid, now).has_value() && sim.m_linked_copy_reads.size() == 1;
		sim.evict_linked_copies(speaker_character);
		speaker.entered = true;
		const bool evicted = sim.m_linked_copy_cache.empty() && sim.m_linked_copy_reads.begin()->second.stale;
		const std::size_t live_mark = listener.conn.queued_bytes().size();
		speaker.inventory.front().current_durability = durability_max; // the live copy differs from the stored one
		sim.finish_linked_copy_read(speaker_character, held_uiid, read_held);
		std::optional<net::chat_item_lookup_result> live;
		for (const net::message& sent : self_test_queued_messages(listener, live_mark))
		{
			if (net::peek_message_id(sent) == net::message_id::chat_item_lookup_result)
			{
				live = net::chat_item_lookup_result::deserialize(sent);
			}
		}
		check(reread_started && evicted && sim.m_linked_copy_cache.empty() && live.has_value() &&
		          live->status == net::chat_item_lookup_status::ok && live->current_durability == durability_max,
		      "chat links: login evicts the owner's cached copies, a read in flight lands uncached, the live copy answers");

		// the copy was relinked by a new, offline owner while the old owner's read ran: that read never answers it
		constexpr std::int64_t new_owner_character = 9449; // never in the world
		sim.begin_linked_copy_read(speaker_character, held_uiid, listener_character);
		const std::vector<std::uint32_t> relinked{held_uiid};
		record_chat_links(listener, new_owner_character, relinked);
		speaker.entered = false;
		const std::size_t relinked_mark = listener.conn.queued_bytes().size();
		const std::size_t reads_relinked = reads();
		sim.finish_linked_copy_read(speaker_character, held_uiid, read_held);
		std::size_t relinked_answers = 0;
		for (const net::message& sent : self_test_queued_messages(listener, relinked_mark))
		{
			if (net::peek_message_id(sent) == net::message_id::chat_item_lookup_result)
			{
				++relinked_answers;
			}
		}
		const auto reread = sim.m_linked_copy_reads.find(linked_copy_key{new_owner_character, held_uiid});
		check(relinked_answers == 0 && reread != sim.m_linked_copy_reads.end() &&
		          reread->second.askers == std::vector<std::int64_t>{listener_character} && reads() == reads_relinked + 1,
		      "chat links: a read under the old owner is never sent for a link the new owner made; the new one is read");
		speaker.entered = true;

		// the record's bound: a repeat moves to the newest end, the oldest past the limit falls out
		client_session& record = outsider;
		record.chat_links_seen.clear();
		for (std::uint32_t uiid = 1; uiid <= chat_links_seen_limit + 1; ++uiid)
		{
			const std::vector<std::uint32_t> one{uiid};
			record_chat_links(record, speaker_character, one);
		}
		const std::vector<std::uint32_t> again{refreshed_uiid};
		record_chat_links(record, speaker_character, again);
		check(record.chat_links_seen.size() == chat_links_seen_limit &&
		          record.chat_links_seen.front().uiid == oldest_kept_uiid &&
		          record.chat_links_seen.back().uiid == refreshed_uiid,
		      "chat links: the record keeps the newest 128, a repeat refreshed to the newest end");
		return check.ok();
	}

} // namespace hb::server

#endif
