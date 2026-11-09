#include "world_runtime.h"

#include "persistence_mail.h"
#include "persistence_player.h"

#include "shared/game/character_creation.h"
#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/rich_text_parse.h"
#include "shared/util/ascii.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// The world runtime's mail (HB-0605): the mailbox gate, the inbox load, open, take, delete and its return, send (player,
// GM and system), the expiry sweep and the rate buckets. Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	namespace
	{
		// One token bucket, the social bucket's rules: the first request starts it full.
		[[nodiscard]] bool take_bucket_token(bool& started, double& tokens, double& stamp, int burst,
		                                     double refill_seconds, double now)
		{
			if (!started)
			{
				started = true;
				stamp = now;
				tokens = static_cast<double>(burst);
			}
			const double elapsed = std::max(0.0, now - stamp);
			stamp = now;
			tokens = std::min(static_cast<double>(burst), tokens + elapsed / refill_seconds);
			if (tokens < 1.0)
			{
				return false;
			}
			tokens -= 1.0;
			return true;
		}

		[[nodiscard]] bool oldest_first(const mail_letter_record& left, const mail_letter_record& right)
		{
			return left.sent_at != right.sent_at ? left.sent_at < right.sent_at : left.id < right.id;
		}

		void insert_oldest_first(std::vector<mail_letter_record>& letters, mail_letter_record letter)
		{
			const auto at = std::ranges::upper_bound(letters, letter, oldest_first);
			letters.insert(at, std::move(letter));
		}

		[[nodiscard]] std::uint8_t attachment_count_of(const mail_letter_record& letter)
		{
			return static_cast<std::uint8_t>(letter.attachments.size() + (letter.gold > 0 ? 1 : 0));
		}

		// The bytes up to `cap`, for server-authored text past a byte cap (logged by the caller).
		[[nodiscard]] std::string cut_to(std::string text, std::size_t cap)
		{
			if (text.size() > cap)
			{
				text.resize(cap);
			}
			return text;
		}
	} // namespace

	// --- the gate and the buckets ---

	bool world_runtime::mailbox_in_reach(const client_session& session) const
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_self_test_mailbox_in_reach)
		{
			return true;
		}
