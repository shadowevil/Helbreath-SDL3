#include "app.h"

#include "accounts.h"
#include "cache_reader.h"
#include "password_worker.h"
#include "schema_identity.h"
#include "world_link.h"

#include "schema/schema.h"
#include "shared/db/connection.h"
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
#include "shared/util/database_config.h"
#include "shared/util/file_source.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/self_test.h"
#include "shared/util/unix_time.h"
#include "shared/util/units.h"
#include "shared/util/version.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace hb::server::login
{

	namespace unix_time = hb::shared::util;
	namespace units = hb::shared::units;

	// run()'s helpers: free functions no other file calls, so app.h declares run() and its data types only.
	namespace
	{

		// HB-0886: the salt of a server with no machine_salt set, generated and written into `local_file` (never the
		// tracked loginserver.json) - only while no salted digest exists, since a new salt orphans every one. A local
		// file that is not plain JSON (comments) is refused rather than rewritten. nullopt = refuse to boot (logged).
		[[nodiscard]] std::optional<machine_salt> first_run_machine_salt(hb::shared::db::database& player,
		                                                                const std::filesystem::path& local_file)
		{
			const std::optional<bool> history = access_guard::has_machine_history(player);
			if (history != std::optional<bool>(false))
			{
				log::error("config REFUSED: no 'machine_salt' in {} or {}, and hb_player {} - the server will not start. "
				           "Put the original value back in {}.",
				           login_config_file_name, local_file.string(),
				           history.has_value() ? "holds machine history a new salt would orphan" : "could not be read",
				           local_file.string());
				return std::nullopt;
			}
			nlohmann::ordered_json local = nlohmann::ordered_json::object();
			std::error_code exists_code;
			if (std::filesystem::exists(local_file, exists_code))
			{
				const std::optional<std::string> text = hb::shared::util::file_source::read_text(local_file);
				local = text.has_value() ? nlohmann::ordered_json::parse(*text, nullptr, false) : nlohmann::ordered_json{};
				if (!local.is_object())
				{
					log::error("config REFUSED: no 'machine_salt' set, and {} is not plain JSON to add one to - add "
					           "\"machine_salt\" (64 hex digits) to it by hand.",
					           local_file.string());
					return std::nullopt;
				}
			}
			const std::string fresh = access_guard::generate_salt_hex();
			local["machine_salt"] = fresh;
			std::string error;
			if (!hb::shared::config::write_authored_json_atomic(local_file, local, error))
			{
				log::error("config REFUSED: the new machine_salt could not be written to {}: {}", local_file.string(),
				           error);
				return std::nullopt;
			}
			log::warning("no machine_salt was set and hb_player holds no machine history: a new one is in {} - keep that "
			             "file, since losing the salt orphans every machine ban",
			             local_file.string());
			return access_guard::parse_salt(fresh);
		}

		// loginserver.json's key table: every key is process wiring, read once at boot. `fresh_pepper` is the
		// default written into a first-run file; empty leaves the pepper with no default, so a file that lost it
		// is refused instead of hashing against a new one.
		hb::shared::config::key_table login_key_table(const std::string& fresh_pepper)
		{
			namespace config = hb::shared::config;
			constexpr double port_low = 1.0;
			constexpr double port_high = 65535.0;
			constexpr double connections_high = 100'000.0;
			constexpr std::int64_t default_max_connections = 100;
			std::vector<config::key_spec> keys;
			const auto add = [&keys](std::string_view path, config::value_kind kind, nlohmann::json fallback,
			                         std::string_view description) -> config::key_spec&
			{
				config::key_spec spec;
				spec.path = std::string(path);
				spec.kind = kind;
				spec.fallback = std::move(fallback);
				spec.reload = config::reload_class::restart;
				spec.description = std::string(description);
				keys.push_back(std::move(spec));
				return keys.back();
			};
			const auto add_port = [&add, port_low, port_high](std::string_view path, std::uint16_t fallback,
			                                                  std::string_view description)
			{
				config::key_spec& spec = add(path, config::value_kind::integer, fallback, description);
				spec.low = port_low;
				spec.high = port_high;
			};
			add("bind_address", config::value_kind::text, "0.0.0.0",
			    "The interface the listener binds; 0.0.0.0 is every interface.");
			add_port("port", hb::shared::net::login_server_port, "The port game clients log in on.");
			config::key_spec& connections = add("max_connections", config::value_kind::integer, default_max_connections,
			                                    "Most client connections held at once.");
			connections.low = 1.0;
			connections.high = connections_high;
			add("password_pepper", config::value_kind::text,
			    fresh_pepper.empty() ? nlohmann::json{} : nlohmann::json(fresh_pepper),
			    "SECRET mixed into every password hash, generated once at first run. Changing or losing it "
			    "invalidates every stored password. Keep it with this file, never in the database.")
				.secret = true;
			// HB-0886: never written with a real value - the tracked file holds the empty placeholder, and the secret
			// lives in the untracked loginserver.local.json, which overrides it.
			add("machine_salt", config::value_kind::text, "",
			    "SECRET mixed into every stored machine-part hash: 64 hex digits, set in loginserver.local.json (never "
			    "here). Unset in both files, a server with no machine history generates one into loginserver.local.json. "
			    "Changing or losing it makes every machine ban and the ledger's machine history unmatchable. Never in the "
			    "database.")
				.secret = true;
			config::append_database_keys(keys, hb::shared::channel());
			add("assets_dir", config::value_kind::text, ".",
			    "Where db/ is read from; . is the server's own folder.");
			add("world_address", config::value_kind::text, "127.0.0.1",
			    "The world server: where its private link is reached, and the address clients are sent to.");
			add_port("world_interserver_port", hb::shared::net::world_interserver_port,
			         "The world server's private link.");
			add_port("world_game_port", hb::shared::net::game_server_port,
			         "The world server's client port, handed to an admitted client.");
			return config::key_table(std::move(keys), {config::database_block_note()});
		}

		const std::vector<std::string>& login_config_header()
		{
			static const std::vector<std::string> header = {
				"loginserver.json - the login server's settings. Every key is listed here.",
				"Put your own values in loginserver.local.json beside this file (untracked): it holds only the keys you",
				"change, and lies over this file.",
				"Every key is read once at boot [needs a restart]; nothing here reloads on a running server.",
				"A file with a syntax error, a wrong type or a value out of range stops the server from starting.",
			};
			return header;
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

		// The session with `id`, or nullptr when that client disconnected while its request was with the world.
		// Deserializes a request answered later (not by respond), dropping a malformed one with a warning.
		template <typename request_type, typename handler_type>
		void route_async_request(const hb::shared::net::message& received, std::string_view label,
		                                handler_type&& handler)
		{
			const auto request = request_type::deserialize(received);
			if (!request.has_value())
			{
				log::warning("malformed {} - ignored", label);
				return;
			}
			handler(*request);
		}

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

		[[nodiscard]] login_client_session* find_parked_client(std::vector<login_client_session>& clients,
		                                                       std::uint64_t ticket)
		{
			for (login_client_session& client : clients)
			{
				if (client.parked.has_value() && client.parked->ticket == ticket)
				{
					return &client;
				}
			}
			return nullptr;
		}

		// A parked request taken off its client when its hash finishes.
		struct claimed_request
		{
			login_client_session* client = nullptr;
			parked_request parked;
		};

		// Takes the request parked under `ticket` off its client, or nullopt when that client has since disconnected
		// (or the ticket is unknown): the late result is dropped.
		[[nodiscard]] std::optional<claimed_request> claim_parked_request(std::vector<login_client_session>& clients,
		                                                                  std::uint64_t ticket)
		{
			login_client_session* const client = find_parked_client(clients, ticket);
			if (client == nullptr)
			{
				return std::nullopt;
			}
			claimed_request claimed{client, std::move(*client->parked)};
			client->parked.reset();
			return claimed;
		}

		// True once `now` is past `deadline` - strictly past, matching login_client_timed_out's boundary, so the
		// instant the deadline names is still inside the window. Split out so the self-test can pin it.
		[[nodiscard]] bool reply_deadline_passed(unix_time::unix_millis now, unix_time::unix_seconds deadline)
		{
			return now > deadline;
		}

		// True when a hb_world-derived cache is too small to have come from a seeded database. Split out of
		// warn_if_cache_looks_unseeded so the self-test can pin the boundary.
		[[nodiscard]] bool cache_looks_unseeded(std::size_t total_bytes)
		{
			return total_bytes < cache_suspiciously_small_bytes;
		}

		// One warning when a pass spent hitch-threshold time on work: every client waits behind it, and the
		// per-phase split says whether it was a login, the world link or the cache recheck.
		void warn_if_loop_hitch(const loop_phase_seconds& phases)
		{
			const double total_seconds = phases.total();
			if (total_seconds < hb::shared::net::loop_hitch_warn_seconds)
			{
				return;
			}
			log::warning("login: tick hitch - {:.0f} ms of work in one pass (world poll {:.0f} ms, clients {:.0f} ms, "
			             "world work {:.0f} ms, cache recheck {:.0f} ms, world flush {:.0f} ms)",
			             total_seconds * units::milliseconds_per_second, phases.world_poll * units::milliseconds_per_second,
			             phases.clients * units::milliseconds_per_second, phases.world_work * units::milliseconds_per_second,
			             phases.cache_recheck * units::milliseconds_per_second,
			             phases.world_flush * units::milliseconds_per_second);
		}

		// Authorizes the request and mints a single-use ticket for the world preload; answers nothing here -
		// service_enter_game_requests queues the client's answer once the world replies or the deadline passes.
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
				response.suspended_until = prep.suspended_until; // HB-0886: only account_suspended carries it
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
			pending.preload.connection_id = static_cast<std::uint64_t>(prep.connection_id);
			pending.preload.force_logout = request.force_logout; // HB-0900: asked only after full re-authentication
			pending.deadline = unix_time::deadline_after(now, interserver_reply_window);
			work.enter_game.push_back(std::move(pending));
		}

		// Asks the world whether the character is in play; deletes only on "absent" - any other answer, or no
		// answer at all, refuses rather than risk a live session. Answers nothing here - see service_delete_requests.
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

		// The granted answer: the world endpoint and the ticket the client connects with.
		void grant_enter_game(hb::shared::net::enter_game_response& response, const login_services& services,
		                             const pending_enter_game& pending)
		{
			response.result = hb::shared::net::enter_game_result::ok;
			response.world_host = services.world_host;
			response.world_port = services.world_game_port;
			response.ticket = pending.preload.ticket;
			log::info("enter-game granted: '{}' -> {}:{}", pending.preload.character_name, services.world_host,
			          services.world_game_port);
		}

		// The client-facing result of a refused preload; ok is granted by finish_enter_game, never mapped here.
		[[nodiscard]] hb::shared::net::enter_game_result refusal_of(hb::shared::net::preload_result verdict)
		{
			using hb::shared::net::enter_game_result;
			using hb::shared::net::preload_result;
			switch (verdict)
			{
			case preload_result::position_invalid:
				return enter_game_result::position_invalid;
			case preload_result::world_full:
				return enter_game_result::world_full;
			case preload_result::character_not_found:
				return enter_game_result::not_owner;
			case preload_result::already_in_game:
				return enter_game_result::already_in_game;
			case preload_result::ok:
			case preload_result::server_error:
			default:
				return enter_game_result::server_error;
			}
		}

		// Maps the world's preload verdict onto the client-facing enter-game result. On success the response
		// carries the world endpoint + ticket for the client to connect with; already_in_game names the character.
		[[nodiscard]] hb::shared::net::enter_game_response finish_enter_game(
			const login_services& services, const pending_enter_game& pending,
			const hb::shared::net::preload_response& verdict)
		{
			hb::shared::net::enter_game_response response;
			if (verdict.result == hb::shared::net::preload_result::ok)
			{
				grant_enter_game(response, services, pending);
				return response;
			}
			response.result = refusal_of(verdict.result);
			response.in_use_character = verdict.in_use_character; // HB-0900: written only with already_in_game
			return response;
		}

		// One answer per waiting enter-game, once per loop pass. Queued and flushed here, not left for the next
		// tick's client pass, because it is the last thing this request needed.
		void service_enter_game_requests(std::vector<login_client_session>& clients, login_services& services,
		                                        login_world_work& work, unix_time::unix_millis now)
		{
			for (auto entry = work.enter_game.begin(); entry != work.enter_game.end();)
			{
				login_client_session* const client = find_client(clients, entry->client_id);
				if (client == nullptr)
				{
					// The client hung up while the world was being asked: cancel the reservation now instead of
					// waiting out its TTL sweep.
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
					client->conn.queue_message(finish_enter_game(services, *entry, *reply).serialize());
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

		// One answer per waiting delete, once per loop pass. Same shape as the enter-game pass above; the difference is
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
					// Every refusal keeps its own reason: down, dropped mid-query and up-but-hung read as three
					// different log lines.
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
					// Still matched on (id, account_id): a password change mid-wait can only fail to prevent a
					// delete it had already permitted, never redirect it.
					client->conn.queue_message(services.accounts.delete_character(entry->prep, entry->name).serialize());
				}
				static_cast<void>(client->conn.flush());
				entry = work.delete_character.erase(entry);
			}
		}

		// Mirrors world_runtime::pre_entry_timed_out. True once `now` is strictly past the deadline for a
		// connection with no complete request yet; always false once first_request_received is true.
		[[nodiscard]] bool login_client_timed_out(bool first_request_received, double accepted_at_seconds, double now,
		                                                 double timeout_seconds)
		{
			return !first_request_received && (now - accepted_at_seconds) > timeout_seconds;
		}

#ifdef DEF_CLAUDE_TESTING
		// Pins login_client_timed_out's boundary with plain doubles, no socket needed - a fail-fast startup check.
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

		// HB-0900: the in-use name and the force flag across both hops, and the refusal of malformed flags.
		bool self_test_force_logout_wire()
		{
			namespace net = hb::shared::net;
			hb::shared::util::self_test_checks check;
			constexpr char any_hex_digit = 'b';
			constexpr std::uint64_t any_ledger_id = 77;
			constexpr std::uint8_t not_a_bool = 2;
			constexpr std::uint8_t unknown_flag = 0x02;
			const std::string in_use = "Wanderer";

			net::preload_response refused;
			refused.ticket = std::string(net::ticket_hex_size, any_hex_digit);
			refused.result = net::preload_result::already_in_game;
			refused.in_use_character = in_use;
			const std::optional<net::preload_response> refused_read = net::preload_response::deserialize(refused.serialize());
			check(refused_read.has_value() && refused_read->in_use_character == in_use,
			      "force logout wire: preload_response already_in_game carries the in-use character");
			net::preload_response full = refused;
			full.result = net::preload_result::world_full;
			check(full.serialize().payload.size() + net::character_name_size == refused.serialize().payload.size(),
			      "force logout wire: only already_in_game appends the name");

			net::enter_game_response answer;
			answer.result = net::enter_game_result::already_in_game;
			answer.in_use_character = in_use;
			const std::optional<net::enter_game_response> answer_read =
				net::enter_game_response::deserialize(answer.serialize());
			check(answer_read.has_value() && answer_read->result == net::enter_game_result::already_in_game &&
			          answer_read->in_use_character == in_use,
			      "force logout wire: enter_game_response already_in_game names the character to the client");

			net::enter_game_request ask;
			ask.account = "account";
			ask.password = "password";
			ask.character = "Picked";
			ask.build = net::make_build_token(net::enter_game_request::id);
			ask.ledger_id = any_ledger_id;
			ask.force_logout = true;
			const std::optional<net::enter_game_request> ask_read = net::enter_game_request::deserialize(ask.serialize());
			check(ask_read.has_value() && ask_read->force_logout && ask_read->ledger_id == any_ledger_id,
			      "force logout wire: enter_game_request carries force_logout after ledger_id");
			net::message no_flag = ask.serialize();
			no_flag.payload.pop_back();
			const std::optional<net::enter_game_request> no_flag_read = net::enter_game_request::deserialize(no_flag);
			check(no_flag_read.has_value() && !no_flag_read->force_logout,
			      "force logout wire: an enter_game_request without the byte reads as no force");
			net::message bad_flag = ask.serialize();
			bad_flag.payload.back() = not_a_bool;
			check(!net::enter_game_request::deserialize(bad_flag).has_value(),
			      "force logout wire: a force byte other than 0 / 1 refuses the request");

			net::preload_request preload;
			preload.ticket = std::string(net::ticket_hex_size, any_hex_digit);
			preload.character_name = "Picked";
			preload.force_logout = true;
			const std::optional<net::preload_request> preload_read = net::preload_request::deserialize(preload.serialize());
			check(preload_read.has_value() && preload_read->force_logout,
			      "force logout wire: preload_request carries the force flag");
			net::message unknown_bit = preload.serialize();
			unknown_bit.payload.back() |= unknown_flag;
			check(!net::preload_request::deserialize(unknown_bit).has_value(),
			      "force logout wire: a preload_request with an unknown flag bit is refused");
			net::message no_flags = preload.serialize();
			no_flags.payload.pop_back();
			check(!net::preload_request::deserialize(no_flags).has_value(),
			      "force logout wire: the preload flags byte is required");

			net::session_ended ended;
			ended.reason = net::session_end_reason::logged_in_elsewhere;
			const std::optional<net::session_ended> ended_read = net::session_ended::deserialize(ended.serialize());
			check(ended_read.has_value() && ended_read->reason == net::session_end_reason::logged_in_elsewhere,
			      "force logout wire: session_ended carries its reason");
			return check.ok();
		}

		// HB-0329: a character still in the world is told so, not handed the generic failure.
		bool self_test_preload_refusals()
		{
			using hb::shared::net::enter_game_result;
			using hb::shared::net::preload_result;
			hb::shared::util::self_test_checks check;

			check(refusal_of(preload_result::already_in_game) == enter_game_result::already_in_game &&
			          refusal_of(preload_result::position_invalid) == enter_game_result::position_invalid &&
			          refusal_of(preload_result::world_full) == enter_game_result::world_full &&
			          refusal_of(preload_result::character_not_found) == enter_game_result::not_owner &&
			          refusal_of(preload_result::server_error) == enter_game_result::server_error,
			      "preload refusals: each world verdict maps to its own enter-game result, already-in-game included");
			constexpr char any_hex_digit = 'a'; // a ticket is fixed-width hex; its value does not matter here
			hb::shared::net::preload_response sent;
			sent.ticket = std::string(hb::shared::net::ticket_hex_size, any_hex_digit);
			sent.result = preload_result::already_in_game;
			const std::optional<hb::shared::net::preload_response> received =
				hb::shared::net::preload_response::deserialize(sent.serialize());
			check(received.has_value() && received->result == preload_result::already_in_game,
			      "preload refusals: already_in_game survives the login <-> world wire");
			return check.ok() && self_test_force_logout_wire();
		}

		// Drives world_link.h's pending_replies and its two pure rules (reply-deadline, client lookup) with no socket
		// or world server: races born when the loop stopped blocking (decisions/enter-game-handoff.md).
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

			// what a failed dial may log (HB-0281): a retried failure warns once, a long outage errors once
			constexpr std::chrono::milliseconds error_after{12'000};
			constexpr std::chrono::milliseconds retry_step{2'000};
			link_outage outage(error_after);
			check(!outage.note_up(started).has_value(), "link outage: a link that never failed reports no outage on coming up");
			check(outage.note_failure(started) == outage_report::warning,
			      "link outage: the first failure is a WARNING - the dial is retried, so it is not yet an error");
			check(outage.note_failure(started + retry_step) == outage_report::silent,
			      "link outage: a retry that fails inside the bound says nothing");
			check(outage.note_failure(started + error_after - std::chrono::milliseconds(1)) == outage_report::silent,
			      "link outage: one millisecond short of the bound is still silent");
			check(outage.note_failure(started + error_after) == outage_report::error,
			      "link outage: a link still down at the bound is an ERROR");
			check(outage.note_failure(started + error_after + retry_step) == outage_report::silent,
			      "link outage: the error is said once per outage, not on every later retry");
			const std::optional<std::chrono::milliseconds> lasted = outage.note_up(started + error_after + retry_step);
			check(lasted.has_value() && *lasted == error_after + retry_step,
			      "link outage: coming up ends the outage and reports how long it lasted");
			check(outage.note_failure(started + error_after + retry_step) == outage_report::warning,
			      "link outage: a failure after the link came up opens a NEW outage and warns again");

			return check.ok();
		}

		// HB-0796: the ledger a login client checks its cache against lists the entries the service holds, each hash
		// the hash of the bytes a sync at client_hash 0 returns; an unknown locale is served as the default, and says so.
		bool self_test_cache_ledger()
		{
			hb::shared::util::self_test_checks check;
			using namespace hb::shared::net;

			cache_service cache;
			const std::vector<std::uint8_t> presets = {1, 2, 3};
			const std::vector<std::uint8_t> names = {4, 5};
			const bool supplied = !cache.supply_structure(cache_resource::appearance_colors, presets).empty() &&
			                      !cache.supply_localized(cache_resource::loc_archetype, {{"enUS", names}}).empty();
			const cache_ledger ledger = cache.ledger("xxXX");
			cache_sync_request ask;
			ask.locale = ledger.locale;
			for (const cache_ledger::entry& item : ledger.resources)
			{
				ask.resources.push_back({.resource = item.resource, .client_hash = 0});
			}
			const cache_sync_response answer = cache.handle(ask);
			bool hashes_match = answer.resources.size() == ledger.resources.size();
			for (std::size_t i = 0; hashes_match && i < ledger.resources.size(); ++i)
			{
				hashes_match = answer.resources[i].changed &&
				               ledger.resources[i].hash == hb::shared::util::fnv1a_64(
								   std::span<const std::uint8_t>(answer.resources[i].bytes));
			}
			check(supplied && ledger.locale == cache_default_locale && ledger.resources.size() == 2 && hashes_match,
			      "cache ledger: lists every entry, each hash is fnv1a of the bytes a sync returns, unknown locale falls back");
			const std::optional<cache_ledger> back = cache_ledger::deserialize(ledger.serialize());
			const std::optional<cache_ledger_request> request_back =
				cache_ledger_request::deserialize(cache_ledger_request{.locale = "enUS"}.serialize());
			check(back.has_value() && back->locale == ledger.locale && back->resources.size() == ledger.resources.size() &&
			          request_back.has_value() && request_back->locale == "enUS",
			      "cache ledger: the request and the ledger round trip");
			return check.ok();
		}

		// Guards a silent failure: an unseeded hb_world yields three empty-but-valid-hash blobs, so every hash
		// check passes and the client shows no archetype presets forever with nothing in the log to say why.
		bool self_test_cache_cold_start()
		{
			hb::shared::util::self_test_checks check;

			constexpr std::size_t measured_unseeded_bytes = 5;   // 3 entries, empty blobs, from an unseeded hb_world
			constexpr std::size_t measured_seeded_bytes = 2829;  // the same 3 entries from a seeded one

			check(cache_looks_unseeded(0), "cache cold start: a cache with no bytes at all is reported");
			check(cache_looks_unseeded(measured_unseeded_bytes),
			      "cache cold start: the measured unseeded size (5 bytes) is reported");
			check(!cache_looks_unseeded(measured_seeded_bytes),
			      "cache cold start: the measured seeded size (2829 bytes) is not reported");
			check(cache_looks_unseeded(cache_suspiciously_small_bytes - 1) &&
			          !cache_looks_unseeded(cache_suspiciously_small_bytes),
			      "cache cold start: the floor itself is big enough to pass (strictly under it is not)");

			return check.ok();
		}

		// A hash that finishes after its client hung up is dropped by the claim apply_password_outcome starts with.
		bool self_test_password_disconnect()
		{
			hb::shared::util::self_test_checks check;

			constexpr std::uint64_t parked_ticket = 41;
			constexpr std::uint64_t other_ticket = 42;
			constexpr std::uint64_t leaving_client = 1;
			constexpr std::uint64_t staying_client = 2;
			std::vector<login_client_session> clients;
			for (const std::uint64_t id : {leaving_client, staying_client})
			{
				clients.push_back(login_client_session{hb::shared::net::connection(hb::shared::net::tcp_socket())});
				clients.back().id = id;
			}
			clients[0].parked = parked_request{{}, parked_ticket, {}};
			clients[1].parked = parked_request{{}, other_ticket, {}};

			check(!claim_parked_request(clients, other_ticket + parked_ticket).has_value(),
			      "password disconnect: a ticket nobody is parked under claims nothing");
			clients.erase(clients.begin()); // the client disconnects while its verify is in flight
			check(!claim_parked_request(clients, parked_ticket).has_value(),
			      "password disconnect: a late result for the departed client is dropped (nothing claimed)");
			check(clients[0].parked.has_value() && clients[0].parked->ticket == other_ticket,
			      "password disconnect: dropping it leaves the other client's parked request alone");
			const std::optional<claimed_request> live = claim_parked_request(clients, other_ticket);
			check(live.has_value() && live->client == &clients[0] && !clients[0].parked.has_value(),
			      "password disconnect: a result for a connected client claims its request and unparks it");
			check(!claim_parked_request(clients, other_ticket).has_value(),
			      "password disconnect: the same result cannot be claimed twice");
			return check.ok();
		}
#endif

		// Says so when the char-select cache looks like it was built from an unseeded hb_world, so a cold start is
		// never silent (tester, 2026-09-17).
		void warn_if_cache_looks_unseeded(const hb::shared::net::cache_service& cache)
		{
			if (!cache_looks_unseeded(cache.total_bytes()))
			{
				return;
			}
			log::warning("cache: char-select cache holds only {} byte(s) across {} entr(y/ies) - hb_world looks "
			             "unseeded (a cold start that read it before the world server wrote its content). It is "
			             "rechecked every {:.0f}s and recovers on its own; until then clients show no archetype "
			             "presets and stats are allocated by hand",
			             cache.total_bytes(), cache.entry_count(),
			             hb::shared::net::cache_recheck_interval_seconds);
		}

		// A finished sweep, on the loop: swapped in and logged with its cost. Nothing is pushed - char select does not
		// handle cache_update, so a client sees a refresh at its next cache_sync_request.
		void apply_cache_sweep(hb::shared::net::cache_service& cache, hb::shared::net::cache_service::rebuilt_set rebuilt)
		{
			if (!rebuilt.trusted)
			{
				log::warning("cache: char-select sweep dropped - a catalog read failed on the reader (logged above); "
				             "the cache keeps what it had");
				return;
			}
			const hb::shared::net::cache_service::locale_updates refreshed = cache.apply_rebuild_all(std::move(rebuilt));
			for (const auto& [locale, list] : refreshed)
			{
				for (const hb::shared::net::cache_update& update : list)
				{
					log::info("cache: char-select resource {} ({}) re-read from hb_world (hash {:016x}, {} byte(s))",
					          update.resource, locale, update.server_hash, update.bytes.size());
				}
			}
			if (!refreshed.empty())
			{
				warn_if_cache_looks_unseeded(cache);
			}
		}

		[[nodiscard]] hb::shared::net::account_create_response answer_account_create(
			login_services& services, const hb::shared::net::account_create_request& request)
		{
			hb::shared::net::account_create_response response;
			response.result = services.accounts.create(request);
			return response;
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
			case message_id::cache_ledger_request:
				// HB-0796: every resource this server serves and its hash; the client then asks only for what it lacks
				respond<cache_ledger_request>(client, received, "cache_ledger_request",
				                              [&](const auto& request) { return services.cache.ledger(request.locale); });
				break;
			case message_id::cache_sync_request:
				// char-select cache phase: the client validates its archetype_presets + loc_archetype copies. The
				// login server is their authority (char-select is pre-world); it answers UNCHANGED or the fresh bytes.
				// HB-0557: an answer past the payload cap goes as several responses, a huge resource as chunks
				route_async_request<cache_sync_request>(
					received, "cache_sync_request",
					[&](const auto& request)
					{
						for (const cache_sync_response& part : split_cache_sync_response(services.cache.handle(request)))
						{
							client.queue_message(part.serialize());
						}
					});
				break;
			case message_id::account_create_request:
				respond<account_create_request>(
					client, received, "account_create_request",
					[&](const auto& request) { return answer_account_create(services, request); });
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
				// ASYNCHRONOUS: nothing is answered here - service_delete_requests queues the verdict, so no other
				// client waits behind this one (it used to wait 4.03 s - dev-changelog.md).
				route_async_request<delete_character_request>(
					received, "delete_character_request", [&](const auto& request)
					{ begin_delete_character(client_id, client, services, work, now, request); });
				break;
			case message_id::enter_game_request:
				// ASYNCHRONOUS, same reason and the same mechanism: service_enter_game_requests answers it.
				route_async_request<enter_game_request>(received, "enter_game_request",
				                                        [&](const auto& request)
				                                        { begin_enter_game(client_id, client, services, work, now, request); });
				break;
			default:
				log::warning("unhandled message id 0x{:04x}", static_cast<std::uint16_t>(*id));
				break;
			}
		}

		// The first hash `received` still needs, or nullopt when it needs none (or is not a password request).
		[[nodiscard]] std::optional<slow_work> next_slow_work_for(account_service& accounts,
		                                                         const hb::shared::net::message& received)
		{
			using namespace hb::shared::net;
			const auto id = peek_message_id(received);
			if (!id.has_value())
			{
				return std::nullopt;
			}
			const auto work_of = [&accounts, &received](auto request_tag) -> std::optional<slow_work>
			{
				using request_type = decltype(request_tag);
				const auto request = request_type::deserialize(received);
				return request.has_value() ? accounts.next_slow_work(*request) : std::nullopt;
			};
			switch (*id)
			{
			case message_id::account_create_request:
				return work_of(account_create_request{});
			case message_id::login_request:
				return work_of(login_request{});
			case message_id::character_create_request:
				return work_of(character_create_request{});
			case message_id::change_password_request:
				return work_of(change_password_request{});
			case message_id::delete_character_request:
				return work_of(delete_character_request{});
			case message_id::enter_game_request:
				return work_of(enter_game_request{});
			default:
				return std::nullopt;
			}
		}

		// The answer to a request the server cannot take right now: the protocol has no busy code, so it is each
		// message's server_error.
		void refuse_request(hb::shared::net::connection& client, const hb::shared::net::message& received)
		{
			using namespace hb::shared::net;
			const auto id = peek_message_id(received);
			if (!id.has_value())
			{
				return;
			}
			switch (*id)
			{
			case message_id::account_create_request:
				client.queue_message(account_create_response{account_create_result::server_error}.serialize());
				break;
			case message_id::login_request:
				client.queue_message(login_response{}.serialize());
				break;
			case message_id::character_create_request:
				client.queue_message(character_create_response{}.serialize());
				break;
			case message_id::change_password_request:
				client.queue_message(change_password_response{}.serialize());
				break;
			case message_id::delete_character_request:
				client.queue_message(delete_character_response{}.serialize());
				break;
			case message_id::enter_game_request:
				client.queue_message(enter_game_response{}.serialize());
				break;
			default:
				break;
			}
		}

		// HB-0573: how long a refused client's connection may wait for its build_mismatch / clock_skew reply to leave
		// before it closes (a clock_skew retry therefore comes on a new connection).
		constexpr double refusal_flush_grace_seconds = 2.0;

		// Whether a refusal is logged: real traffic is; the boot self-tests' deliberate refusals are not, and never touch
		// the rate cap's state.
		enum class refusal_logging : std::uint8_t
		{
			real,
			self_test,
		};

		// HB-0573: caps the build-refusal warnings an unauthenticated peer can force.
		hb::shared::net::refusal_log_limiter build_refusal_log;
		// HB-0550: caps the password-queue refusal warnings a flooding address can force.
		hb::shared::net::refusal_log_limiter password_refusal_log;

		// HB-0573: the build gate for the six password / enter requests. Returns the refusal when `received` is one of
		// them and its token is not admitted - build_mismatch, or clock_skew carrying `our_window` - else nullopt. Logs
		// which check failed, never a seed or a proof.
		[[nodiscard]] std::optional<hb::shared::net::message> build_gate_reply(
			const hb::shared::net::message& received, const hb::shared::net::build_identity& ours,
			std::uint32_t our_window, bool enforced, refusal_logging logging = refusal_logging::real)
		{
			using namespace hb::shared::net;

			const auto id = peek_message_id(received);
			if (!id.has_value())
			{
				return std::nullopt;
			}
			// Reads the request's token and, when it is refused, builds the reply the request's own response type carries.
			const auto gate = [&](auto request_tag, auto response_tag, auto mismatch, auto skew, std::string_view label)
				-> std::optional<message>
			{
				using request_type = decltype(request_tag);
				const auto request = request_type::deserialize(received);
				if (!request.has_value())
				{
					return std::nullopt; // malformed is the handler's to log
				}
				const build_check check = check_build_token(request->build, request_type::id, ours, our_window, enforced);
				if (check.admitted())
				{
					return std::nullopt;
				}
				if (logging == refusal_logging::real)
				{
					const refusal_log_limiter::verdict logged = build_refusal_log.note(
						std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
					if (logged.suppressed > 0)
					{
						log::warning("login: {} further build refusal(s) not logged", logged.suppressed);
					}
					if (logged.log)
					{
						log::warning("login: {} refused - {}: {}", label, check.clock_skew() ? "clock skew" : "build mismatch",
						             describe_build_refusal(request->build, check));
					}
				}
				decltype(response_tag) reply{};
				reply.result = check.clock_skew() ? skew : mismatch;
				if (check.clock_skew())
				{
					reply.server_window = our_window;
				}
				return reply.serialize();
			};
			switch (*id)
			{
			case message_id::account_create_request:
				return gate(account_create_request{}, account_create_response{}, account_create_result::build_mismatch,
				            account_create_result::clock_skew, "account_create_request");
			case message_id::login_request:
				return gate(login_request{}, login_response{}, login_result::build_mismatch, login_result::clock_skew,
				            "login_request");
			case message_id::character_create_request:
				return gate(character_create_request{}, character_create_response{},
				            character_create_result::build_mismatch, character_create_result::clock_skew,
				            "character_create_request");
			case message_id::change_password_request:
				return gate(change_password_request{}, change_password_response{}, change_password_result::build_mismatch,
				            change_password_result::clock_skew, "change_password_request");
			case message_id::delete_character_request:
				return gate(delete_character_request{}, delete_character_response{},
				            delete_character_result::build_mismatch, delete_character_result::clock_skew,
				            "delete_character_request");
			case message_id::enter_game_request:
				return gate(enter_game_request{}, enter_game_response{}, enter_game_result::build_mismatch,
				            enter_game_result::clock_skew, "enter_game_request");
			default:
				return std::nullopt;
			}
		}

#ifdef DEF_CLAUDE_TESTING
		// HB-0573: the gate's reply for each of the six requests, with the gate forced on (Debug never enforces).
		bool self_test_build_gate()
		{
			using namespace hb::shared::net;
			hb::shared::util::self_test_checks check;

			const build_identity ours{.build_id = 0x00010002, .seed = 0x1122334455667788ULL};
			const build_identity wrong_seed{.build_id = ours.build_id, .seed = ours.seed ^ 1};
			const build_identity wrong_id{.build_id = ours.build_id ^ 1, .seed = ours.seed};
			// a fixed window, so the test never depends on the clock
			constexpr std::uint32_t our_window = 29000000;
			constexpr std::uint32_t skew_past = static_cast<std::uint32_t>(build_proof_window_tolerance) + 1;

			// The gate's reply to `request` carrying `build`, read back as its own response type (nullopt = admitted).
			const auto expect_gate = [&](auto request, auto response_tag, auto mismatch, auto skew, std::string_view label)
			{
				using request_type = decltype(request);
				using response_type = decltype(response_tag);
				const auto reply_to = [&](std::optional<client_build_token> build, bool enforced)
					-> std::optional<response_type>
				{
					request.build = build;
					const std::optional<message> reply = build_gate_reply(request.serialize(), ours, our_window, enforced,
						                                                                refusal_logging::self_test);
					if (!reply.has_value())
					{
						return std::nullopt;
					}
					return response_type::deserialize(*reply);
				};
				const auto token = [&](const build_identity& who, std::uint32_t window, message_id id)
				{
					return std::optional<client_build_token>(make_build_token(who, window, id));
				};
				const auto refused_as = [&](const std::optional<response_type>& reply, auto expected)
				{
					return reply.has_value() && reply->result == expected;
				};
				const message_id other_id = message_id::cache_sync_request;
				check(refused_as(reply_to(token(wrong_seed, our_window, request_type::id), true), mismatch) &&
				          refused_as(reply_to(token(wrong_id, our_window, request_type::id), true), mismatch) &&
				          refused_as(reply_to(token(ours, our_window, other_id), true), mismatch) &&
				          refused_as(reply_to(std::nullopt, true), mismatch),
				      label);
				const auto ahead = reply_to(token(ours, our_window + skew_past, request_type::id), true);
				const auto behind = reply_to(token(ours, our_window - skew_past, request_type::id), true);
				check(refused_as(ahead, skew) && ahead->server_window == our_window && refused_as(behind, skew) &&
				          behind->server_window == our_window,
				      label);
				check(!reply_to(token(ours, our_window, request_type::id), true).has_value() &&
				          !reply_to(token(ours, our_window + 1, request_type::id), true).has_value() &&
				          !reply_to(token(ours, our_window - 1, request_type::id), true).has_value() &&
				          !reply_to(token(wrong_seed, our_window, request_type::id), false).has_value() &&
				          !reply_to(std::nullopt, false).has_value(),
				      label);
			};
			expect_gate(account_create_request{}, account_create_response{}, account_create_result::build_mismatch,
			            account_create_result::clock_skew, "build gate: account_create_request");
			expect_gate(login_request{}, login_response{}, login_result::build_mismatch, login_result::clock_skew,
			            "build gate: login_request");
			expect_gate(character_create_request{}, character_create_response{}, character_create_result::build_mismatch,
			            character_create_result::clock_skew, "build gate: character_create_request");
			expect_gate(change_password_request{}, change_password_response{}, change_password_result::build_mismatch,
			            change_password_result::clock_skew, "build gate: change_password_request");
			expect_gate(delete_character_request{}, delete_character_response{}, delete_character_result::build_mismatch,
			            delete_character_result::clock_skew, "build gate: delete_character_request");
			expect_gate(enter_game_request{}, enter_game_response{}, enter_game_result::build_mismatch,
			            enter_game_result::clock_skew, "build gate: enter_game_request");
			check(!build_gate_reply(cache_sync_request{}.serialize(), ours, our_window, true).has_value(),
			      "build gate: a request outside the six is not gated");
			return check.ok();
		}
#endif

		// HB-0573: false (the refusal queued, the connection set to close) when an ARRIVING request's build token is not
		// admitted. Called once, from handle_request; a request parked for its hash resumes through run_request and is
		// never gated again (a later window would refuse an admitted request after its hash was spent).
		[[nodiscard]] bool admit_arrival(login_client_session& client, const hb::shared::net::message& request,
		                                 const hb::shared::net::build_identity& ours, std::uint32_t our_window, bool enforced,
		                                 refusal_logging logging = refusal_logging::real)
		{
			const auto refusal = build_gate_reply(request, ours, our_window, enforced, logging);
			if (!refusal.has_value())
			{
				return true;
			}
			client.conn.queue_message(*refusal);
			client.close_after_flush = true;
			client.backlog.clear();
			return false;
		}

#ifdef DEF_CLAUDE_TESTING
		// The arrival gate refuses a stale-window request and admits a fresh one; the refusal log cap.
		bool self_test_arrival_gate()
		{
			using namespace hb::shared::net;
			hb::shared::util::self_test_checks check;

			const build_identity ours{.build_id = 0x00010002, .seed = 0x1122334455667788ULL};
			constexpr std::uint32_t our_window = 29000000;
			login_request stale{};
			constexpr std::uint32_t skew_past = static_cast<std::uint32_t>(build_proof_window_tolerance) + 1;
			stale.build = make_build_token(ours, our_window - skew_past, login_request::id);
			const message request = stale.serialize();

			login_client_session arriving{connection(tcp_socket())};
			check(!admit_arrival(arriving, request, ours, our_window, true, refusal_logging::self_test) && arriving.close_after_flush,
			      "arrival gate: a request outside the window is refused and its connection set to close");
			login_client_session admitted{connection(tcp_socket())};
			stale.build = make_build_token(ours, our_window, login_request::id);
			check(admit_arrival(admitted, stale.serialize(), ours, our_window, true) && !admitted.close_after_flush,
			      "arrival gate: a request inside the window is admitted");

			// the refusal log cap: N lines per interval, the rest counted and reported once in the next interval
			refusal_log_limiter limiter;
			std::uint32_t written = 0;
			for (std::uint32_t i = 0; i < refusal_log_max_per_interval + 3; ++i)
			{
				written += limiter.note(1.0).log ? 1 : 0;
			}
			check(written == refusal_log_max_per_interval, "refusal log cap: no more than the cap is written per interval");
			const refusal_log_limiter::verdict next = limiter.note(1.0 + refusal_log_interval_seconds);
			check(next.log && next.suppressed == 3, "refusal log cap: the next interval opens with the suppressed count");
			check(limiter.note(2.0 + refusal_log_interval_seconds).suppressed == 0,
			      "refusal log cap: the count is reported once");
			return check.ok();
		}
#endif

		// Runs an ADMITTED request: parks it behind the password worker when it still needs a hash, else dispatches it.
		// A full worker queue refuses the request instead of growing.
		void run_request(login_client_session& client, hb::shared::net::message request, login_services& services,
		                 login_world_work& work, unix_time::unix_millis now)
		{
			services.accounts.begin_request(client.id, client.conn.peer_address());
			std::optional<slow_work> slow = next_slow_work_for(services.accounts, request);
			if (!slow.has_value())
			{
				dispatch(client.id, client.conn, request, services, work, now);
				services.accounts.end_request();
				return;
			}
			const std::uint64_t ticket = services.next_password_ticket++;
			if (!services.passwords.submit(ticket, slow->job, client.conn.peer_address()))
			{
				const hb::shared::net::refusal_log_limiter::verdict logged = password_refusal_log.note(
					std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
				if (logged.suppressed > 0)
				{
					log::warning("login: {} further password queue refusal(s) not logged", logged.suppressed);
				}
				if (logged.log)
				{
					log::warning("login: password queue full ({} pending) or {} at its per-address limit - request refused",
					             services.passwords.pending_count(), client.conn.peer_address());
				}
				refuse_request(client.conn, request);
				services.accounts.end_request();
				return;
			}
			client.parked = parked_request{std::move(request), ticket, std::move(*slow)};
		}

		// Handles one request that just arrived. The build gate runs BEFORE any hashing, parking or world work: an
		// unadmitted build costs the server nothing.
		void handle_request(login_client_session& client, hb::shared::net::message request, login_services& services,
		                    login_world_work& work, unix_time::unix_millis now)
		{
			if (!admit_arrival(client, request, hb::shared::net::local_build_identity(),
			                   hb::shared::net::current_build_window(), hb::shared::net::build_gate_enforced))
			{
				return;
			}
			run_request(client, std::move(request), services, work, now);
		}

		// Handles queued requests in order until one parks or none is left.
		void drain_backlog(login_client_session& client, login_services& services, login_world_work& work,
		                   unix_time::unix_millis now)
		{
			while (!client.close_after_flush && !client.parked.has_value() && !client.backlog.empty())
			{
				hb::shared::net::message next = std::move(client.backlog.front());
				client.backlog.pop_front();
				handle_request(client, std::move(next), services, work, now);
			}
		}

		// A finished hash, on the tick: applied to the client that asked, then the request moves on. A client that
		// disconnected in the meantime has no session, so the answer is dropped. A job that threw refuses the request
		// with the message's server_error, never as a wrong password.
		void apply_password_outcome(std::vector<login_client_session>& clients, login_services& services,
		                            login_world_work& work, unix_time::unix_millis now, const password_outcome& outcome)
		{
			std::optional<claimed_request> claimed = claim_parked_request(clients, outcome.ticket);
			if (!claimed.has_value())
			{
				return;
			}
			services.accounts.begin_request(claimed->client->id, claimed->client->conn.peer_address());
			if (outcome.failed)
			{
				log::error("login: the password worker failed a job - request refused");
				refuse_request(claimed->client->conn, claimed->parked.request);
				services.accounts.end_request();
				return;
			}
			services.accounts.apply_slow_result(claimed->parked.work, outcome);
			// Admitted when it arrived (handle_request): run_request has no gate, so a later window cannot refuse it.
			run_request(*claimed->client, std::move(claimed->parked.request), services, work, now);
		}

	} // namespace

	int run(const std::vector<std::string_view>& arguments)
	{
		log::info("Helbreath Login Server {}", hb::shared::version_string(hb::shared::component::server));
		log::debug("source state: {} ({})", hb::shared::commit_sha(),
		           hb::shared::source_clean() ? "clean" : "dirty working tree, build id is a fingerprint");
		// The databases are versioned apart from the servers (.claude/docs/versioning/release_versioning.md),
		// so the release the shipped migrations belong to is worth stating alongside.
		log::info("database release {}", hb::shared::release_version(hb::shared::component::sql));
		// The world server must run the same hb_schema build; the inter-server hello compares this.
		log::debug("hb_schema {}", schema_library_hash());

		// An OPERATOR flag (parsed in every build, not a test hook): honoured in DEV only, for the player schema
		// this server ensures; hb_schema copies the schema before applying anything (schema/schema.h).
		bool allow_destructive_schema = false;
		for (std::size_t i = 1; i < arguments.size(); ++i)
		{
			if (arguments[i] == "--allow-destructive-schema")
			{
				allow_destructive_schema = true;
			}
		}

		// An OPERATOR flag, every build: put columns in declared order for this boot's ensure_schema only. Never persisted.
		const bool reorder_columns =
			std::find(arguments.begin(), arguments.end(), "--reorder-columns") != arguments.end();

		// "--run-seconds <n>": exit after n seconds (agent/test automation)
		// "--write-default-config <file>": write the commented loginserver.json, with a fresh pepper, and exit.
		for (std::size_t i = 1; i + 1 < arguments.size(); ++i)
		{
			if (arguments[i] == "--write-default-config")
			{
				const bool written = hb::shared::config::write_template(
					login_key_table(hb::shared::password::generate_salt_hex()), std::filesystem::path(arguments[i + 1]),
					login_config_header());
				return written ? 0 : 1;
			}
		}

		double run_seconds = 0.0;
#ifdef DEF_CLAUDE_TESTING
		for (std::size_t i = 1; i + 1 < arguments.size(); ++i)
		{
			if (arguments[i] == "--run-seconds")
			{
				run_seconds = std::stod(std::string(arguments[i + 1]));
			}
		}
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
		if (!self_test_preload_refusals())
		{
			log::error("preload refusal self-test failed - refusing to start");
			return 1;
		}
		if (!self_test_arrival_gate())
		{
			log::error("arrival-gate self-test failed - refusing to start");
			return 1;
		}
		if (!access_guard::self_test_rules())
		{
			log::error("access rules self-test failed - refusing to start");
			return 1;
		}
		if (!hb::shared::net::self_test_machine_profile())
		{
			log::error("machine profile self-test failed - refusing to start");
			return 1;
		}
		if (!self_test_build_gate())
		{
			log::error("build gate self-test failed - refusing to start");
			return 1;
		}
		if (!self_test_async_world_requests())
		{
			log::error("asynchronous world-link self-test failed - refusing to start");
			return 1;
		}
		if (!self_test_cache_ledger())
		{
			log::error("char-select cache ledger self-test failed - refusing to start");
			return 1;
		}
		if (!self_test_cache_cold_start())
		{
			log::error("char-select cache cold-start self-test failed - refusing to start");
			return 1;
		}
		if (!self_test_password_worker() || !self_test_password_disconnect())
		{
			log::error("password worker self-test failed - refusing to start");
			return 1;
		}
		hb::shared::util::report_self_test_summary("login self-test");
#endif

		// loginserver.json, then loginserver.local.json over it (untracked, optional), checked whole against the
		// key table. Only a first run gets a fresh pepper: an existing file must carry its own.
		const std::filesystem::path config_file{login_config_file_name};
		std::error_code config_code;
		const bool first_run = !std::filesystem::exists(config_file, config_code);
		const hb::shared::config::key_table config_table =
			login_key_table(first_run ? hb::shared::password::generate_salt_hex() : std::string{});
		const std::optional<hb::shared::config::candidate> loaded_config = hb::shared::config::load_at_boot(
			config_table, config_file, hb::shared::config::local_override_of(config_file), login_config_header());
		if (!loaded_config.has_value())
		{
			return hb::shared::config::config_refused_exit_code;
		}
		const nlohmann::json& config = loaded_config->document;
		const auto found_pepper = config.find("password_pepper");
		if (found_pepper == config.end() || found_pepper->get_ref<const std::string&>().empty())
		{
			log::error("config REFUSED: {} has no 'password_pepper' - the server will not start, since a new pepper "
			           "would invalidate every stored password. Put the original value back.",
			           login_config_file_name);
			return hb::shared::config::config_refused_exit_code;
		}
		const auto pepper = found_pepper->get<std::string>();
		// HB-0886: the machine salt, refused like the pepper when lost (a new one orphans every machine ban). Unset in
		// both files, a server with no machine history generates one into the .local.json once the database is open.
		const auto found_salt = config.find("machine_salt");
		const std::string salt_text =
			found_salt != config.end() && found_salt->is_string() ? found_salt->get<std::string>() : std::string{};
		std::optional<machine_salt> salt = access_guard::parse_salt(salt_text);
		if (!salt.has_value() && !salt_text.empty())
		{
			log::error("config REFUSED: 'machine_salt' in {} or its .local.json is not 64 hex digits - the server will "
			           "not start. Put the original value back in the .local.json.",
			           login_config_file_name);
			return hb::shared::config::config_refused_exit_code;
		}
		const auto max_connections = config.at("max_connections").get<std::size_t>();
		const std::filesystem::path assets_dir = config.value("assets_dir", std::string("."));
		const std::optional<hb::shared::db::database_config> database_settings =
			hb::shared::config::load_database_config(config, login_config_file_name);
		if (!database_settings.has_value())
		{
			return 1;
		}

#ifdef DEF_CLAUDE_TESTING
		// --self-test-access writes and lifts bans: a verify copy only, refused before the database is even opened
		if (std::ranges::find(arguments, std::string_view("--self-test-access")) != arguments.end() &&
		    !database_settings->schemas.player.starts_with(hb::shared::db::verify_prefix))
		{
			log::error("--self-test-access refused: hb_player schema '{}' is not an {} copy",
			           database_settings->schemas.player, hb::shared::db::verify_prefix);
			return 1;
		}
#endif

		// The login server waits for the world server's world, ensures player, then waits for gamedata (P4), so it
		// listens only once every schema it reads is ready. world is read-only here: the world server owns it.
		hb::shared::schema::side_options schema_options;
		schema_options.assets_dir = assets_dir;
		schema_options.policy = allow_destructive_schema ? hb::shared::schema::destructive_policy::allow_dev_only
		                                                 : hb::shared::schema::destructive_policy::refuse;
		schema_options.reorder_columns = reorder_columns;
		if (reorder_columns)
		{
			log::info("--reorder-columns: this boot reorders columns of hb_player to the declared order");
		}
		if (allow_destructive_schema)
		{
			log::warning("--allow-destructive-schema: this boot may apply player schema changes that lose data "
			             "(DEV only; the schema is copied before any is applied)");
		}
		hb::shared::db::connection database_connection;
		if (!database_connection.open(*database_settings) ||
		    !hb::shared::schema::ensure_login_side(database_connection, schema_options))
		{
			return 1;
		}
		hb::shared::db::database& player = database_connection.view(hb::shared::db::schema_kind::player);
		hb::shared::db::database& world_db = database_connection.view(hb::shared::db::schema_kind::world);
		hb::shared::db::database& gamedata_db = database_connection.view(hb::shared::db::schema_kind::gamedata);
		if (!salt.has_value())
		{
			salt = first_run_machine_salt(player, hb::shared::config::local_override_of(config_file));
			if (!salt.has_value())
			{
				return hb::shared::config::config_refused_exit_code;
			}
		}

		account_service accounts(player, world_db, gamedata_db, pepper, *salt);
#ifdef DEF_CLAUDE_TESTING
		// "--self-test-delete-character <name>": HB-0885 verification on hb_verify_ copies - the real delete against
		// real keys, then exit (0 = deleted).
		for (std::size_t i = 1; i + 1 < arguments.size(); ++i)
		{
			// "--self-test-access <account> <other account>": HB-0886 bans, ledger and match on hb_verify_ copies
			if (arguments[i] == "--self-test-access" && i + 2 < arguments.size())
			{
				const bool passed = accounts.self_test_access(std::string(arguments[i + 1]), std::string(arguments[i + 2]));
				hb::shared::util::report_self_test_summary("login access self-test");
				return passed ? 0 : 1;
			}
			if (arguments[i] == "--self-test-delete-character")
			{
				const bool deleted = accounts.self_test_delete_character(std::string(arguments[i + 1]));
				log::info("self-test delete: character '{}' {}", arguments[i + 1], deleted ? "DELETED" : "NOT deleted");
				return deleted ? 0 : 1;
			}
		}
#endif
		// PBKDF2 runs here, never on the tick; stopped (and joined) on every exit path by its destructor.
		password_worker passwords(pepper);
		passwords.start();

		hb::shared::net::cache_service login_cache;
		// loc_map is served in the LOGIN phase too (not only by the world server) so the character-select
		// screen can show localized map names; the strings live in the same hb_world localization table.
		// appearance_colors (HB-0442) too: character create draws and picks from the palette before any world.
		const std::array owned = {hb::shared::net::cache_resource::archetype_presets,
		                          hb::shared::net::cache_resource::loc_archetype,
		                          hb::shared::net::cache_resource::loc_map,
		                          hb::shared::net::cache_resource::appearance_colors,
		                          hb::shared::net::cache_resource::animation};
		static_assert(owned.size() <= hb::shared::net::max_cache_resources,
		              "the login cache cannot own more resources than the enum names");
		const std::array locales = {std::string(hb::shared::net::cache_default_locale)};
		if (!login_cache.load(world_db, owned, locales))
		{
			log::warning("cache: char-select cache failed to load - clients show no archetype presets and stats are allocated by hand");
		}
		// The animation table (HB-0544) bounds character create's hair style: refused at boot when it fails to load
		// or validate. Not /reload-able: restart.
		const std::optional<hb::shared::game::animation_table> animation =
			hb::shared::net::parse_animation_blob(login_cache.structure_bytes(hb::shared::net::cache_resource::animation));
		if (!animation.has_value() || !hb::shared::game::set_animations(*animation))
		{
			log::error("animation: hb_world action_timings / hair_styles did not load as a valid table - refusing to start");
			return 1;
		}
		// ONE READ IS NOT ENOUGH, and this is where that used to be assumed. The loop below rechecks it.
		warn_if_cache_looks_unseeded(login_cache);
		// The recheck's reader: its own thread and connection, so the loop never runs a catalog read (P5).
		cache_reader char_select_reader(*database_settings);
		if (!char_select_reader.start())
		{
			return 1;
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
		const auto bind_address = config.at("bind_address").get<std::string>();
		if (!listener.listen(port, bind_address))
		{
			log::error("listen failed on {}:{}", bind_address, port);
			hb::shared::net::tcp_socket::shutdown();
			return 1;
		}
		log::info("login server listening on port {} (bound to {})", port, bind_address);

		login_services services{accounts, passwords, world, login_cache, world_address, world_game_port};
		login_world_work world_work;

		std::vector<login_client_session> clients;
		std::vector<hb::shared::net::message> received;
		// handed out in accept order and never reused, so a request waiting on the world server can name the
		// client that asked for it across ticks (login_client_session::id). Never 0.
		std::uint64_t next_client_id = 1;
		double last_cache_sweep_seconds = 0.0; // since process start, so the first sweep is one interval in
		const auto started = std::chrono::steady_clock::now();

		hb::shared::net::socket_wait_set waiting;
		std::vector<password_outcome> finished_hashes;

		bool running = true;
		while (running)
		{
			const auto tick_start = std::chrono::steady_clock::now();
			// Seconds since process start, not wall-clock - accepted_at_seconds / login_client_timed_out only
			// ever subtract two of these, so the reference point does not matter.
			const double tick_now_seconds = std::chrono::duration<double>(tick_start - started).count();
			// Wall clock, sampled once: the deadlines a request waiting on the world server is measured against
			// are Unix instants (unix_time.h), not offsets from this process's start.
			const unix_time::unix_millis now = unix_time::now_unix_millis();
			loop_phase_seconds phases;
			lap_timer lap;

			// BEFORE anything else reads a reply: settle the link's background connect and route whatever the
			// world server has answered to the request that is waiting for it. Never blocks.
			world.poll(now);
			phases.world_poll = lap.take();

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

			// Finished hashes first, so a reply goes out in this pass's flush.
			finished_hashes.clear();
			passwords.take_results(finished_hashes);
			for (const password_outcome& outcome : finished_hashes)
			{
				apply_password_outcome(clients, services, world_work, now, outcome);
			}

			for (auto client = clients.begin(); client != clients.end();)
			{
				received.clear();
				const bool alive = client->conn.pump_receive(received);
				if (!client->first_request_received && !received.empty())
				{
					// Marked before the deadline below is evaluated, so a first request landing the same tick
					// the deadline trips still counts (mirrors world_runtime.cpp's service_clients).
					client->first_request_received = true;
				}
				for (auto& incoming : received)
				{
					client->backlog.push_back(std::move(incoming));
				}
				drain_backlog(*client, services, world_work, now);
				bool timed_out = false;
				if (client->backlog.size() > max_backlog_per_client)
				{
					log::warning("login: closing connection - {} requests queued behind one waiting on a password check",
					             client->backlog.size());
					timed_out = true;
				}
				if (login_client_timed_out(client->first_request_received, client->accepted_at_seconds,
				                           tick_now_seconds, hb::shared::net::login_first_request_deadline_seconds))
				{
					// NAMELESS ON PURPOSE FOR NOW: tcp_socket exposes no remote-address accessor yet
					// (plans/network-dual-connection.md 3.11); the open-connection count is fine until then.
					log::warning("login: closing pre-request connection - no complete request within {:.0f}s of "
					             "connecting ({} connection(s) open)",
					             hb::shared::net::login_first_request_deadline_seconds, clients.size());
					timed_out = true;
				}
				if (client->close_after_flush && !client->close_started_seconds.has_value())
				{
					client->close_started_seconds = tick_now_seconds;
				}
				const bool flushed = client->conn.flush();
				// HB-0573: a refused build is closed once its reply has left, or after a short named grace.
				const bool refusal_done =
					client->close_after_flush && (!client->conn.has_pending_outbound() ||
				                                  tick_now_seconds - client->close_started_seconds.value_or(tick_now_seconds) >=
					                                      refusal_flush_grace_seconds);
				if (!alive || !flushed || timed_out || refusal_done)
				{
					services.accounts.begin_request(client->id, client->conn.peer_address());
					services.accounts.end_request();
					client->conn.close();
					client = clients.erase(client);
					log::info("client disconnected ({} active)", clients.size());
					continue;
				}
				++client;
			}

			phases.clients = lap.take();

			// After the client pass (a request arriving this tick is sent this tick) and before the link's
			// flush below (so it leaves in the same coalesced send).
			service_enter_game_requests(clients, services, world_work, now);
			service_delete_requests(clients, services, world_work, now);
			phases.world_work = lap.take();

			// The periodic sweep (also the cold-start recovery): the reader reads and hashes, the loop only asks
			// and swaps the finished set in.
			if (!login_cache.owned().empty() &&
			    tick_now_seconds - last_cache_sweep_seconds >= hb::shared::net::cache_recheck_interval_seconds)
			{
				last_cache_sweep_seconds = tick_now_seconds;
				char_select_reader.request_sweep(login_cache);
			}
			if (std::optional<hb::shared::net::cache_service::rebuilt_set> swept = char_select_reader.take_result())
			{
				apply_cache_sweep(login_cache, std::move(*swept));
			}

			phases.cache_recheck = lap.take();

			// ONE COALESCED SEND for everything this tick queued on the inter-server link.
			world.flush(now);
			phases.world_flush = lap.take();
			warn_if_loop_hitch(phases);

			if (run_seconds > 0.0 && tick_now_seconds >= run_seconds)
			{
				running = false;
				continue;
			}

			// Sleep on the sockets, not the clock: a request or a world reply that lands during the sleep is
			// handled by the next pass at once instead of waiting out the rest of the tick.
			waiting.clear();
			waiting.add(listener);
			world.watch(waiting);
			for (const login_client_session& client : clients)
			{
				client.conn.watch(waiting);
			}
			const auto time_left = tick_start + login_tick_interval - std::chrono::steady_clock::now();
			static_cast<void>(waiting.wait(std::chrono::ceil<std::chrono::milliseconds>(time_left)));
		}

		log::info("login server shutting down ({} client(s) open)", clients.size());
		char_select_reader.stop();
		passwords.stop();
		clients.clear();
		listener.close();
		hb::shared::net::tcp_socket::shutdown();
		return 0;
	}

} // namespace hb::server::login
