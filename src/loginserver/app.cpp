#include "app.h"

#include "accounts.h"
#include "world_link.h"

#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/net/cache_service.h"
#include "shared/net/connection.h"
#include "shared/net/ports.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/net/timing.h"
#include "shared/util/claude_testing.h"
#include "shared/util/config.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/precise_sleep.h"
#include "shared/util/self_test.h"
#include "shared/util/unix_time.h"
#include "shared/util/version.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace hb::server::login
{

	namespace unix_time = hb::shared::util;

	namespace
	{

		// login traffic is rare and bursty; 20 ticks per second is plenty
		constexpr auto tick_interval = std::chrono::milliseconds(50);
		constexpr int max_accepts_per_tick = 16;

		constexpr double milliseconds_per_second = 1000.0;

		// HOW LONG A CLIENT REQUEST WAITS FOR THE WORLD SERVER before the login server answers it on its own.
		// The same ceiling the blocking round-trip used, now held as a wall-clock deadline (unix_time.h) while the
		// loop carries on serving everyone else, instead of on the loop thread. deadline_after CEILS to the whole
		// second, so the window is 5-6 s rather than exactly 5 - the rounding is deliberately against expiring
		// early (unix_time.h), and a refusal a fraction late is better than one a fraction early.
		constexpr auto interserver_reply_window = std::chrono::milliseconds(
			static_cast<std::int64_t>(hb::shared::net::interserver_request_timeout_seconds * milliseconds_per_second));

		// A CHAR-SELECT CACHE THIS SMALL DID NOT COME FROM A SEEDED world.db. Measured: the three resources the
		// login server serves are 2829 bytes from a seeded world.db and 5 bytes (three empty blobs, each still
		// hashing to a stable non-zero value) from one whose rows have not been written yet - which is what a cold
		// start with an empty data/ directory produces when the login server reads world.db before the world server
		// has seeded it. Anything under this floor is reported rather than served silently.
		constexpr std::size_t cache_suspiciously_small_bytes = 64;

		nlohmann::json default_config()
		{
			return {
				{"bind_address", "0.0.0.0"},
				{"port", hb::shared::net::login_server_port},
				{"max_connections", 100},
				// secret server-side pepper mixed into every password hash; generated once at
				// first provision - keep it with the config, never in the database
				{"password_pepper", hb::shared::password::generate_salt_hex()},
				// both servers run from one server folder and share data/ inside it. The login server is the
				// authority for player.db; it also opens the shared world.db purely to READ the creation archetype
				// presets it hands the client (it never writes world.db), and gamedata.db as a data consumer whose one
				// write is a character delete's cleanup (the world server owns that schema).
				{"databases", {{"player", "data/player.db"}, {"gamedata", "data/gamedata.db"}, {"world", "data/world.db"}}},
				// assets root: the server's OWN run folder. The deploy gives bin/server its own db
				// migrations (<assets_dir>/db/<name>/); "." resolves them from the working directory.
				// Login needs only the player migrations (no maps).
				{"assets_dir", "."},
				// the world server: where to reach its internal channel for enter-game preloads,
				// and the address+port the client is told to connect to once admitted
				{"world_address", "127.0.0.1"},
				{"world_interserver_port", hb::shared::net::world_interserver_port},
				{"world_game_port", hb::shared::net::game_server_port},
			};
		}

		// Deserializes the request, hands it to the service call, and queues the serialized
		// answer - the one shape every login-server message follows.
		template <typename request_type, typename handler_type>
		void respond(hb::shared::net::connection& client, const hb::shared::net::message& received,
		             std::string_view label, handler_type&& handler)
		{
			const auto request = request_type::deserialize(received);
			if (!request.has_value())
			{
				log::warning("malformed {} - ignored", label);
				return;
			}
			client.queue_message(handler(*request).serialize());
		}

		// One login-port connection: an accepted socket that may or may not have delivered its first complete
		// request yet. accepted_at_seconds and first_request_received back the fixed accept-to-first-request
		// deadline (login_client_timed_out) - see shared/net/timing.h's login_first_request_deadline_seconds for
		// why this exists at all.
		//
		// `id` IS THE ONLY SAFE WAY TO NAME A CLIENT ACROSS TICKS. The sessions live in a vector that accepts
		// reallocate and disconnects erase, so a pointer or an iterator held from one tick to the next is not a
		// client. A request waiting on the world server records this id and looks the session up again when the
		// answer is ready; ids are handed out by run() and never reused, so a lookup miss means exactly one
		// thing - that client has disconnected.
		struct login_client_session
		{
			hb::shared::net::connection conn;
			std::uint64_t id = 0;
			double accepted_at_seconds = 0.0;
			bool first_request_received = false;
		};

		// The session with `id`, or nullptr when that client disconnected while its request was with the world.
		[[nodiscard]] login_client_session* find_client(std::vector<login_client_session>& clients, std::uint64_t id)
		{
			if (id == 0)
			{
				return nullptr; // 0 is never handed out, so it can only be an unset field
			}
			for (login_client_session& client : clients)
			{
				if (client.id == id)
				{
					return &client;
				}
			}
			return nullptr;
		}

		// The login server's per-process services, assembled once in run(). Passed as one reference because the
		// two asynchronous paths need more than a per-call parameter list carries legibly.
		struct login_services
		{
			account_service& accounts;
			world_link& world;
			hb::shared::net::cache_service& cache;
			std::string world_host;              // the address an admitted client is told to connect to
			std::uint16_t world_game_port = 0;   // and the client-facing port there
		};

		// AN ENTER-GAME THE LOGIN SERVER HAS ANSWERED NOTHING TO YET, because its answer is the world server's
		// preload verdict. The whole preload_request is kept rather than its parts: while the link is down there
		// is nothing to send it on, so it is re-sent from here on later ticks until the deadline expires.
		struct pending_enter_game
		{
			std::uint64_t client_id = 0;
			hb::shared::net::preload_request preload;
			bool sent = false;
			// the link generation the preload went out on; a newer one means that connection is gone and the
			// reply with it. 0 while unsent, which never matches a live link.
			std::uint32_t link_generation = 0;
			unix_time::unix_seconds deadline{};
		};

		// A CHARACTER DELETE waiting on the world server's presence answer, same shape and same reasons.
		struct pending_delete_character
		{
			std::uint64_t client_id = 0;
			delete_character_prep prep;
			std::string name;
			bool sent = false;
			std::uint32_t query_id = 0; // 0 until the query is actually on the wire
			std::uint32_t link_generation = 0;
			unix_time::unix_seconds deadline{};
		};

		// Every client request that is currently waiting on the world server.
		struct login_world_work
		{
			std::vector<pending_enter_game> enter_game;
			std::vector<pending_delete_character> delete_character;

			// TRUE WHILE ANY WORLD REQUEST FOR THIS CHARACTER IS STILL OUTSTANDING, and the reason the delete
			// guard is still sound now that it does not block the loop.
			//
			// The guard's correctness used to rest on the loop being single-threaded AND synchronous: the world
			// admits a character only through a preload this loop issues, so with the loop parked on the presence
			// round-trip nothing could begin entering the character between the "absent" reply and the delete.
			// Asynchronous, that no longer holds on its own - an enter-game for the same character could be
			// authorized and preloaded in the ticks between the query and its answer, and the delete would then
			// act on an answer that was true when it was given and false when it was used.
			//
			// So AT MOST ONE WORLD REQUEST PER CHARACTER IS IN FLIGHT. A second request for a character that
			// already has one is refused outright, which restores the invariant without any locking: nothing can
			// begin entering the character between the presence reply and the delete, because nothing else for
			// that character can be in flight at all.
			[[nodiscard]] bool character_busy(std::int64_t character_id) const
			{
				for (const pending_enter_game& entry : enter_game)
				{
					if (entry.preload.character_id == static_cast<std::uint64_t>(character_id))
					{
						return true;
					}
				}
				for (const pending_delete_character& entry : delete_character)
				{
					if (entry.prep.character_id == character_id)
					{
						return true;
					}
				}
				return false;
			}
		};

		// True once `now` is PAST `deadline` - strictly past, matching login_client_timed_out's boundary, so the
		// instant the deadline names is still inside the window. Split out so the self-test can pin it.
		[[nodiscard]] bool reply_deadline_passed(unix_time::unix_millis now, unix_time::unix_seconds deadline)
		{
			return now > deadline;
		}

		// True when a world.db-derived cache is too small to have come from a SEEDED database. Split out of
		// warn_if_cache_looks_unseeded so the self-test can pin the boundary against the two measured sizes.
		[[nodiscard]] bool cache_looks_unseeded(std::size_t total_bytes)
		{
			return total_bytes < cache_suspiciously_small_bytes;
		}

		// HOW OFTEN ONE recheck_next CALL IS DUE so the whole owned set still comes round every
		// cache_recheck_interval_seconds - the same derivation the world server makes for its twelve resources,
		// and derived rather than authored so adding a resource cannot quietly stretch the freshness promise.
		// A count of 0 (nothing loaded) yields the whole interval; the recheck is a no-op then anyway.
		[[nodiscard]] double cache_recheck_slice_interval(std::size_t resource_count)
		{
			return hb::shared::net::cache_recheck_interval_seconds /
			       static_cast<double>(std::max<std::size_t>(1, resource_count));
		}

		// Starts an enter-game: authorizes the request, mints a single-use ticket and asks the world server to
		// preload the character. ANSWERS NOTHING HERE - service_enter_game_requests queues the client's answer
		// when the world replies or the deadline passes, and the loop serves everyone else in between.
		void begin_enter_game(std::uint64_t client_id, hb::shared::net::connection& client, login_services& services,
		                      login_world_work& work, unix_time::unix_millis now,
		                      const hb::shared::net::enter_game_request& request)
		{
			using hb::shared::net::enter_game_result;

			const enter_game_prep prep = services.accounts.resolve_enter_game(request);
			if (prep.result != enter_game_result::ok)
			{
				hb::shared::net::enter_game_response response;
				response.result = prep.result;
				client.queue_message(response.serialize());
				return;
			}
			if (work.character_busy(prep.character_id))
			{
				log::warning("enter-game refused: '{}' (id {}) - another world request for this character is still "
				             "outstanding",
				             request.character, prep.character_id);
				hb::shared::net::enter_game_response response;
				response.result = enter_game_result::server_error;
				client.queue_message(response.serialize());
				return;
			}

			pending_enter_game pending;
			pending.client_id = client_id;
			pending.preload.ticket = hb::shared::password::generate_salt_hex();
			pending.preload.account_id = static_cast<std::uint64_t>(prep.account_id);
			pending.preload.character_id = static_cast<std::uint64_t>(prep.character_id);
			pending.preload.character_name = request.character;
			pending.deadline = unix_time::deadline_after(now, interserver_reply_window);
			work.enter_game.push_back(std::move(pending));
		}

		// Authorizes a character delete and asks the world server whether that character is in play. Deletes only
		// on "absent" (standards wave, 2026-09-16); every other answer is a refusal, and so is no answer at all.
		// ANSWERS NOTHING HERE - see service_delete_requests.
		//
		// WHY AN UNREACHABLE WORLD REFUSES. From here "the world server is down" and "the world server is up but
		// the link to it is broken" look the same, and in the second case a live session may still be saving this
		// character - which is exactly the corruption the guard exists to stop. A world that really is down has
		// nothing to race, but the login server has no way to know that, so it refuses and says why in the log.
		//
		// No client change: delete_character_result has no "in play" value, so every refusal here is server_error,
		// the value an internal fault already uses (the same choice world entry made for "no free tile").
		void begin_delete_character(std::uint64_t client_id, hb::shared::net::connection& client,
		                            login_services& services, login_world_work& work, unix_time::unix_millis now,
		                            const hb::shared::net::delete_character_request& request)
		{
			using result = hb::shared::net::delete_character_result;

			const delete_character_prep prep = services.accounts.resolve_delete_character(request);
			if (prep.result != result::ok)
			{
				client.queue_message(services.accounts.answer_delete(prep, prep.result).serialize());
				return;
			}
			if (work.character_busy(prep.character_id))
			{
				log::warning("character delete refused: '{}' (id {}) - another world request for this character is "
				             "still outstanding; refused rather than act on an answer that could already be stale",
				             request.name, prep.character_id);
				client.queue_message(services.accounts.answer_delete(prep, result::server_error).serialize());
				return;
			}

			pending_delete_character pending;
			pending.client_id = client_id;
			pending.prep = prep;
			pending.name = request.name;
			pending.deadline = unix_time::deadline_after(now, interserver_reply_window);
			work.delete_character.push_back(std::move(pending));
		}

		// Maps the world's preload verdict onto the client-facing enter-game result. On success the response
		// carries the world endpoint + ticket for the client to connect with.
		[[nodiscard]] hb::shared::net::enter_game_response finish_enter_game(const login_services& services,
		                                                                     const pending_enter_game& pending,
		                                                                     hb::shared::net::preload_result verdict)
		{
			using hb::shared::net::enter_game_result;
			using hb::shared::net::preload_result;
			hb::shared::net::enter_game_response response;

			switch (verdict)
			{
			case preload_result::ok:
				response.result = enter_game_result::ok;
				response.world_host = services.world_host;
				response.world_port = services.world_game_port;
				response.ticket = pending.preload.ticket;
				log::info("enter-game granted: '{}' -> {}:{}", pending.preload.character_name, services.world_host,
				          services.world_game_port);
				break;
			case preload_result::position_invalid:
				response.result = enter_game_result::position_invalid;
				break;
			case preload_result::world_full:
				response.result = enter_game_result::world_full;
				break;
			case preload_result::character_not_found:
				response.result = enter_game_result::not_owner;
				break;
			case preload_result::server_error:
			default:
				response.result = enter_game_result::server_error;
				break;
			}
			return response;
		}

		// ONE ANSWER PER WAITING ENTER-GAME, once per tick: take the reply poll() routed, send what could not be
		// sent yet, and expire the rest. The answer is queued AND flushed here rather than left for the next
		// tick's client pass, because it is the last thing this request needed and holding it would add the loop
		// period to every login.
		void service_enter_game_requests(std::vector<login_client_session>& clients, login_services& services,
		                                 login_world_work& work, unix_time::unix_millis now)
		{
			for (auto entry = work.enter_game.begin(); entry != work.enter_game.end();)
			{
				login_client_session* const client = find_client(clients, entry->client_id);
				if (client == nullptr)
				{
					// The client hung up while the world was being asked. Nothing to answer, the ticket must stop
					// being outstanding so a late reply is dropped rather than matched, and the reservation the
					// world may already hold is cancelled now instead of waiting out its TTL sweep.
					if (entry->sent)
					{
						services.world.abandon_preload(entry->preload.ticket);
						services.world.cancel(now, entry->preload.ticket);
					}
					log::info("enter-game abandoned: '{}' - the client disconnected before the world answered",
					          entry->preload.character_name);
					entry = work.enter_game.erase(entry);
					continue;
				}

				if (!entry->sent && services.world.send_preload(now, entry->preload))
				{
					entry->sent = true;
					entry->link_generation = services.world.generation();
				}

				std::optional<hb::shared::net::preload_response> reply;
				if (entry->sent)
				{
					reply = services.world.take_preload_reply(entry->preload.ticket);
				}
				if (reply.has_value())
				{
					client->conn.queue_message(finish_enter_game(services, *entry, reply->result).serialize());
					static_cast<void>(client->conn.flush());
					entry = work.enter_game.erase(entry);
					continue;
				}

				const bool link_lost = entry->sent && entry->link_generation != services.world.generation();
				if (!link_lost && !reply_deadline_passed(now, entry->deadline))
				{
					++entry; // still waiting, and still inside its window
					continue;
				}

				if (link_lost)
				{
					log::warning("world link: preload [ticket {}] lost - the link dropped while awaiting the reply "
					             "(or its connect never settled)",
					             entry->preload.ticket);
				}
				else if (!entry->sent)
				{
					log::warning("world link: preload [ticket {}] never sent - the world server is not reachable",
					             entry->preload.ticket);
				}
				else
				{
					log::warning("world link: preload timed out [ticket {}]", entry->preload.ticket);
					services.world.abandon_preload(entry->preload.ticket);
					// a reply that crosses this deadline leaves the world holding a slot nobody will claim; free
					// it now rather than wait out preload_claim_timeout_seconds
					services.world.cancel(now, entry->preload.ticket);
				}
				hb::shared::net::enter_game_response response;
				response.result = hb::shared::net::enter_game_result::world_unavailable;
				client->conn.queue_message(response.serialize());
				static_cast<void>(client->conn.flush());
				entry = work.enter_game.erase(entry);
			}
		}

		// ONE ANSWER PER WAITING DELETE, once per tick. Same shape as the enter-game pass above; the difference is
		// that every path that is not a plain "absent" is a refusal, and each keeps its own reason in the log.
		void service_delete_requests(std::vector<login_client_session>& clients, login_services& services,
		                             login_world_work& work, unix_time::unix_millis now)
		{
			using hb::shared::net::character_presence;
			using result = hb::shared::net::delete_character_result;

			for (auto entry = work.delete_character.begin(); entry != work.delete_character.end();)
			{
				login_client_session* const client = find_client(clients, entry->client_id);
				if (client == nullptr)
				{
					if (entry->sent)
					{
						services.world.abandon_presence_query(entry->query_id);
					}
					log::info("character delete abandoned: '{}' (id {}) - the client disconnected before the world "
					          "answered whether the character is in play",
					          entry->name, entry->prep.character_id);
					entry = work.delete_character.erase(entry);
					continue;
				}

				if (!entry->sent)
				{
					const std::optional<std::uint32_t> query =
						services.world.send_presence_query(now, entry->prep.account_id, entry->prep.character_id);
					if (query.has_value())
					{
						entry->sent = true;
						entry->query_id = *query;
						entry->link_generation = services.world.generation();
					}
				}

				std::optional<character_presence> presence;
				if (entry->sent)
				{
					presence = services.world.take_presence_reply(entry->query_id);
				}
				if (!presence.has_value())
				{
					const bool link_lost = entry->sent && entry->link_generation != services.world.generation();
					if (!link_lost && !reply_deadline_passed(now, entry->deadline))
					{
						++entry; // still waiting, and still inside its window
						continue;
					}
					// EVERY REFUSAL KEEPS ITS REASON: a world server that is down, one whose link broke mid-query,
					// and one that is up and hung are three different faults and read as three different lines.
					if (link_lost)
					{
						log::warning("world link: presence of character {} unknown - the link dropped while awaiting "
						             "the reply (or its connect never settled) [query {}]",
						             entry->prep.character_id, entry->query_id);
					}
					else if (!entry->sent)
					{
						log::warning("world link: presence of character {} unknown - the world server is not reachable",
						             entry->prep.character_id);
					}
					else
					{
						log::warning("world link: presence of character {} unknown - no reply within {:.0f}s [query {}]",
						             entry->prep.character_id,
						             hb::shared::net::interserver_request_timeout_seconds, entry->query_id);
						services.world.abandon_presence_query(entry->query_id);
					}
					log::warning("character delete refused: '{}' (id {}) - the world server did not say whether the "
					             "character is in play (see the world link line above); refused rather than risk a "
					             "live session",
					             entry->name, entry->prep.character_id);
					client->conn.queue_message(
						services.accounts.answer_delete(entry->prep, result::server_error).serialize());
					static_cast<void>(client->conn.flush());
					entry = work.delete_character.erase(entry);
					continue;
				}

				if (*presence != character_presence::absent)
				{
					log::info("character delete refused: '{}' (id {}) is {}", entry->name, entry->prep.character_id,
					          *presence == character_presence::in_world   ? "in the world"
					          : *presence == character_presence::entering ? "entering the world (reserved)"
					                                                      : "reported in an unknown state");
					client->conn.queue_message(
						services.accounts.answer_delete(entry->prep, result::server_error).serialize());
				}
				else
				{
					// The authorization in begin_delete_character is what this acts on, and the row is still
					// matched on (id, account_id) - so a password change that landed while the world was being
					// asked cannot redirect the delete, only fail to prevent one it had already permitted.
					client->conn.queue_message(services.accounts.delete_character(entry->prep, entry->name).serialize());
				}
				static_cast<void>(client->conn.flush());
				entry = work.delete_character.erase(entry);
			}
		}

		// Pure predicate behind the login server's fixed accept-to-first-request deadline - mirrors the world
		// server's world_runtime::pre_entry_timed_out (same shape, same reason: an accepted socket that opens and
		// sends nothing, or trickles bytes to stay open, otherwise sits in the connection list forever). True once
		// `now` is more than `timeout_seconds` past `accepted_at_seconds` for a connection that has not yet
		// delivered a complete request. Always false once first_request_received is true, no matter how much time
		// has passed - receipt alone retires the deadline; what the request turned out to contain is dispatch's
		// business, not this predicate's.
		[[nodiscard]] bool login_client_timed_out(bool first_request_received, double accepted_at_seconds, double now,
		                                          double timeout_seconds)
		{
			return !first_request_received && (now - accepted_at_seconds) > timeout_seconds;
		}

#ifdef DEF_CLAUDE_TESTING
		// Pins login_client_timed_out's boundary with plain doubles, no socket needed: not yet due at accept, not
		// yet due exactly at the deadline (strictly greater, not equal), due one moment past it, and never due once
		// a first request has landed no matter how stale the accept stamp is left. Run at every debug-build
		// startup, right after the password self-test below - both are fail-fast checks the server refuses to
		// start without.
		bool self_test_login_client_timeout()
		{
			hb::shared::util::self_test_checks check;

			constexpr double accepted = 100.0;
			constexpr double timeout = 20.0;

			check(!login_client_timed_out(false, accepted, accepted, timeout),
			      "login pre-request timeout: the instant of accept is never timed out");
			check(!login_client_timed_out(false, accepted, accepted + timeout, timeout),
			      "login pre-request timeout: exactly at the deadline is not yet past it (strictly greater, not "
			      "equal)");
			check(login_client_timed_out(false, accepted, accepted + timeout + 0.001, timeout),
			      "login pre-request timeout: one moment past the deadline is timed out");
			check(!login_client_timed_out(true, accepted, accepted + 10'000.0, timeout),
			      "login pre-request timeout: a connection whose first request has landed is never timed out, no "
			      "matter how stale the accept stamp is left");

			return check.ok();
		}

		// THE RACES THE ASYNCHRONOUS WORLD LINK HAS TO SURVIVE, driven with no socket and no world server: the
		// correlation store (world_link.h's pending_replies) plus the two pure rules the pending service leans on -
		// the reply deadline's boundary, and "which client asked for this".
		//
		// IT EXISTS BECAUSE THE SYNCHRONOUS VERSION COULD NOT GET THESE WRONG. A blocking round-trip had exactly
		// one request outstanding, matched exactly one reply and then returned; every case below - a reply for a
		// query that has already been given up on, a second reply for one that was answered, an id nobody asked
		// for, a client that hung up mid-query - is new state that only exists because the loop no longer waits.
		// None of them is reachable from a running game on demand, so the assertion has to be made here.
		bool self_test_async_world_requests()
		{
			using hb::shared::net::character_presence;
			hb::shared::util::self_test_checks check;

			constexpr std::uint32_t first_query = 7;
			constexpr std::uint32_t second_query = 8;
			constexpr std::uint32_t never_asked_query = 99;

			pending_replies<std::uint32_t, character_presence> presence;
			check(presence.register_request(first_query), "async presence: a fresh query id registers");
			check(!presence.register_request(first_query),
			      "async presence: a DUPLICATE query id is refused rather than shadowing the request that holds it");
			check(presence.accept_reply(first_query, character_presence::absent),
			      "async presence: the answer for an outstanding query is accepted");
			check(!presence.accept_reply(first_query, character_presence::in_world),
			      "async presence: a SECOND answer for the same query is dropped (the first one retired the id)");
			const std::optional<character_presence> taken = presence.take(first_query);
			check(taken.has_value() && *taken == character_presence::absent,
			      "async presence: the answer taken is the one that arrived, unchanged");
			check(!presence.take(first_query).has_value(), "async presence: taking an answer twice yields nothing");

			check(presence.register_request(second_query), "async presence: a second query registers alongside");
			check(!presence.accept_reply(never_asked_query, character_presence::absent),
			      "async presence: an UNKNOWN query id is dropped, never applied to another delete");
			check(!presence.take(second_query).has_value(),
			      "async presence: a query with no answer yet yields nothing (the unknown id did not answer it)");
			presence.abandon(second_query);
			check(!presence.accept_reply(second_query, character_presence::absent),
			      "async presence: an answer arriving AFTER the deadline (the query abandoned) is dropped");
			check(presence.outstanding_count() == 0 && presence.reply_count() == 0,
			      "async presence: nothing is left outstanding or unread once every query is settled");

			// the link died under an outstanding query: neither it nor an unread answer may survive the connection
			pending_replies<std::uint32_t, character_presence> dropped_link;
			check(dropped_link.register_request(first_query), "async presence: query registered before the link drop");
			check(dropped_link.accept_reply(first_query, character_presence::absent),
			      "async presence: answer stored before the link drop");
			dropped_link.clear();
			check(dropped_link.outstanding_count() == 0 && dropped_link.reply_count() == 0 &&
			          !dropped_link.take(first_query).has_value(),
			      "async presence: a lost link clears both the outstanding queries and the unread answers");

			// the reply deadline, in wall-clock terms (unix_time.h): strictly past, like every other deadline here
			const unix_time::unix_millis started = unix_time::now_unix_millis();
			const unix_time::unix_seconds deadline = unix_time::deadline_after(started, interserver_reply_window);
			const auto deadline_ms = std::chrono::time_point_cast<std::chrono::milliseconds>(deadline);
			check(!reply_deadline_passed(started, deadline), "async reply deadline: the instant of the request is inside it");
			check(!reply_deadline_passed(deadline_ms, deadline),
			      "async reply deadline: exactly at the deadline is not yet past it (strictly greater, not equal)");
			check(reply_deadline_passed(deadline_ms + std::chrono::milliseconds(1), deadline),
			      "async reply deadline: one millisecond past the deadline has expired");

			// "which client asked for this" - a closed socket is all a session needs to be looked up by id
			constexpr std::uint64_t connected_clients = 3;
			constexpr std::uint64_t present_client = 2;
			constexpr std::uint64_t gone_client = 9;
			std::vector<login_client_session> clients;
			for (std::uint64_t id = 1; id <= connected_clients; ++id)
			{
				clients.push_back(login_client_session{hb::shared::net::connection(hb::shared::net::tcp_socket())});
				clients.back().id = id;
			}
			const login_client_session* const found = find_client(clients, present_client);
			check(found != nullptr && found->id == present_client, "async client lookup: a connected client is found by id");
			check(find_client(clients, gone_client) == nullptr,
			      "async client lookup: a reply for a client that has since disconnected finds nothing (and is dropped)");
			check(find_client(clients, 0) == nullptr, "async client lookup: id 0 is never a client");

			return check.ok();
		}

		// THE CHAR-SELECT CACHE'S COLD-START RULES, against the two sizes that were actually measured. It exists
		// because the failure it guards is SILENT: an unseeded world.db yields three empty blobs with valid
		// non-zero hashes, so every hash check passes, the handshake succeeds, and the client simply keeps its
		// built-ins forever with nothing in the log to say why (tester, 2026-09-17).
		bool self_test_cache_cold_start()
		{
			hb::shared::util::self_test_checks check;

			constexpr std::size_t measured_unseeded_bytes = 5;   // 3 entries, empty blobs, from an unseeded world.db
			constexpr std::size_t measured_seeded_bytes = 2829;  // the same 3 entries from a seeded one
			constexpr std::size_t resources_served = 3;

			check(cache_looks_unseeded(0), "cache cold start: a cache with no bytes at all is reported");
			check(cache_looks_unseeded(measured_unseeded_bytes),
			      "cache cold start: the measured unseeded size (5 bytes) is reported");
			check(!cache_looks_unseeded(measured_seeded_bytes),
			      "cache cold start: the measured seeded size (2829 bytes) is not reported");
			check(cache_looks_unseeded(cache_suspiciously_small_bytes - 1) &&
			          !cache_looks_unseeded(cache_suspiciously_small_bytes),
			      "cache cold start: the floor itself is big enough to pass (strictly under it is not)");

			// the sliced recheck: however many resources are owned, the whole set comes round once per interval
			constexpr double cadence_tolerance_seconds = 1e-9; // the division is in doubles, so exact equality is not owed
			const double slice = cache_recheck_slice_interval(resources_served);
			check(slice > 0.0 && std::fabs(slice * static_cast<double>(resources_served) -
			                               hb::shared::net::cache_recheck_interval_seconds) < cadence_tolerance_seconds,
			      "cache recheck cadence: one slice per resource covers the whole set in exactly one interval");
			check(cache_recheck_slice_interval(0) == hb::shared::net::cache_recheck_interval_seconds,
			      "cache recheck cadence: an empty cache yields the whole interval rather than dividing by zero");

			return check.ok();
		}
#endif

		// Says so when the char-select cache looks like it was built from an UNSEEDED world.db, so a cold start is
		// never silent (tester, 2026-09-17: an empty data/ directory produced 3 entries totalling 5 bytes, with
		// valid non-zero hashes and no warning, served for the life of the process).
		void warn_if_cache_looks_unseeded(const hb::shared::net::cache_service& cache)
		{
			if (!cache_looks_unseeded(cache.total_bytes()))
			{
				return;
			}
			log::warning("cache: char-select cache holds only {} byte(s) across {} entr(y/ies) - world.db looks "
			             "unseeded (a cold start that read it before the world server wrote its content). It is "
			             "rechecked every {:.0f}s and recovers on its own; clients keep their built-ins until then",
			             cache.total_bytes(), cache.entry_count(),
			             hb::shared::net::cache_recheck_interval_seconds);
		}

		void dispatch(std::uint64_t client_id, hb::shared::net::connection& client,
		              const hb::shared::net::message& received, login_services& services, login_world_work& work,
		              unix_time::unix_millis now)
		{
			using namespace hb::shared::net;

			const auto id = peek_message_id(received);
			if (!id.has_value())
			{
				return;
			}
			if (is_interserver_message(*id))
			{
				// the login <-> world block never arrives on a client connection: refused before any case can read it
				log::warning("login: refused inter-server message 0x{:04x} on a client connection",
				             static_cast<std::uint16_t>(*id));
				return;
			}
			switch (*id)
			{
			case message_id::cache_sync_request:
				// char-select cache phase: the client validates its archetype_presets + loc_archetype copies. The
				// login server is their authority (char-select is pre-world); it answers UNCHANGED or the fresh bytes.
				respond<cache_sync_request>(client, received, "cache_sync_request",
				                            [&](const auto& request) { return services.cache.handle(request); });
				break;
			case message_id::account_create_request:
				respond<account_create_request>(client, received, "account_create_request",
				                                [&](const auto& request)
				                                {
					                                account_create_response response;
					                                response.result = services.accounts.create(request);
					                                return response;
				                                });
				break;
			case message_id::login_request:
				respond<login_request>(client, received, "login_request",
				                       [&](const auto& request) { return services.accounts.login(request); });
				break;
			case message_id::character_create_request:
				respond<character_create_request>(client, received, "character_create_request",
				                                  [&](const auto& request)
				                                  { return services.accounts.create_character(request); });
				break;
			case message_id::change_password_request:
				respond<change_password_request>(client, received, "change_password_request",
				                                 [&](const auto& request)
				                                 { return services.accounts.change_password(request); });
				break;
			case message_id::delete_character_request:
			{
				// ASYNCHRONOUS: nothing is answered here. The world server is asked whether the character is in
				// play and service_delete_requests queues the verdict when it replies or the deadline passes, so
				// no other client waits behind this one (it used to wait 4.03 s behind it - world_link.h).
				const auto request = delete_character_request::deserialize(received);
				if (!request.has_value())
				{
					log::warning("malformed delete_character_request - ignored");
					break;
				}
				begin_delete_character(client_id, client, services, work, now, *request);
				break;
			}
			case message_id::enter_game_request:
			{
				// ASYNCHRONOUS, same reason and the same mechanism: service_enter_game_requests answers it.
				const auto request = enter_game_request::deserialize(received);
				if (!request.has_value())
				{
					log::warning("malformed enter_game_request - ignored");
					break;
				}
				begin_enter_game(client_id, client, services, work, now, *request);
				break;
			}
			default:
				log::warning("unhandled message id 0x{:04x}", static_cast<std::uint16_t>(*id));
				break;
			}
		}

	} // namespace

	int run(int argc, char** argv)
	{
		log::info("Helbreath Login Server {}", hb::shared::version_string(hb::shared::component::server));
		log::info("source state: {} ({})", hb::shared::commit_sha(),
		          hb::shared::source_clean() ? "clean" : "dirty working tree, build id is a fingerprint");
		// The databases are versioned apart from the servers (.claude/docs/versioning/release_versioning.md),
		// so the release the shipped migrations belong to is worth stating alongside.
		log::info("database release {}", hb::shared::release_version(hb::shared::component::sql));

		// "--run-seconds <n>": exit after n seconds (agent/test automation)
		double run_seconds = 0.0;
#ifdef DEF_CLAUDE_TESTING
		for (int i = 1; i < argc - 1; ++i)
		{
			if (std::string(argv[i]) == "--run-seconds")
			{
				run_seconds = std::stod(argv[i + 1]);
			}
		}
#else
		static_cast<void>(argc);
		static_cast<void>(argv);
#endif

		if (!hb::shared::password::self_test())
		{
			log::error("password hashing self-test failed - refusing to start");
			return 1;
		}

#ifdef DEF_CLAUDE_TESTING
		if (!self_test_login_client_timeout())
		{
			log::error("login pre-request timeout self-test failed - refusing to start");
			return 1;
		}
		if (!self_test_async_world_requests())
		{
			log::error("asynchronous world-link self-test failed - refusing to start");
			return 1;
		}
		if (!self_test_cache_cold_start())
		{
			log::error("char-select cache cold-start self-test failed - refusing to start");
			return 1;
		}
#endif

		const nlohmann::json config = hb::shared::config::load_or_create("loginserver.json", default_config());
		const auto pepper = config.at("password_pepper").get<std::string>();
		const auto max_connections = config.at("max_connections").get<std::size_t>();
		const std::filesystem::path assets_dir = config.value("assets_dir", std::string("."));

		// player.db is the login server's OWN database - accounts and characters are created here - so it is
		// opened as an authority: schema_kind::player names the C++ models ensure_schema applies, and the
		// non-empty directory names the data migrations that follow.
		//
		// THE WORLD SERVER IS AN AUTHORITY FOR THIS SAME FILE, and schemata makes that safe rather than us: on
		// SQLite ensure_schema opens a BEGIN IMMEDIATE before it reads anything and re-checks the fingerprint
		// inside that lock, so a cold start of both processes at once cannot have the two of them computing the
		// same CREATE TABLE. It supersedes the old "warm up single-threaded before starting the pair" workaround
		// for schema creation. The loser of the lock waits up to the schemata busy timeout (5000 ms by default)
		// before raising lock_timeout, which player.db stays well inside because it is small and unseeded - the
		// seeded database, world.db, deliberately has only one authority (server/app.cpp says so at its opens).
		hb::shared::db::database player;
		if (!player.open(config.at("databases").at("player").get<std::string>(),
		                 hb::shared::db::schema_kind::player,
		                 hb::shared::db::migrations_dir(assets_dir, "player")))
		{
			return 1;
		}

		// the shared world.db, opened for the char-select cache AND to resolve each character's equipped item ids
		// into display ids for the dressed slot-doll: char-select is pre-world, so the login server is the only one
		// that can serve the archetype_presets + loc_archetype resources the creation screen needs
		// (.claude/design/plans/partial/cache-system.md). Opened as a READ-ONLY CONSUMER - the EMPTY migrations path is the
		// explicit opt-out, and it now opts out of BOTH halves: no ensure_schema for the kind and no data
		// migrations. The WORLD server owns world.db, so the login server must never be a second authority for it
		// (that raced the world server at startup - a world.db whose schema has not been created yet simply yields
		// an empty cache here, and the client keeps its built-ins). The kind is still named because the signature
		// takes it; with no migrations directory it selects nothing.
		// Optional - if it cannot be opened at all the cache serves nothing and dolls show no gear; login is fine.
		hb::shared::db::database world_db;
		const auto world_path = config.at("databases").value("world", std::string("data/world.db"));
		if (!world_db.open(world_path, hb::shared::db::schema_kind::world, {}))
		{
			log::warning("world.db unavailable ({}) - char-select cache + doll gear disabled (client uses built-ins)",
			             world_path);
		}

		// gamedata.db, opened as a DATA CONSUMER (the empty migrations path: no schema pass, no migrations - the
		// world server is its only authority). Its one use here is a character delete's cleanup, which refuses
		// the delete when this is not open, so a missing gamedata.db costs deletes and nothing else.
		hb::shared::db::database gamedata_db;
		const auto gamedata_path = config.at("databases").value("gamedata", std::string("data/gamedata.db"));
		if (!gamedata_db.open(gamedata_path, hb::shared::db::schema_kind::gamedata, {}))
		{
			log::warning("gamedata.db unavailable ({}) - character deletes will be refused", gamedata_path);
		}

		account_service accounts(player, world_db, gamedata_db, pepper);

		hb::shared::net::cache_service login_cache;
		if (world_db.is_open())
		{
			// loc_map is served in the LOGIN phase too (not only by the world server) so the character-select
			// screen can show localized map names; the strings live in the same world.db localization table.
			const std::array<hb::shared::net::cache_resource, 3> owned = {
				hb::shared::net::cache_resource::archetype_presets,
				hb::shared::net::cache_resource::loc_archetype,
				hb::shared::net::cache_resource::loc_map};
			const std::array<std::string, 1> locales = {std::string(hb::shared::net::cache_default_locale)};
			if (!login_cache.load(world_db, owned, locales))
			{
				log::warning("cache: char-select cache failed to load - client falls back to its built-ins");
			}
			// ONE READ IS NOT ENOUGH, and this is where that used to be assumed. The loop below rechecks it.
			warn_if_cache_looks_unseeded(login_cache);
		}

		// link to the world server's internal channel, and the endpoint handed to admitted
		// clients (the world's address + its client-facing game port)
		const auto world_address = config.value("world_address", std::string("127.0.0.1"));
		const auto world_interserver = config.value("world_interserver_port",
		                                            hb::shared::net::world_interserver_port);
		const auto world_game_port = config.value("world_game_port", hb::shared::net::game_server_port);
		world_link world(world_address, world_interserver);

		if (!hb::shared::net::tcp_socket::startup())
		{
			log::error("socket startup failed");
			return 1;
		}

		const auto port = config.at("port").get<std::uint16_t>();
		hb::shared::net::tcp_listener listener;
		if (!listener.listen(port))
		{
			log::error("listen failed on port {}", port);
			hb::shared::net::tcp_socket::shutdown();
			return 1;
		}
		// the listener binds every interface today; bind_address stays in the config
		// for the future listen-on-address support, but is not echoed as if honored
		log::info("login server listening on port {}", port);

		login_services services{accounts, world, login_cache, world_address, world_game_port};
		login_world_work world_work;

		std::vector<login_client_session> clients;
		std::vector<hb::shared::net::message> received;
		// handed out in accept order and never reused, so a request waiting on the world server can name the
		// client that asked for it across ticks (login_client_session::id). Never 0.
		std::uint64_t next_client_id = 1;
		double last_cache_recheck_seconds = 0.0;
		const auto started = std::chrono::steady_clock::now();

		bool running = true;
		while (running)
		{
			const auto tick_start = std::chrono::steady_clock::now();
			// Seconds since process start - not wall-clock, but the only thing accepted_at_seconds /
			// login_client_timed_out ever do with it is subtract two of these, so the reference point does not
			// matter. Mirrors run_seconds' own use of (tick_start - started) just below.
			const double tick_now_seconds = std::chrono::duration<double>(tick_start - started).count();
			// Wall clock, sampled once: the deadlines a request waiting on the world server is measured against
			// are Unix instants (unix_time.h), not offsets from this process's start.
			const unix_time::unix_millis now = unix_time::now_unix_millis();

			// BEFORE anything else reads a reply: settle the link's background connect and route whatever the
			// world server has answered to the request that is waiting for it. Never blocks.
			world.poll(now);

			for (int i = 0; i < max_accepts_per_tick; ++i)
			{
				hb::shared::net::tcp_socket incoming;
				if (listener.accept(incoming) != hb::shared::net::socket_result::ok)
				{
					break;
				}
				if (clients.size() >= max_connections)
				{
					log::warning("connection limit reached ({}) - rejecting client", max_connections);
					incoming.close();
					continue;
				}
				clients.push_back(login_client_session{hb::shared::net::connection(std::move(incoming))});
				clients.back().id = next_client_id++;
				// stamps the fixed accept-to-first-request deadline now, not at its 0.0 default - see
				// login_client_session::accepted_at_seconds and login_first_request_deadline_seconds.
				clients.back().accepted_at_seconds = tick_now_seconds;
				log::info("client connected ({} active)", clients.size());
			}

			for (auto client = clients.begin(); client != clients.end();)
			{
				received.clear();
				const bool alive = client->conn.pump_receive(received);
				if (!client->first_request_received && !received.empty())
				{
					// Marked the instant a complete frame arrives, before the deadline below is evaluated - so
					// a first request landing in the same tick the fixed deadline trips still counts, the same
					// race the world server's equivalent peek avoids (world_runtime.cpp's service_clients).
					client->first_request_received = true;
				}
				for (const auto& incoming : received)
				{
					dispatch(client->id, client->conn, incoming, services, world_work, now);
				}
				bool timed_out = false;
				if (login_client_timed_out(client->first_request_received, client->accepted_at_seconds,
				                           tick_now_seconds, hb::shared::net::login_first_request_deadline_seconds))
				{
					// NAMELESS ON PURPOSE FOR NOW: same limitation as the world server's equivalent warning -
					// tcp_socket exposes no remote-address accessor today. Queued for the networking split
					// (.claude/design/plans/network-dual-connection.md 3.11); the open-connection count is fine for now
					// (PM ruling, 2026-09-15).
					log::warning("login: closing pre-request connection - no complete request within {:.0f}s of "
					             "connecting ({} connection(s) open)",
					             hb::shared::net::login_first_request_deadline_seconds, clients.size());
					timed_out = true;
				}
				if (!alive || !client->conn.flush() || timed_out)
				{
					client->conn.close();
					client = clients.erase(client);
					log::info("client disconnected ({} active)", clients.size());
					continue;
				}
				++client;
			}

			// AFTER the client pass, so a request that arrived this tick is sent this tick, and before the
			// link's flush below, so it leaves in the same coalesced send. Disconnects have already been erased
			// above, which is exactly when a waiting request finds its client gone and is abandoned.
			service_enter_game_requests(clients, services, world_work, now);
			service_delete_requests(clients, services, world_work, now);

			// COLD-START RECOVERY FOR THE CHAR-SELECT CACHE. The three resources served here are derived from
			// world.db, which the WORLD server seeds - so a cold start with an empty data/ directory can read
			// the file before a single row exists and then serve near-empty blobs, with valid non-zero hashes,
			// for the life of the process (measured: 5 bytes across 3 entries against 2829 from a seeded
			// database). The same sliced recheck the world server runs fixes it: one resource per pass, the
			// whole set every cache_recheck_interval_seconds, re-read and re-hashed in place.
			//
			// NOTHING IS PUSHED HERE. recheck_next hands back ready-to-send cache_update messages and the world
			// server force-pushes them to its in-world clients; the char-select screens do not handle that id
			// (only the in-game screen does), so a refreshed resource is logged and reaches the client through
			// its next cache_sync_request instead. That is also why the HASHES are unaffected by this: the same
			// bytes from the same rows hash to the same value, and a recheck that finds no change writes nothing.
			if (world_db.is_open() && login_cache.recheck_resource_count() > 0)
			{
				const double cache_slice_interval_seconds =
					cache_recheck_slice_interval(login_cache.recheck_resource_count());
				if (tick_now_seconds - last_cache_recheck_seconds >= cache_slice_interval_seconds)
				{
					last_cache_recheck_seconds = tick_now_seconds;
					const std::vector<hb::shared::net::cache_update> refreshed =
						login_cache.recheck_next(world_db, std::string(hb::shared::net::cache_default_locale));
					for (const hb::shared::net::cache_update& update : refreshed)
					{
						log::info("cache: char-select resource {} re-read from world.db (hash {:016x}, {} byte(s))",
						          update.resource, update.server_hash, update.bytes.size());
					}
					if (!refreshed.empty())
					{
						warn_if_cache_looks_unseeded(login_cache);
					}
				}
			}

			// ONE COALESCED SEND for everything this tick queued on the inter-server link.
			world.flush(now);

			if (run_seconds > 0.0 && tick_now_seconds >= run_seconds)
			{
				running = false;
				continue;
			}
			hb::shared::util::precise_sleep_until(tick_start + tick_interval);
		}

		log::info("login server shutting down ({} client(s) open)", clients.size());
		clients.clear();
		listener.close();
		hb::shared::net::tcp_socket::shutdown();
		return 0;
	}

} // namespace hb::server::login
