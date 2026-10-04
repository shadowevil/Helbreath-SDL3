#pragma once

#include "shared/net/connection.h"
#include "shared/net/message.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace hb::client
{

	// The world-server connection for the whole in-world session (unlike the one-shot server_request): a network
	// thread owns the socket and does every read and write; the game thread only hands messages over.
	class world_connection
	{
	public:
		// When the latency probe went out and when its reply came in, both stamped on the network thread.
		struct probe_timing
		{
			std::chrono::steady_clock::time_point written_at{};
			std::chrono::steady_clock::time_point read_at{};
		};

		world_connection() = default;
		world_connection(const world_connection&) = delete;
		world_connection& operator=(const world_connection&) = delete;
		~world_connection();

		// Begins a NON-BLOCKING connect and starts the network thread; outbound messages buffer until the
		// handshake settles. Returns false only if the connect cannot start.
		[[nodiscard]] bool begin(const std::string& host, std::uint16_t port);

		// Hands the message to the network thread, which sends it at once (once established).
		void queue(const hb::shared::net::message& outgoing);

		// Appends every message received since the last pump, in arrival order. Returns false once the
		// connection has dropped (the messages that arrived before the drop are still delivered).
		[[nodiscard]] bool pump(std::vector<hb::shared::net::message>& out);

		[[nodiscard]] bool is_open() const;
		[[nodiscard]] bool is_established() const;

		// Stops and joins the network thread, then closes the socket. Unsent messages are dropped.
		void close();

		// The timing of the server_time_request carrying `token`, once its reply has been read; empty before.
		[[nodiscard]] std::optional<probe_timing> probe_timing_of(std::uint32_t token) const;

	private:
		// With a wake socket every event ends the wait early; this ceiling only bounds a lost wake.
		static constexpr std::chrono::milliseconds woken_wait_ceiling{100};
		// Without one (it could not be opened), a short wait so a queued message still leaves promptly.
		static constexpr std::chrono::milliseconds unwoken_wait{1};

		// The latency probe as the network thread saw it; guarded by m_mutex.
		struct probe_state
		{
			std::uint32_t token = 0;
			bool written = false;
			bool read = false;
			probe_timing timing{};
		};

		// What one network-thread pass produced, handed to the game side in one locked step.
		struct pass_result
		{
			bool alive = true;
			bool established = false;
			std::optional<std::uint32_t> written_probe; // a probe whose bytes all left during this pass
			std::chrono::steady_clock::time_point written_at{};
			std::chrono::steady_clock::time_point read_at{}; // when this pass's messages came off the socket
		};

		// The network thread's body: owns `link` until the connection drops or a stop is requested.
		void run(const std::stop_token& stop, hb::shared::net::connection link);
		// Frames the outgoing messages into `link`; returns the token of a latency probe among them.
		[[nodiscard]] static std::optional<std::uint32_t> frame_outgoing(
			hb::shared::net::connection& link, const std::vector<hb::shared::net::message>& outgoing);
		// Moves `incoming` to the inbox, stamps the probe and publishes the connection state.
		void publish(std::vector<hb::shared::net::message>& incoming, const pass_result& pass);

#ifdef DEF_CLAUDE_TESTING
		using message_id = hb::shared::net::message_id;

		// The journal's net.packet events carry the message NAME and byte size, never the payload. A table
		// rather than a switch so it stays in step with protocol.h's enum.
		static constexpr auto message_type_names = std::to_array<std::pair<message_id, std::string_view>>({
			{message_id::account_create_request, "account_create_request"},
			{message_id::account_create_response, "account_create_response"},
			{message_id::login_request, "login_request"},
			{message_id::login_response, "login_response"},
			{message_id::character_create_request, "character_create_request"},
			{message_id::character_create_response, "character_create_response"},
			{message_id::change_password_request, "change_password_request"},
			{message_id::change_password_response, "change_password_response"},
			{message_id::delete_character_request, "delete_character_request"},
			{message_id::delete_character_response, "delete_character_response"},
			{message_id::enter_game_request, "enter_game_request"},
			{message_id::enter_game_response, "enter_game_response"},
			{message_id::world_enter_request, "world_enter_request"},
			{message_id::world_enter_response, "world_enter_response"},
			{message_id::move_request, "move_request"},
			{message_id::move_confirm, "move_confirm"},
			{message_id::move_reject, "move_reject"},
			{message_id::entity_appeared, "entity_appeared"},
			{message_id::entity_moved, "entity_moved"},
			{message_id::entity_vanished, "entity_vanished"},
			{message_id::entity_stopped, "entity_stopped"},
			{message_id::creature_spawn_region, "creature_spawn_region"},
			{message_id::object_appeared, "object_appeared"},
			{message_id::object_vanished, "object_vanished"},
			{message_id::world_warp, "world_warp"},
			{message_id::teleport_tile_appeared, "teleport_tile_appeared"},
			{message_id::teleport_tile_vanished, "teleport_tile_vanished"},
			{message_id::attack_request, "attack_request"},
			{message_id::attack_event, "attack_event"},
			{message_id::entity_hp, "entity_hp"},
			{message_id::entity_experience, "entity_experience"},
			{message_id::vitals_update, "vitals_update"},
			{message_id::ground_item_appeared, "ground_item_appeared"},
			{message_id::ground_item_vanished, "ground_item_vanished"},
			{message_id::ground_field_appeared, "ground_field_appeared"},
			{message_id::ground_field_vanished, "ground_field_vanished"},
			{message_id::resurrect_offer, "resurrect_offer"},
			{message_id::resurrect_answer, "resurrect_answer"},
			{message_id::spell_scan_result, "spell_scan_result"},
			{message_id::pickup_request, "pickup_request"},
			{message_id::inventory_update, "inventory_update"},
			{message_id::inventory_move_request, "inventory_move_request"},
			{message_id::equip_request, "equip_request"},
			{message_id::unequip_request, "unequip_request"},
			{message_id::entity_equipment_updated, "entity_equipment_updated"},
			{message_id::entity_status_changed, "entity_status_changed"},
			{message_id::stance_change_request, "stance_change_request"},
			{message_id::facing_change_request, "facing_change_request"},
			{message_id::entity_facing_changed, "entity_facing_changed"},
			{message_id::drop_item_request, "drop_item_request"},
			{message_id::action_notice, "action_notice"},
			{message_id::use_item_request, "use_item_request"},
			{message_id::server_time_request, "server_time_request"},
			{message_id::server_time_response, "server_time_response"},
			{message_id::revive_request, "revive_request"},
			{message_id::allocate_stats_request, "allocate_stats_request"},
			{message_id::stats_updated, "stats_updated"},
			{message_id::cache_sync_request, "cache_sync_request"},
			{message_id::cache_sync_response, "cache_sync_response"},
			{message_id::cache_update, "cache_update"},
			{message_id::world_clock, "world_clock"},
			{message_id::map_weather, "map_weather"},
			{message_id::npc_interact_request, "npc_interact_request"},
			{message_id::npc_interact_open, "npc_interact_open"},
			{message_id::npc_offering_request, "npc_offering_request"},
			{message_id::npc_talk_state, "npc_talk_state"},
			{message_id::npc_choice_request, "npc_choice_request"},
			{message_id::npc_leave_request, "npc_leave_request"},
			{message_id::npc_interact_end, "npc_interact_end"},
			{message_id::shop_open_request, "shop_open_request"},
			{message_id::shop_open, "shop_open"},
			{message_id::spell_shop_open_request, "spell_shop_open_request"},
			{message_id::spell_shop_open, "spell_shop_open"},
			{message_id::spell_learn_request, "spell_learn_request"},
			{message_id::shop_buy_request, "shop_buy_request"},
			{message_id::shop_sell_request, "shop_sell_request"},
			{message_id::shop_buyback_request, "shop_buyback_request"},
			{message_id::shop_repair_request, "shop_repair_request"},
			{message_id::shop_state, "shop_state"},
			{message_id::chat_send_request, "chat_send_request"},
			{message_id::chat_message, "chat_message"},
			{message_id::chat_rejected, "chat_rejected"},
			{message_id::debug_kill_request, "debug_kill_request"},
			{message_id::preload_request, "preload_request"},
			{message_id::preload_response, "preload_response"},
			{message_id::preload_cancel, "preload_cancel"},
			{message_id::spell_arm_request, "spell_arm_request"},
			{message_id::spell_release_request, "spell_release_request"},
			{message_id::spell_cancel_request, "spell_cancel_request"},
			{message_id::spell_cast_begin, "spell_cast_begin"},
			{message_id::spell_cast_cancelled, "spell_cast_cancelled"},
			{message_id::spell_cast_resolved, "spell_cast_resolved"},
			{message_id::spell_hit, "spell_hit"},
			{message_id::spell_learned, "spell_learned"},
			{message_id::entity_status_effects, "entity_status_effects"},
			{message_id::world_rules, "world_rules"},
			{message_id::object_interact_request, "object_interact_request"},
			{message_id::object_dialog_open, "object_dialog_open"},
			{message_id::object_dialog_close_request, "object_dialog_close_request"},
			{message_id::object_dialog_end, "object_dialog_end"},
		});
		static constexpr std::string_view unnamed_message_type = "unknown"; // a payload too short to carry an id

		// An unlisted id falls back to its hex value ("0x00bc"), so a missing table row still names the packet.
		[[nodiscard]] static std::string message_type_name(const hb::shared::net::message& carried);
		// `journal_type` is packet_in or packet_out.
		static void record_packet(std::string_view journal_type, const hb::shared::net::message& carried);
#endif

		// Shared between the game and network threads; everything in this group is guarded by m_mutex.
		mutable std::mutex m_mutex;
		std::vector<hb::shared::net::message> m_outbox; // queued by the game thread, sent by the network thread
		std::vector<hb::shared::net::message> m_inbox;  // read by the network thread, drained by pump
		bool m_alive = false;
		bool m_established = false; // kept as it was at a drop, so the drop can say whether it ever connected
		probe_state m_probe{};

		// Game thread only.
		bool m_started = false; // begin() succeeded and close() has not run
#ifdef DEF_CLAUDE_TESTING
		bool m_drop_recorded = false; // connection_lost is journaled once per connection, not once per frame
#endif

		hb::shared::net::wake_signal m_wake; // the game thread's "there is output" nudge
		std::jthread m_thread;               // last, so it is joined before anything it touches goes away
	};

} // namespace hb::client