#endif
		if (session.dialog_object_id == 0)
		{
			return false;
		}
		const map_object_instance* object = m_maps.object_on(session.map_id, session.dialog_object_id);
		const gameobject_definition* definition =
			object != nullptr ? m_maps.gameobject_of(object->gameobject_id) : nullptr;
		if (definition == nullptr || !definition->interactive() ||
		    definition->dialog_kind() != hb::shared::game::gameobject_dialog_kind::mailbox)
		{
			return false;
		}
		const int distance = hb::shared::game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                                          object->x, object->y);
		return distance <= definition->use_rule->use_range;
	}

	bool world_runtime::take_mail_send_token(client_session& session, double now)
	{
		return take_bucket_token(session.mail_send_started, session.mail_send_tokens, session.mail_send_tokens_seconds,
		                         mail_send_burst, mail_send_refill_seconds, now);
	}

	bool world_runtime::take_mail_request_token(client_session& session, double now)
	{
		return take_bucket_token(session.mail_request_started, session.mail_request_tokens,
		                         session.mail_request_tokens_seconds, mail_request_burst, mail_request_refill_seconds, now);
	}

	// --- the requests ---

	void world_runtime::handle_mail_inbox_request(client_session& session,
	                                              const hb::shared::net::mail_inbox_request& request, double now)
	{
		namespace net = hb::shared::net;
		static_cast<void>(request);
		if (!take_mail_request_token(session, now))
		{
			return;
		}
		if (!mailbox_in_reach(session))
		{
			send_mail_result(session, net::mail_operation::open, net::mail_reason::not_at_mailbox, 0, {});
			return;
		}
		if (!session.mail_loaded)
		{
			session.mail_inbox_owed = true; // the load's completion answers it
			return;
		}
		send_mail_inbox(session);
	}

	void world_runtime::handle_mail_open(client_session& session, const hb::shared::net::mail_open_request& request,
	                                     double now)
	{
		namespace net = hb::shared::net;
		if (!take_mail_request_token(session, now))
		{
			return;
		}
		if (!mailbox_in_reach(session))
		{
			send_mail_result(session, net::mail_operation::open, net::mail_reason::not_at_mailbox, request.letter_id, {});
			return;
		}
		open_mail_letter(session, request.letter_id);
	}

	void world_runtime::handle_mail_take(client_session& session, const hb::shared::net::mail_take_request& request,
	                                     double now)
	{
		namespace net = hb::shared::net;
		if (!take_mail_request_token(session, now))
		{
			return;
		}
		if (!mailbox_in_reach(session))
		{
			send_mail_result(session, net::mail_operation::take, net::mail_reason::not_at_mailbox, request.letter_id, {});
			return;
		}
		if (economy_paused(session, "mail take")) // HB-0845
		{
			send_mail_result(session, net::mail_operation::take, net::mail_reason::try_again, request.letter_id, {});
			return;
		}
		take_mail_attachment(session, request);
	}

	void world_runtime::handle_mail_delete(client_session& session, const hb::shared::net::mail_delete_request& request,
	                                       double now)
	{
		namespace net = hb::shared::net;
		if (!take_mail_request_token(session, now))
		{
			return;
		}
		if (!mailbox_in_reach(session))
		{
			send_mail_result(session, net::mail_operation::delete_letter, net::mail_reason::not_at_mailbox,
			                 request.letter_id, {});
			return;
		}
		delete_mail_letter(session, request.letter_id);
	}

	void world_runtime::handle_mail_send(client_session& session, const hb::shared::net::mail_send_request& request,
	                                     double now)
	{
		namespace net = hb::shared::net;
		if (!take_mail_send_token(session, now))
		{
			send_mail_result(session, net::mail_operation::send, net::mail_reason::try_again, 0, request.recipient_name);
			return;
		}
		if (!mailbox_in_reach(session))
		{
			send_mail_result(session, net::mail_operation::send, net::mail_reason::not_at_mailbox, 0,
			                 request.recipient_name);
			return;
		}
		if (!items_may_leave(session, "mail send") || economy_paused(session, "mail send")) // HB-0845: the pause too
		{
			send_mail_result(session, net::mail_operation::send, net::mail_reason::try_again, 0, request.recipient_name);
			return;
		}
		begin_mail_send(session, request);
	}

	// --- open, take, delete ---

	void world_runtime::open_mail_letter(client_session& session, std::uint64_t letter_id)
	{
		namespace net = hb::shared::net;
		mail_letter_record* letter = find_held_letter(session, static_cast<std::int64_t>(letter_id));
		if (letter == nullptr)
		{
			send_mail_result(session, net::mail_operation::open, net::mail_reason::letter_gone, letter_id, {});
			return;
		}
		if (!letter->is_read)
		{
			letter->is_read = true;
			m_statistics.add(session.character_id, statistic::mail_opened); // HB-0794: the received count
			enqueue_mail_unit(single_statement_unit(unit_mail_open,
			                                        mail_letter_update(letter->id, {{"is_read", std::int64_t{1}}})),
			                  {session.character_id}, {}, 0);
			send_mail_unread(session);
		}
		send_mail_letter(session, *letter);
	}

	void world_runtime::take_mail_attachment(client_session& session, const hb::shared::net::mail_take_request& request)
	{
		namespace net = hb::shared::net;
		const auto refuse = [&session, &request](net::mail_reason reason)
		{
			send_mail_result(session, net::mail_operation::take, reason, request.letter_id, {});
		};
		mail_letter_record* letter = find_held_letter(session, static_cast<std::int64_t>(request.letter_id));
		if (letter == nullptr)
		{
			refuse(net::mail_reason::letter_gone);
			return;
		}
		if (letter->pending)
		{
			refuse(net::mail_reason::try_again); // its own unit has not landed yet
			return;
		}
		// HB-0887: a letter whose balances could not be read moves no ledgered unit (the bag's check would take it)
		const bool holds_ledgered =
			(letter->gold > 0 && is_ledgered_type(m_items.gold_item_id())) ||
			std::ranges::any_of(letter->attachments, [this](const mail_attachment& attached)
		                        { return !attached.affix.has_value() && is_ledgered_type(static_cast<int>(attached.item.item_id)); });
		if (holds_ledgered && !m_ledger.is_loaded(letter_of(letter->id)))
		{
			reread_letter_ledger(session.character_id, letter->id); // the next try finds it loaded
			refuse(net::mail_reason::try_again);
			return;
		}
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const std::int64_t now = unix_time::to_db(stamp);
		write_unit unit = atomic_unit(unit_mail_take);
		mail_take_undo undo;
		undo.character_id = session.character_id;
		undo.account_id = session.account_id;
		undo.letter_id = letter->id;
		std::string taken;
		item_uiid watched_uiid = item_uiid::none; // HB-0885: a whole row's hand-off, sent to the verdict if refused
		if (request.item_row_id == net::mail_take_gold)
		{
			const item_definition* gold = m_items.definition_of(m_items.gold_item_id());
			if (letter->gold <= 0 || gold == nullptr)
			{
				refuse(net::mail_reason::item_missing);
				return;
			}
			if (!gold_fits(session, letter->gold))
			{
				refuse(net::mail_reason::bag_full);
				return;
			}
			// A transfer, never a gain: the gold_gaining hook (and any multiplier on it) does not run for it.
			const bool had_stack = bag_stack_of(session, gold->id) != nullptr;
			const int granted = grant_item(session, *gold, static_cast<int>(letter->gold), 0, m_item_ids, stamp, unit,
			                               item_origin::mailed);
			if (granted <= 0)
			{
				refuse(net::mail_reason::bag_full);
				return;
			}
			const hb::shared::net::inventory_item* purse = bag_stack_of(session, gold->id);
			undo.kind = mail_take_kind::gold;
			undo.item_id = gold->id;
			undo.added = granted;
			undo.letter_gold = letter->gold;
			undo.unlanded_row_id = !had_stack && purse != nullptr ? purse->id : 0;
			taken = std::format("{} gold", granted);
			letter->gold = std::max<std::int64_t>(0, letter->gold - granted);
			unit.ops.push_back(mail_letter_update(letter->id, {{"gold", letter->gold}}));
			ledger_move(unit, letter_of(letter->id), bag_of(session.character_id), gold->id, granted,
			            ledger_move_kind::mail_take); // HB-0887
		}
		else
		{
			const auto attached = std::ranges::find_if(letter->attachments, [&request](const mail_attachment& held)
			                                           { return held.item.id == request.item_row_id; });
			const item_definition* def =
				attached != letter->attachments.end() ? m_items.definition_of(static_cast<int>(attached->item.item_id))
				                                      : nullptr;
			if (def == nullptr)
			{
				refuse(net::mail_reason::item_missing);
				return;
			}
			if (item_frozen(uiid_of(attached->item)))
			{
				refuse(net::mail_reason::try_again); // HB-0885: held for a verdict
				return;
			}
			const std::uint64_t asked = attached->item.id;
			const bool row_in_flight = std::ranges::any_of(m_mail_takes, [&](const auto& entry)
			                                               {
				                                               return entry.second.letter_id == letter->id &&
				                                                      entry.second.kind != mail_take_kind::gold &&
				                                                      entry.second.attachment.item.id == asked;
			                                               });
			if (row_in_flight)
			{
				refuse(net::mail_reason::try_again); // a part of this row is still on its way: its quantity is not known yet
				return;
			}
			const int quantity = static_cast<int>(attached->item.quantity);
			// HB-0840: an affixed row never joins a stack; it moves into the bag as its own row
			const hb::shared::net::inventory_item* held_stack =
				stack_cap(*def) > 1 && !attached->affix.has_value() ? bag_stack_of(session, def->id) : nullptr;
			if (held_stack != nullptr && static_cast<int>(held_stack->quantity) >= stack_cap(*def))
			{
				refuse(net::mail_reason::stack_full); // one bag stack per item id (HB-0376), and it is full
				return;
			}
			// HB-0843: past an owned uniqueness group the take is refused, the letter keeps it (a grouped type is one copy)
			const int attached_affix = attached->affix.has_value() ? attached->affix->affix_id : 0;
			if (const std::optional<int> group = owned_limit_breach(session, *def, attached_affix, 1))
			{
				send_unique_refusal(session, net::notice_code::item_unique_held, def->id, *group);
				refuse(net::mail_reason::unique_held);
				return;
			}
			// A stacking attachment tops up the held stack as far as it holds; the rest stays in the letter.
			const int accepted = bag_intake_of(session, *def, quantity, attached->affix.has_value()).accepted;
			if (accepted <= 0 || (held_stack == nullptr && accepted < quantity))
			{
				refuse(net::mail_reason::bag_full); // a new row is all or nothing: a letter never splits one into the bag
				return;
			}
			const std::uint64_t row_id = attached->item.id;
			undo.item_id = def->id;
			undo.attachment = *attached;
			if (held_stack != nullptr)
			{
				// One bag stack per item id (HB-0376): the units join the held stack; the letter's row goes, or keeps
				// what the stack had no room for.
				undo.kind = mail_take_kind::stack;
				undo.added = grant_item(session, *def, accepted, def->max_durability, m_item_ids, stamp, unit,
				                        item_origin::mailed, attached->item.is_soulbound != 0);
				ledger_move(unit, letter_of(letter->id), bag_of(session.character_id), def->id, undo.added,
				            ledger_move_kind::mail_take); // HB-0887
				const std::int64_t left = static_cast<std::int64_t>(quantity) - undo.added;
				if (left > 0)
				{
					unit.ops.push_back(mail_item_row_update(row_id, letter->id, {{"quantity", left}, {"last_updated", now}}));
					attached->item.quantity = static_cast<std::uint32_t>(left);
					taken = std::format("{}x item {} (row {}, {} left in the letter)", undo.added, def->id, row_id, left);
				}
				else
				{
					unit.ops.push_back(mail_item_row_remove(row_id, letter->id));
				}
			}
			else
			{
				// The row itself moves into the bag: its row id, wear, dye, bind and use count travel with it.
				undo.kind = mail_take_kind::row;
				const bag_slot slot = next_bag_slot(session);
				hb::shared::net::inventory_item item = attached->item;
				item.location = location_inventory;
				item.worn_slot = 0;
				item.pos_x = static_cast<std::int16_t>(slot.x);
				item.pos_y = static_cast<std::int16_t>(slot.y);
				item.pos_z = static_cast<std::uint16_t>(slot.z);
				unit.ops.push_back(mail_item_row_update(
					row_id, letter->id,
					{{"character_id", session.character_id},
					 {"account_id", session.account_id},
					 {"location", static_cast<std::int64_t>(location_inventory)},
					 {std::string(mail_letter_id_column), nullptr},
					 {"worn_slot", std::int64_t{0}},
					 {"pos_x", static_cast<std::int64_t>(slot.x)},
					 {"pos_y", static_cast<std::int64_t>(slot.y)},
					 {"pos_z", static_cast<std::int64_t>(slot.z)},
					 {"last_updated", now}}));
				if (is_whole(*def, attached->affix.has_value()))
				{
					// HB-0885: the same row (and link), now the taker's: last touched by it, still held in player_items
					watched_uiid = uiid_of(attached->item);
					unit.ops.push_back(provenance_handoff(watched_uiid, item_holder::player_items,
					                                      item_holder::player_items, session.character_id, now));
				}
				if (attached->usage_count != 0)
				{
					session.item_usage_counts[row_id] = attached->usage_count;
				}
				if (attached->affix.has_value())
				{
					session.item_affixes[row_id] = *attached->affix; // HB-0840: the affix travels with the row
				}
				enlist_inventory_item(session, item, item_origin::mailed);
				if (attached->affix.has_value())
				{
					static_cast<void>(resolve_item_affix(session, session.inventory.back()));
				}
				else
				{
					ledger_move(unit, letter_of(letter->id), bag_of(session.character_id), def->id, quantity,
					            ledger_move_kind::mail_take); // HB-0887 (a whole type posts nothing)
				}
			}
			const bool remainder_stays = attached->item.quantity < static_cast<std::uint32_t>(quantity);
			if (!remainder_stays)
			{
				taken = std::format("{}x item {} (row {})", quantity, def->id, row_id);
				letter->attachments.erase(attached);
			}
		}
		const std::int64_t taker = session.character_id;
		const std::uint64_t token = ++m_mail_undo_ids;
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, token]() { runtime->revert_mail_take(token); };
		unit.holds_items = true; // HB-0845: what is taken leaves the bag only once the take has landed
		if (watched_uiid != item_uiid::none)
		{
			watch_handoff(unit, watched_uiid); // after the revert: it runs first, then the verdict reads
		}
		m_mail_takes.emplace(token, std::move(undo));
		static_cast<void>(enqueue_mail_unit(std::move(unit), {taker}, {}, 0));
		// Queued behind the unit: its completion runs once the unit has landed or (after on_refused) been dropped.
		m_persistence.enqueue(read_job{std::string(job_mail_take_settle),
		                               [runtime, token](hb::shared::db::connection&) -> persistence_completion
		                               { return [runtime, token]() { runtime->settle_mail_take(token); }; }});
		log::info("mail audit: '{}' (character {}) TOOK {} from letter {}", session.name, taker, taken, letter->id);
		send_mail_result(session, net::mail_operation::take, net::mail_reason::ok, request.letter_id, {});
		send_inventory_snapshot(session);
		send_mail_letter(session, *letter);
		send_mail_inbox(session);
	}

	void world_runtime::settle_mail_take(std::uint64_t token)
	{
		const auto found = m_mail_takes.find(token);
		if (found == m_mail_takes.end())
		{
			return; // refused, and already put back
		}
		const std::int64_t character_id = found->second.character_id;
		m_mail_takes.erase(found);
		release_mail_parking(character_id);
	}

	bool world_runtime::mail_take_in_flight(std::int64_t letter_id) const
	{
		return std::ranges::any_of(m_mail_takes, [letter_id](const auto& entry)
		                           { return entry.second.letter_id == letter_id; });
	}

	void world_runtime::revert_mail_take(std::uint64_t token)
	{
		const auto found = m_mail_takes.find(token);
		if (found == m_mail_takes.end())
		{
			return;
		}
		const mail_take_undo undo = std::move(found->second);
		m_mail_takes.erase(found);
		log::error("mail: the database refused a take of character {} from letter {} - the bag gives it back",
		           undo.character_id, undo.letter_id);
		client_session* session = find_session_by_character(undo.character_id);
		const bag_mark corrected_from = mark_bag_of(undo.character_id);
		write_unit fix = atomic_unit(unit_mail_take_revert);
		if (undo.kind == mail_take_kind::row)
		{
			// The row never left the letter (the table keeps a mail_letter_id row at location 3): only the bag drops it.
			const std::uint64_t row_id = undo.attachment.item.id;
			if (session != nullptr && find_inventory_item(*session, row_id) != session->inventory.end())
			{
				session->item_usage_counts.erase(row_id);
				erase_inventory_item(*session, row_id, item_departure::mailed);
			}
		}
		else
		{
			const item_definition* def = m_items.definition_of(undo.item_id);
			const std::int64_t missing =
				def != nullptr
					? withdraw_bag_units(undo.character_id, undo.account_id, *def, undo.added, undo.unlanded_row_id, fix)
					: undo.added;
			if (missing > 0)
			{
				// Spent before the refusal came back: the letter keeps only what the bag could give back.
				log::error("mail: character {} spent {} of item {} taken from letter {} before the take was refused - the "
				           "letter keeps that much less",
				           undo.character_id, missing, undo.item_id, undo.letter_id);
				if (undo.kind == mail_take_kind::gold)
				{
					fix.ops.push_back(mail_letter_update(
						undo.letter_id, {{"gold", std::max<std::int64_t>(0, undo.letter_gold - missing)}}));
				}
				else
				{
					const std::int64_t left = static_cast<std::int64_t>(undo.attachment.item.quantity) - missing;
					const std::uint64_t row_id = undo.attachment.item.id;
					write_op shortened = left > 0 ? mail_item_row_update(row_id, undo.letter_id, {{"quantity", left}})
					                              : mail_item_row_remove(row_id, undo.letter_id);
					shortened.must_match = false; // a letter gone meanwhile must not refuse the bag's correction
					fix.ops.push_back(std::move(shortened));
				}
			}
		}
		// The fix first, then the inbox read behind it: the read sees the letter as the fix left it.
		guard_correction(fix, corrected_from); // HB-0845
		static_cast<void>(enqueue_mail_unit(std::move(fix), {undo.character_id}, {}, 0));
		release_mail_parking(undo.character_id);
		if (session != nullptr)
		{
			send_inventory_snapshot(*session);
		}
		reload_mail_after_refusal(undo.character_id, "take");
	}

	// --- the bag stacks a refusal corrects ---

	std::int64_t world_runtime::withdraw_bag_units(std::int64_t character_id, std::int64_t account_id,
	                                               const item_definition& def, std::int64_t amount,
	                                               std::uint64_t unlanded_row_id, write_unit& fix, item_departure departure)
	{
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const std::int64_t now = unix_time::to_db(stamp);
		if (client_session* session = find_session_by_character(character_id))
		{
			const auto held = std::ranges::find_if(session->inventory, [&def](const hb::shared::net::inventory_item& row)
			                                       {
				                                       return row.location == location_inventory &&
				                                              static_cast<int>(row.item_id) == def.id;
			                                       });
			if (held == session->inventory.end())
			{
				return amount;
			}
			const hb::shared::net::inventory_item before = *held;
			const std::int64_t taken = std::min<std::int64_t>(amount, before.quantity);
			const std::int64_t left = static_cast<std::int64_t>(before.quantity) - taken;
			if (before.id == unlanded_row_id)
			{
				// Its row never landed: the bag drops it, and what stays (gained since) is minted afresh.
				erase_inventory_item(*session, before.id, departure);
				if (left > 0)
				{
					static_cast<void>(grant_item(*session, def, static_cast<int>(left), before.current_durability,
					                             m_item_ids, stamp, fix, item_origin::mailed, before.is_soulbound != 0,
					                             before.color_id));
				}
			}
			else if (left <= 0)
			{
				erase_inventory_item(*session, before.id, departure);
				fix.ops.push_back(item_row_remove(before.id));
			}
			else
			{
				held->quantity = static_cast<std::uint32_t>(left);
				fix.ops.push_back(item_row_update(before.id, {{"quantity", left}, {"last_updated", now}}));
			}
			return amount - taken;
		}
		const auto parked_bag = m_mail_parked.find(character_id);
		if (parked_bag == m_mail_parked.end() || !parked_bag->second.contains(def.id))
		{
			log::error("mail: character {} left without its item {} stack parked - {} unit(s) cannot be taken back",
			           character_id, def.id, amount);
			return amount;
		}
		std::optional<hb::shared::net::inventory_item>& parked = parked_bag->second[def.id];
		if (!parked.has_value())
		{
			return amount;
		}
		const std::int64_t taken = std::min<std::int64_t>(amount, parked->quantity);
		const std::int64_t left = static_cast<std::int64_t>(parked->quantity) - taken;
		if (parked->id == unlanded_row_id)
		{
			mint_parked_stack(character_id, account_id, def, parked, left, fix);
		}
		else if (left <= 0)
		{
			fix.ops.push_back(item_row_remove(parked->id));
			parked.reset();
		}
		else
		{
			parked->quantity = static_cast<std::uint32_t>(left);
			fix.ops.push_back(item_row_update(parked->id, {{"quantity", left}, {"last_updated", now}}));
		}
		return amount - taken;
	}

	std::int64_t world_runtime::deposit_bag_units(std::int64_t character_id, std::int64_t account_id,
	                                              const item_definition& def, std::int64_t amount, write_unit& fix,
	                                              item_origin origin)
	{
		if (amount <= 0)
		{
			return 0;
		}
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		if (client_session* session = find_session_by_character(character_id))
		{
			const int granted = grant_item(*session, def, static_cast<int>(amount), def.max_durability, m_item_ids,
			                               stamp, fix, origin);
			return amount - granted;
		}
		const auto parked_bag = m_mail_parked.find(character_id);
		if (parked_bag == m_mail_parked.end() || !parked_bag->second.contains(def.id))
		{
			log::error("mail: character {} left without its item {} stack parked - {} unit(s) cannot be given back",
			           character_id, def.id, amount);
			return amount;
		}
		std::optional<hb::shared::net::inventory_item>& parked = parked_bag->second[def.id];
		const std::int64_t cap = stack_cap(def);
		if (!parked.has_value())
		{
			const std::int64_t put = std::min(amount, cap);
			mint_parked_stack(character_id, account_id, def, parked, put, fix);
			return amount - put;
		}
		const std::int64_t add = std::min(amount, std::max<std::int64_t>(0, cap - parked->quantity));
		if (add > 0)
		{
			parked->quantity = static_cast<std::uint32_t>(parked->quantity + add);
			fix.ops.push_back(item_row_update(parked->id, {{"quantity", static_cast<std::int64_t>(parked->quantity)},
			                                                 {"last_updated", unix_time::to_db(stamp)}}));
		}
		return amount - add;
	}

	void world_runtime::mint_parked_stack(std::int64_t character_id, std::int64_t account_id, const item_definition& def,
	                                      std::optional<hb::shared::net::inventory_item>& parked, std::int64_t quantity,
	                                      write_unit& fix)
	{
		if (quantity <= 0)
		{
			parked.reset();
			return;
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		hb::shared::net::inventory_item row;
		if (parked.has_value())
		{
			row = *parked;
		}
		else
		{
			// A new stack goes where the next bag intake would have gone when the character left.
			const auto free_slot = m_mail_parked_slots.find(character_id);
			const bag_slot slot = free_slot != m_mail_parked_slots.end() ? free_slot->second
			                                                                   : bag_slot{inventory_center_x, inventory_center_y};
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.location = location_inventory;
			row.pos_x = static_cast<std::int16_t>(slot.x);
			row.pos_y = static_cast<std::int16_t>(slot.y);
			row.pos_z = static_cast<std::uint16_t>(slot.z);
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
		}
		const std::int64_t row_id = m_item_ids.row_ids.take();
		row.id = static_cast<std::uint64_t>(row_id);
		row.quantity = static_cast<std::uint32_t>(quantity);
		// a stack (one bag stack per item id): no link
		static_cast<void>(queue_item_row_insert(
			fix, def, false, row_id, item_uiid::none,
			{{"account_id", account_id},
			 {"character_id", character_id},
			 {"item_id", static_cast<std::int64_t>(def.id)},
			 {"quantity", quantity},
			 {"location", static_cast<std::int64_t>(location_inventory)},
			 {"pos_x", static_cast<std::int64_t>(row.pos_x)},
			 {"pos_y", static_cast<std::int64_t>(row.pos_y)},
			 {"pos_z", static_cast<std::int64_t>(row.pos_z)},
			 {"current_durability", static_cast<std::int64_t>(row.current_durability)},
			 {"is_soulbound", static_cast<std::int64_t>(row.is_soulbound)},
			 {"color_id", static_cast<std::int64_t>(row.color_id)},
			 {"obtained_when", now},
			 {"last_updated", now}}));
		parked = row;
	}

	void world_runtime::park_mail_bag(const client_session& session)
	{
		const std::int64_t character_id = session.character_id;
		std::unordered_set<int> item_ids;
		for (const auto& [token, take] : m_mail_takes)
		{
			if (take.character_id == character_id && take.kind != mail_take_kind::row)
			{
				item_ids.insert(take.item_id);
			}
		}
		for (const auto& [letter_id, send] : m_mail_sends)
		{
			if (send.sender_id == character_id)
			{
				item_ids.insert(m_items.gold_item_id());
			}
		}
		if (escrowed_gold(character_id) > 0)
		{
			item_ids.insert(m_items.gold_item_id()); // HB-0885: a sale in flight - its refusal takes the credit from here
		}
		for (const auto& [token, flight] : m_warehouse_in_flight)
		{
			if (flight.character_id == character_id)
			{
				item_ids.insert(flight.item_ids.begin(), flight.item_ids.end()); // HB-0896: its undo corrects from here
			}
		}
		if (item_ids.empty())
		{
			return;
		}
		// Rewritten as they stand, behind every unit the session queued: whatever a refusal finds later, the table holds
		// these values, and the refusal corrects them from here.
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		auto& parked = m_mail_parked[character_id];
		m_mail_parked_slots[character_id] = next_bag_slot(session);
		write_unit unit;
		unit.label = std::string(unit_mail_park);
		for (const int item_id : item_ids)
		{
			const hb::shared::net::inventory_item* held = bag_stack_of(session, item_id);
			parked[item_id] = held != nullptr ? std::optional<hb::shared::net::inventory_item>(*held) : std::nullopt;
			if (held != nullptr)
			{
				unit.ops.push_back(item_row_update(
					held->id, {{"quantity", static_cast<std::int64_t>(held->quantity)}, {"last_updated", now}}));
			}
		}
		static_cast<void>(enqueue_mail_unit(std::move(unit), {character_id}, {}, 0));
	}

	void world_runtime::release_mail_parking(std::int64_t character_id)
	{
		const bool takes_left = std::ranges::any_of(m_mail_takes, [character_id](const auto& entry)
		                                            { return entry.second.character_id == character_id; });
		const bool sends_left = std::ranges::any_of(m_mail_sends, [character_id](const auto& entry)
		                                            { return entry.second.sender_id == character_id; });
		const bool warehouse_left = std::ranges::any_of(m_warehouse_in_flight, [character_id](const auto& entry)
		                                                { return entry.second.character_id == character_id; });
		if (!takes_left && !sends_left && !warehouse_left && escrowed_gold(character_id) <= 0)
		{
			m_mail_parked.erase(character_id);
			m_mail_parked_slots.erase(character_id);
		}
	}

	void world_runtime::delete_mail_letter(client_session& session, std::uint64_t letter_id)
	{
		namespace net = hb::shared::net;
		const auto answer = [&session, letter_id](net::mail_reason reason)
		{
			send_mail_result(session, net::mail_operation::delete_letter, reason, letter_id, {});
		};
		mail_letter_record* letter = find_held_letter(session, static_cast<std::int64_t>(letter_id));
		if (letter == nullptr)
		{
			answer(net::mail_reason::letter_gone);
			return;
		}
		if (letter->pending || mail_take_in_flight(letter->id))
		{
			answer(net::mail_reason::try_again);
			return;
		}
		const bool bare = letter->gold <= 0 && letter->attachments.empty();
		if (!bare && !mail_letter_returnable(*letter))
		{
			answer(net::mail_reason::take_attachments_first);
			return;
		}
		std::optional<mail_letter_record> taken = take_held_letter(session, letter->id);
		answer(net::mail_reason::ok);
		if (!bare)
		{
			// User ruling 2026-10-16: confirmed on the client, then the letter and its attachments go home (the return
			// sends the holder its unread count and inbox).
			return_mail_letter(&session, std::move(*taken));
			return;
		}
		const std::int64_t holder = session.character_id;
		write_unit unit = single_statement_unit(unit_mail_delete, mail_letter_remove(taken->id));
		unit.atomic = true;
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, holder]() { runtime->reload_mail_after_refusal(holder, "delete"); };
		enqueue_mail_unit(std::move(unit), {holder}, {}, 0);
		send_mail_unread(session);
		send_mail_inbox(session);
	}

	// --- send ---

	std::optional<hb::shared::net::mail_reason> world_runtime::mail_text_refusal(std::string_view subject,
	                                                                           std::string_view body)
	{
		namespace net = hb::shared::net;
		namespace rich_text = hb::shared::game::rich_text;
		if (subject.size() > net::mail_subject_wire_size || body.size() > net::mail_body_wire_size)
		{
			return net::mail_reason::text_too_long;
		}
		const auto printable = [](char raw)
		{
			const auto byte = static_cast<std::uint8_t>(raw);
			return byte >= hb::shared::ascii::printable_first && byte <= hb::shared::ascii::printable_last;
		};
		if (!std::ranges::all_of(subject, printable))
		{
			return net::mail_reason::text_invalid; // no line break in a subject
		}
		std::size_t line_breaks = 0;
		for (const char raw : body)
		{
			if (raw == '\n')
			{
				++line_breaks;
				continue;
			}
			if (!printable(raw))
			{
				return net::mail_reason::text_invalid; // a CR, a tab or anything past ASCII
			}
		}
		if (line_breaks > net::mail_body_max_line_breaks)
		{
			return net::mail_reason::text_invalid;
		}
		if (rich_text::visible_length(subject, rich_text::typed_syntax) > net::mail_subject_visible_size ||
		    rich_text::visible_length(body, rich_text::typed_syntax) > net::mail_body_visible_size)
		{
			return net::mail_reason::text_too_long;
		}
		return std::nullopt;
	}

	bool world_runtime::mail_item_may_travel(const item_definition& def, const hb::shared::net::inventory_item& instance,
	                                         bool same_account)
	{
		if (item_may_leave(def, instance))
		{
			return true;
		}
		// Account-bound by type travels inside the account; an instance bound to its character never does.
		return same_account && def.bind_type == static_cast<int>(hb::shared::game::item_bind::account_bound) &&
		       instance.is_soulbound == 0;
	}

	std::optional<hb::shared::net::mail_reason> world_runtime::mail_sender_refusal(
		const client_session& sender, const hb::shared::net::mail_send_request& request) const
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		const bool as_gm = request.as_gm != 0;
		if (as_gm && !sender.gm_mode)
		{
			return net::mail_reason::not_gm;
		}
		if (!as_gm && sender.entity.get_faction() == game::faction::traveler)
		{
			return net::mail_reason::traveler;
		}
		if (!game::is_valid_name(request.recipient_name))
		{
			return net::mail_reason::no_such_character; // no character can carry it, so no read is needed
		}
		if (hb::shared::ascii::iequals(request.recipient_name, sender.name))
		{
			return net::mail_reason::self;
		}
		if (const std::optional<net::mail_reason> text = mail_text_refusal(request.subject, request.body))
		{
			return text;
		}
		if (request.gold < 0 || request.gold > static_cast<std::int64_t>(unlimited_stack_cap))
		{
			return net::mail_reason::not_enough_gold; // more than any purse holds
		}
		if (request.item_row_ids.size() + (request.gold > 0 ? 1 : 0) > net::max_mail_attachments)
		{
			return net::mail_reason::too_many_attachments;
		}
		std::unordered_set<std::uint64_t> seen;
		for (const std::uint64_t row_id : request.item_row_ids)
		{
			const auto found = std::ranges::find_if(sender.inventory, [row_id](const hb::shared::net::inventory_item& held)
			                                        { return held.id == row_id; });
			const item_definition* def = found != sender.inventory.end()
			                                 ? m_items.definition_of(static_cast<int>(found->item_id))
			                                 : nullptr;
			// A bag item, named once, never the gold stack (gold travels in the gold field).
			if (!seen.insert(row_id).second || def == nullptr || found->location != location_inventory ||
			    def->id == m_items.gold_item_id())
			{
				return net::mail_reason::item_missing;
			}
			if (item_frozen(uiid_of(*found)))
			{
				return net::mail_reason::try_again; // HB-0885: held for a verdict
			}
			if (!mail_item_may_travel(*def, *found, true))
			{
				return net::mail_reason::item_bound; // the account exception is judged against the recipient
			}
		}
		const std::int64_t postage = as_gm ? 0 : net::mail_postage_gold;
		if (spendable_gold(sender) < request.gold + postage)
		{
			return net::mail_reason::not_enough_gold;
		}
		return std::nullopt;
	}

	std::optional<hb::shared::net::mail_reason> world_runtime::mail_recipient_refusal(
		const client_session& sender, const hb::shared::net::mail_send_request& request,
		const mail_recipient& recipient) const
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		if (recipient.character_id == sender.character_id)
		{
			return net::mail_reason::self;
		}
		if (request.as_gm == 0)
		{
			// Player mail stays inside one faction; a traveler receives none (GM and system mail reach anyone).
			const auto side = static_cast<std::uint8_t>(sender.entity.get_faction());
			if (recipient.side == static_cast<std::uint8_t>(game::faction::traveler) || recipient.side != side)
			{
				return net::mail_reason::other_faction;
			}
			if (recipient.ignores_sender)
			{
				return net::mail_reason::cannot_receive;
			}
			if (recipient.player_letters >= net::max_mail_player_letters)
			{
				return net::mail_reason::inbox_full;
			}
		}
		const bool same_account = recipient.account_id == sender.account_id;
		for (const std::uint64_t row_id : request.item_row_ids)
		{
			const auto found = std::ranges::find_if(sender.inventory, [row_id](const hb::shared::net::inventory_item& held)
			                                        { return held.id == row_id; });
			const item_definition* def = found != sender.inventory.end()
			                                 ? m_items.definition_of(static_cast<int>(found->item_id))
			                                 : nullptr;
			if (def == nullptr)
			{
				return net::mail_reason::item_missing;
			}
			if (!mail_item_may_travel(*def, *found, same_account))
			{
				return net::mail_reason::item_bound;
			}
		}
		return std::nullopt;
	}

	world_runtime::mail_recipient world_runtime::mail_recipient_of(const client_session& recipient,
	                                                               const client_session& sender)
	{
		mail_recipient resolved;
		resolved.character_id = recipient.character_id;
		resolved.account_id = recipient.account_id;
		resolved.name = recipient.name;
		resolved.side = static_cast<std::uint8_t>(recipient.entity.get_faction());
		resolved.ignores_sender = is_ignoring(recipient, sender);
		resolved.player_letters = counted_player_letters(recipient);
		return resolved;
	}

	void world_runtime::begin_mail_send(client_session& sender, const hb::shared::net::mail_send_request& request)
	{
		namespace net = hb::shared::net;
		if (const std::optional<net::mail_reason> refused = mail_sender_refusal(sender, request))
		{
			send_mail_result(sender, net::mail_operation::send, *refused, 0, request.recipient_name);
			return;
		}
		const client_session* online = find_session_by_name(request.recipient_name);
		if (online != nullptr && online->mail_loaded)
		{
			finish_mail_send(sender, request, mail_recipient_of(*online, sender));
			return;
		}
		lookup_mail_recipient_for(sender, request);
	}

	void world_runtime::lookup_mail_recipient_for(client_session& sender, const hb::shared::net::mail_send_request& request)
	{
		// One indexed read (characters.name is unique) plus two keyed ones, on the writer in queue order; the send
		// bucket bounds how often. Values only cross; the completion runs on the tick.
		const std::int64_t sender_id = sender.character_id;
		world_runtime* const runtime = this;
		m_persistence.enqueue(read_job{
			std::string(job_mail_lookup),
			[runtime, sender_id, request](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				const mail_lookup_result found = lookup_mail_recipient(source, request.recipient_name, sender_id);
				return [runtime, sender_id, request, found]() { runtime->finish_mail_lookup(sender_id, request, found); };
			}});
	}

	void world_runtime::finish_mail_lookup(std::int64_t sender_id, const hb::shared::net::mail_send_request& request,
	                                       const mail_lookup_result& found)
	{
		namespace net = hb::shared::net;
		client_session* sender = find_session_by_character(sender_id);
		if (sender == nullptr)
		{
			return; // left meanwhile: nothing was taken, so nothing is owed
		}
		const auto refuse = [sender, &request](net::mail_reason reason)
		{
			send_mail_result(*sender, net::mail_operation::send, reason, 0, request.recipient_name);
		};
		if (!mailbox_in_reach(*sender))
		{
			refuse(net::mail_reason::not_at_mailbox);
			return;
		}
		if (found.read_failed)
		{
			refuse(net::mail_reason::try_again);
			return;
		}
		if (!found.target_id.has_value())
		{
			refuse(net::mail_reason::no_such_character);
			return;
		}
		// A recipient who entered (and loaded) during the read is judged by its session, the newer truth.
		const client_session* online = find_session_by_character(*found.target_id);
		if (online != nullptr && online->mail_loaded)
		{
			finish_mail_send(*sender, request, mail_recipient_of(*online, *sender));
			return;
		}
		mail_recipient recipient;
		recipient.character_id = *found.target_id;
		recipient.account_id = found.target_account_id;
		recipient.name = found.target_name;
		recipient.side = found.target_side;
		recipient.ignores_sender = found.ignores_sender;
		// Letters to it still in flight landed after the read was queued: the read could not count them.
		recipient.player_letters = found.player_letters + in_flight_player_letters(*found.target_id);
		if (online != nullptr)
		{
			// Entered with its load in flight: its own session is the newer faction and ignore list.
			const mail_recipient live = mail_recipient_of(*online, *sender);
			recipient.side = live.side;
			recipient.ignores_sender = live.ignores_sender;
		}
		finish_mail_send(*sender, request, recipient);
	}

	void world_runtime::finish_mail_send(client_session& sender, const hb::shared::net::mail_send_request& request,
	                                     const mail_recipient& recipient)
	{
		namespace net = hb::shared::net;
		std::optional<net::mail_reason> refused = mail_sender_refusal(sender, request);
		// HB-0629: checked again here, where the items leave - an offline recipient's lookup completes later
		if (!refused.has_value() && !items_may_leave(sender, "mail send"))
		{
			refused = net::mail_reason::try_again;
		}
		if (!refused.has_value())
		{
			refused = mail_recipient_refusal(sender, request, recipient);
		}
		if (refused.has_value())
		{
			const std::string_view shown =
				recipient.name.empty() ? std::string_view(request.recipient_name) : std::string_view(recipient.name);
			send_mail_result(sender, net::mail_operation::send, *refused, 0, shown);
			return;
		}
		deliver_player_mail(sender, request, recipient);
	}

	void world_runtime::deliver_player_mail(client_session& sender, const hb::shared::net::mail_send_request& request,
	                                        const mail_recipient& recipient)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		const bool as_gm = request.as_gm != 0;
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const std::int64_t now = unix_time::to_db(stamp);
		const std::int64_t postage = as_gm ? 0 : net::mail_postage_gold;
		// Planned before anything moves: a shortfall (impossible after the rules) sends nothing and charges nothing.
		const std::optional<std::vector<gold_debit_step>> debit =
			plan_currency_debit(sender, m_items.gold_item_id(), request.gold + postage);
		if (!debit.has_value())
		{
			send_mail_result(sender, net::mail_operation::send, net::mail_reason::not_enough_gold, 0, recipient.name);
			return;
		}
		// HB-0887: nothing leaves the bag beyond what the ledger holds, summed per type
		const ledger_account bag = bag_of(sender.character_id);
		const int gold_id = m_items.gold_item_id();
		std::map<int, std::int64_t> leaving{{gold_id, request.gold + postage}};
		for (const std::uint64_t row_id : request.item_row_ids)
		{
			const auto found = find_inventory_item(sender, row_id);
			if (found != sender.inventory.end() && !sender.item_affixes.contains(row_id))
			{
				leaving[static_cast<int>(found->item_id)] += static_cast<std::int64_t>(found->quantity);
			}
		}
		for (const auto& [item_id, quantity] : leaving)
		{
			if (!ledger_covers(bag, item_id, quantity, cause_of(ledger_move_kind::mail_send)))
			{
				const net::mail_reason reason =
					item_id == gold_id ? net::mail_reason::not_enough_gold : net::mail_reason::item_missing;
				send_mail_result(sender, net::mail_operation::send, reason, 0, recipient.name);
				return;
			}
		}

		mail_letter_record letter;
		letter.id = m_mail_letter_ids.take();
		letter.holder_character_id = recipient.character_id;
		letter.sender_kind = as_gm ? net::mail_sender_kind::gm : net::mail_sender_kind::player;
		letter.sender_character_id = sender.character_id;
		letter.sender_account_id = sender.account_id;
		letter.sender_name = sender.name;
		letter.subject = request.subject;
		letter.body = request.body;
		letter.gold = request.gold;
		letter.sent_at = now;
		if (!as_gm)
		{
			letter.expires_at = now + net::mail_expiry_seconds; // GM mail never expires
		}
		letter.pending = true;

		mail_send_undo undo;
		undo.sender_id = sender.character_id;
		undo.sender_account_id = sender.account_id;
		undo.recipient_id = recipient.character_id;
		undo.letter_id = letter.id;
		undo.recipient_name = recipient.name;
		undo.as_gm = as_gm;

		// ONE unit: the letter first (the items' key names it), then each item moved, the debit and the town's tax.
		write_unit unit = atomic_unit(unit_mail_send);
		unit.ops.push_back(mail_letter_insert(letter));
		m_ledger.mark_loaded(letter_of(letter.id)); // HB-0887: a new holder
		std::vector<item_uiid> watched_uiids; // HB-0885: the whole items whose hand-off a refusal sends to the verdict
		for (const std::uint64_t row_id : request.item_row_ids)
		{
			const auto found = find_inventory_item(sender, row_id);
			mail_attachment attached;
			attached.item = *found;
			const auto used = sender.item_usage_counts.find(row_id);
			attached.usage_count = used != sender.item_usage_counts.end() ? used->second : 0;
			attached.affix = item_affix_of(sender, row_id); // HB-0840: the row's columns stay; memory keeps the roll
			undo.items.push_back(attached); // the bag row as it left
			attached.item.location = static_cast<std::uint8_t>(game::item_location::mail);
			attached.item.worn_slot = 0;
			attached.item.pos_x = 0;
			attached.item.pos_y = 0;
			attached.item.pos_z = 0;
			hb::shared::db::fields moved{{"character_id", recipient.character_id},
			                             {"account_id", recipient.account_id},
			                             {"location", static_cast<std::int64_t>(game::item_location::mail)},
			                             {std::string(mail_letter_id_column), letter.id},
			                             {"worn_slot", std::int64_t{0}},
			                             {"pos_x", std::int64_t{0}},
			                             {"pos_y", std::int64_t{0}},
			                             {"pos_z", std::int64_t{0}},
			                             {"usage_count", static_cast<std::int64_t>(attached.usage_count)},
			                             {"last_updated", now}};
			if (attached.item.max_durability > 0)
			{
				// wear the bag held but had not flushed travels with the row
				moved["current_durability"] = static_cast<std::int64_t>(attached.item.current_durability);
			}
			write_op moved_row = item_row_update(row_id, std::move(moved));
			if (is_whole_held(sender, *found))
			{
				// HB-0885: the row (and its link) moves only while the sender still holds it; last touched by the sender
				const item_uiid uiid = uiid_of(*found);
				moved_row.condition["character_id"] = sender.character_id;
				moved_row.must_match = true;
				unit.ops.push_back(provenance_handoff(uiid, item_holder::player_items, item_holder::player_items,
				                                      sender.character_id, now));
				watched_uiids.push_back(uiid);
			}
			unit.ops.push_back(std::move(moved_row));
			if (!attached.affix.has_value())
			{
				ledger_move(unit, bag, letter_of(letter.id), static_cast<int>(attached.item.item_id), attached.item.quantity,
				            ledger_move_kind::mail_send); // HB-0887 (a whole type posts nothing)
			}
			sender.worn_item_row_ids.erase(row_id);
			sender.durability_unsent.erase(row_id);
			sender.item_usage_counts.erase(row_id);
			erase_inventory_item(sender, row_id, item_departure::mailed);
			letter.attachments.push_back(std::move(attached));
		}
		undo.refund_gold = request.gold + postage;
		for (const gold_debit_step& step : *debit)
		{
			if (step.left <= 0)
			{
				undo.spent_gold_row_ids.push_back(step.row_id);
			}
		}
		queue_gold_debit(*debit, stamp, unit);
		apply_gold_debit(sender, *debit); // HB-0794: its gold reaches the statistics in settle_mail_send
		ledger_move(unit, bag, letter_of(letter.id), m_items.gold_item_id(), request.gold, ledger_move_kind::mail_send);
		std::int64_t postage_taxed = 0;
		if (postage > 0)
		{
			// The tax share goes to the SENDER's town, whatever map the mailbox stands on (HB-0605 ruling).
			const game::faction side = sender.entity.get_faction();
			if (side == game::faction::aresden || side == game::faction::elvine)
			{
				undo.town = side;
				const std::int64_t before = m_town_treasuries[side].gold;
				postage_taxed = credit_city_tax(side, postage, unit);
				undo.town_gold = m_town_treasuries[side].gold - before;
				ledger_move(unit, bag, treasury_of(side), m_items.gold_item_id(), postage_taxed, ledger_move_kind::tax);
			}
		}
		ledger_burn(unit, bag, m_items.gold_item_id(), postage - postage_taxed, ledger_sink::postage); // HB-0887
		const std::int64_t letter_id = letter.id;
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, letter_id]() { runtime->revert_mail_send(letter_id); };
		for (const item_uiid uiid : watched_uiids)
		{
			watch_handoff(unit, uiid); // after the revert: it runs first, then the verdict reads
		}
		m_mail_sends.emplace(letter_id, std::move(undo));
		static_cast<void>(enqueue_mail_unit(std::move(unit), {sender.character_id, recipient.character_id},
		                                    {recipient.character_id}, letter_id));
		log::info("mail audit: '{}' (character {}) SENT letter {} to '{}' (character {}){}: {} gold, {} item(s), postage {}",
		          sender.name, sender.character_id, letter_id, recipient.name, recipient.character_id,
		          as_gm ? " as GM" : "", letter.gold, letter.attachments.size(), postage);
		place_arrived_letter(std::move(letter));
		// The bag shows the debit now; the result waits for the unit (settle_mail_send), so a draft is never cleared
		// for a letter the database then refuses.
		send_inventory_snapshot(sender);
	}

	void world_runtime::settle_mail_send(std::int64_t letter_id)
	{
		namespace net = hb::shared::net;
		const auto found = m_mail_sends.find(letter_id);
		if (found == m_mail_sends.end())
		{
			return; // not a send, or refused and already answered
		}
		const std::int64_t sender_id = found->second.sender_id;
		const std::string recipient_name = found->second.recipient_name;
		// HB-0794: counted once the database took the letter; a sender gone offline meanwhile has no live statistics.
		m_statistics.add(sender_id, statistic::mail_sent);
		if (found->second.refund_gold > 0)
		{
			m_statistics.add(sender_id, statistic::gold_spent, static_cast<std::uint64_t>(found->second.refund_gold));
		}
		m_mail_sends.erase(found);
		release_mail_parking(sender_id);
		client_session* sender = find_session_by_character(sender_id);
		if (sender == nullptr)
		{
			return;
		}
		send_mail_result(*sender, net::mail_operation::send, net::mail_reason::ok, 0, recipient_name);
		send_mail_inbox(*sender);
	}

	std::size_t world_runtime::in_flight_player_letters(std::int64_t recipient_id) const
	{
		return static_cast<std::size_t>(std::ranges::count_if(m_mail_sends, [recipient_id](const auto& entry)
		                                                      {
			                                                      return entry.second.recipient_id == recipient_id &&
			                                                             !entry.second.as_gm;
		                                                      }));
	}

	void world_runtime::revert_mail_send(std::int64_t letter_id)
	{
		namespace net = hb::shared::net;
		const auto found = m_mail_sends.find(letter_id);
		if (found == m_mail_sends.end())
		{
			return;
		}
		const mail_send_undo undo = std::move(found->second);
		m_mail_sends.erase(found);
		log::warning("mail: the database refused letter {} from character {} to character {} - put back", undo.letter_id,
		             undo.sender_id, undo.recipient_id);
		if (client_session* recipient = find_session_by_character(undo.recipient_id))
		{
			if (take_held_letter(*recipient, undo.letter_id).has_value() && recipient->mail_loaded)
			{
				send_mail_unread(*recipient);
				if (mailbox_in_reach(*recipient))
				{
					send_mail_inbox(*recipient);
				}
			}
		}
		const bag_mark corrected_from = mark_bag_of(undo.sender_id);
		write_unit fix = atomic_unit(unit_mail_send_revert);
		if (undo.town.has_value() && undo.town_gold > 0)
		{
			town_treasury& held = m_town_treasuries[*undo.town];
			held.gold = std::max<std::int64_t>(0, held.gold - undo.town_gold);
			deposit_town_gold(undo.town, 0, fix); // the treasury's absolute values, the tax taken out again
		}
		client_session* sender = find_session_by_character(undo.sender_id);
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		if (sender != nullptr)
		{
			// The rows never moved: they come back into the session, each into a free place as any bag intake.
			for (const mail_attachment& attached : undo.items)
			{
				if (find_inventory_item(*sender, attached.item.id) != sender->inventory.end())
				{
					continue;
				}
				const bag_slot slot = next_bag_slot(*sender);
				hb::shared::net::inventory_item item = attached.item;
				item.pos_x = static_cast<std::int16_t>(slot.x);
				item.pos_y = static_cast<std::int16_t>(slot.y);
				item.pos_z = static_cast<std::uint16_t>(slot.z);
				fix.ops.push_back(item_row_update(item.id, {{"pos_x", static_cast<std::int64_t>(slot.x)},
				                                              {"pos_y", static_cast<std::int64_t>(slot.y)},
				                                              {"pos_z", static_cast<std::int64_t>(slot.z)},
				                                              {"last_updated", now}}));
				if (attached.usage_count != 0)
				{
					sender->item_usage_counts[item.id] = attached.usage_count;
				}
				if (attached.affix.has_value())
				{
					sender->item_affixes[item.id] = *attached.affix; // HB-0840
				}
				enlist_inventory_item(*sender, item, item_origin::mailed);
			}
		}
		// Gone, the rows stand where they were: nothing touched them after the bag let them go.
		// A gold stack the debit removed still stands in the table: it goes, and the refund lands on today's stack (the
		// session's, or the one parked when the sender left).
		for (const std::uint64_t row_id : undo.spent_gold_row_ids)
		{
			if (sender == nullptr || find_inventory_item(*sender, row_id) == sender->inventory.end())
			{
				fix.ops.push_back(item_row_remove(row_id));
			}
		}
		const item_definition* gold = m_items.definition_of(m_items.gold_item_id());
		const std::int64_t unpaid =
			gold != nullptr ? deposit_bag_units(undo.sender_id, undo.sender_account_id, *gold, undo.refund_gold, fix)
			                : undo.refund_gold;
		if (unpaid > 0)
		{
			log::error("mail: character {} was refunded {} of {} gold for refused letter {}", undo.sender_id,
			           undo.refund_gold - unpaid, undo.refund_gold, undo.letter_id);
		}
		guard_correction(fix, corrected_from); // HB-0845
		enqueue_player_unit(undo.sender_id, std::move(fix));
		release_mail_parking(undo.sender_id);
		if (sender != nullptr)
		{
			send_inventory_snapshot(*sender);
			send_mail_result(*sender, net::mail_operation::send, net::mail_reason::try_again, 0, undo.recipient_name);
		}
	}

	// --- bag overflow (HB-0536) ---

	std::size_t world_runtime::mail_bag_overflow(client_session& session)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		const int excess = bag_slots_used(session) - bag_slot_ceiling();
		if (excess <= 0)
		{
			return 0;
		}
		// The newest rows first (the highest row id), until the slots they hold cover the excess.
		std::vector<net::inventory_item> candidates;
		for (const net::inventory_item& item : session.inventory)
		{
			if (item.location == location_inventory)
			{
				candidates.push_back(item);
			}
		}
		std::ranges::sort(candidates, [](const net::inventory_item& a, const net::inventory_item& b)
		                  { return a.id > b.id; });
		const ledger_account bag = bag_of(session.character_id);
		std::map<int, std::int64_t> covered; // stack units already picked, by type: the ledger must hold them all
		std::vector<net::inventory_item> leaving;
		int freed = 0;
		for (const net::inventory_item& item : candidates)
		{
			if (freed >= excess)
			{
				break;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			const int slots = row_slots(def, static_cast<int>(item.quantity));
			if (def == nullptr || slots <= 0 || !mail_item_may_travel(*def, item, true))
			{
				continue; // currency holds no slot; a character-bound item never travels: it stays
			}
			if (is_whole_held(session, item) && item_frozen(uiid_of(item)))
			{
				continue; // held for a verdict: it stays for a later login
			}
			if (!session.item_affixes.contains(item.id))
			{
				const std::int64_t wanted = covered[def->id] + static_cast<std::int64_t>(item.quantity);
				if (!ledger_covers(bag, def->id, wanted, cause_of(ledger_move_kind::mail_send)))
				{
					log::warning("bag: character {} row {} ({}x item {}) is past the ceiling but the bag ledger holds "
					             "less - kept",
					             session.character_id, item.id, item.quantity, def->id);
					continue;
				}
				covered[def->id] = wanted;
			}
			freed += slots;
			leaving.push_back(item);
		}
		if (leaving.empty())
		{
			return 0;
		}
		log::warning("bag: '{}' (character {}) holds {} slot(s), past the ceiling {} - the newest {} row(s) mailed back",
		             session.name, session.character_id, bag_slots_used(session), bag_slot_ceiling(), leaving.size());
		return mail_bag_rows_home(session, leaving, items_returned_subject, bag_overflow_body);
	}

	std::size_t world_runtime::mail_bag_rows_home(client_session& session,
	                                              const std::vector<hb::shared::net::inventory_item>& leaving,
	                                              std::string_view subject, std::string_view body)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const auto mail = static_cast<std::int64_t>(game::item_location::mail);
		const ledger_account bag = bag_of(session.character_id);
		std::size_t letters = 0;
		for (std::size_t first = 0; first < leaving.size(); first += net::max_mail_attachments)
		{
			const std::size_t last = std::min(leaving.size(), first + net::max_mail_attachments);
			mail_letter_record letter;
			letter.id = m_mail_letter_ids.take();
			letter.holder_character_id = session.character_id;
			letter.sender_kind = net::mail_sender_kind::system;
			letter.subject = std::string(subject);
			letter.body = std::string(body);
			letter.sent_at = now;
			letter.pending = true;
			fit_system_text(letter.subject, letter.body, session.character_id);
			bag_overflow_undo undo;
			undo.character_id = session.character_id;
			undo.letter_id = letter.id;
			// ONE unit a letter: the letter first (the items' key names it), then each row moved, the ledger, the hand-offs.
			write_unit unit = atomic_unit(unit_bag_overflow);
			unit.ops.push_back(mail_letter_insert(letter));
			m_ledger.mark_loaded(letter_of(letter.id)); // HB-0887: a new holder
			std::vector<item_uiid> watched_uiids;
			for (std::size_t at = first; at < last; ++at)
			{
				const net::inventory_item& row = leaving[at];
				const std::uint64_t row_id = row.id;
				mail_attachment attached;
				attached.item = row;
				const auto used = session.item_usage_counts.find(row_id);
				attached.usage_count = used != session.item_usage_counts.end() ? used->second : 0;
				attached.affix = item_affix_of(session, row_id);
				undo.items.push_back(attached); // the bag row as it left
				attached.item.location = static_cast<std::uint8_t>(mail);
				attached.item.worn_slot = 0;
				attached.item.pos_x = 0;
				attached.item.pos_y = 0;
				attached.item.pos_z = 0;
				hb::shared::db::fields moved{{"location", mail},
				                             {std::string(mail_letter_id_column), letter.id},
				                             {"worn_slot", std::int64_t{0}},
				                             {"pos_x", std::int64_t{0}},
				                             {"pos_y", std::int64_t{0}},
				                             {"pos_z", std::int64_t{0}},
				                             {"usage_count", static_cast<std::int64_t>(attached.usage_count)},
				                             {"last_updated", now}};
				if (attached.item.max_durability > 0)
				{
					moved["current_durability"] = static_cast<std::int64_t>(attached.item.current_durability);
				}
				write_op moved_row = item_row_update(row_id, std::move(moved));
				if (is_whole_held(session, row))
				{
					// HB-0885: the row keeps its uiid and link; it moves only while the character still holds it
					const item_uiid uiid = uiid_of(row);
					moved_row.condition["character_id"] = session.character_id;
					moved_row.must_match = true;
					unit.ops.push_back(provenance_handoff(uiid, item_holder::player_items, item_holder::player_items,
					                                      session.character_id, now));
					watched_uiids.push_back(uiid);
				}
				unit.ops.push_back(std::move(moved_row));
				if (!attached.affix.has_value())
				{
					ledger_move(unit, bag, letter_of(letter.id), static_cast<int>(attached.item.item_id),
					            attached.item.quantity, ledger_move_kind::mail_send);
				}
				session.worn_item_row_ids.erase(row_id);
				session.durability_unsent.erase(row_id);
				session.item_usage_counts.erase(row_id);
				erase_inventory_item(session, row_id, item_departure::mailed);
				letter.attachments.push_back(std::move(attached));
			}
			const std::int64_t letter_id = letter.id;
			world_runtime* const runtime = this;
			unit.on_refused = [runtime, undo = std::move(undo)]() { runtime->revert_bag_overflow(undo); };
			for (const item_uiid uiid : watched_uiids)
			{
				watch_handoff(unit, uiid); // after the revert: it runs first, then the verdict reads
			}
			static_cast<void>(enqueue_mail_unit(std::move(unit), {session.character_id}, {session.character_id},
			                                    letter_id));
			log::info("bag audit: '{}' (character {}) - letter {} MAILED {} item row(s) home ('{}')", session.name,
			          session.character_id, letter_id, letter.attachments.size(), subject);
			place_arrived_letter(std::move(letter), false); // the caller sends one unread count for all
			++letters;
		}
		send_inventory_snapshot(session);
		return letters;
	}

	void world_runtime::revert_bag_overflow(const bag_overflow_undo& undo)
	{
		log::warning("bag: the database refused letter {} of character {}'s mailed-home rows - its {} row(s) stay in the bag",
		             undo.letter_id, undo.character_id, undo.items.size());
		client_session* session = find_session_by_character(undo.character_id);
		if (session == nullptr)
		{
			return; // the rows never moved in the table: the next entry reads them in the bag
		}
		if (take_held_letter(*session, undo.letter_id).has_value())
		{
			send_mail_unread(*session);
			if (mailbox_in_reach(*session))
			{
				send_mail_inbox(*session);
			}
		}
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		write_unit fix = atomic_unit(unit_bag_overflow);
		for (const mail_attachment& attached : undo.items)
		{
			if (find_inventory_item(*session, attached.item.id) != session->inventory.end())
			{
				continue;
			}
			const bag_slot slot = next_bag_slot(*session);
			hb::shared::net::inventory_item item = attached.item;
			item.pos_x = static_cast<std::int16_t>(slot.x);
			item.pos_y = static_cast<std::int16_t>(slot.y);
			item.pos_z = static_cast<std::uint16_t>(slot.z);
			fix.ops.push_back(item_row_update(item.id, {{"pos_x", static_cast<std::int64_t>(slot.x)},
			                                              {"pos_y", static_cast<std::int64_t>(slot.y)},
			                                              {"pos_z", static_cast<std::int64_t>(slot.z)},
			                                              {"last_updated", now}}));
			if (attached.usage_count != 0)
			{
				session->item_usage_counts[item.id] = attached.usage_count;
			}
			if (attached.affix.has_value())
			{
				session->item_affixes[item.id] = *attached.affix;
			}
			enlist_inventory_item(*session, item, item_origin::mailed);
		}
		enqueue_player_unit(undo.character_id, std::move(fix));
		send_inventory_snapshot(*session);
	}

	// --- system mail ---

	void world_runtime::fit_system_text(std::string& subject, std::string& body, std::int64_t recipient_id)
	{
		namespace net = hb::shared::net;
		if (const std::optional<net::mail_reason> text = mail_text_refusal(subject, body))
		{
			log::error("mail: a system letter to character {} breaks the text rules (reason {}) - sent cut to the byte "
			           "caps",
			           recipient_id, static_cast<int>(*text));
			subject = cut_to(std::move(subject), net::mail_subject_wire_size);
			body = cut_to(std::move(body), net::mail_body_wire_size);
		}
	}

	std::int64_t world_runtime::attach_system_gold_letter(write_unit& unit, std::int64_t recipient_character_id,
	                                                      std::string subject, std::string body, std::int64_t gold,
	                                                      mail_delivered_callback delivered)
	{
		const client_session* online = find_session_by_character(recipient_character_id);
		if (online == nullptr || gold <= 0 || gold > unlimited_stack_cap)
		{
			return 0;
		}
		fit_system_text(subject, body, recipient_character_id);
		return deliver_system_mail(recipient_character_id, online->account_id, subject, body, gold, {},
		                           std::move(delivered), &unit);
	}

	bool world_runtime::send_system_mail(std::int64_t recipient_character_id, std::string subject, std::string body,
	                                     std::int64_t gold, std::vector<mail_grant> items,
	                                     mail_delivered_callback delivered)
	{
		namespace net = hb::shared::net;
		if (recipient_character_id == 0)
		{
			log::error("mail: a system letter named no recipient - not sent");
			return false;
		}
		fit_system_text(subject, body, recipient_character_id);
		gold = std::max<std::int64_t>(0, gold);
		if (const client_session* online = find_session_by_character(recipient_character_id))
		{
			deliver_system_mail(recipient_character_id, online->account_id, subject, body, gold, items,
			                    std::move(delivered));
			return true;
		}
		// Offline: the item rows need the recipient's account, one keyed read off the tick.
		world_runtime* const runtime = this;
		m_persistence.enqueue(read_job{
			std::string(job_mail_account),
			[runtime, recipient_character_id, subject, body, gold, items,
			 delivered](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				bool read_failed = false;
				const std::optional<std::int64_t> account =
					lookup_character_account(source, recipient_character_id, read_failed);
				return [runtime, recipient_character_id, subject, body, gold, items, delivered, account, read_failed]()
				{
					if (!account.has_value())
					{
						log::error("mail: a system letter to character {} was not sent - {}", recipient_character_id,
						           read_failed ? "its account could not be read" : "no such character");
						if (delivered)
						{
							delivered(false);
						}
						return;
					}
					runtime->deliver_system_mail(recipient_character_id, *account, subject, body, gold, items, delivered);
				};
			}});
		return true;
	}

	std::int64_t world_runtime::deliver_system_mail(std::int64_t recipient_id, std::int64_t account_id,
	                                                const std::string& subject, const std::string& body,
	                                                std::int64_t gold, const std::vector<mail_grant>& items,
	                                                mail_delivered_callback delivered, write_unit* shared)
	{
		// A caller's unit takes exactly one letter: no items, and gold within one purse (programmer error otherwise).
		if (shared != nullptr && (!items.empty() || gold <= 0 || gold > unlimited_stack_cap))
		{
			log::error("mail: a system letter to character {} asked for a shared unit but is not exactly one letter "
			           "({} item grant(s), {} gold) - not sent",
			           recipient_id, items.size(), gold);
			return 0;
		}
		std::int64_t shared_letter_id = 0;
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const std::int64_t now = unix_time::to_db(stamp);
		// Each grant as rows of at most a stack, every row one attachment.
		struct planned_row
		{
			const item_definition* def = nullptr;
			int quantity = 0;
			const mail_grant* grant = nullptr;
		};
		std::vector<planned_row> rows;
		for (const mail_grant& grant : items)
		{
			const item_definition* def = m_items.definition_of(grant.item_id);
			if (def == nullptr || grant.quantity <= 0)
			{
				log::error("mail: a system letter to character {} names item {} x{}, which cannot be minted - skipped",
				           recipient_id, grant.item_id, grant.quantity);
				continue;
			}
			const int cap = stack_cap(*def) > 1 ? stack_cap(*def) : 1;
			for (int left = grant.quantity; left > 0; left -= cap)
			{
				rows.push_back(planned_row{def, std::min(left, cap), &grant});
			}
		}
		const std::uint64_t batch_id = ++m_mail_undo_ids;
		mail_system_batch& batch = m_mail_system_batches[batch_id];
		batch.recipient_id = recipient_id;
		batch.delivered = std::move(delivered);
		std::size_t next_row = 0;
		std::int64_t gold_left = gold;
		do
		{
			mail_letter_record letter;
			letter.id = m_mail_letter_ids.take();
			letter.holder_character_id = recipient_id;
			letter.sender_kind = net::mail_sender_kind::system;
			letter.subject = subject;
			letter.body = body;
			letter.sent_at = now;
			letter.pending = true;
			std::size_t room = net::max_mail_attachments;
			if (gold_left > 0)
			{
				// At most one purse's worth per letter, so an empty purse can always take it.
				letter.gold = std::min<std::int64_t>(gold_left, unlimited_stack_cap);
				gold_left -= letter.gold;
				--room;
			}
			// The caller's unit takes the first letter (HB-0788); every other letter is a unit of its own.
			const bool into_shared = shared != nullptr && shared_letter_id == 0;
			write_unit own = into_shared ? write_unit{} : atomic_unit(unit_mail_system);
			write_unit& unit = into_shared ? *shared : own;
			unit.ops.push_back(mail_letter_insert(letter));
			for (; room > 0 && next_row < rows.size(); --room, ++next_row)
			{
				const planned_row& planned = rows[next_row];
				const int durability = std::clamp(planned.grant->durability.value_or(planned.def->max_durability), 0,
				                                  planned.def->max_durability);
				item_uiid link = item_uiid::none;
				if (is_whole(*planned.def, false))
				{
					// HB-0885: made by the game, carried by this letter; its provenance first (the row links to it)
					const std::optional<item_uiid> minted =
						mint_whole_identity(unit, planned.def->id, {.kind = item_origin_kind::system_mail, .ref = letter.id},
						                    item_holder::player_items, now);
					if (!minted.has_value())
					{
						continue; // no uiid left: the row is not made (logged by the mint)
					}
					link = *minted;
				}
				const std::int64_t row_id = m_item_ids.row_ids.take();
				if (!queue_item_row_insert(unit, *planned.def, false, row_id, link,
				                           {{"account_id", account_id},
				                            {"character_id", recipient_id},
				                            {"item_id", static_cast<std::int64_t>(planned.def->id)},
				                            {"quantity", static_cast<std::int64_t>(planned.quantity)},
				                            {"location", static_cast<std::int64_t>(game::item_location::mail)},
				                            {std::string(mail_letter_id_column), letter.id},
				                            {"pos_x", std::int64_t{0}},
				                            {"pos_y", std::int64_t{0}},
				                            {"pos_z", std::int64_t{0}},
				                            {"current_durability", static_cast<std::int64_t>(durability)},
				                            {"is_soulbound", std::int64_t{planned.grant->soulbound ? 1 : 0}},
				                            {"color_id", static_cast<std::int64_t>(planned.grant->color_id)},
				                            {"obtained_when", now},
				                            {"last_updated", now}}))
				{
					continue;
				}
				mail_attachment attached;
				attached.item.id = static_cast<std::uint64_t>(row_id);
				attached.item.uiid = static_cast<std::uint32_t>(link);
				attached.item.item_id = static_cast<std::uint32_t>(planned.def->id);
				attached.item.quantity = static_cast<std::uint32_t>(planned.quantity);
				attached.item.location = static_cast<std::uint8_t>(game::item_location::mail);
				attached.item.pos_z = 0;
				attached.item.current_durability = static_cast<std::uint16_t>(durability);
				attached.item.max_durability = static_cast<std::uint16_t>(planned.def->max_durability);
				attached.item.is_soulbound = planned.grant->soulbound ? 1 : 0;
				attached.item.color_id = planned.grant->color_id;
				letter.attachments.push_back(std::move(attached));
			}
			// HB-0887: a new holder, minted into in its own unit
			m_ledger.mark_loaded(letter_of(letter.id));
			ledger_mint(unit, letter_of(letter.id), m_items.gold_item_id(), letter.gold, ledger_source::system_mail);
			for (const mail_attachment& attached : letter.attachments)
			{
				ledger_mint(unit, letter_of(letter.id), static_cast<int>(attached.item.item_id), attached.item.quantity,
				            ledger_source::system_mail);
			}
			const std::int64_t letter_id = letter.id;
			const std::size_t attached_count = letter.attachments.size();
			world_runtime* const runtime = this;
			const persistence_completion caller_refused = std::move(unit.on_refused);
			unit.on_refused = [runtime, recipient_id, letter_id, caller_refused]()
			{
				log::error("mail: the database refused system letter {} to character {} - its gold and items were not "
				           "minted",
				           letter_id, recipient_id);
				if (client_session* holder = runtime->find_session_by_character(recipient_id))
				{
					static_cast<void>(take_held_letter(*holder, letter_id));
					send_mail_unread(*holder);
				}
				runtime->settle_system_letter(letter_id, true);
				if (caller_refused)
				{
					caller_refused();
				}
			};
			m_mail_system_letters[letter_id] = batch_id;
			++batch.letters_left;
			if (into_shared)
			{
				shared_letter_id = letter_id; // the caller queues its unit with the letter's settle
			}
			else
			{
				static_cast<void>(enqueue_mail_unit(std::move(unit), {recipient_id}, {recipient_id}, letter_id));
			}
			log::info("mail audit: SYSTEM letter {} to character {}: {} gold, {} item row(s)", letter_id, recipient_id,
			          letter.gold, attached_count);
			place_arrived_letter(std::move(letter));
		} while (next_row < rows.size() || gold_left > 0);
		return shared_letter_id;
	}

	void world_runtime::settle_system_letter(std::int64_t letter_id, bool refused)
	{
		const auto letter = m_mail_system_letters.find(letter_id);
		if (letter == m_mail_system_letters.end())
		{
			return; // not a system letter, or settled already (a refusal settles before its read)
		}
		const std::uint64_t batch_id = letter->second;
		m_mail_system_letters.erase(letter);
		const auto batch = m_mail_system_batches.find(batch_id);
		if (batch == m_mail_system_batches.end())
		{
			return;
		}
		batch->second.refused = batch->second.refused || refused;
		if (batch->second.letters_left > 1)
		{
			--batch->second.letters_left;
			return;
		}
		const bool landed = !batch->second.refused;
		const std::int64_t recipient_id = batch->second.recipient_id;
		const mail_delivered_callback delivered = std::move(batch->second.delivered);
		m_mail_system_batches.erase(batch);
		if (!landed)
		{
			log::error("mail: system mail to character {} did not land whole - its sender is told", recipient_id);
		}
		if (delivered)
		{
			delivered(landed);
		}
	}

	// --- return, keep, arrival ---

	bool world_runtime::mail_letter_returnable(const mail_letter_record& letter)
	{
		return letter.sender_kind == hb::shared::net::mail_sender_kind::player && !letter.is_returned &&
		       letter.sender_character_id.has_value() && letter.sender_account_id.has_value() && !letter.return_refused;
	}

	void world_runtime::return_mail_letter(client_session* holder, mail_letter_record letter)
	{
		const mail_letter_record original = letter;
		const std::int64_t from = letter.holder_character_id;
		const std::int64_t to = *letter.sender_character_id;
		const std::int64_t to_account = *letter.sender_account_id;
		letter.holder_character_id = to;
		letter.is_returned = true;
		letter.expires_at.reset(); // a returned letter never expires again
		letter.is_read = false;
		letter.pending = true;
		write_unit unit = atomic_unit(unit_mail_return);
		unit.ops.push_back(mail_letter_update(letter.id, {{"recipient_character_id", to},
		                                                  {"is_returned", std::int64_t{1}},
		                                                  {"expires_at", nullptr},
		                                                  {"is_read", std::int64_t{0}}}));
		if (!letter.attachments.empty())
		{
			unit.ops.push_back(mail_attachments_update(
				letter.id, {{"character_id", to},
				            {"account_id", to_account},
				            {"last_updated", unix_time::to_db(unix_time::now_unix_seconds())}}));
		}
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, from, to, original]() { runtime->revert_mail_return(from, to, original); };
		if (holder != nullptr)
		{
			// HB-0885: a holder sending it home touched each whole attachment last (an expiry touches nothing)
			const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
			for (const mail_attachment& attached : letter.attachments)
			{
				const item_definition* def = m_items.definition_of(static_cast<int>(attached.item.item_id));
				if (def != nullptr && is_whole(*def, attached.affix.has_value()))
				{
					const item_uiid uiid = uiid_of(attached.item);
					unit.ops.push_back(provenance_handoff(uiid, item_holder::player_items, item_holder::player_items, from, now));
					watch_handoff(unit, uiid);
				}
			}
		}
		enqueue_mail_unit(std::move(unit), {from, to}, {to}, letter.id);
		log::info("mail audit: letter {} RETURNED from character {} to its sender, character {} ({} gold, {} item(s))",
		          letter.id, from, to, letter.gold, letter.attachments.size());
		if (holder != nullptr)
		{
			send_mail_unread(*holder);
			if (mailbox_in_reach(*holder))
			{
				send_mail_inbox(*holder);
			}
		}
		place_arrived_letter(std::move(letter));
	}

	void world_runtime::revert_mail_return(std::int64_t holder_id, std::int64_t sender_id,
	                                       const mail_letter_record& original)
	{
		log::warning("mail: the database refused returning letter {} from character {} to character {} - kept",
		             original.id, holder_id, sender_id);
		if (client_session* sender = find_session_by_character(sender_id))
		{
			if (take_held_letter(*sender, original.id).has_value())
			{
				send_mail_unread(*sender);
			}
		}
		client_session* holder = find_session_by_character(holder_id);
		if (holder == nullptr)
		{
			return;
		}
		mail_letter_record kept = original;
		kept.pending = false;
		kept.return_refused = true; // never offered as returnable again this session
		place_arrived_letter(std::move(kept));
	}

	void world_runtime::keep_expired_letter(std::int64_t holder_id, std::int64_t letter_id)
	{
		write_unit unit = single_statement_unit(unit_mail_keep, mail_letter_update(letter_id, {{"expires_at", nullptr}}));
		enqueue_mail_unit(std::move(unit), {holder_id}, {}, 0);
		client_session* holder = find_session_by_character(holder_id);
		if (holder == nullptr)
		{
			return;
		}
		if (mail_letter_record* letter = find_held_letter(*holder, letter_id))
		{
			letter->expires_at.reset();
			letter->sender_character_id.reset(); // the sender is gone: nothing is returnable any more
			letter->sender_account_id.reset();
		}
		if (mailbox_in_reach(*holder))
		{
			send_mail_inbox(*holder);
		}
	}

	void world_runtime::place_arrived_letter(mail_letter_record letter, bool announce)
	{
		ledger_adopt_letter(letter); // HB-0887
		client_session* holder = find_session_by_character(letter.holder_character_id);
		if (holder == nullptr)
		{
			return; // offline: the table alone holds it, read at the next world entry
		}
		if (!holder->mail_loaded)
		{
			holder->mail_arrivals.push_back(std::move(letter)); // merged when the load answers
			return;
		}
		insert_oldest_first(holder->mail, std::move(letter));
		if (!announce)
		{
			return;
		}
		send_mail_unread(*holder);
		if (mailbox_in_reach(*holder))
		{
			send_mail_inbox(*holder);
		}
	}

	std::optional<mail_letter_record> world_runtime::take_held_letter(client_session& session, std::int64_t letter_id)
	{
		for (std::vector<mail_letter_record>* list : {&session.mail, &session.mail_arrivals})
		{
			const auto found =
				std::ranges::find_if(*list, [letter_id](const mail_letter_record& held) { return held.id == letter_id; });
			if (found != list->end())
			{
				mail_letter_record taken = std::move(*found);
				list->erase(found);
				return taken;
			}
		}
		return std::nullopt;
	}

	mail_letter_record* world_runtime::find_held_letter(client_session& session, std::int64_t letter_id)
	{
		const auto found =
			std::ranges::find_if(session.mail, [letter_id](const mail_letter_record& held) { return held.id == letter_id; });
		return found != session.mail.end() ? &*found : nullptr;
	}

	// --- the units ---

	std::uint64_t world_runtime::enqueue_mail_unit(write_unit unit, const std::vector<std::int64_t>& characters,
	                                               const std::vector<std::int64_t>& holders, std::int64_t settle_letter)
	{
		if (unit.ops.empty())
		{
			return 0;
		}
		// Every character the unit touches is "written since" a delete barrier queued before it (sect. 4.5), and since
		// any expiry sweep read queued before it.
		const std::uint64_t serial = ++m_write_serial;
		for (const std::int64_t character : characters)
		{
			m_character_last_write[character] = serial;
			m_mail_written[character] = serial;
		}
		unit.characters.insert(unit.characters.end(), characters.begin(), characters.end()); // HB-0845
		const bool holds = unit.holds_items;
		m_persistence.enqueue(std::move(unit));
		if (holds)
		{
			hold_unit_characters(characters); // HB-0845: behind the unit
		}
		if (settle_letter == 0)
		{
			return serial;
		}
		// Queued behind the unit, so its completion runs once the unit has landed or been refused.
		world_runtime* const runtime = this;
		m_persistence.enqueue(read_job{
			std::string(job_mail_settle),
			[runtime, holders, settle_letter](hb::shared::db::connection&) -> persistence_completion
			{ return [runtime, holders, settle_letter]() { runtime->settle_mail_letter(holders, settle_letter); }; }});
		return serial;
	}

	void world_runtime::settle_mail_letter(const std::vector<std::int64_t>& holders, std::int64_t letter_id)
	{
		for (const std::int64_t holder_id : holders)
		{
			client_session* holder = find_session_by_character(holder_id);
			if (holder == nullptr)
			{
				continue;
			}
			for (std::vector<mail_letter_record>* list : {&holder->mail, &holder->mail_arrivals})
			{
				for (mail_letter_record& letter : *list)
				{
					if (letter.id == letter_id)
					{
						letter.pending = false;
					}
				}
			}
		}
		// A refusal ran first and dropped these; still held, the unit landed.
		settle_mail_send(letter_id);
		settle_system_letter(letter_id, false);
	}

	void world_runtime::reload_mail_after_refusal(std::int64_t character_id, std::string_view what)
	{
		log::error("mail: the database refused a mail {} of character {} - its inbox is read again", what, character_id);
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return;
		}
		session->mail_load_attempts = 0;
		begin_mail_load(*session);
	}

	// --- the inbox load ---

	void world_runtime::begin_mail_load(client_session& session)
	{
		session.mail_loaded = false;
		session.mail.clear();
		session.mail_arrivals.clear();
		const std::int64_t character_id = session.character_id;
		world_runtime* const runtime = this;
		m_persistence.enqueue(read_job{
			std::string(job_mail_load),
			[runtime, character_id](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				const stored_mail_inbox loaded = load_stored_mail(source, character_id);
				// HB-0887: the letters' ledger balances, in the same job
				std::vector<std::int64_t> letter_ids;
				for (const mail_letter_record& letter : loaded.letters)
				{
					letter_ids.push_back(letter.id);
				}
				std::optional<std::vector<stored_balance>> balances(std::in_place);
				if (!read_balances(source, ledger_holder::letter, letter_ids, *balances))
				{
					balances.reset();
				}
				return [runtime, character_id, loaded, balances]()
				{ runtime->finish_mail_load(character_id, loaded, balances); };
			}});
	}

	void world_runtime::finish_mail_load(std::int64_t character_id, const stored_mail_inbox& loaded,
	                                     const std::optional<std::vector<stored_balance>>& letter_balances)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return;
		}
		if (loaded.read_failed)
		{
			if (++session->mail_load_attempts < mail_load_attempt_limit)
			{
				log::warning("mail: reading the inbox of character {} failed - reading it again", character_id);
				std::vector<mail_letter_record> arrivals = std::move(session->mail_arrivals);
				begin_mail_load(*session);
				session->mail_arrivals = std::move(arrivals);
				return;
			}
			log::error("mail: the inbox of character {} could not be read - mail stays closed this session",
			           character_id);
			return;
		}
		std::vector<mail_letter_record> letters = attach_stored_mail(loaded.letters, loaded.attachments);
		// Landed after the read was queued, so the read cannot hold them; by id all the same.
		for (mail_letter_record& arrived : session->mail_arrivals)
		{
			const bool known = std::ranges::any_of(letters, [&arrived](const mail_letter_record& held)
			                                       { return held.id == arrived.id; });
			if (!known)
			{
				letters.push_back(std::move(arrived));
			}
		}
		session->mail_arrivals.clear();
		std::ranges::sort(letters, oldest_first);
		// The table is the truth: a row held by a letter is never also a bag row.
		for (const mail_letter_record& letter : letters)
		{
			for (const mail_attachment& attached : letter.attachments)
			{
				if (find_inventory_item(*session, attached.item.id) != session->inventory.end())
				{
					log::error("mail: item row {} of character {} is both in letter {} and the bag - the letter keeps it",
					           attached.item.id, character_id, letter.id);
					erase_inventory_item(*session, attached.item.id, item_departure::mailed);
					send_inventory_snapshot(*session);
				}
			}
		}
		session->mail = std::move(letters);
		session->mail_loaded = true;
		if (letter_balances.has_value())
		{
			check_letter_ledger(*session, *letter_balances);
		}
		else if (!loaded.read_failed)
		{
			log::warning("ledger: the letter balances of character {} could not be read - each letter is read "
			             "again at its first take", character_id);
		}
		session->mail_load_attempts = 0;
		static_cast<void>(mail_bag_overflow(*session)); // HB-0536: the unread count below covers its letters
		static_cast<void>(mail_unique_extras(*session)); // HB-0843: copies past an owned uniqueness group go home
		session->mail_unread_sent.reset(); // the count at entry goes out whatever it is
		send_mail_unread(*session);
		if (session->mail_inbox_owed || mailbox_in_reach(*session))
		{
			session->mail_inbox_owed = false;
			send_mail_inbox(*session);
		}
	}

	std::vector<mail_letter_record> world_runtime::attach_stored_mail(
		std::vector<mail_letter_record> letters, const std::vector<stored_mail_attachment>& attachments) const
	{
		for (const stored_mail_attachment& stored : attachments)
		{
			const auto letter = std::ranges::find_if(letters, [&stored](const mail_letter_record& held)
			                                         { return held.id == stored.letter_id; });
			if (letter == letters.end())
			{
				continue; // a letter the read did not take (another batch); its own read carries it
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(stored.item.item_id));
			if (def == nullptr)
			{
				log::warning("mail: letter {} carries unknown item_id {} (row {}) - kept, shown raw", stored.letter_id,
				             stored.item.item_id, stored.item.row_id);
			}
			const int max_durability = def != nullptr ? def->max_durability : 0;
			mail_attachment attached;
			attached.item.id = static_cast<std::uint64_t>(stored.item.row_id);
			attached.item.uiid = static_cast<std::uint32_t>(stored.item.uiid); // HB-0898: 0 for a stack
			attached.item.item_id = static_cast<std::uint32_t>(stored.item.item_id);
			attached.item.quantity = static_cast<std::uint32_t>(std::max<std::int64_t>(0, stored.item.quantity));
			attached.item.location = static_cast<std::uint8_t>(hb::shared::game::item_location::mail);
			attached.item.pos_z = 0;
			attached.item.current_durability = static_cast<std::uint16_t>(
				std::clamp<std::int64_t>(stored.item.current_durability.value_or(max_durability), 0, max_durability));
			attached.item.max_durability = static_cast<std::uint16_t>(max_durability);
			attached.item.is_soulbound = stored.item.is_soulbound ? 1 : 0;
			attached.item.color_id = static_cast<std::uint16_t>(stored.item.color_id);
			attached.usage_count = static_cast<int>(stored.item.usage_count);
			if (live_affix(stored.item.affix).has_value() && def != nullptr)
			{
				// HB-0840: the attachment's affix, read against the current catalog; a Strong copy's own maximum
				attached.affix = stored.item.affix;
				const item_affix_copy copy = affix_copy_of(*def, *stored.item.affix);
				attached.item.affix = copy.block;
				attached.item.unit_value = copy.block.affix_id != 0 ? copy.unit_value : 0;
				attached.item.max_durability = static_cast<std::uint16_t>(copy.max_durability);
				attached.item.current_durability = static_cast<std::uint16_t>(std::clamp<std::int64_t>(
					stored.item.current_durability.value_or(copy.max_durability), 0, copy.max_durability));
			}
			letter->attachments.push_back(std::move(attached));
		}
		return letters;
	}

	// --- the expiry sweep ---

	void world_runtime::step_mail_expiry(double now)
	{
		if (m_mail_expiry_in_flight)
		{
			return;
		}
		if (!m_mail_expiry_more && m_last_mail_expiry_seconds > 0.0 &&
		    now - m_last_mail_expiry_seconds < mail_expiry_interval_seconds)
		{
			return;
		}
		m_last_mail_expiry_seconds = now;
		m_mail_expiry_in_flight = true;
		const std::int64_t cutoff = unix_time::to_db(unix_time::now_unix_seconds());
		// Any mail unit queued from here on lands after the read: its characters' letters may be newer than it saw.
		const std::uint64_t sweep_serial = m_write_serial;
		world_runtime* const runtime = this;
		m_persistence.enqueue(read_job{
			std::string(job_mail_expiry),
			[runtime, cutoff, sweep_serial](hb::shared::db::connection& connection) -> persistence_completion
			{
				const stored_mail_expiry found = load_expired_mail(connection, cutoff, mail_expiry_batch);
				return [runtime, found, cutoff, sweep_serial]()
				{ runtime->finish_mail_expiry(found, cutoff, sweep_serial); };
			}});
	}

	bool world_runtime::mail_written_since(std::int64_t character_id, std::uint64_t serial) const
	{
		const auto found = m_mail_written.find(character_id);
		return found != m_mail_written.end() && found->second > serial;
	}

	void world_runtime::finish_mail_expiry(const stored_mail_expiry& found, std::int64_t cutoff,
	                                       std::uint64_t sweep_serial)
	{
		m_mail_expiry_in_flight = false;
		m_mail_expiry_more = false;
		if (found.read_failed)
		{
			log::warning("mail: the expiry sweep's read failed - the next sweep tries again");
			return;
		}
		m_mail_expiry_more = found.letters.size() >= static_cast<std::size_t>(mail_expiry_batch);
		for (mail_letter_record& letter : attach_stored_mail(found.letters, found.attachments))
		{
			client_session* holder = find_session_by_character(letter.holder_character_id);
			if (holder != nullptr)
			{
				if (!holder->mail_loaded)
				{
					continue; // its load is in flight and may hold the letter: the next sweep finds it again
				}
				// An online holder's session is the truth for what the letter still holds.
				mail_letter_record* held = find_held_letter(*holder, letter.id);
				if (held == nullptr || !held->expires_at.has_value() || *held->expires_at >= cutoff)
				{
					continue; // deleted, returned or kept meanwhile
				}
				if (held->pending || mail_take_in_flight(held->id))
				{
					continue; // its unit lands first; the next interval's sweep reads it again
				}
				if (!letter.sender_character_id.has_value())
				{
					keep_expired_letter(letter.holder_character_id, letter.id);
					continue;
				}
				held->sender_character_id = letter.sender_character_id;
				held->sender_account_id = letter.sender_account_id;
				std::optional<mail_letter_record> taken = take_held_letter(*holder, letter.id);
				return_mail_letter(holder, std::move(*taken));
				continue;
			}
			// Offline holder: the read is the truth only when no mail unit of the holder was queued after it (a take,
			// say, just before it left); otherwise the next sweep reads the letter again.
			if (mail_written_since(letter.holder_character_id, sweep_serial))
			{
				continue; // read again at the next interval, not the next poll (a writer backlog stays unread)
			}
			if (!letter.sender_character_id.has_value())
			{
				keep_expired_letter(letter.holder_character_id, letter.id);
				continue;
			}
			return_mail_letter(nullptr, std::move(letter));
		}
		// A serial at or below this sweep's can never be "after" a later sweep's: those entries go.
		std::erase_if(m_mail_written, [sweep_serial](const auto& entry) { return entry.second <= sweep_serial; });
	}

	// --- the messages ---

	void world_runtime::send_mail_inbox(client_session& session)
	{
		namespace net = hb::shared::net;
		net::mail_inbox inbox;
		inbox.total_count =
			static_cast<std::uint16_t>(std::min<std::size_t>(session.mail.size(), std::numeric_limits<std::uint16_t>::max()));
		const std::size_t shown = std::min(session.mail.size(), net::max_mail_shown);
		inbox.letters.reserve(shown);
		for (std::size_t index = 0; index < shown; ++index)
		{
			const mail_letter_record& letter = session.mail[index];
			net::mail_inbox_entry entry;
			entry.letter_id = static_cast<std::uint64_t>(letter.id);
			entry.sender_kind = letter.sender_kind;
			entry.sender_name = letter.sender_name;
			entry.subject = letter.subject;
			entry.sent_at = letter.sent_at;
			entry.expires_at = letter.expires_at.value_or(0);
			entry.flags = static_cast<std::uint8_t>((letter.is_read ? net::mail_flag_read : 0) |
			                                        (letter.is_returned ? net::mail_flag_returned : 0));
			entry.attachment_count = attachment_count_of(letter);
			entry.gold = letter.gold;
			inbox.letters.push_back(std::move(entry));
		}
		session.conn.queue_message(inbox.serialize());
	}

	void world_runtime::send_mail_letter(client_session& session, const mail_letter_record& letter)
	{
		hb::shared::net::mail_letter shown;
		shown.letter_id = static_cast<std::uint64_t>(letter.id);
		shown.body = letter.body;
		shown.gold = letter.gold;
		shown.items.reserve(letter.attachments.size());
		for (const mail_attachment& attached : letter.attachments)
		{
			shown.items.push_back(attached.item);
		}
		session.conn.queue_message(shown.serialize());
	}

	void world_runtime::send_mail_unread(client_session& session)
	{
		if (!session.mail_loaded)
		{
			return;
		}
		const std::size_t unread = static_cast<std::size_t>(
			std::ranges::count_if(session.mail, [](const mail_letter_record& letter) { return !letter.is_read; }));
		const auto count =
			static_cast<std::uint16_t>(std::min<std::size_t>(unread, std::numeric_limits<std::uint16_t>::max()));
		if (session.mail_unread_sent == count)
		{
			return;
		}
		session.mail_unread_sent = count;
		hb::shared::net::mail_unread notice;
		notice.unread_count = count;
		session.conn.queue_message(notice.serialize());
	}

	void world_runtime::send_mail_result(client_session& session, hb::shared::net::mail_operation operation,
	                                     hb::shared::net::mail_reason reason, std::uint64_t letter_id,
	                                     std::string_view recipient_name)
	{
		hb::shared::net::mail_result result;
		result.operation = operation;
		result.reason = reason;
		result.letter_id = letter_id;
		result.recipient_name = std::string(recipient_name);
		session.conn.queue_message(result.serialize());
	}

	std::size_t world_runtime::counted_player_letters(const client_session& session)
	{
		const auto counted = [](const mail_letter_record& letter)
		{ return letter.sender_kind == hb::shared::net::mail_sender_kind::player && !letter.is_returned; };
		return static_cast<std::size_t>(std::ranges::count_if(session.mail, counted) +
		                                std::ranges::count_if(session.mail_arrivals, counted));
	}

} // namespace hb::server
