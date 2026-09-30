#pragma once

#include "shared/game/appearance.h"
#include "shared/game/spell_magnitude.h"
#include "shared/net/message.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::net
{

	// Protocol principles (.claude/design/decisions.md): server authoritative; messages are numeric
	// ids followed by fixed, ORDERED data values, little-endian; strings cross the wire
	// only where genuinely necessary, as fixed-size zero-padded fields. Static content
	// travels through the cache system, not gameplay messages.

	enum class message_id : std::uint16_t
	{
		account_create_request = 0x0010,
		account_create_response = 0x0011,
		login_request = 0x0020,
		login_response = 0x0021,
		character_create_request = 0x0030,
		character_create_response = 0x0031,
		change_password_request = 0x0040,
		change_password_response = 0x0041,
		delete_character_request = 0x0050,
		delete_character_response = 0x0051,
		enter_game_request = 0x0060,
		enter_game_response = 0x0061,
		world_enter_request = 0x0070,
		world_enter_response = 0x0071,
		// in-world gameplay (client <-> world server)
		move_request = 0x0080,  // client: I am stepping from one tile to an adjacent one
		move_confirm = 0x0081,  // server: that step is accepted (matched by sequence)
		move_reject = 0x0082,   // server: rejected - here is your authoritative tile to snap back to
		// entity streaming: the server tells a client about other entities inside its interest area
		entity_appeared = 0x0083, // a nearby entity entered view (or you just arrived near it)
		entity_moved = 0x0084,    // a known nearby entity stepped to an adjacent tile
		entity_vanished = 0x0085, // a known entity left your interest area (or disconnected)
		entity_stopped = 0x008B,  // a known entity's authoritative movement ended (leave the walk animation)
		creature_spawn_region = 0x008C, // DEBUG: a creature spawn's home tile + spawn rectangle (tint overlay)
		// static map-object streaming: the server tells a client about objects inside its interest area
		object_appeared = 0x0086, // a static map object entered the client's interest area
		object_vanished = 0x0087, // a known map object left the interest area (objects never move)
		// teleportation: the server warps a player to another map/tile, and streams teleport-tile
		// LOCATIONS into the interest area (server-authoritative; the client only renders/marks them)
		world_warp = 0x0088,            // server: you have been moved to this map + tile (load it, reset)
		teleport_tile_appeared = 0x0089, // a teleport tile entered the client's interest area
		teleport_tile_vanished = 0x008A, // a known teleport tile left the interest area (they never move)
		// combat (client <-> world server)
		attack_request = 0x0090, // client: I am attacking this target (server validates range/cooldown/damage)
		attack_event = 0x0091,   // server: <attacker> swung at <target> for <damage> (drives anim + numbers)
		entity_hp = 0x0092,      // server: this entity's current/max HP changed (the player's bar; creatures later)
		entity_experience = 0x0093, // server: the player's level/experience changed (drives the exp bar + level-ups)
		vitals_update = 0x0094,  // server: the player's stamina + hunger changed (running spends SP, eating restores
		                         // hunger); sent only to the owning client (these pools are private)
		// ground items: the server streams items lying on the map into the client's interest area; the client
		// drops an owned item onto its own tile and requests pickups. Items live in gamedata.db ground_items as
		// a per-tile stack (top = highest z); only the top item of a tile is rendered and picked up.
		ground_item_appeared = 0x00A0, // a ground item entered the client's interest area
		ground_item_vanished = 0x00A1, // a known ground item was picked up, despawned, or left the interest area
		pickup_request = 0x00A2,       // client: I am picking up the top item on my tile (server validates owner/range/cap)
		inventory_update = 0x00A3,     // server: the character's full owned-item snapshot (at entry + on any change)
		inventory_move_request = 0x00A4, // client: I dragged an owned item to a new panel position (persist it)
		equip_request = 0x00A5,          // client: equip this owned item to its slot (server resolves the slot + conflicts)
		unequip_request = 0x00A6,        // client: take this equipped item off, back to the bag
		entity_equipment_updated = 0x00A7, // server: a visible player's worn equipment changed (broadcast to observers)
		drop_item_request = 0x00A8,      // client: drop this owned item onto my tile (server validates the per-tile cap)
		action_notice = 0x00A9,          // server: a brief action-rejection reason for the player (notice_code)
		use_item_request = 0x00AA,       // client: use this owned consumable (server runs its effect, consumes a unit)
		// clock sync: the client asks the world server for its time so the Settings System tab can show it
		server_time_request = 0x00B0,  // client: what is your clock?
		server_time_response = 0x00B1, // server: my current unix time (seconds)
		// death / revive: a killed player stays down (dying animation, immovable) until they choose to revive
		revive_request = 0x00B2,       // client: revive me at my faction-home town spawn (honored only while dead)
		// stat allocation: the client stages point spends locally and submits the whole batch; the server
		// validates against the unspent pool + caps, recomputes vitals, persists, and re-sends the truth.
		allocate_stats_request = 0x00B3, // client: apply this batch of per-stat point spends (from the unspent pool)
		stats_updated = 0x00B4,          // server: authoritative stats + unspent points + recomputed vitals (allocate/level-up)
		// 0x00B5 IS PERMANENTLY DEAD. It was `recall_request` (client: recall me to a random town spawn, a
		// debug convenience bound to Escape). Retired 2026-09-15 when the user ruled Escape should only cancel
		// things (.claude/design/plans/spells.md 4.50 item 6): the client stopped sending it, and the Recall spell's
		// teleport outcome now calls world_runtime::recall_player directly, server-side, with no client
		// request at all. The id is deliberately never reused: a stale client build that still sends 0x00B5
		// must land as an unknown message and be dropped, not be misread as something else.
		entity_status_changed = 0x00B6,  // server: a visible entity's identity or combat stance changed
		stance_change_request = 0x00B7,  // client: I drew or sheathed my weapon (peace/combat pose)
		facing_change_request = 0x00B8,  // client: I turned in place to face this direction
		entity_facing_changed = 0x00B9,  // server: a visible entity turned in place (no step)
		// spells (.claude/design/plans/spells.md 4.32 - the frozen wire contract). The client asks; the server
		// judges, resolves and broadcasts; the client renders and decides nothing about outcome.
		//
		// NOTE the ids: 4.32 froze this block at 0x00B6-0x00BB, which was measured on 2026-09-06 to collide
		// with four LIVE messages (entity_status_changed, stance_change_request, facing_change_request,
		// entity_facing_changed, all above). The block is shifted by four into the first free contiguous run;
		// every FIELD LAYOUT is exactly as 4.32 froze it. The sixth message is also RENAMED, because
		// `entity_status_changed` is already taken by a shipping message meaning "this entity's mutable
		// IDENTITY changed" - a different thing from the timed states a spell leaves behind.
		//
		// 0x00BA IS PERMANENTLY DEAD. It was `spell_cast_request`, the single message that carried the aim,
		// retired 2026-09-06 when the cast became two steps (4.32's amendment: the wind-up starts on the
		// SELECT click, before an aim exists). The id is deliberately never reused: a stale client build that
		// still sends 0x00BA must land as an unknown message and be dropped, not be misread as an arm.
		spell_cast_begin = 0x00BB,      // server: <caster> started a wind-up (drives the rune circle, cast_ms)
		spell_cast_resolved = 0x00BC,   // server: the cast landed - here is its whole beat schedule
		spell_hit = 0x00BD,             // server: <spell> struck <target> for <amount> (flinch + number)
		spell_learned = 0x00BE,         // server: you acquired a spell (never revokes - spells.md 4.17)
		entity_status_effects = 0x00BF, // server: a visible entity's COMPLETE current status set
		// THE CAST IS TWO STEPS (spells.md 4.32, amended 2026-09-06): click the spell -> the wind-up begins;
		// click the target -> the wound-up spell fires. A single request carrying the aim cannot express that,
		// because it can only be sent once the aim exists - which is after the wind-up should already be
		// running. This is the 1999 flow (Client/Game.cpp:32491 sends the motion at SELECT time and only then
		// sets m_bIsGetPointingMode; the aim arrives on a later click).
		//
		// NOTE the ids AGAIN: the amendment assigned 0x00C0 / 0x00C1, which were measured on 2026-09-06 to be
		// the LIVE cache handshake (cache_sync_request / cache_sync_response, just below) - the same collision
		// that hit the first freeze. The pair is shifted into the first free contiguous run above the cache
		// block. FIELD LAYOUTS ARE EXACTLY AS THE AMENDMENT FROZE THEM; only the ids moved.
		spell_arm_request = 0x00C3,     // client: I selected this spell - start winding it up (no aim yet)
		spell_release_request = 0x00C4, // client: fire the wound-up spell at this target / tile
		// THE CANCEL (spells.md 4.35, 2026-09-06). An armed cast used to have no exit at all: the caster was
		// rooted, handle_move refused the step, and a right-click abandoned the arm on the CLIENT only - which
		// left the server holding a rooted, armed caster whose next arm request was silently dropped. An arm
		// now ends only when the player ends it, by moving, by cancelling, or by casting.
		//
		// Ids verified free against this enum before being written into 4.35: the assigned run stopped at
		// 0x00C4 and resumed at 0x00D0, so 0x00C5-0x00CF were unused AT THAT MOMENT.
		//
		// THAT SENTENCE WENT STALE THE INSTANT IT WAS WRITTEN, and it is corrected here rather than left to
		// mislead the next reader: the two lines DIRECTLY BELOW IT take 0x00C5 and 0x00C6, so the claim was
		// already false about the very ids the paragraph was introducing. Re-grepped 2026-09-07 for the
		// ground fields below: the run now stops at 0x00C8 and resumes at 0x00D0, so 0x00C9-0x00CF are the
		// free ones. (0x00BA stays permanently dead - see the block above.)
		//
		// The rule this is an example of: a "these ids are free" comment is a MEASUREMENT with a date, not a
		// property of the enum. State when it was taken and re-take it before trusting it.
		spell_cancel_request = 0x00C5,  // client: drop whatever I have armed (right-click / any local abandon)
		spell_cast_cancelled = 0x00C6,  // server: <caster>'s armed cast ended without firing - retract the circle
		// PERSISTENT GROUND FIELDS (.claude/design/plans/ground_fields.md 8 - a client <-> server contract, frozen
		// before either side was written). A field is a STREAMED WORLD OBJECT, not a beat: a beat is a
		// one-shot render event with no lifetime and no re-send, so a player who walks into view ten seconds
		// after the cast would receive nothing - invisible to exactly the observer the mechanic exists for.
		// The pattern is ground_item_appeared / _vanished plus stream_ground_items, one level up.
		//
		// PER CELL, NOT PER FIELD. A field straddling the interest-area edge has cells in and out, so a
		// per-field message would be all-or-nothing AND would have to re-send the whole list every time one
		// cell expired. Cost: 25 messages of 24 bytes for a Cloud Kill, comparable to a loot drop.
		ground_field_appeared = 0x00C7, // server: a field cell is burning here - on placement AND on stream-in
		ground_field_vanished = 0x00C8, // server: a known field cell is gone (expired / removed / left the AOI)
		// client cache (.claude/design/plans/partial/cache-system.md): the client hash-validates its locally cached copies of
		// server-authored static content and pulls only what changed. Handshaken once per loading phase (login
		// for char-select resources, world-enter for in-world resources); the server can also push a fresh copy
		// to a connected client when the underlying data is edited.
		cache_sync_request = 0x00C0,  // client: here are the hashes I hold for these resources - what changed?
		cache_sync_response = 0x00C1, // server: per resource, UNCHANGED or the new hash + canonical bytes
		cache_update = 0x00C2,        // server push: this resource changed - here is the new hash + bytes
		// the server-owned sky (.claude/design/decisions/shadows.md): the world clock and each map's weather
		world_clock = 0x00D0, // server: the global day-night time (pushed on entry and every few seconds)
		map_weather = 0x00D1, // server: a map's cloud/precipitation levels (on entry, warp, and change)
		// NPC dialogue (working/reference/historical/docs/plans/npc-dialogue.md): thin id-only messages - the client already holds the
		// whole talk tree + its localized text through the content cache, so the wire only moves WHERE the
		// server-authoritative conversation stands. No display text ever rides here.
		npc_interact_request = 0x00E0, // client: I clicked this interactable NPC (server validates + rolls a greeting)
		npc_interact_open = 0x00E1,    // server: interaction open - show the offering menu with this rolled greeting
		npc_offering_request = 0x00E2, // client: I picked this offering button (talk -> enter the talk tree)
		npc_talk_state = 0x00E3,       // server: the conversation now stands at this talk node (entry and every branch)
		npc_choice_request = 0x00E4,   // client: I picked this choice inside the current node
		npc_leave_request = 0x00E5,    // client: I pressed Leave / Escape - end the conversation
		npc_interact_end = 0x00E6,     // server: the conversation is over (leave, close action, or force-end)
		// shops (.claude/design/plans/completed/shop-dialog.md): opened from an NPC's Shop offering exactly like a talk. Ids-and-
		// prices only - item display data resolves from the items cache; item + gold MOVES ride the existing
		// inventory_update stream. The buy-back pool list is the one shop-specific payload.
		shop_open_request = 0x00E7,    // client: I picked a Shop offering on this NPC - open its shop
		shop_open = 0x00E8,            // server: the shop is open - capabilities + buyable stock + the buy-back pool
		shop_buy_request = 0x00E9,     // client: buy N of this shop ware
		shop_sell_request = 0x00EA,    // client: sell this owned bag item (guid)
		shop_buyback_request = 0x00EB, // client: buy this buy-back pool row back
		shop_repair_request = 0x00EC,  // client: repair one owned item (guid), or everything damaged (a flag)
		shop_state = 0x00ED,           // server: the buy-back pool changed (after a sell / buy-back) - the new list
		chat_send_request = 0x00EE,    // client: I said this, on this channel
		chat_message = 0x00EF,         // server: someone said this - to everyone entitled to hear it, sender included
		chat_rejected = 0x00F0,        // server: your line was refused, and why
		debug_kill_request = 0x00F1,   // client: kill me (DEF_CLAUDE_TESTING on BOTH sides; see the struct)
		// RESURRECTION CONSENT + THE SCAN ANSWER (.claude/design/plans/spells.md 4.50 item 8 and 4.60; frozen with
		// the client 2026-09-08). Both were designed with their resolvers and deliberately left unsent until
		// the shapes were agreed, because a one-sided packet breaks a running game with nothing on screen.
		//
		// Ids MEASURED free against this enum on 2026-09-08: the assigned run stopped at 0x00F1 and the next
		// assignment is 0x0100, so 0x00F2-0x00FF were unused AT THAT MOMENT. (0x00BA stays permanently dead -
		// see the spell block above.) That is a measurement with a date, not a property of the enum: re-take
		// it before trusting it.
		resurrect_offer = 0x00F2,  // server -> the DEAD player ALONE: <caster> offers to raise you; answer within
		resurrect_answer = 0x00F3, // client: my answer to the standing offer (yes / no)
		spell_scan_result = 0x00F4, // server -> the CASTER ALONE: this entity's hp and mp, as raw numbers
		// THE WIZARD TOWER MAGIC SHOP (.claude/design/plans/completed/magic-shop.md sect. 7; frozen with the client 2026-09-15). Ids
		// measured free against this enum on 2026-09-15: the assigned run stopped at 0x00F4 and 0x0100 is
		// inter-server. The reply to a learn is the EXISTING spell_learned, and the gold debit rides the existing
		// inventory_update, so the shop needs no message of its own for either.
		spell_shop_open_request = 0x00F5, // client: I picked a Spell Shop offering on this NPC - open its list
		spell_shop_open = 0x00F6,         // server: the spell shop is open - its spells and their prices
		spell_learn_request = 0x00F7,     // client: learn this spell from the open spell shop
		// internal login <-> world server channel (never sent by clients). THE WHOLE 0x0100 BLOCK IS
		// INTER-SERVER: is_interserver_message() below answers by range, and both servers refuse any id in it
		// that arrives on a client-facing socket.
		preload_request = 0x0100,
		preload_response = 0x0101,
		preload_cancel = 0x0102,
		// the login server asks whether a character is in the world before deleting it (standards wave,
		// 2026-09-16). Ids MEASURED free on 2026-09-16: 95 assigned ids, no duplicates, and 0x0100-0x0102 the
		// only ones in this block; nothing in client/ names a raw 0x01xx id.
		character_presence_request = 0x0103,
		character_presence_response = 0x0104,
		// the link's hb_schema identity check (P4, 2026-09-29). Ids MEASURED free on 2026-09-29: 0x0100-0x0104
		// the only ones in this block, and no raw 0x01xx id in client/, server/ or loginserver/.
		interserver_hello = 0x0105,
		interserver_hello_response = 0x0106,
	};

	// The inter-server block: [0x0100, 0x0200). Every id in it travels ONLY on the login <-> world link.
	inline constexpr std::uint16_t interserver_message_id_first = 0x0100;
	inline constexpr std::uint16_t interserver_message_id_end = 0x0200;

	// True for an id in the inter-server block. A client-facing dispatcher refuses such a message outright
	// (logged, never handled), whatever the id's own handler would have done with it.
	[[nodiscard]] constexpr bool is_interserver_message(message_id id)
	{
		const auto raw = static_cast<std::uint16_t>(id);
		return raw >= interserver_message_id_first && raw < interserver_message_id_end;
	}

	// fixed wire widths (also the gameplay caps; the client's textboxes match)
	inline constexpr std::size_t account_name_size = 10;
	inline constexpr std::size_t account_password_size = 10;
	inline constexpr std::size_t account_email_size = 50;
	inline constexpr std::size_t character_name_size = 10;
	// minimum lengths (validated server-side; the client pre-checks with the same values)
	inline constexpr std::size_t account_name_min_size = 3;
	inline constexpr std::size_t account_password_min_size = 4;
	inline constexpr std::size_t character_slot_count = 4;
	inline constexpr std::size_t character_stat_count = 7; // str, vit, dex, int, mag, spi, agi
	// creation model: every stat starts at the base floor, and the player distributes a fixed pool of
	// creation points on top (archetype presets pre-fill them, editable). Enforced identically client-side
	// (the stepper UI) and login-side (create validation). The per-level allocation model that follows uses
	// the same base floor; its limits (per-stat cap, points/level, level cap) are server config streamed at
	// world-enter, NOT fixed here, so tuning propagates without a client rebuild.
	inline constexpr int character_stat_base = 10;         // floor + starting value of every stat
	inline constexpr int character_creation_points = 10;   // points distributed across stats at creation
	inline constexpr int character_stat_creation_sum =     // total of all stats a valid new character has
		static_cast<int>(character_stat_count) * character_stat_base + character_creation_points;
	// single-use enter-game ticket: a random lowercase-hex string (matches the salt format,
	// 16 bytes -> 32 hex chars). Binds the login server's world preload to the client's
	// subsequent connection to the world server.
	inline constexpr std::size_t ticket_hex_size = 32;
	// world-server address handed back to the client on a successful enter-game (an IP or
	// host name); fixed-size zero-padded like every other wire string.
	inline constexpr std::size_t host_name_size = 64;
	// map internal name on the wire (lowercase [a-z0-9_], <= 31 chars; matches the .map header).
	inline constexpr std::size_t map_name_size = 32;
	// the inter-server hello's schema identity: SHA-256 of the built hb_schema library as lowercase hex
	// (build/generated/<Configuration>/hb_schema/hb_schema_hash.h).
	inline constexpr std::size_t schema_library_hash_size = 64;

	// One chat message, in BYTES. Chosen so a full message wraps to six lines in the say bubble's 210
	// logical-px column, which is two three-line segments - see .claude/design/plans/completed/chat_system.md. Emoji cross
	// the wire as their ASCII ":shortcode:", never as a codepoint, so they cost this budget what their
	// shortcode costs and the whole path stays ASCII.
	inline constexpr std::size_t chat_text_size = 192;
	// upper bound on the items carried in one inventory_update snapshot. Comfortably above the gameplay
	// inventory cap (worn items count toward it too), and far under max_payload_size (shared/net/connection.h's
	// frame cap) at ~25 bytes/item. The count rides the wire as a u16; both the writer and the reader clamp
	// to this.
	inline constexpr std::size_t max_inventory_items = 256;

	// Sequential little-endian payload writer: the message id goes first, fields follow
	// in declaration order.
	class payload_writer
	{
	public:
		explicit payload_writer(message_id id);
		// framing-free byte accumulator (NO leading message id) for building cache resource blobs and other
		// sub-payloads; pair it with take_bytes(). The message-id constructor stays the normal message path.
		payload_writer() = default;

		void write_u8(std::uint8_t value);
		void write_u16(std::uint16_t value);
		void write_u32(std::uint32_t value);
		void write_i32(std::int32_t value);
		void write_u64(std::uint64_t value);

		// zero-padded fixed field; over-length input is truncated (caps match gameplay)
		void write_fixed_string(std::string_view text, std::size_t field_size);

		// variable-length string: a u16 byte length then the bytes (no terminator). For genuinely
		// variable internal text (item names / descriptions) where a fixed field would waste space or
		// truncate; the 1999-style fields stay write_fixed_string. Over-0xffff input is truncated.
		void write_string(std::string_view text);

		// opaque byte blob: a u32 byte length then the bytes. Carries a whole cache resource's canonical bytes
		// inside a message; over-length input is truncated to max_cache_blob_size.
		void write_blob(std::span<const std::uint8_t> bytes);

		[[nodiscard]] message take(delivery_class delivery = delivery_class::reliable_ordered);
		// the accumulated bytes as-is (the framing-free path: build a blob, then hash/ship it)
		[[nodiscard]] std::vector<std::uint8_t> take_bytes();

	private:
		std::vector<std::uint8_t> m_bytes;
	};

	// Sequential reader; any out-of-bounds read marks the payload bad and zero-fills.
	class payload_reader
	{
	public:
		explicit payload_reader(std::span<const std::uint8_t> payload);

		[[nodiscard]] std::uint8_t read_u8();
		[[nodiscard]] std::uint16_t read_u16();
		[[nodiscard]] std::uint32_t read_u32();
		[[nodiscard]] std::int32_t read_i32();
		[[nodiscard]] std::uint64_t read_u64();
		[[nodiscard]] std::string read_fixed_string(std::size_t field_size);
		// reads a u16 length then that many bytes; a length past the payload end marks the reader invalid.
		[[nodiscard]] std::string read_string();
		// reads a u32 length then that many bytes (the write_blob pairing); a length past the payload end or
		// over max_cache_blob_size marks the reader invalid.
		[[nodiscard]] std::vector<std::uint8_t> read_blob();

		[[nodiscard]] bool is_valid() const
		{
			return m_valid;
		}

	private:
		std::span<const std::uint8_t> m_payload;
		std::size_t m_position = 0;
		bool m_valid = true;
	};

	// Peeks the leading message id of a received payload (nullopt = too short).
	[[nodiscard]] std::optional<message_id> peek_message_id(const message& received);

	//============================================================================
	// account creation (the first protocol slice)
	//============================================================================

	struct account_create_request
	{
		static constexpr message_id id = message_id::account_create_request;

		std::string name;     // <= account_name_size
		std::string password; // <= account_password_size (hashed server-side, never stored)
		std::string email;    // <= account_email_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<account_create_request> deserialize(const message& received);
	};

	enum class account_create_result : std::uint8_t
	{
		ok = 0,
		name_taken = 1,
		invalid_input = 2,
		server_error = 3,
	};

	struct account_create_response
	{
		static constexpr message_id id = message_id::account_create_response;

		account_create_result result = account_create_result::server_error;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<account_create_response> deserialize(const message& received);
	};

	//============================================================================
	// login and the character list
	//============================================================================

	// One worn equipment piece of a player, enough to draw the on-character overlay: the display-catalog id
	// (which world model pak to draw) + the slot it occupies (the layer order). VISUAL gear only - never guids,
	// bag positions, or tooltip text. Rides on entity_appeared / entity_equipment_updated (other players in the
	// world) AND on character_summary (the select screen's own dolls).
	struct worn_item
	{
		std::uint16_t display_id = 0;
		std::uint8_t equip_position = 0; // hb::shared::game::equip_position (1..12; 0 = none)
	};
	// upper bound on the worn pieces carried in one message - one per equip_position slot, with headroom. The
	// count rides the wire as a u8; both the writer and reader clamp to this.
	inline constexpr std::size_t max_worn_items = 16;

	// one character as the select screen needs it: name, the raw appearance bytes (per protocol principles: plain
	// values, no bit-packing), level, its currently equipped gear (so the slot doll shows the character dressed),
	// and the RAW internal name of the map it is standing on (shown as-is until a map-name cache reaches login).
	struct character_summary
	{
		std::string name; // <= character_name_size
		hb::shared::game::appearance look{};
		std::uint16_t level = 1;
		std::vector<worn_item> worn;   // equipped pieces, for the dressed slot-doll
		std::string map_name;          // raw internal map id the character last stood on (e.g. "aresden")
	};

	// A character-creation archetype preset (dev-authored in world.db archetype_presets): the internal name
	// and the seven starting stat values in canonical order. Delivered to the client through the cache system
	// (cache_resource::archetype_presets, .claude/design/plans/partial/cache-system.md) so the creation screen's optional
	// archetype buttons come straight from the database (a designer re-tunes them with no client rebuild). The
	// name is the INTERNAL value; the client localizes it through the loc_archetype cache (key
	// 'archetype.<name>.name'), falling back to the raw name until it is delivered.
	struct archetype_preset
	{
		std::string name; // internal name (e.g. "warrior"); localized client-side via the loc_archetype cache
		std::array<std::uint16_t, character_stat_count> stats{}; // str, vit, dex, int, mag, spi, agi
	};
	// upper bound on the presets carried in one cache blob (well above the five authored today); the count
	// rides as a u8 and both sides clamp to it.
	inline constexpr std::size_t max_archetype_presets = 32;

	struct login_request
	{
		static constexpr message_id id = message_id::login_request;

		std::string name;     // <= account_name_size
		std::string password; // <= account_password_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<login_request> deserialize(const message& received);
	};

	enum class login_result : std::uint8_t
	{
		ok = 0,
		bad_credentials = 1,
		server_error = 2,
	};

	struct login_response
	{
		static constexpr message_id id = message_id::login_response;

		login_result result = login_result::server_error;
		std::vector<character_summary> characters; // <= character_slot_count

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<login_response> deserialize(const message& received);
	};

	//============================================================================
	// character creation
	//============================================================================

	// the client sends optimistically and assumes success; the server validates
	// everything and rejects with a reason when the claim is invalid
	struct character_create_request
	{
		static constexpr message_id id = message_id::character_create_request;

		std::string account;  // <= account_name_size (re-authenticated per request)
		std::string password; // <= account_password_size
		std::string name;     // <= character_name_size
		hb::shared::game::appearance look{};
		std::array<std::uint8_t, character_stat_count> stats{}; // str, vit, dex, int, mag, spi, agi

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_create_request> deserialize(const message& received);
	};

	enum class character_create_result : std::uint8_t
	{
		ok = 0,
		name_taken = 1,
		invalid_input = 2,
		account_full = 3,
		bad_credentials = 4,
		server_error = 5,
	};

	struct character_create_response
	{
		static constexpr message_id id = message_id::character_create_response;

		character_create_result result = character_create_result::server_error;
		std::vector<character_summary> characters; // the refreshed list on success

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_create_response> deserialize(const message& received);
	};

	//============================================================================
	// password change
	//============================================================================

	struct change_password_request
	{
		static constexpr message_id id = message_id::change_password_request;

		std::string account;      // <= account_name_size
		std::string old_password; // <= account_password_size
		std::string new_password; // <= account_password_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<change_password_request> deserialize(const message& received);
	};

	enum class change_password_result : std::uint8_t
	{
		ok = 0,
		bad_credentials = 1,
		invalid_input = 2,
		server_error = 3,
	};

	struct change_password_response
	{
		static constexpr message_id id = message_id::change_password_response;

		change_password_result result = change_password_result::server_error;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<change_password_response> deserialize(const message& received);
	};

	//============================================================================
	// character deletion (cascades through everything the character owns)
	//============================================================================

	struct delete_character_request
	{
		static constexpr message_id id = message_id::delete_character_request;

		std::string account;  // <= account_name_size
		std::string password; // <= account_password_size
		std::string name;     // <= character_name_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<delete_character_request> deserialize(const message& received);
	};

	enum class delete_character_result : std::uint8_t
	{
		ok = 0,
		bad_credentials = 1,
		not_found = 2,
		server_error = 3,
	};

	struct delete_character_response
	{
		static constexpr message_id id = message_id::delete_character_response;

		delete_character_result result = delete_character_result::server_error;
		std::vector<character_summary> characters; // the refreshed list

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<delete_character_response> deserialize(const message& received);
	};

	//============================================================================
	// enter game (client asks the login server to hand it to the world)
	//============================================================================

	struct enter_game_request
	{
		static constexpr message_id id = message_id::enter_game_request;

		std::string account;   // <= account_name_size (re-authenticated)
		std::string password;  // <= account_password_size
		std::string character; // <= character_name_size (must be owned by the account)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<enter_game_request> deserialize(const message& received);
	};

	enum class enter_game_result : std::uint8_t
	{
		ok = 0,
		bad_credentials = 1,
		not_owner = 2,        // the account does not own a character by that name
		position_invalid = 3, // the world rejected the stored spawn position
		world_full = 4,
		already_in_game = 5,
		world_unavailable = 6, // the world server did not answer in time
		server_error = 7,
	};

	// On ok the client disconnects from the login server, connects to world_host:world_port,
	// and presents ticket. On any failure the client shows a generic "unable to enter" message
	// keyed by result; the host/port/ticket fields are unused.
	struct enter_game_response
	{
		static constexpr message_id id = message_id::enter_game_response;

		enter_game_result result = enter_game_result::server_error;
		std::string world_host; // <= host_name_size
		std::uint16_t world_port = 0;
		std::string ticket;     // ticket_hex_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<enter_game_response> deserialize(const message& received);
	};

	//============================================================================
	// world entry (client connects to the world server and claims its ticket)
	//============================================================================

	struct world_enter_request
	{
		static constexpr message_id id = message_id::world_enter_request;

		std::string character; // <= character_name_size (must match the reserved entry)
		std::string ticket;    // ticket_hex_size (single-use, from the enter-game response)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_enter_request> deserialize(const message& received);
	};

	enum class world_enter_result : std::uint8_t
	{
		ok = 0,
		bad_ticket = 1,   // no matching reservation (wrong/expired/already-claimed ticket)
		server_error = 2,
	};

	// The world-entry blob: the spawned character's server-assigned object id, where it is, and
	// what it looks like - enough for the client to render and place it.
	struct world_enter_response
	{
		static constexpr message_id id = message_id::world_enter_response;

		world_enter_result result = world_enter_result::server_error;
		std::uint32_t object_id = 0;
		std::string map_name; // <= map_name_size
		std::int32_t x = 0;
		std::int32_t y = 0;
		std::uint8_t direction = 0;
		hb::shared::game::appearance look{};
		std::string name; // <= character_name_size
		std::uint16_t level = 1;
		// experience into the current level + what the next level requires (0 at the cap). The client draws the
		// exp bar as a pure experience / experience_next, so it never needs the server's curve. Updated in-world
		// by entity_experience messages.
		std::uint64_t experience = 0;
		std::uint64_t experience_next = 0;
		// the player's seven primary stats in canonical order (str, vit, dex, int, mag, spi, agi). The client
		// displays these on the Character sheet; it never derives vitals from them (the server owns that math).
		std::array<std::uint16_t, character_stat_count> stats{};
		// points earned but not yet spent (level-ups grant them; a fresh character has 0). The Level-Up
		// allocate dialog spends from this pool and submits a batch; the server re-sends the reconciled total.
		std::uint16_t unspent_stat_points = 0;
		// allocation limits, streamed from server config so tuning propagates without a client rebuild: the
		// base/floor value every stat starts at, the per-stat hard cap, the points granted per level, and the
		// level cap. The client uses these to drive + bound the allocate UI.
		std::uint16_t stat_base = 10;
		std::uint16_t stat_cap = 200;
		std::uint16_t stat_points_per_level = 3;
		std::uint16_t stat_max_level = 160;
		// the spawned character's vital pools (current + max) and hunger. current == max on entry (no combat
		// yet); the client draws these as the bottom-left bars and updates them as combat/regen messages arrive.
		std::int32_t hp = 0;
		std::int32_t max_hp = 0;
		std::int32_t mp = 0;
		std::int32_t max_mp = 0;
		std::int32_t sp = 0;
		std::int32_t max_sp = 0;
		std::int32_t hunger = 0;
		std::int32_t max_hunger = 0;
		// the player's authoritative melee swing duration in ms (one full swing). The client times its swing
		// ANIMATION to this and paces its attacks by it, so it can never visually swing faster than a hit can
		// land. A single value today (full bare-hand swing); later it varies with the equipped weapon/strength.
		std::int32_t attack_swing_ms = 600;
		// the CRITICAL strike's reach in tiles (Chebyshev). Bare-hand basic attacks are always 1 tile; the
		// critical is the only attack that reaches farther (overrides the melee range). The client mirrors this.
		std::int32_t crit_attack_range = 2;
		// the bare-hand melee range (worldserver.json) the Character sheet shows when no weapon is worn, plus the
		// STR melee bonus at max STR in basis points (1000 = +100%). The sheet mirrors the server's damage formula
		// to show the player's potential range: roll * (1 + str_frac), where str_frac ramps linearly from 0 at
		// stat_base to (str_damage_bonus_bp / 1000) at stat_cap. Streamed so the client never hardcodes the curve.
		std::uint16_t hand_damage_min = 1;
		std::uint16_t hand_damage_max = 5;
		std::uint16_t str_damage_bonus_bp = 1000;
		// percentage-defense mitigation config (worldserver.json): reduction = min(defense_cap, defense / (defense +
		// defense_k)). The Character sheet mirrors it to show a Damage Reduction %. defense_cap_pct is the cap as a
		// whole percent (80 = 80%). Streamed so the sheet never hardcodes the curve.
		std::uint16_t defense_k = 60;
		std::uint16_t defense_cap_pct = 80;
		// the player's own identity (team + PvP state). The client uses these to compute the relationship to
		// other entities (cursor/nameplate). Default traveler/civilian/innocent until factions are assignable.
		std::uint8_t faction = 0;       // hb::shared::game::faction (0 = traveler)
		std::uint8_t engagement = 0;    // hb::shared::game::engagement (0 = civilian)
		std::int32_t criminal_count = 0; // > 0 = flagged (red)
		std::uint8_t damage_allowed = 1; // 0 = this whole map is a no-combat safe zone (client suppresses the
		                                 // attack cursor; the server is the authority that no-ops the damage)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_enter_response> deserialize(const message& received);
	};

	//============================================================================
	// in-world movement (client <-> world server)
	//============================================================================

	// The client predicts its own movement (it walks immediately) and reports each one-tile step. The
	// server is authoritative: it checks the claimed origin matches where it has the character, that the
	// destination is adjacent and standable, and that the step is not faster than allowed, then confirms
	// or rejects. The sequence number lets a confirm/reject be matched to the step that produced it while
	// several are in flight (the client caps how far ahead it predicts).
	struct move_request
	{
		static constexpr message_id id = message_id::move_request;

		std::uint16_t sequence = 0; // client step counter
		std::int16_t from_x = 0;    // tile the step starts on (server checks it matches its record)
		std::int16_t from_y = 0;
		std::int16_t to_x = 0;      // destination tile (must be an adjacent, standable tile)
		std::int16_t to_y = 0;
		std::uint8_t direction = 0; // facing for the step (0-7)
		std::uint8_t running = 0;   // 0 = walk, 1 = run (sets the speed the server times against)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<move_request> deserialize(const message& received);
	};

	// The step identified by sequence was accepted; the client's prediction stands and it can retire that
	// in-flight step. (Position is implied - the client already moved there.)
	struct move_confirm
	{
		static constexpr message_id id = message_id::move_confirm;

		std::uint16_t sequence = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<move_confirm> deserialize(const message& received);
	};

	// WHY a step was refused. The client needs this to tell an OCCUPANCY loss (someone took the tile first -
	// re-path around them and keep walking) from an AUTHORITY CORRECTION (our simulation disagreed - accept the
	// snap and do not re-plan). Without it nine distinct causes collapse to one wordless position snap, and the
	// client cannot recover a journey it should have recovered.
	//
	// ONLY blocked_entity and blocked_terrain authorize a client re-path. Every other value is a correction the
	// client accepts as-is: the client decides nothing about the outcome, it only chooses whether to keep its
	// existing goal. `unspecified` is the safe default so an unclassified server path can never fake a re-path.
	enum class move_reject_reason : std::uint8_t
	{
		unspecified = 0,     // not classified - treat as an authority correction
		blocked_entity = 1,  // another entity holds the destination tile (the tile race) - re-path around it
		blocked_terrain = 2, // the destination is not walkable - re-path
		bad_origin = 3,      // the claimed origin disagreed with ours - accept and re-plan from the snap
		too_fast = 4,        // the step arrived before the movement cooldown elapsed - accept, do not re-path
		immobile = 5,        // this state forbids movement at all (dead, teleport pending)
		out_of_range = 6,    // the destination is not adjacent to the origin, or is off-map
		staggered = 7,       // a hit's flinch is still playing - accept, do not re-path. Split out of immobile
		                     // because it is the one movement lock that expires on its own in well under a
		                     // second: a client that wants to retry rather than drop the journey can only tell
		                     // a transient stagger from a real state lock (dead / teleport) if they differ here.
		bad_facing = 8,      // the claimed facing does not match the claimed step - a MALFORMED request, not a
		                     // world state. Never a re-path (there is nothing to route around); the client
		                     // adopts the authoritative facing carried in the reject.
		map_unavailable = 9, // the session names a map this server does not hold - a server-side state fault.
		                     // Never a re-path: a retry would fail identically.
	};

	// The step identified by sequence was refused (bad origin, blocked/occupied destination, too fast).
	// The client snaps to the authoritative tile/facing carried here and re-plans from there.
	struct move_reject
	{
		static constexpr message_id id = message_id::move_reject;

		std::uint16_t sequence = 0;
		std::int16_t x = 0;         // authoritative tile to snap back to
		std::int16_t y = 0;
		std::uint8_t direction = 0; // authoritative facing
		move_reject_reason reason = move_reject_reason::unspecified; // whether the client may re-path

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<move_reject> deserialize(const message& received);
	};

	// Clock sync + latency probe: the client asks the world server for its time (the Settings System tab
	// shows the server clock) and the server echoes the request's token, so the client can match the reply
	// to its send and measure the round-trip time. Stateless - the server replies the moment it receives it.
	struct server_time_request
	{
		static constexpr message_id id = message_id::server_time_request;

		std::uint32_t client_token = 0; // opaque; echoed back to match the reply + measure the round-trip

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<server_time_request> deserialize(const message& received);
	};

	struct server_time_response
	{
		static constexpr message_id id = message_id::server_time_response;

		std::uint64_t unix_seconds = 0; // server clock, seconds since the unix epoch (UTC)
		std::uint32_t client_token = 0; // the request's token, echoed verbatim (round-trip measurement)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<server_time_response> deserialize(const message& received);
	};

	// Server -> client: the world's day-night time, plus the PACE it advances at. time_scaled spans one
	// full cycle (0 = midnight wrap, 32768 ~ noon) as the light model's t in 1/65535 steps.
	//
	// The push is a periodic RESYNC, not the animation. The server re-sends this every few seconds on a
	// fixed wall-clock cadence that does not scale with the configured cycle length, so a client that
	// only applied time_scaled would step the whole sky - sun position, ambient, light shafts - in
	// discrete jumps and sit still in between (invisible on a long day, visible stair-stepping on a
	// short one). The client advances t LOCALLY between pushes and treats each arriving push as the
	// authoritative correction.
	//
	// t does NOT advance at a constant rate, which is why both durations are on the wire and a single
	// client-side rate will not do: the day phase (t hb::shared::game::day_phase_start ->
	// day_phase_end) takes day_seconds of real time and the night phase (the rest of t, wrapping through
	// midnight) takes night_seconds, so t moves at day_phase_span / day_seconds through the day and at
	// night_phase_span / night_seconds through the night. Those spans and boundaries are
	// shared/game/day_cycle.h - both sides read them from there.
	//
	// Both durations are REAL seconds, clamped to the u16 ceiling (65535 ~ 18.2h per phase) on the way
	// out; the server logs a warning if a configured cycle would have overflowed. A zero duration means
	// that phase has no configured length: do not advance locally through it, wait for the next push.
	struct world_clock
	{
		static constexpr message_id id = message_id::world_clock;

		std::uint16_t time_scaled = 0;   // t in 1/65535 steps
		std::uint16_t day_seconds = 0;   // real seconds the DAY phase takes end to end
		std::uint16_t night_seconds = 0; // real seconds the NIGHT phase takes end to end

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_clock> deserialize(const message& received);
	};

	// Server -> client: a map's sky levels, 0..255 each (the server sim slides them gradually - the
	// client renders them directly). map_name lets the client drop a stale push racing a warp.
	struct map_weather
	{
		static constexpr message_id id = message_id::map_weather;

		std::string map_name;
		std::uint8_t clouds = 0;  // 0 = clear .. 255 = dense cover
		std::uint8_t weather = 0; // 0 = dry .. 255 = thunderstorm

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<map_weather> deserialize(const message& received);
	};

	// Client -> server: the dead player asks to be revived at their faction-home town spawn. No payload - the
	// server knows which session sent it and ignores the request unless that session is actually dead.
	struct revive_request
	{
		static constexpr message_id id = message_id::revive_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<revive_request> deserialize(const message& received);
	};

	// The client stages point spends in its Level-Up allocate dialog and submits the whole batch at once
	// (never per point). deltas are signed and in canonical stat order: positive spends from the unspent
	// pool onto that stat. Negative (refund/respec) is reserved for the future and rejected today. The
	// server validates the batch (pool sufficiency, per-stat cap, no negatives), applies it atomically
	// (all-or-nothing), recomputes vitals, persists, and answers with stats_updated - which the client
	// adopts wholesale, so a rejected batch simply re-syncs the unchanged truth.
	struct allocate_stats_request
	{
		static constexpr message_id id = message_id::allocate_stats_request;

		std::array<std::int16_t, character_stat_count> deltas{}; // per-stat point spends, canonical order

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<allocate_stats_request> deserialize(const message& received);
	};

	// The authoritative progression state, pushed after a level-up (new points + bigger pools) or an
	// allocate attempt (accepted => new stats; rejected => unchanged). The client replaces its local copy
	// wholesale; there is no partial apply. Vitals are recomputed server-side (the client is only told the
	// numbers); current values are preserved across a recompute (a bigger max does not top you up).
	struct stats_updated
	{
		static constexpr message_id id = message_id::stats_updated;

		std::array<std::uint16_t, character_stat_count> stats{}; // canonical order (str, vit, dex, int, mag, spi, agi)
		std::uint16_t unspent_stat_points = 0;
		std::int32_t hp = 0;
		std::int32_t max_hp = 0;
		std::int32_t mp = 0;
		std::int32_t max_mp = 0;
		std::int32_t sp = 0;
		std::int32_t max_sp = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<stats_updated> deserialize(const message& received);
	};

	//============================================================================
	// NPC dialogue (working/reference/historical/docs/plans/npc-dialogue.md)
	//============================================================================
	// Server-authoritative conversation flow, ids only: the tree structure + localized text are already on
	// the client via the content cache (cache_resource::npc_dialogue + loc_dialogue), so these messages
	// carry nothing but the NPC's guid and which greeting/node/offering/choice id the conversation is at.

	// Client -> server: open an interaction with this NPC (sent when the player clicks an interactable NPC
	// and is within npc_interaction_range_tiles; the server re-validates everything).
	struct npc_interact_request
	{
		static constexpr message_id id = message_id::npc_interact_request;

		std::uint32_t npc_guid = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_interact_request> deserialize(const message& received);
	};

	// Server -> client: the interaction is open - show the offering menu with this server-rolled greeting.
	struct npc_interact_open
	{
		static constexpr message_id id = message_id::npc_interact_open;

		std::uint32_t npc_guid = 0;
		std::uint32_t greeting_id = 0; // npc_greetings.id (the client resolves its text via the cache)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_interact_open> deserialize(const message& received);
	};

	// Client -> server: the player picked one of the NPC's offering buttons.
	struct npc_offering_request
	{
		static constexpr message_id id = message_id::npc_offering_request;

		std::uint32_t npc_guid = 0;
		std::uint32_t offering_id = 0; // npc_offerings.id (must belong to this NPC)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_offering_request> deserialize(const message& received);
	};

	// Server -> client: the conversation now stands at this talk node (on entering the talk tree and on
	// every accepted branch).
	struct npc_talk_state
	{
		static constexpr message_id id = message_id::npc_talk_state;

		std::uint32_t npc_guid = 0;
		std::uint32_t node_id = 0; // npc_talk_nodes.id

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_talk_state> deserialize(const message& received);
	};

	// Client -> server: the player picked a choice inside the current talk node.
	struct npc_choice_request
	{
		static constexpr message_id id = message_id::npc_choice_request;

		std::uint32_t npc_guid = 0;
		std::uint32_t choice_id = 0; // npc_talk_choices.id (must belong to the current node)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_choice_request> deserialize(const message& received);
	};

	// Client -> server: the player pressed Leave (or Escape) - end the conversation.
	struct npc_leave_request
	{
		static constexpr message_id id = message_id::npc_leave_request;

		std::uint32_t npc_guid = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_leave_request> deserialize(const message& received);
	};

	// Server -> client: the conversation is over (an acknowledged leave, a close-action choice, or a server
	// force-end: the player moved out of range, entered combat, warped, or the NPC died).
	struct npc_interact_end
	{
		static constexpr message_id id = message_id::npc_interact_end;

		std::uint32_t npc_guid = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_interact_end> deserialize(const message& received);
	};

	//============================================================================
	// shops (.claude/design/plans/completed/shop-dialog.md)
	//============================================================================
	// A shop opens from an NPC's Shop offering exactly like a talk does, inside the same interaction (the
	// same range/auto-end rules apply; npc_interact_end also closes an open shop). The wire carries ids +
	// prices only: the client resolves every display field from the items cache. Item and gold MOVES ride
	// the existing inventory_update snapshot; only the buy-back pool has its own refresh (shop_state).

	// upper bound on the buyable wares one shop_open carries (a u16 count; both sides clamp to it)
	inline constexpr std::size_t max_shop_stock = 64;
	// upper bound on the buy-back rows carried (a u8 count) - the pool itself is capped at
	// hb::shared::game::shop_buyback_pool_max (12), so this only guards a malformed payload.
	inline constexpr std::size_t max_shop_sold = 16;

	// one buyable ware of an open shop: which item, and the authoritative unit price the server will charge
	// (items.buy_price; 0 = free, never negative here - unbuyable rows are not sent).
	struct shop_stock_row
	{
		std::uint32_t item_id = 0;
		std::int32_t buy_price = 0;
	};

	// one row of the character's buy-back pool: the durable row id (gamedata.db buyback_history.id) the
	// client hands back in shop_buyback_request, what was sold, and what the shop paid (the buy-back charge
	// is the shared shop_buyback_price of it). Listed newest first.
	struct shop_sold_row
	{
		std::uint64_t buyback_id = 0;
		std::uint32_t item_id = 0;
		std::uint32_t quantity = 1;
		std::int32_t sale_value = 0;
	};

	// Client -> server: the player picked a Shop offering on this NPC - open that shop. Mirrors
	// npc_offering_request (the server validates the offering belongs to the NPC, is kind shop, and the
	// interaction is still open + in range); a separate message so the talk path stays talk-only.
	struct shop_open_request
	{
		static constexpr message_id id = message_id::shop_open_request;

		std::uint32_t npc_guid = 0;
		std::uint32_t offering_id = 0; // npc_offerings.id (kind = shop; its shop_id names the shop)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_open_request> deserialize(const message& received);
	};

	// Server -> client: the shop is open - its capability flags (which tabs to show), the buyable stock,
	// and the character's current buy-back pool.
	struct shop_open
	{
		static constexpr message_id id = message_id::shop_open;

		std::uint32_t npc_guid = 0;
		std::uint32_t shop_id = 0;
		std::uint8_t can_buy = 0;
		std::uint8_t can_sell = 0;
		std::uint8_t can_repair = 0;
		std::vector<shop_stock_row> stock; // <= max_shop_stock, in the shop's authored order
		std::vector<shop_sold_row> sold;   // <= max_shop_sold, newest first

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_open> deserialize(const message& received);
	};

	// Client -> server: buy `quantity` of a ware from the open shop. Carries the item id (not a list index)
	// so a concurrent stock edit can never buy the wrong item.
	struct shop_buy_request
	{
		static constexpr message_id id = message_id::shop_buy_request;

		std::uint32_t npc_guid = 0;
		std::uint32_t item_id = 0;
		std::uint32_t quantity = 1;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_buy_request> deserialize(const message& received);
	};

	// Client -> server: sell some (or all) of one owned bag item to the open shop.
	struct shop_sell_request
	{
		static constexpr message_id id = message_id::shop_sell_request;

		std::uint32_t npc_guid = 0;
		std::uint64_t guid = 0;     // player.db player_items.guid of the item to sell
		std::uint32_t quantity = 0; // how many of the stack to sell; 0 (or over the stack) = the whole stack

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_sell_request> deserialize(const message& received);
	};

	// Client -> server: buy a buy-back pool row back (at the shared marked-up price).
	struct shop_buyback_request
	{
		static constexpr message_id id = message_id::shop_buyback_request;

		std::uint32_t npc_guid = 0;
		std::uint64_t buyback_id = 0; // gamedata.db buyback_history.id (from shop_open / shop_state)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_buyback_request> deserialize(const message& received);
	};

	// Client -> server: repair one owned item (guid), or - with repair_all set - every damaged item the
	// character owns (guid ignored). Only a can_repair shop honours this.
	struct shop_repair_request
	{
		static constexpr message_id id = message_id::shop_repair_request;

		std::uint32_t npc_guid = 0;
		std::uint64_t guid = 0;      // the item to repair (0 with repair_all)
		std::uint8_t repair_all = 0; // 1 = repair everything damaged, charge the summed cost

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_repair_request> deserialize(const message& received);
	};

	// Server -> client: the buy-back pool changed (a sell tracked a row, a buy-back consumed one) - here is
	// the new list. Gold + item changes ride the inventory_update that accompanies it.
	struct shop_state
	{
		static constexpr message_id id = message_id::shop_state;

		std::uint32_t npc_guid = 0;
		std::vector<shop_sold_row> sold; // <= max_shop_sold, newest first

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_state> deserialize(const message& received);
	};

	//============================================================================
	// the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 7; frozen with the client 2026-09-15)
	//============================================================================
	// A spell shop opens from an NPC's Spell Shop offering (offering_kind::spell_shop) inside the same NPC
	// interaction a talk or an item shop lives in, so the same range and auto-end rules apply and
	// npc_interact_end closes it. Ids and prices only: every other field a row draws rides the spells cache,
	// and whether a spell is known comes from the client's own book. A learn is answered by the existing
	// spell_learned, and its gold debit by the existing inventory_update.
	//
	// PAYLOAD BYTES (the u16 message id included): spell_shop_open_request 10; spell_shop_open 12 + 6 per row;
	// spell_learn_request 8. Pinned by world_runtime::self_test_spell_shop_wire.

	// upper bound on the rows one spell_shop_open carries (a u16 count; both sides clamp to it)
	inline constexpr std::size_t max_spell_shop_rows = 128;
	// the price a spell_shop_row carries for a spell that is not for sale (spells.buyable = 0)
	inline constexpr std::int32_t spell_shop_price_not_for_sale = -1;

	// Client -> server: the player picked a Spell Shop offering on this NPC - open that spell shop. Same shape
	// as shop_open_request; the server validates the offering is this NPC's, is kind spell_shop, and that the
	// interaction is open and in range.
	struct spell_shop_open_request
	{
		static constexpr message_id id = message_id::spell_shop_open_request;

		std::uint32_t npc_guid = 0;
		std::uint32_t offering_id = 0; // npc_offerings.id (kind = spell_shop; its spell_shop_id names the spell shop)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_shop_open_request> deserialize(const message& received);
	};

	// one listed spell of an open spell shop: which spell, and the authoritative price the server will charge
	// (spells.learn_cost). -1 = NOT FOR SALE (spells.buyable = 0) - the draw_gold_price convention; 0 = free.
	struct spell_shop_row
	{
		std::uint16_t spell_id = 0;
		std::int32_t price = 0;
	};

	// Server -> client: the spell shop is open - every spell it lists, in the shop's authored sort_order.
	struct spell_shop_open
	{
		static constexpr message_id id = message_id::spell_shop_open;

		std::uint32_t npc_guid = 0;
		std::uint32_t spell_shop_id = 0;   // world.db spell_shops.id
		std::vector<spell_shop_row> spells; // <= max_spell_shop_rows, u16 count, 6 bytes each

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_shop_open> deserialize(const message& received);
	};

	// Client -> server: learn this spell from the spell shop open with this NPC. Carries the spell id, never a
	// list index, so a concurrent list edit can never teach the wrong spell. Answered by spell_learned: learned
	// (after an inventory_update carrying the debit) or the first refusal in spell_learn_gate's order.
	struct spell_learn_request
	{
		static constexpr message_id id = message_id::spell_learn_request;

		std::uint32_t npc_guid = 0;
		std::uint16_t spell_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_learn_request> deserialize(const message& received);
	};

	//============================================================================
	// chat (.claude/design/plans/completed/chat_system.md)
	//============================================================================

	// Which channel a line belongs to. The channel decides BOTH who receives it and where the client
	// draws it, and the two never overlap: faction goes to the top-left log and never over a head, say
	// goes over the speaker's head and never into the log.
	enum class chat_channel : std::uint8_t
	{
		say = 0,     // everyone who can SEE the speaker, whatever their faction
		faction = 1, // the speaker's faction, plus travelers (who read both and may not send)
	};

	// Client -> server: I said this. The client never renders its own line locally - it waits for the
	// broadcast to come back, so there is one authority on what a message says and one code path that
	// renders it.
	//
	// The leading '!' that selects the faction channel is consumed by the INPUT LINE and never reaches
	// here; `channel` carries the choice instead. A traveler may not send on `faction` and the server
	// drops it if they try.
	struct chat_send_request
	{
		static constexpr message_id id = message_id::chat_send_request;

		chat_channel channel = chat_channel::say;
		std::string text; // <= chat_text_size, ASCII; variable-length on the wire, not a padded field

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_send_request> deserialize(const message& received);
	};

	// Server -> client: someone said this. Broadcast to everyone entitled to hear it, THE SPEAKER
	// INCLUDED. Filtering is entirely server-side - the client renders whatever arrives and never
	// decides who was allowed to hear it.
	//
	// speaker_id is always the speaker's real entity id, so a say bubble can anchor to the sprite and
	// follow it while it lives. The receiver may not know that entity - a faction line from across the
	// map is the normal case - and then no bubble is drawn; the log line still renders from the name.
	//
	// speaker_side exists for one job: a traveler reads BOTH faction channels and needs the
	// '[Aresden]' / '[Elvine]' tag to tell them apart. A factioned player only ever receives their own
	// side's lines and renders no faction tag at all. Faction is carried by that tag text and never by
	// colour - both sides share one red.
	// Why a line was refused. The client mirrors most of these rules locally so a legitimate player
	// rarely sees one - but "rarely" is not "never", and the dead case proved the cost of silence: a
	// rule that exists on ONE side only fails invisibly, and the player watches their words vanish with
	// nothing said. This notice is what stops client/server drift from being unobservable.
	enum class chat_reject : std::uint8_t
	{
		rate_limited = 0,   // the token bucket refused it
		dead = 1,           // the dead speak on neither channel
		no_faction = 2,     // a traveler on the faction channel: they read both and speak on neither
		too_long = 3,       // over chat_text_size
		empty = 4,          // nothing but whitespace
		not_printable = 5,  // a byte outside 0x20-0x7E
		bad_channel = 6,    // a channel value that is neither say nor faction
	};

	// Server -> the SPEAKER ONLY: the line you just sent was not delivered, and this is why. Never
	// broadcast - nobody else needs to know, and a refusal is not content.
	struct chat_rejected
	{
		static constexpr message_id id = message_id::chat_rejected;

		chat_reject reason = chat_reject::rate_limited;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_rejected> deserialize(const message& received);
	};

	// DEBUG aid: "kill the character I am playing", so that anything gated on player death can be
	// tested at all. Today nothing can: `client_session::dead` is set only by a creature landing a lethal
	// blow, reaching a monster from the town spawn is a multi-map walk with no return teleport, and there
	// is no HP-set or god-mode anywhere - which leaves the server's dead chat gate, the revive flow,
	// corpse rendering for observers and the death UI all untestable.
	//
	// The id lives here unconditionally, the way `creature_spawn_region` does, while both the send and
	// the handling are `DEF_CLAUDE_TESTING` - a release build contains neither.
	//
	// It carries NO payload and the client sets NOTHING locally. The client asks; the server kills
	// through its own existing `kill_player` path and pushes the ordinary death events back. Death then
	// arrives at the client by exactly the route a real death uses, so the two sides can never disagree
	// about whether the player is dead - which a client-side "pretend I died" would guarantee they did.
	struct debug_kill_request
	{
		static constexpr message_id id = message_id::debug_kill_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<debug_kill_request> deserialize(const message& received);
	};

	struct chat_message
	{
		static constexpr message_id id = message_id::chat_message;

		std::uint32_t speaker_id = 0; // entity id, or 0 when the speaker is not a visible entity
		std::string speaker_name;     // <= character_name_size, RAW (server-authored, never localized)
		chat_channel channel = chat_channel::say;
		std::uint8_t speaker_side = 0; // hb::shared::game::faction, as a plain value (0 = traveler)
		std::string text;              // <= chat_text_size, ASCII, shortcodes unresolved

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_message> deserialize(const message& received);
	};

	//============================================================================
	// client cache (.claude/design/plans/partial/cache-system.md)
	//============================================================================

	// the only locale today (the client sends it in every cache_sync_request; the server pushes it). enUS is
	// the authoring default; multi-locale is a later slice that keys the loc_* resources per locale.
	inline constexpr std::string_view cache_default_locale = "enUS";
	// how many resources one cache handshake may name (well above the v1 set; the count rides as a u8)
	inline constexpr std::size_t max_cache_resources = 32;
	// a single resource's canonical bytes are length-prefixed by a u32; this bounds one blob well above any
	// real content size (all localized text for a namespace is a few KB) while capping a malformed length.
	inline constexpr std::size_t max_cache_blob_size = 1u << 20; // 1 MiB

	// The server-authored static resources the cache delivers. The id rides the wire as a u16 and is STABLE
	// (never renumbered): structure resources in 1..9, localization slices in 10..19. Structure is locale-free;
	// the loc_* slices are per-locale. Only the v1 set is listed - the atlases and the item/creature/map
	// STRUCTURE caches join later with their wire-simplification consumers (.claude/design/plans/partial/cache-system.md).
	enum class cache_resource : std::uint16_t
	{
		archetype_presets = 1, // structure: creation presets (code + seven stats) - char-select phase
		items = 2,             // structure: item definitions (display + enum codes + effect) - world-enter phase
		creatures = 3,         // structure: creature templates (display_id + internal_name) - world-enter phase
		npc_dialogue = 4,      // structure: NPC offerings + greetings + talk tree - world-enter phase
		spells = 5,            // structure: spell definitions (display + gates + tooltip numbers) - world-enter
		status_effects = 6,    // structure: the status catalog (aura art + the numbers a status moves) - world-enter
		loc_archetype = 10,    // strings: 'archetype.*' names - char-select phase
		loc_item = 11,         // strings: 'item.*' names + descriptions - world-enter phase
		loc_effect = 12,       // strings: 'effect.*' description templates - world-enter phase
		loc_map = 13,          // strings: 'map.*' names - world-enter phase
		loc_creature = 14,     // strings: 'creature.*' names + '.role' titles - world-enter phase
		loc_dialogue = 15,     // strings: 'dialogue.*' bodies + labels - world-enter phase
		loc_spell = 16,        // strings: 'spell.*' names + descriptions - world-enter phase
		loc_status = 17,       // strings: 'status_effect.*' names + descriptions - world-enter phase
	};

	// One item DEFINITION as the client cache carries it (cache_resource::items): everything the client needs to
	// render an owned/ground item from its item_id alone, so the gameplay messages (inventory_item,
	// ground_item_appeared) no longer repeat it per instance. Server-authority fields (max_usage, cooldown, ...)
	// are deliberately absent - the server enforces those. The names ride raw; the client localizes them via the
	// loc_item/loc_effect caches. ids + enum codes are u16 (uniform); the effect VALUES are per-definition here
	// (same for every instance of the item). Sorted by id in the blob (see serialize_items_blob).
	struct item_cache_row
	{
		std::uint16_t id = 0;             // world.db items(id) - the key inventory_item/ground_item reference
		std::string item_name;            // internal name (loc_item key + raw fallback)
		std::uint16_t display_id = 0;     // client display catalog id (the icon to draw)
		std::uint16_t equip_position = 0; // equip_position enum
		std::uint16_t material_type = 0;  // material_type enum
		std::uint16_t item_type = 0;      // item_type enum
		std::uint16_t item_sub_type = 0;  // item_sub_type enum
		std::uint16_t effect_id = 0;      // item_effect enum (0 = none)
		std::uint16_t effect_type = 0;    // effect_trigger enum (0 = none, on_use = 1)
		std::int32_t effect_value1 = 0;   // feeds the effect's {v1}
		std::int32_t effect_value2 = 0;   // feeds the effect's {v2}
		std::string effect_name;          // effect internal name (loc_effect key + raw fallback; empty = no effect)
		std::int16_t max_stack = 1;       // 1 = no stacking; N = stack to N; -1 = unlimited
		std::uint16_t damage_min = 0;     // melee damage range for a WEAPON (0 for non-weapons); shown in the tooltip
		std::uint16_t damage_max = 0;     // (the server rolls this range on an attack; the client only displays it)
		std::uint16_t defense = 0;        // defense for an ARMOR/CLOTHING item (0 otherwise, enforced server-side);
		                                  // shown in the tooltip + summed into the wearer's total defense on the sheet
		std::uint8_t sex_restriction = 0; // sex_requirement enum (0 = any); the client blocks a wrong-sex equip and
		                                  // shows a "<sex> only" line in the tooltip (the server also enforces it)
		// shop economics (.claude/design/plans/completed/shop-dialog.md): what the shop pays for this item (0 = not sellable), what
		// the player pays for it (-1 = not buyable, 0 = free), and the definition's full durability (0 =
		// indestructible). The client prices stock/sold/repair displays from these; the server is the authority.
		std::int32_t sell_price = 100;
		std::int32_t buy_price = -1;
		std::uint16_t max_durability = 0;
	};

	// One SPELL as the client cache carries it (cache_resource::spells): everything the client needs to draw
	// the spell book row, its tooltip and its ground preview, and to pace its own wind-up - and NOTHING it
	// could lie about. Sorted by id in the blob (see serialize_spells_blob).
	//
	// WHAT IS DELIBERATELY ABSENT (.claude/design/plans/spells.md 4.32): splash magnitudes, the permission columns and
	// retarget_each_tick. The client has no use for them and no authority over them, and shipping them would only
	// give a modified client something to lie about.
	//
	// THE CASTER-STAT SCALING WAS ON THAT LIST AND IS NOT ANY MORE (spells.md 4.74; user, 2026-09-10: a tooltip
	// shows the READER'S OWN range). A number that is the same for every reader cannot be the number any reader
	// gets once a stat scales it - Great Heal's row read 12-32 while a Spirit-200 caster healed 109-291 - so each
	// quoted band now rides as its AUTHORED INPUTS (hb::shared::game::magnitude_band) and the client computes it
	// against the viewer's own stats with the same shared function the server rolls with. It leaks nothing a
	// player cannot measure by casting the spell twice at two stat values.
	//
	// WHICH ROW A TOKEN QUOTES is still RESOLVED SERVER-SIDE at cache-build time - and for a field spell, which SET
	// that row lives on - so the client never sees an outcome row. The full contract, field by field and token by
	// token, is the block above the tooltip fields at the end of this struct.
	//
	// TRAP, and it is a real one: `area_x_tiles`/`area_y_tiles` here are the CLIENT'S ground-preview footprint
	// (half-extents, so 3/3 previews as 7x7). The RESOLVER reads spell_outcomes.radius, which never reaches
	// the client. The two agree today by authoring and could legitimately diverge tomorrow.
	struct spell_cache_row
	{
		std::uint16_t id = 0;             // world.db spells(id) - what every gameplay message references
		std::string spell_name;           // internal name (loc_spell key + raw fallback)
		std::string display_id;           // client display catalog key (data/spells.json is STRING-keyed)
		std::uint16_t behaviour = 0;      // spell_behaviour: 0 here means the client cannot render it at all
		std::uint16_t target_kind = 0;    // spell_target: decides the cursor and what a click means
		std::uint16_t area_shape = 0;     // spell_area: decides the ground preview under the cursor
		// damage_element: tints the BOOK ROW, and nothing else. The number a spell's hit draws takes its ink from
		// spell_hit.element, which every hit carries, and never from this field (the client agent found this comment
		// claiming both, 2026-09-10). 0 IS MAGIC, a real element, not "no element"
		// (spells.md 4.73b renamed the codes and moved none of them). DERIVED by the server from the spell's
		// declared damage types on a world.db at 0112 or later (shared/game/damage.h display_element_of), and read
		// from `spells.element` only below that - so thirteen spells that arrived as air, earth or water now arrive
		// as 0. Same u16, same position: a value change, not a layout change.
		std::uint16_t element = 0;
		std::uint16_t category = 0;       // spell_category: support | offensive | defensive
		std::uint16_t required_int = 0;   // book gating (DISPLAY only - the server enforces it)
		std::uint16_t required_level = 0;
		// THE THIRD GATE, and it was the one the book could not see. `spells.required_spirit` is loaded and
		// enforced at the server's cast gate beside required_int / required_level, but it did not ride here -
		// so a spirit-gated spell drew as castable in the book and was refused the moment it was cast. That is
		// exactly the book/gate divergence the cast_range_tiles floor comment two fields down warns about,
		// arrived at by omission rather than by disagreement. DISPLAY ONLY, like its two siblings: the client
		// greys the row and states the requirement, and the server remains the only thing that refuses a cast.
		//
		// Resurrection cannot be seeded without it - it is the first spell whose gate is SPI - which is why
		// this is the field that unblocks that content rather than a tidy-up.
		std::uint16_t required_spirit = 0;
		std::int32_t mana_cost = 0;       // book display + the client's own pre-check
		std::int32_t learn_cost = 0;
		std::uint16_t circle = 0;         // the book page it sits on, stored as displayed (0-9)
		std::uint16_t cast_ms = 0;        // the DEFAULT wind-up; a cast's own spell_cast_begin is the truth
		std::uint16_t cooldown_ms = 0;
		std::uint16_t cast_range_tiles = 0; // the client greys the cursor beyond it
		// THE VISIBLE FOOTPRINT, all five numbers, in HALF-EXTENTS - so only odd sizes are expressible
		// (3 -> 7 wide, 1 -> 3 wide). The client DERIVES its visual from these rather than authoring a size
		// of its own (spells.md 4.33): retuning the damage footprint moves the ice with it, in one edit, and
		// a visual can never lie about where the spell lands the way the 1999 client's did.
		//
		// They are display geometry, not resolver inputs - a player watches the shape happen anyway - so
		// shipping them leaks nothing. The magnitudes, scaling, permissions and spell_outcomes.radius stay
		// withheld, and radius in particular is NOT one of these (see the TRAP note above).
		std::uint16_t area_x_tiles = 0;      // the area footprint's half-extents (3 -> 7 wide)
		std::uint16_t area_y_tiles = 0;
		std::uint16_t line_start_tiles = 0;  // how far from the caster the corridor begins
		std::uint16_t line_length_tiles = 0; // how many steps it walks toward the aim
		std::uint16_t line_width_tiles = 0;  // half-extent across the corridor (1 -> 3 wide)
		std::uint16_t tick_count = 0;       // how many resolutions one cast produces (1 = the 1999 instant)
		std::uint16_t tick_interval_ms = 0;
		// --- THE TOOLTIP BANDS: WHAT RIDES, AND WHAT THE CLIENT MUST COMPUTE (.claude/design/plans/spells.md 4.74) ---
		//
		// THIS BLOCK IS THE CONTRACT. On 2026-09-10 it replaced four pre-computed numbers - tooltip_damage_min/max
		// and tooltip_field_damage_min/max, which carried the UNSCALED range with the bonus already folded in - so the
		// layout is NEW FROM tick_interval_ms ONWARD. A client parsing the old layout runs its reader off the end, and
		// parse_spells_blob answers {}: an empty spell book with no error anywhere. Both binaries ship together.
		//
		// WIRE ORDER, immediately after tick_interval_ms:
		//
		//     tooltip_magnitude            magnitude_band   (26 bytes)
		//     tooltip_status_ms            u16
		//     tooltip_status_tick          magnitude_band   (26 bytes)
		//     tooltip_field_duration_ms    u32
		//     tooltip_field_magnitude      magnitude_band   (26 bytes)
		//     tooltip_field_status_ms      u16
		//     tooltip_field_status_tick    magnitude_band   (26 bytes)
		//
		// ONE magnitude_band ON THE WIRE, little-endian like everything else, in this order:
		//
		//     i32  magnitude_min       the authored roll range, UNSCALED
		//     i32  magnitude_max
		//     i32  magnitude_bonus     NOT folded into the range: it is added after scaling
		//     u16  scale_stat          hb::shared::game::stat_code (0 = none)
		//     i32  scale_floor
		//     u64  scale_percent_per   the IEEE-754 binary64 BIT PATTERN (std::bit_cast), so the client holds the
		//                              exact double the server rolls with. A decimal or fixed-point encoding would
		//                              round, and a tooltip one point off the roll is the bug this contract closes.
		//
		// WHAT THE CLIENT COMPUTES. `stats` is the viewer's seven primary stats exactly as the server last sent them -
		// the character_stat_count array on world entry and on every stat update, str vit dex int mag spi agi. That
		// array IS what the server scales on: a cast snapshots session.stats at release, a field at placement, and
		// to_wire_stats sends that same struct. Nothing modifies a stat today; the day gear or a status does, both
		// sides move together or this contract breaks. For each band B:
		//
		//     S = hb::shared::game::primary_stat_of(B.scale_stat, stats)
		//
		//     {damage_min} {damage_max}                   game::scaled_band(tooltip_magnitude, S)           .min .max
		//     {status_duration}                           tooltip_status_ms, as before
		//     {status_tick_min} {status_tick_max}         game::status_tick_range(tooltip_status_tick, S)   .min .max
		//     {field_duration}                            tooltip_field_duration_ms, as before
		//     {field_damage_min} {field_damage_max}       game::scaled_band(tooltip_field_magnitude, S)     .min .max
		//     {field_status_duration}                     tooltip_field_status_ms
		//     {field_status_tick_min} {field_status_tick_max}
		//                                                 game::status_tick_range(tooltip_field_status_tick, S)
		//                                                                                                   .min .max
		//
		// Both functions live in shared/game/spell_magnitude.h and are what the server's roll calls - never
		// reimplement them. Bind each PAIR only when its computed .max is above 0, and each duration only when it is
		// above 0, exactly as the book gated the old fields: an unbound token prints verbatim, which is the visible
		// failure the house rule wants instead of a 0 that reads as content. Recompute whenever the viewer's stats
		// change - a band is inputs, never a cached number.
		//
		// WHICH ROW EACH BAND IS READ FROM (the server resolves it at cache-build time):
		//
		//   tooltip_magnitude          THE HEADLINE BAND: the spell's own set's first row, by `ordinal`, of the four
		//                              magnitude kinds - `damage`, `heal`, `restore_pool`, `drain_pool`. On Heal it
		//                              is health restored and on Stamina Drain stamina taken: a MAGNITUDE, still
		//                              quoted as {damage_*} only because 24 live descriptions already say so.
		//                              FIRST-WINS is the precedence rule, and the author chooses by ordering rows.
		//   tooltip_status_ms          the spell's own set's first `apply_status` row's duration_ms, clamped to u16.
		//   tooltip_status_tick        THAT SAME `apply_status` row's magnitude, so {status_duration} and
		//                              {status_tick_*} always describe one status - and ONLY when that status is
		//                              periodic (the row's tick_ms, else the status's default_tick_ms, above 0) and
		//                              the row authors a magnitude_max above 0, the gate both resolvers apply before
		//                              a status carries any magnitude at all. Otherwise every field is 0 and
		//                              scale_stat is none. Today: Poison 12, Mass Poison 18, and the burn 10 on Mass
		//                              Fire Strike and Meteor Strike.
		//   tooltip_field_duration_ms  the `place_field` row's own duration_ms: the field's LIFETIME.
		//   tooltip_field_magnitude    the headline band of the PAYLOAD set that row names (field_outcome_set_id), by
		//                              the same four-kind first-wins rule.
		//   tooltip_field_status_ms    the payload set's first `apply_status` row's duration_ms: the rider a field
		//                              leaves on whoever stands in it, clamped to u16. {status_duration} cannot reach
		//                              it, because a field spell's own set holds nothing but its `place_field` row.
		//   tooltip_field_status_tick  that payload rider's magnitude, under the same periodic gate as
		//                              tooltip_status_tick. Today: Poison Cloud 12, Cloud Kill 18, and the burn 10 on
		//                              Fire Wall and Fire Field.
		//
		// THE UNITS DIFFER, WHICH IS WHY THE FIELD BANDS ARE SEPARATE. The headline band is per CAST; the field band
		// and both tick bands are per TICK. Every authored field and periodic status ticks at 1000 ms, so per tick
		// reads as per second today - and the cadence deliberately does NOT ride: world.db 0078 refused a
		// {tick_interval} token as "a transform, not a column", so a description states the cadence in prose.
		//
		// THE APPLIER'S SIDE ONLY. A band is what the applier's stats buy. The victim's wards, poison's
		// damage_floor_hp and the occupancy graze all reduce what lands, and none is a property of the spell.
		//
		// THE FOOTPRINT STILL DOES NOT RIDE for a field - not field_width, not field_height. The shape is on the
		// ground the moment the field lands, and a token would only let "five paces long" outlive the tuning.
		hb::shared::game::magnitude_band tooltip_magnitude;
		std::uint16_t tooltip_status_ms = 0;
		hb::shared::game::magnitude_band tooltip_status_tick;
		std::uint32_t tooltip_field_duration_ms = 0;
		hb::shared::game::magnitude_band tooltip_field_magnitude;
		std::uint16_t tooltip_field_status_ms = 0;
		hb::shared::game::magnitude_band tooltip_field_status_tick;
	};

	// One creature TEMPLATE as the client cache carries it (cache_resource::creatures): enough to resolve a
	// streamed creature from its TEMPLATE id alone - the art handle (display_id) and the internal name (which
	// keys loc_creature and disambiguates shared art, e.g. the three guard templates that share one art). All
	// gameplay stats stay server-only. Sorted by id in the blob.
	struct creature_cache_row
	{
		std::uint16_t id = 0;         // world.db creatures(id) - the template id entity_appeared references
		std::uint16_t display_id = 0; // entity_registry art handle (the sprite to draw)
		std::string internal_name;    // template internal name (loc_creature key + raw fallback)
	};

	// One STATUS as the client cache carries it (cache_resource::status_effects). This resource exists because
	// entity_status_effects carries a bare integer id and, until now, the client had no way to turn it into
	// anything at all - not a name, not an icon, not an aura (.claude/design/plans/spells.md 4.39). It is the
	// resolution table for that id and nothing more.
	//
	// What rides is exactly what a client must DISPLAY, and no more. The GATES (blocks_move / blocks_cast /
	// speed_modifier_factor) deliberately do NOT travel: they are permissions, the server is their sole
	// authority,
	// and a client that held them would only be able to lie about what it may do. The numbers that DO travel
	// are the two a player reads off their own character sheet and tooltip - a shield the sheet does not
	// count is a sheet that lies, which is the whole reason defense_bonus is here.
	//
	// Sorted by id in the blob (see serialize_status_effects_blob).
	struct status_effect_cache_row
	{
		std::uint16_t id = 0;      // world.db status_effects(id) - what entity_status_effects carries
		std::string internal_name; // internal name (loc_status key 'status_effect.<name>.name' + raw fallback)
		std::string display_id;    // client display catalog key for the AURA art ("" = no aura is drawn)
		std::uint8_t positive = 0; // 1 = a boon, 0 = an affliction (tints the icon; never a gameplay decision)
		// the two numbers a status moves that a player can SEE. defense_bonus is flat and in the same unit as
		// items.defense, so the character sheet adds it to the worn total the same way; magic_protection_pct is
		// how much of an incoming spell the status stops - 0 = none, 50 = half, 100 = immune. Both are DISPLAY
		// copies of columns the server alone applies - the client never computes a mitigated number from them.
		//
		// THE FIELD INVERTED IN world.db 0078 AND THE BYTE LAYOUT DID NOT. It was `magic_damage_pct`, percent
		// TAKEN, where 100 meant unchanged; it is now percent STOPPED, where 0 means unchanged. Same u16, same
		// position, same blob size - this is a VALUE change on a field nothing on the client reads yet, not a
		// packet-contract change, and it needed no client edit. The day a tooltip does read it, the number it
		// wants is this one: "reduces magic damage by N%" reads straight off the field.
		//
		// WHICH ROW IT IS READ FROM MOVED IN world.db 0112, AND THE FIELD DID NOT (spells.md 4.73b). Magic
		// Protection is keyed on the hidden `elemental` damage group now, so the server projects that row here;
		// below 0112 it projects the `magic` row, where the ward was keyed before. Same number, same meaning.
		std::int32_t defense_bonus = 0;
		std::uint16_t magic_protection_pct = 0;
		// THE THREE ILLUSION FLAGS, AND WHY THEY RIDE THE VIEWER RATHER THAN THE WIRE (spells.md 4.50 items
		// 25-28: Illusion #80, Mass Illusion #90, Illusion Movement #77, Mass Illusion Movement #95).
		//
		// All of these spells are cast ON A VICTIM and change what THAT VICTIM sees. So the status sits on
		// the VIEWER - who already knows their own status set from entity_status_effects - and the client
		// applies the deception at the point of DISPLAY. That is what makes them cost no wire at all:
		// nothing per-observer is fanned out, entity_status_changed keeps its broadcast contract, and no
		// entity's streamed faction is ever a lie. The alternative (the server telling each observer a
		// different faction for the same entity) needed a per-viewer packet, a refresh on every status
		// change, and a server that renders - which is the composer/renderer split backwards.
		//
		// THE LIMIT THAT BUYS, STATED SO THE NEXT READER DOES NOT READ IT AS AN OVERSIGHT: "one entity
		// looks friendly to EVERYONE" cannot be expressed this way, because it is a fact about the
		// entity and not about any viewer. It genuinely needs the wire. It is out of scope on purpose -
		// the user's specification is victim-centric ("makes the entities THEY see ... show as friendly").
		//
		// Each mirrors a world.db status_effects column of the same name; the server is still their only
		// authority, and a client that flips one only fools its own player. 0 = the pre-migration
		// behaviour on all three, which is "nobody is deceived".
		std::uint8_t disguises_factions = 0; // 1 = every entity the carrier sees reads as the carrier's faction
		std::uint8_t inverts_movement = 0;   // 1 = the carrier's own walk goal is mirrored through them
		// THE THIRD FLAG, AND THE 1999 BEHAVIOUR IT RESTORES (world.db 0106). The original's own notify
		// strings say what the two spells are: Confusion is "impossible to determine player allegience",
		// Illusion is "impossible to tell who is who!" (Client/Game.cpp:39302-39318). So Confusion is the
		// faction lie ALONE, and Illusion is a strict SUPERSET of it - every other entity the carrier sees
		// is redrawn with the carrier's own appearance and every name is blanked, on top of the faction lie
		// Illusion carries too (Game.cpp:2097-2106 substitutes the appearance, :29232 guards the name,
		// :29124 tests confusion OR illusion for the faction). That superset relationship is why this is a
		// SECOND flag and not a wider enum on the first: 0106 sets disguises_factions on both statuses and
		// masks_identity on illusion alone, so the two compose instead of excluding one another.
		//
		// Like the other two it is display-only and rides the viewer. Nothing server-side reads it: the
		// 1999 server sent the status and nothing else, and so does this one.
		std::uint8_t masks_identity = 0; // 1 = every OTHER entity the carrier sees wears the carrier's look,
		                                 //     and no name is drawn over any of them
	};

	// The NPC dialogue STRUCTURE as the client cache carries it (cache_resource::npc_dialogue): everything
	// needed to render a conversation offline - the wire then only moves ids (working/reference/historical/docs/plans/npc-dialogue.md).
	// internal_name rides along so the client can build the 'dialogue.<internal_name>.body/.label'
	// localization keys (and fall back to the raw name, like every other server string). All display text
	// stays in the loc_dialogue slice; kind/action values are the shared/game/dialogue.h enums.
	struct npc_offering_row // one top-level button of an NPC's interaction menu
	{
		std::uint32_t id = 0;
		std::uint16_t creature_id = 0; // world.db creatures(id) - the template the offering belongs to
		std::uint8_t kind = 0;         // offering_kind (1 talk, 2 shop, 3 quest, 4 repair, 5 spell shop)
		// id into the kind's data; 0 = none. DERIVED, not a column: world.db stores one typed nullable key per
		// kind (talk -> npc_talk_nodes.id in talk_node_id, shop -> shops.id in shop_id, spell shop ->
		// spell_shops.id in spell_shop_id) and the cache loader copies the one matching `kind` here, so the
		// blob bytes did not change when the single ref_id column was split (standards wave, 2026-09-16).
		std::uint32_t ref_id = 0;
		std::uint16_t sort_order = 0;
	};

	struct npc_greeting_row // one rollable opener (the server picks one id per interaction)
	{
		std::uint32_t id = 0;
		std::uint16_t creature_id = 0;
		std::string internal_name; // keys 'dialogue.<internal_name>.body'
	};

	struct npc_talk_node_row // one conversation node (a talk offering's ref_id names the entry node)
	{
		std::uint32_t id = 0;
		std::string internal_name; // keys 'dialogue.<internal_name>.body'
	};

	struct npc_talk_choice_row // one button inside a node; chains to the next node
	{
		std::uint32_t id = 0;
		std::uint32_t node_id = 0;
		std::string internal_name;    // keys 'dialogue.<internal_name>.label'
		std::uint8_t action = 0;      // talk_action (0 branch, 1 close)
		std::uint32_t next_node_id = 0; // branch target (0 = none)
		std::uint16_t sort_order = 0;
	};

	// the four dialogue tables bundled as one structure resource (loaded + serialized together so the
	// blob - and thus its hash - is a single consistent snapshot of the talk content)
	struct npc_dialogue_cache
	{
		std::vector<npc_offering_row> offerings;
		std::vector<npc_greeting_row> greetings;
		std::vector<npc_talk_node_row> nodes;
		std::vector<npc_talk_choice_row> choices;
	};

	// one localization row as the cache carries it: the dotted key and its text for one locale. A loc_*
	// resource's canonical blob is these rows sorted by key (serialize_localization_blob below).
	struct localization_row
	{
		std::string key;
		std::string text;
	};

	// Canonical cache-blob codecs. The server serializes a resource's rows to these exact bytes, hashes them,
	// and ships them; the client stores the bytes verbatim, re-hashes them (shared/util/hash.h), and parses
	// them back with the matching reader - so the two sides agree on the hashed bytes by construction. The
	// caller pre-sorts rows (by key / by code) so the bytes are stable across runs and machines.
	[[nodiscard]] std::vector<std::uint8_t> serialize_localization_blob(const std::vector<localization_row>& rows);
	[[nodiscard]] std::vector<localization_row> parse_localization_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_archetype_blob(const std::vector<archetype_preset>& presets);
	[[nodiscard]] std::vector<archetype_preset> parse_archetype_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_items_blob(const std::vector<item_cache_row>& rows);
	[[nodiscard]] std::vector<item_cache_row> parse_items_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_creatures_blob(const std::vector<creature_cache_row>& rows);
	[[nodiscard]] std::vector<creature_cache_row> parse_creatures_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_npc_dialogue_blob(const npc_dialogue_cache& data);
	[[nodiscard]] npc_dialogue_cache parse_npc_dialogue_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_spells_blob(const std::vector<spell_cache_row>& rows);
	[[nodiscard]] std::vector<spell_cache_row> parse_spells_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_status_effects_blob(
		const std::vector<status_effect_cache_row>& rows);
	[[nodiscard]] std::vector<status_effect_cache_row> parse_status_effects_blob(std::span<const std::uint8_t> bytes);

	// Client -> server: the hashes the client holds for a set of cache resources, plus the locale it wants
	// strings in. The server answers each with UNCHANGED or the fresh bytes. Sent once per loading phase
	// (login for char-select resources; world-enter for in-world resources).
	struct cache_sync_request
	{
		static constexpr message_id id = message_id::cache_sync_request;

		// one requested resource + the hash the client currently holds for it (0 = "I have nothing, always send")
		struct entry
		{
			std::uint16_t resource = 0;    // cache_resource
			std::uint64_t client_hash = 0;
		};

		std::string locale;           // e.g. "enUS" (the only locale today); applies to the loc_* resources
		std::vector<entry> resources; // <= max_cache_resources

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_sync_request> deserialize(const message& received);
	};

	// Server -> client: per requested resource, whether the client's copy is current. When it is not (or the
	// client had none) the fresh hash + canonical bytes ride along; the client stores the bytes verbatim,
	// re-hashes them on its next handshake, and parses them for use. All requested resources ride in this one
	// bundled message today (comfortably under the transport cap at current content sizes); if the bundle ever
	// approaches the cap, per-resource delivery (one cache_update per changed resource) is the documented next
	// step (.claude/design/plans/partial/cache-system.md).
	struct cache_sync_response
	{
		static constexpr message_id id = message_id::cache_sync_response;

		struct entry
		{
			std::uint16_t resource = 0;      // cache_resource
			bool changed = false;            // false = the client's copy is current (bytes omitted)
			std::uint64_t server_hash = 0;   // the authoritative hash (sent either way, for the client's record)
			std::vector<std::uint8_t> bytes; // the canonical resource bytes (present only when changed)
		};

		std::vector<entry> resources; // <= max_cache_resources

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_sync_response> deserialize(const message& received);
	};

	// Server -> a connected client: a resource the client cares about changed on the server (a live data edit
	// the periodic re-check caught). Carries the full new bytes so the client refreshes without re-handshaking;
	// it stores + re-parses exactly as it would a cache_sync_response refresh.
	struct cache_update
	{
		static constexpr message_id id = message_id::cache_update;

		std::uint16_t resource = 0;      // cache_resource
		std::uint64_t server_hash = 0;
		std::vector<std::uint8_t> bytes; // the canonical resource bytes

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_update> deserialize(const message& received);
	};

	// What KIND of entity an entity_appeared describes - the leading discriminator the client reads to pick
	// the renderer and how to interpret the rest of the message. player => use `look` (the appearance) +
	// the player_renderer; creature => use `display_id` (the entity_registry art handle) + the
	// creature_renderer. Sent as a u8 in front of the streamed entity so the two never get confused.
	enum class entity_kind : std::uint8_t
	{
		player = 0,
		creature = 1,
	};


	// A nearby OTHER entity, enough for the client to render and label it. Sent when the entity enters the
	// client's interest area (or the client just spawned near it). The client creates a remote entity from
	// this (a player from `look`, a creature from `display_id`) and slides it on subsequent entity_moved
	// messages. `look` is meaningful only for players, `display_id` only for creatures; the unused one is a
	// harmless default (this is our own internal channel, not the 1999 wire, so clarity beats packing).
	struct entity_appeared
	{
		static constexpr message_id id = message_id::entity_appeared;

		entity_kind kind = entity_kind::player;
		std::uint32_t object_id = 0;
		std::int16_t x = 0;
		std::int16_t y = 0;
		std::uint8_t direction = 0;
		hb::shared::game::appearance look{};  // players: the layered appearance
		std::uint16_t display_id = 0;         // creatures: the entity_registry art handle
		std::uint16_t creature_id = 0;        // creatures: the world.db creatures TEMPLATE id (0 for players). The
		                                      // client resolves the localized name from it via the creatures cache
		                                      // (creature.<internal_name>.name) - which disambiguates shared art
		                                      // (the three guard templates share one display_id). Sent empty `name`
		                                      // for creatures; the further slim of the player-only fields (look /
		                                      // name / worn) for creatures via kind-conditional serialization is a
		                                      // documented follow-up (.claude/design/plans/partial/cache-system.md).
		std::uint16_t attack_delay_ms = 0;    // creatures: the swing speed (its attack ATime); the client times
		                                      // its attack ANIMATION to this so a slow creature swings slowly. 0
		                                      // for players (their swing speed rides world_enter_response).
		std::string name; // players: the character name (<= character_name_size); empty for creatures
		// identity for the client's relationship() (cursor frame + nameplate color). faction applies to every
		// entity; engagement/criminal are meaningful only for player entities; invulnerable marks a keeper.
		std::uint8_t faction = 0;       // hb::shared::game::faction
		std::uint8_t engagement = 0;    // hb::shared::game::engagement (players)
		std::uint8_t invulnerable = 0;  // 1 = keeper (never damaged; friendly cursor)
		std::int32_t criminal_count = 0; // players: > 0 = flagged (red)
		std::uint8_t dead = 0;           // 1 = a corpse (killed, awaiting revive, or a lingering creature body): the
		                                 // client streams it straight into the held dying pose instead of standing,
		                                 // so an observer entering range after the killing blow still sees a corpse
		std::vector<worn_item> worn;     // players: the worn equipment overlays (seeds the client's per-entity
		                                 // cache on first sighting; entity_equipment_updated overrides it). Empty
		                                 // for creatures.

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_appeared> deserialize(const message& received);
	};

	// A visible player's worn equipment changed (they equipped or unequipped something). Broadcast to the
	// observers who already know that player, carrying the COMPLETE new worn set (a full replace, not a delta -
	// the sets are tiny). The client overrides its cached worn set for object_id. The owner is not sent this
	// (it already gets its own inventory_update); animations keep flowing through the normal entity_* stream.
	struct entity_equipment_updated
	{
		static constexpr message_id id = message_id::entity_equipment_updated;

		std::uint32_t object_id = 0;
		std::vector<worn_item> worn;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_equipment_updated> deserialize(const message& received);
	};

	// A known nearby entity stepped to an adjacent tile. The client slides it there with the same smooth
	// move-state machine the local player uses.
	struct entity_moved
	{
		static constexpr message_id id = message_id::entity_moved;

		std::uint32_t object_id = 0;
		std::int16_t x = 0;         // destination tile
		std::int16_t y = 0;
		std::uint8_t direction = 0;
		std::uint8_t running = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_moved> deserialize(const message& received);
	};

	// A known entity left the client's interest area (moved away, or disconnected). The client drops it.
	struct entity_vanished
	{
		static constexpr message_id id = message_id::entity_vanished;

		std::uint32_t object_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_vanished> deserialize(const message& received);
	};

	// A known entity's authoritative movement ENDED (it reached its destination and is not stepping again):
	// the client returns it to its rest pose so it leaves the looping walk animation. Needed because the
	// move stream only carries steps, not stops - a remote in a looping walk would otherwise animate in
	// place forever. Sent once on the transition to idle (not every step of a continuous walk).
	struct entity_stopped
	{
		static constexpr message_id id = message_id::entity_stopped;

		std::uint32_t object_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_stopped> deserialize(const message& received);
	};

	// Client -> server: the player toggled their combat stance (drew or sheathed their weapon). The stance was
	// purely client-local until now, so the server could only infer it from attack_request.stance - meaning a
	// player who drew their weapon and simply STOOD THERE stayed in a peace pose on every other screen until
	// they swung at something. The pose is player state, so it belongs on the wire in its own right.
	//
	// The server is authoritative: it may refuse (dead, mid-swing, stunned) and it decides when the change is
	// broadcast, via entity_status_changed. The client asks and then renders what comes back - it does not
	// adopt the new pose locally on the strength of its own request.
	struct stance_change_request
	{
		static constexpr message_id id = message_id::stance_change_request;

		std::uint8_t combat_stance = 0; // 1 = draw the weapon (combat pose), 0 = sheathe it (peace pose)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<stance_change_request> deserialize(const message& received);
	};

	// Client -> server: the player turned IN PLACE, without stepping. Facing only ever reached the wire as a
	// field on entity_moved, so a turn that was not part of a step went nowhere and every other client kept
	// drawing the player facing the way they last walked. Right-hold-to-face (the 1999 cadence, throttled to
	// ~10/s client-side) is the path that produces it.
	//
	// The server is authoritative and rate-limits this: a turn is cheap but it is also the easiest message to
	// flood, since a dragged mouse generates one per throttle tick per client and each one fans out to every
	// observer. A refusal is silent - the player simply keeps the facing the server last accepted.
	struct facing_change_request
	{
		static constexpr message_id id = message_id::facing_change_request;

		std::uint8_t direction = 0; // the requested facing (0-7), same encoding as move_request

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<facing_change_request> deserialize(const message& received);
	};

	// A visible entity turned in place. Deliberately its own message rather than a field on
	// entity_status_changed: a turn is frequent (up to the throttle rate, per player) while an identity change
	// is rare, so folding it in would resend the whole mutable identity set on every twitch of a mouse. It is
	// also NOT entity_moved with an unchanged tile - that would start a walk animation on the observer for a
	// player who never took a step.
	//
	// Sent to observers via the streamed known_ids set, like every other entity-scoped message.
	struct entity_facing_changed
	{
		static constexpr message_id id = message_id::entity_facing_changed;

		std::uint32_t object_id = 0;
		std::uint8_t direction = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_facing_changed> deserialize(const message& received);
	};

	// A visible entity's MUTABLE identity or combat stance changed after it was streamed in. entity_appeared
	// carries these same fields once, at first sighting, and there was no channel to update them afterwards -
	// so a player who went criminal mid-fight kept the nameplate colour they appeared with, and a player who
	// drew their weapon looked unchanged to everyone else.
	//
	// Sent to every observer that already knows the entity (the streamed known_ids set, NOT a geometric test -
	// an update naming an entity the receiver was never told about is a bug). Carries the whole mutable set
	// rather than a delta: it is our own internal channel, it is rare, and a full set cannot desync.
	//
	// NOTE the two different things called "stance" in this codebase, deliberately named apart here:
	// `engagement` is the civilian/combatant PvP flag (game::engagement, the civilian gate), while
	// `combat_stance` is the peace/combat POSE the renderer animates. They change independently.
	struct entity_status_changed
	{
		static constexpr message_id id = message_id::entity_status_changed;

		std::uint32_t object_id = 0;
		std::uint8_t faction = 0;       // hb::shared::game::faction
		std::uint8_t engagement = 0;    // hb::shared::game::engagement (players): the civilian PvP gate
		std::int32_t criminal_count = 0; // players: > 0 = flagged (red nameplate, open target)
		std::uint8_t combat_stance = 0;  // 1 = weapon drawn (combat pose), 0 = peace pose
		std::uint8_t dead = 0;           // 1 = a corpse. There is no other channel for this: an observer who
		                                 // missed the killing attack_event never learns the player died, and a
		                                 // REVIVE was broadcast nowhere at all, so a revived player stayed a
		                                 // corpse on every other screen for the rest of the session.

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_status_changed> deserialize(const message& received);
	};

	// Client: I am attacking <target_id> (a creature or, later, a player). The server is authoritative - it
	// validates the target is in reach, not invulnerable, alive, and that the attack cooldown elapsed, then
	// rolls the hit/damage and broadcasts the outcome. attack_type selects basic/dash/critical (only basic
	// is resolved for now; dash/critical carry flat bonuses in a later slice).
	struct attack_request
	{
		static constexpr message_id id = message_id::attack_request;

		std::uint32_t target_id = 0;
		std::uint8_t attack_type = 0; // 0 = basic, 1 = dash, 2 = critical
		std::uint8_t stance = 1;      // the attacker's stance at request time: 0 = peace, 1 = combat. A basic
		                              // (type 0) swing in peace stance deals zero damage (animation only).
		// SAFE ATTACK MODE, AND THE BIT READS THE OPPOSITE WAY FROM THE ctrl_attack IT REPLACES (spells.md
		// 4.58). This is the player's persistent protection setting sampled at the moment of the swing, not a
		// force modifier:
		//
		//   1 = SAFE MODE ON (the default). A target that is not hostile - a same-faction player, a neutral
		//       creature - is PROTECTED, and the swing at them is refused.
		//   0 = SAFE MODE OFF. Everything the permission layer allows is struck, allies included.
		//
		// So 1 is the CAUTIOUS value and 0 is the dangerous one, which is the reverse of the old
		// `ctrl_attack` (where 1 meant "force through the protection"). A client that sends 0 by omission
		// hurts its own allies, so the struct default is 1 and stays 1.
		//
		// It never opens what the permission layer forbids: travelers, civilians and invulnerable keepers are
		// still refused with safe mode off.
		std::uint8_t safe_attack = 1;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<attack_request> deserialize(const message& received);
	};

	// Server -> observers: <attacker> swung at <target>. Drives the attacker's attack animation on every
	// client that can see it, the floating damage number over the target on a hit, and the target's dying
	// animation when killed. A miss carries hit = 0 / damage = 0.
	struct attack_event
	{
		static constexpr message_id id = message_id::attack_event;

		std::uint32_t attacker_id = 0;
		std::uint32_t target_id = 0;
		std::uint8_t attack_type = 0;
		std::uint8_t hit = 0;    // 1 = landed, 0 = missed
		std::uint8_t killed = 0; // 1 = this blow dropped the target to 0 HP
		// The attacker's STANCE, echoed from their request (0 = peace, 1 = combat). The motion differs, not
		// just the damage: a peace attack is a restrained bow, so it has no weapon swing to be heard. The
		// client cannot infer this - it does not track a remote player's stance, and the attacker's own swing
		// animation may already have ended by the time this event arrives - so the fact travels with the event
		// that causes the sound. Distinct from `hit`: a combat swing in a no-damage zone also reports hit 0,
		// and that one IS a real swing.
		std::uint8_t stance = 0;
		std::int32_t damage = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<attack_event> deserialize(const message& received);
	};

	// Server -> client: an entity's current/max HP changed (took damage, healed, respawned). Sent for the
	// player's own character to drive the HP bar; creature HP bars over heads can reuse it later.
	struct entity_hp
	{
		static constexpr message_id id = message_id::entity_hp;

		std::uint32_t object_id = 0;
		std::int32_t hp = 0;
		std::int32_t max_hp = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_hp> deserialize(const message& received);
	};

	// Server -> client: the player's level / experience changed (a kill granted exp, possibly a level-up). Sent
	// for the player's own character only. Carries the experience INTO the current level plus the requirement to
	// reach the next (so the bar is a pure experience / experience_next, no client-side curve), and the vital
	// pools - because a level-up recomputes the max pools (the level term feeds them) and full-heals.
	struct entity_experience
	{
		static constexpr message_id id = message_id::entity_experience;

		std::uint32_t object_id = 0;
		std::uint16_t level = 1;
		std::uint64_t experience = 0;      // experience into the current level
		std::uint64_t experience_next = 0; // experience needed to reach the next level (0 at the cap)
		std::int32_t hp = 0, max_hp = 0;
		std::int32_t mp = 0, max_mp = 0;
		std::int32_t sp = 0, max_sp = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_experience> deserialize(const message& received);
	};

	// Server -> client: the player's stamina (SP) and hunger changed. HP has its own entity_hp channel; SP and
	// hunger have no incremental push otherwise, so running (which spends SP) and eating (which restores hunger)
	// stream through this. Sent only to the owning client - these pools are private (not broadcast to observers).
	struct vitals_update
	{
		static constexpr message_id id = message_id::vitals_update;

		std::int32_t mp = 0, max_mp = 0;
		std::int32_t sp = 0, max_sp = 0;
		std::int32_t hunger = 0, max_hunger = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<vitals_update> deserialize(const message& received);
	};

	// Server -> client: a ground item entered the interest area. A tile holds a stack ordered by z; the
	// client renders ONLY the top (highest z) item per tile, and a pickup always takes the top. owner_id is
	// the owning OBJECT id (runtime, matches the local player's object id; 0 = nobody / free-for-all); before
	// owner_protect_until (UTC epoch ms) only the owner may pick it up, and the client fades the icon for
	// non-owners until then. The definition (display_id / internal name) no longer rides the wire - the client
	// resolves it from the items cache by item_id (content_cache::item_of) and localizes the Alt label through
	// loc_item (.claude/design/plans/partial/cache-system.md, items structure cache).
	//
	// THE WIRE AND THE DATABASE SAY OWNER DIFFERENTLY, deliberately (standards wave, 2026-09-16). gamedata.db
	// stores the owning CHARACTER id (ground_items.owner_character_id, NULL = free) and whole Unix SECONDS; the
	// server translates at send time - the owner's live object id, and the deadline times 1000. An owner who
	// is OFFLINE has no object id, so the item is sent with owner_id 0 while the server still refuses other
	// takers until the window closes: a mismatch of at most the owner window (15 s by default), ACCEPTED by
	// the user rather than paid for with a wire change.
	struct ground_item_appeared
	{
		static constexpr message_id id = message_id::ground_item_appeared;

		std::uint32_t ground_instance_id = 0;  // server instance id (keys the client's ground-item map)
		std::int16_t x = 0;                    // tile position
		std::int16_t y = 0;
		std::uint16_t z = 0;                    // per-tile stack layer; top (highest z) is the rendered/pickable one
		std::uint32_t item_id = 0;             // world.db items(id) - the definition the client resolves from the cache
		std::uint32_t owner_id = 0;            // owning OBJECT id while the owner is online (0 = nobody / free / offline)
		std::uint64_t owner_protect_until = 0; // UTC epoch ms; before it, only owner_id may pick up (fade + gate)
		std::uint32_t quantity = 1;            // stack quantity of this single instance (u32 so gold reaches millions)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ground_item_appeared> deserialize(const message& received);
	};

	// Server -> client: a known ground item was picked up, despawned, or left the interest area. The client
	// drops it from its ground-item map (and the next item down the tile's stack becomes the new top).
	struct ground_item_vanished
	{
		static constexpr message_id id = message_id::ground_item_vanished;

		std::uint32_t ground_instance_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ground_item_vanished> deserialize(const message& received);
	};

	// Client -> server: I am picking up the top item on my tile. The server picks the authoritative top (highest
	// z) on the player's tile, validates owner window / range / inventory cap, and moves it into the bag.
	struct pickup_request
	{
		static constexpr message_id id = message_id::pickup_request;

		std::uint32_t ground_instance_id = 0; // the top item the client saw (the server re-resolves the real top)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<pickup_request> deserialize(const message& received);
	};

	// Client -> server: drop one owned item onto the player's own tile. The server validates ownership and the
	// per-tile cap, then places it on the ground (top of the tile's stack). quantity is how many of a stack to
	// drop: the server clamps it to [1, the stack size], splits the stack (the source keeps the remainder), and
	// 0 means "drop the whole stack" (the client sends the picked amount; a single item just sends 1 or 0).
	struct drop_item_request
	{
		static constexpr message_id id = message_id::drop_item_request;

		std::uint64_t guid = 0;      // player.db player_items.guid of the item to drop
		std::uint32_t quantity = 0;  // how many to drop (0 = the whole stack); clamped server-side to [1, stack]

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<drop_item_request> deserialize(const message& received);
	};

	// Why a drop/pickup was rejected, shown to the player as a brief notice. Wire enum: the client maps the
	// code to a localized lang.json string (a client-side prettification of a shared code).
	enum class notice_code : std::uint16_t
	{
		none = 0,
		ground_tile_full = 1, // drop rejected: the target tile already holds the maximum ground items
		inventory_full = 2,   // pickup rejected: the bag is at the item cap
		not_owner_yet = 3,    // pickup rejected: still inside the owner's protection window
		too_far = 4,          // pickup rejected: out of range
		item_gone = 5,        // pickup rejected: the item is no longer there (already taken / despawned)
		on_cooldown = 6,      // use rejected: the item's effect is still cooling down
		item_broken = 7,      // equip/use rejected (or a worn piece just broke): 0 durability - repair it first
		cannot_afford = 8,    // shop action rejected: not enough gold
		not_sellable = 9,     // sell rejected: the item has no sale value (or is currency)
		// spell cast refusals (.claude/design/plans/spells.md 4.32). Deliberately an EXTENSION of this enum rather
		// than a second rejection channel: action_notice already exists and the client already localizes
		// these from lang.json. A refusal that is an ANTI-CHEAT signal (a forged spell id, a cast of a spell
		// the character never learned) is NOT one of these - it is dropped silently and logged, exactly as
		// handle_attack does, so a modified client learns nothing from the reply.
		spell_not_known = 10,   // the character has not learned this spell
		not_enough_mana = 11,   // mana_cost exceeds the current pool
		spell_on_cooldown = 12, // this spell's cooldown has not elapsed
		out_of_range = 13,      // the aim is beyond cast_range_tiles
		no_valid_target = 14,   // the aim tile is out of bounds / impassable, or the target is not castable on
		cast_interrupted = 15,  // a wind-up in progress was broken off by something OTHER than the player:
		                        // death, or a warp. NEVER sent for a cancel the player caused (a move, a
		                        // right-click, or re-arming onto another spell) - those are things they just
		                        // did, their own client already knows which, and printing "your cast was
		                        // broken off" on every deliberate right-click is noise (spells.md 4.35).
		                        // spell_cast_cancelled is the whole story on a player cancel.
		cast_failed = 16,       // the cast-success roll fizzled (costs no mana)
		magic_forbidden = 17,   // an offensive spell inside a no-damage zone
		int_too_low = 18,       // required_int no longer met (the cast-time backstop). NARROWED to INT alone
		                        // on 2026-09-09 - see level_too_low / spirit_too_low below. The VALUE is
		                        // frozen and the meaning only ever got smaller, so an older client reading 18
		                        // still says something true; that is what makes the split additive.
		already_protected = 19, // ONE WARD AT A TIME (spells.md 4.46). Every entity this cast's ward could
		                        // reach already carries a status from the same exclusive_group, so the cast
		                        // would replace a live ward rather than add one - and replacing it is how a
		                        // player silently downgrades themselves. Refused at the AIM gate, so nothing
		                        // is spent and the arm is held: another tile may still be a legal aim.
		                        //
		                        // Named for what the player is told rather than for the mechanism, because
		                        // exclusive_group 1 is the protections and a code the client cannot phrase
		                        // usefully is a code that ends up as "something went wrong". A future group
		                        // that is not a ward wants its own code, not a rewording of this one.
		safe_mode_forbids = 20, // THE CAST IS REFUSED BECAUSE SAFE ATTACK MODE IS ON (user rule, 2026-09-07).
		                        // Today that is every spell placing a ground field, and the reason is that a
		                        // placed field damages whoever stands in it INCLUDING ITS CASTER, safe mode or
		                        // not - so safe attack cannot keep its promise about that cast and the honest
		                        // answer is to refuse it rather than to place a hazard that ignores the mode.
		                        //
		                        // NAMED FOR THE RULE, NOT FOR THE SPELL CLASS. "field spells" is what the rule
		                        // covers this week; what the code MEANS is "your attack mode will not allow
		                        // this cast", which is what the player needs told, and a future spell class
		                        // refused for the same reason wants this code rather than a second one.
		                        //
		                        // AN AIM REFUSAL, so the arm is held and the wind-up is not charged twice: the
		                        // recovery is a toggle and a second click, not a different tile.
		status_forbids = 21,    // A STATUS EFFECT ON YOU REFUSES THIS ACTION (.claude/design/plans/spells.md 4.50
		                        // items 15/16/19). The three action gates on `status_effects` -
		                        // `blocks_cast` (Inhibition Casting), `blocks_attack` and `blocks_pickup` -
		                        // all refused SILENTLY until this code existed, because the frozen set had no
		                        // "a status is stopping you" value and every near neighbour said something
		                        // untrue: cast_interrupted claims a cast was broken off (and DISARMS the
		                        // client), item_gone claims the item vanished, and int_too_low blames a stat.
		                        // A silent refusal is the same class of fault as damage with no number over
		                        // it - the mechanic works and the player concludes it does not.
		                        //
		                        // ONE VALUE FOR ALL THREE GATES, named for the RULE the way safe_mode_forbids
		                        // is. The player already knows WHICH action they just attempted (they made
		                        // the request), and WHICH status is answered by their own icon bar and its pie
		                        // timer (spells.md 4.53) - which no per-action code would answer either. A
		                        // fourth gate added later inherits this code instead of needing a number.
		                        //
		                        // WHAT IT DOES TO AN ARMED CAST IS DECIDED BY THE CLIENT'S OWN ARM STATE, and
		                        // that is what lets one code serve two opposite cast refusals:
		                        //   armed    - the ARM gate refused; the server armed NOTHING, so disarm.
		                        //   released - the RELEASE gate refused; the server still HOLDS the arm and
		                        //              nothing was spent, so go back to armed (an aim refusal).
		                        //   none     - an attack or a pickup refusal; there is no cast to fix.
		                        // Both server sites are exact about which state they leave behind, so the two
		                        // can never disagree.
		level_too_low = 22,  // THE CAST-TIME STAT BACKSTOP, SPLIT THREE WAYS (2026-09-09). The gate has always
		spirit_too_low = 23, // tested three requirements - required_int, required_level, required_spirit - and
		                     // answered all three with int_too_low, so a character short on level or on SPI was
		                     // told their intelligence was insufficient. Resurrection (world.db 0102: INT 100,
		                     // SPI 200) made that absurd rather than merely imprecise: a caster with INT 200 was
		                     // told 200 INT was not enough.
		                     //
		                     // THREE CODES, NOT TWO, because two of the three lied. Fixing only SPI would have
		                     // left `level` saying the same wrong thing for the first spell that gates on it.
		                     //
		                     // ADDITIVE, so no version negotiation: 18 keeps its number and only NARROWS (a
		                     // client that has never heard of 22/23 still renders 18 truthfully), and a client
		                     // that does not map 22/23 falls back to its unknown-code line rather than to a
		                     // falsehood.
		                     //
		                     // NAMED FOR THE REQUIREMENT, and each names a stat the client can actually phrase -
		                     // which is the bar already_protected sets a few values up: a code the client cannot
		                     // turn into a useful sentence is worse than no code, because it ends up rendered as
		                     // "something went wrong". These clear it easily (the spell book already prints the
		                     // very same three numbers on the row), which is why they earn values where a
		                     // generic "a requirement is unmet" would not have.
		                     //
		                     // ONLY THE FIRST UNMET ONE IS SENT, in the order INT -> level -> SPI. That order is
		                     // chosen, not incidental; world_runtime's gate 4 carries the reasoning, and the
		                     // spell book's lock reason must not pick a different one for the same character.
	};

	// Server -> client: a brief reason an action was rejected (drop onto a full tile, pickup with a full bag,
	// pickup of another player's not-yet-released loot, ...). The client shows the matching lang.json line.
	struct action_notice
	{
		static constexpr message_id id = message_id::action_notice;

		std::uint16_t code = 0; // notice_code

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<action_notice> deserialize(const message& received);
	};

	// One owned item instance as the client needs it to render and (later) act on it. The server resolves the
	// gameplay item_id to its display_id (the client display catalog) so the client renders by icon alone; guid
	// is the durable instance id the client will reference for drag/equip/drop. location says whether it sits in
	// the bag, is worn, or is in storage; pos_x/pos_y/pos_z are inventory-panel-relative (the free-floating
	// layout). Internal channel, so plain values over packing (matches entity_appeared's reasoning).
	// Slimmed to the per-INSTANCE state only (.claude/design/plans/partial/cache-system.md, items structure cache): everything
	// definitional (display_id, the enum codes, the effect id/type/values, the internal item + effect names) is
	// no longer repeated per item - the client looks it all up from the items cache by item_id (content_cache::
	// item_of) and localizes the names through loc_item/loc_effect. What stays is what varies per owned instance:
	// the durable guid, which definition it is (item_id), how many, where it lives, and its panel spot.
	struct inventory_item
	{
		std::uint64_t guid = 0;    // player.db player_items.guid (durable instance id)
		std::uint32_t item_id = 0; // world.db items(id) - the definition the client resolves from the items cache
		std::uint32_t quantity = 1; // stack size (u32 so gold reaches millions - the comma display expects it)
		std::uint8_t location = 0; // item_location enum: 0 inventory, 1 equipped, 2 storage
		std::int16_t pos_x = 0;    // inventory-panel-relative position (free-floating layout)
		std::int16_t pos_y = 0;
		std::uint8_t pos_z = 1;    // draw layer (stacking order on the panel)
		// per-instance durability (.claude/design/plans/completed/shop-dialog.md, phase 2a): combat wears it down, a shop repair
		// restores it, 0 on a wearable = BROKEN (auto-unequipped; equip/use refused until repaired). The max is
		// definitional but rides along so the client's durability read-outs need no cache join. 0/0 for an
		// indestructible item - the client shows no durability for those.
		std::uint16_t current_durability = 0;
		std::uint16_t max_durability = 0;
	};

	// Server -> client: the full snapshot of a character's owned items. Sent once right after world entry, and
	// (later) re-sent whenever the set changes. A full snapshot, not a delta - the client replaces its whole
	// view from it; while inventories are small and changes are rare this is the simplest correct design, and a
	// delta channel can come later if it ever matters. The count is a u16 clamped to max_inventory_items.
	struct inventory_update
	{
		static constexpr message_id id = message_id::inventory_update;

		std::vector<inventory_item> items; // the character's complete current inventory (bag + worn)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<inventory_update> deserialize(const message& received);
	};

	// Client -> server: the player dragged one owned item to a new free-floating position on the inventory
	// panel. The server validates the guid belongs to the character, clamps if needed, and persists the new
	// pos to player_items. A drag changes the position AND the stacking layer (grabbing an item raises it above
	// the others), so pos_z rides along; the client moved it optimistically.
	struct inventory_move_request
	{
		static constexpr message_id id = message_id::inventory_move_request;

		std::uint64_t guid = 0;  // player.db player_items.guid of the dragged item
		std::int16_t pos_x = 0;  // new inventory-panel-relative position
		std::int16_t pos_y = 0;
		std::uint8_t pos_z = 1;  // new draw layer (a grab raises the item to the front of the stack)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<inventory_move_request> deserialize(const message& received);
	};

	// Client -> server: equip one owned (bag) item. The server resolves the destination from the item's own
	// equip_position, frees that slot (and resolves two-hand vs one-hand conflicts), persists, and re-sends the
	// full inventory_update so the client sees the new equipped state. Only the guid travels.
	struct equip_request
	{
		static constexpr message_id id = message_id::equip_request;

		std::uint64_t guid = 0; // player.db player_items.guid of the item to equip

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<equip_request> deserialize(const message& received);
	};

	// Client -> server: take one equipped item off (back to the bag). The server persists and re-sends the full
	// inventory_update. Only the guid travels.
	struct unequip_request
	{
		static constexpr message_id id = message_id::unequip_request;

		std::uint64_t guid = 0; // player.db player_items.guid of the equipped item to take off

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<unequip_request> deserialize(const message& received);
	};

	// Client -> server: use one owned consumable (double-clicked in the bag). The server re-validates it is a
	// consumable with an on_use effect, checks the effect's cooldown, runs the effect (e.g. heal, streamed via the
	// vitals path), consumes one usage (a stack loses one; the last unit is deleted), and re-sends the full
	// inventory_update. Only the guid travels; the effect + values come from the item's server-side definition.
	struct use_item_request
	{
		static constexpr message_id id = message_id::use_item_request;

		std::uint64_t guid = 0; // player.db player_items.guid of the item to use

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<use_item_request> deserialize(const message& received);
	};

	// DEBUG aid: a creature spawn's home anchor tile plus its spawn/roam rectangle, so a debug client can
	// tint the home tile and outline the spawn area in the tile-tint overlay. Sent once per map on
	// enter/warp by debug servers only (release servers never stream it; release clients never draw it).
	struct creature_spawn_region
	{
		static constexpr message_id id = message_id::creature_spawn_region;

		std::int16_t anchor_x = 0;
		std::int16_t anchor_y = 0;
		std::int16_t rect_x = 0; // spawn rectangle top-left tile
		std::int16_t rect_y = 0;
		std::int16_t rect_w = 0; // extent in tiles
		std::int16_t rect_h = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<creature_spawn_region> deserialize(const message& received);
	};

	// A static map object inside the client's interest area, enough to draw it. Sent when the object
	// enters the interest area as the player moves near it. Objects never move, so there is no
	// object_moved; object_vanished drops it when it leaves. display_id indexes the runtime objects.pak
	// (object_sheet_cell_of); object_id is the server instance id the client keys its object map by.
	struct object_appeared
	{
		static constexpr message_id id = message_id::object_appeared;

		std::uint32_t object_id = 0;
		std::uint16_t display_id = 0;
		std::int16_t x = 0;
		std::int16_t y = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<object_appeared> deserialize(const message& received);
	};

	// A known map object left the client's interest area. The client drops it.
	struct object_vanished
	{
		static constexpr message_id id = message_id::object_vanished;

		std::uint32_t object_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<object_vanished> deserialize(const message& received);
	};

	// The server warped the player to another map (a teleport tile). The client loads the new map, resets
	// its world state, and snaps the player to (x, y) facing direction. Coords are ALREADY RESOLVED by the
	// server (never the -1 "use initial point" sentinel). The player's own object id is unchanged.
	struct world_warp
	{
		static constexpr message_id id = message_id::world_warp;

		std::string map_name; // <= map_name_size
		std::int16_t x = 0;
		std::int16_t y = 0;
		std::uint8_t direction = 0;
		std::uint8_t damage_allowed = 1; // 0 = the destination map is a no-combat safe zone (cursor suppression)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_warp> deserialize(const message& received);
	};

	// A teleport tile entered the client's interest area (server-authoritative; the client only marks it,
	// e.g. a debug tint). Keyed by tile (x, y) - teleport tiles never move, so there is no moved message;
	// teleport_tile_vanished drops it when it leaves the interest area.
	struct teleport_tile_appeared
	{
		static constexpr message_id id = message_id::teleport_tile_appeared;

		std::int16_t x = 0;
		std::int16_t y = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<teleport_tile_appeared> deserialize(const message& received);
	};

	// A known teleport tile left the client's interest area. The client drops it.
	struct teleport_tile_vanished
	{
		static constexpr message_id id = message_id::teleport_tile_vanished;

		std::int16_t x = 0;
		std::int16_t y = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<teleport_tile_vanished> deserialize(const message& received);
	};

	//============================================================================
	// spells (.claude/design/plans/spells.md 4.32 - THE FROZEN WIRE CONTRACT)
	//============================================================================
	//
	// "The client is the renderer, the server is the composer." The client asks for a cast and renders what
	// comes back; the server states what a spell is, what it costs, what it does, what to play and for how
	// long, and decides every outcome. No display text ever rides here - the spell's name and description
	// reach the client through the loc_spell cache resource and are NEVER pre-resolved server-side.
	//
	// The ID BLOCK deviates from 4.32 as frozen, and only in the ids: 4.32 assigned 0x00B6-0x00BB, which was
	// measured to collide with four live messages, so the block is shifted to 0x00BA-0x00BF and the sixth is
	// renamed entity_status_effects (see the message_id enum). Every FIELD LAYOUT below is exactly as frozen.

	// upper bound on the beats one spell_cast_resolved may carry. Blizzard - the widest footprint authored -
	// produces at most 8 line steps x 5 tiles plus a 7x7 area plus the aim tile, so this has real headroom.
	// The count rides the wire as a u16; both the writer and the reader clamp to this.
	inline constexpr std::size_t max_spell_beats = 256;
	// upper bound on the statuses one entity_status_effects may carry. A handful is the realistic case; the
	// cap exists so a malformed payload cannot make the reader allocate. Count rides as a u16.
	inline constexpr std::size_t max_active_statuses = 32;

	// Client -> server: I selected <spell_id> in the book. START THE WIND-UP. There is no aim in this message
	// and there deliberately cannot be one - the wind-up begins on the select click, before the player has
	// pointed at anything (spells.md 4.32, amended).
	//
	// The server runs the gates that need NO aim, in this order (spells.md 6.1, gates 1-5): alive / entered /
	// not flinching / not gated by a status; the spell exists AND the character has learned it; cooldown;
	// required_int / required_level / required_spirit (each with its OWN notice code, first unmet one wins);
	// mana. On success it arms the cast and broadcasts spell_cast_begin to every observer.
	//
	// THE CASTER IS NOT ROOTED. It used to be: handle_move refused the step for the whole armed window, which
	// left a player who changed their mind stuck with no way out (spells.md 4.35b). A move request now
	// CANCELS the cast and then walks. The caster still stands still for a cast that completes - that is what
	// keeps every observer's rune circle on its anchor - but as a consequence of the player choosing to, not
	// as a lock the server holds them in.
	//
	// AN ARM WHILE ALREADY ARMED REPLACES THE ARM (spells.md 4.35). It used to be dropped, which read to the
	// player as the spell book having gone dead: they clicked a second spell and nothing happened at all, with
	// no reply of any kind. Selecting another spell is the player saying "that one instead", so the old cast
	// is cancelled - spell_cast_cancelled broadcast included - and the new wind-up starts.
	//
	// MANA IS NOT SPENT HERE. It is spent at RESOLUTION (spell_system.md 8.4), so a refused release, and a
	// cast the player cancels or walks away from, never charge for a cast that did not happen. A fizzle costs
	// nothing either.
	//
	// A refused arm leaves the caster UNROOTED and UNARMED: nothing is half-committed, and no
	// spell_cast_begin was broadcast, so no observer has a rune circle to retract.
	struct spell_arm_request
	{
		static constexpr message_id id = message_id::spell_arm_request;

		std::uint16_t spell_id = 0; // world.db spells(id), from the client's own cache row
		std::uint8_t direction = 0; // the caster's facing at ARM time (0-7); there is no aim to face yet

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_arm_request> deserialize(const message& received);
	};

	// Client -> server: I clicked the target. FIRE THE WOUND-UP SPELL. Every field is always present and
	// unused ones are zero, so the message stays fixed-size.
	//
	// spell_id MUST match what is armed; a mismatch is DROPPED (silently, logged), as is a release with
	// nothing armed and a second release against one arm. None of the three is reachable from a correct
	// client, so all three are treated as the anti-cheat signals they are.
	//
	// The server runs the aim-dependent gates (spells.md 6.1, gates 6-9): range plus a passable, in-bounds
	// aim tile; the no-damage zone for an offensive spell; the permission gates; and finally the cast-success
	// roll. A refusal comes back as action_notice.
	//
	// TIMING: a release that arrives BEFORE the wind-up has finished does not short-circuit it. The gates run
	// at release, the resolution is scheduled for the moment the wind-up completes, and cast_ms therefore
	// stays exactly as authoritative as spell_cast_begin promised - a spell fires when it is WOUND UP, never
	// as fast as the player can click. A release after the wind-up resolves on the spot.
	struct spell_release_request
	{
		static constexpr message_id id = message_id::spell_release_request;

		std::uint16_t spell_id = 0;  // must equal the armed spell; a mismatch is dropped
		std::uint32_t target_id = 0; // entity target; 0 when ground-aimed
		std::uint16_t tile_x = 0;    // the aimed tile; 0 when entity-targeted
		std::uint16_t tile_y = 0;
		std::uint8_t direction = 0;  // the caster's facing at release time (0-7)
		// SAFE ATTACK MODE, the same bit and the same polarity as attack_request::safe_attack (spells.md
		// 4.58): 1 = ON (allies and the caster are skipped), 0 = OFF (everything the cast reaches is struck,
		// the caster included). 1 is the safe value; the default is 1 for the reason given there.
		//
		// SAMPLED AT THE RELEASE, NOT AT THE ARM (spells.md 4.36). The release click is the cast's swing -
		// the moment the player commits - so the mode is read there, exactly as melee reads it per swing.
		// The value is then SNAPSHOT onto the cast: an area spell's beats can span a second, and one cast is
		// judged under one set of rules however the player toggles mid-flight.
		//
		// It applies only to an OFFENSIVE spell (spells.category 1). A support or defensive cast has no ally
		// to protect anyone from, so a ward still lands on its caster with safe mode on.
		std::uint8_t safe_attack = 1;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_release_request> deserialize(const message& received);
	};

	// Client -> server: DROP MY ARMED CAST. Sent when the player abandons the aim locally (the right-click in
	// the 1999 flow), so the server stops holding a rooted caster the client has already let go of.
	//
	// NO PAYLOAD, deliberately. The session identifies the caster and the server cancels whatever THAT caster
	// has armed - there is no spell id to disagree about and therefore nothing to desync. A cancel arriving
	// with nothing armed is a plain no-op, not an error: the client may legitimately send one after the cast
	// already resolved, and racing the resolution must not be punished.
	//
	// The reply is spell_cast_cancelled to every observer (including the sender), and NO action_notice: the
	// player just did this and their own client knows it (spells.md 4.35).
	struct spell_cancel_request
	{
		static constexpr message_id id = message_id::spell_cancel_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_cancel_request> deserialize(const message& received);
	};

	// Server -> everyone who can see the caster: a wind-up has started. This is the message that stops remote
	// casters being invisible - every observer plays the charge on the caster and draws the rune circle at
	// their feet for cast_ms.
	//
	// cast_ms is AUTHORITATIVE and rides here as well as in the cache: the observer must pace the circle to a
	// number the SERVER chose, never to a client constant, and a future haste effect will vary it per cast.
	//
	// SENT ON THE ARM (spells.md 4.32, amended), which is BEFORE an aim exists. The layout is unchanged and
	// frozen, so the aim fields carry the only honest answer available at that moment: target_id is 0 and
	// (tile_x, tile_y) is the CASTER'S OWN TILE - which is where the rune circle spawns anyway. The aim
	// arrives later, on spell_release_request, and reaches observers in spell_cast_resolved.
	struct spell_cast_begin
	{
		static constexpr message_id id = message_id::spell_cast_begin;

		std::uint32_t caster_id = 0;
		std::uint16_t spell_id = 0;
		std::uint32_t target_id = 0; // always 0 here: the arm has no aim yet
		std::uint16_t tile_x = 0;    // the CASTER's tile (where the rune circle spawns), not an aim
		std::uint16_t tile_y = 0;
		std::uint8_t direction = 0;
		std::uint16_t cast_ms = 0;   // the authoritative wind-up length for THIS cast

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_cast_begin> deserialize(const message& received);
	};

	// Server -> everyone who received the matching spell_cast_begin, INCLUDING the caster's own client: that
	// wind-up ended without firing. Retract the rune circle, drop the charge pose, stop the voice.
	//
	// Without it every observer's circle would burn for its full cast_ms after a cast that no longer exists,
	// and - now that an arm no longer expires (spells.md 4.35a) - a cancelled cast has no natural end at all,
	// so the circle would simply never come down.
	//
	// Sent on EVERY cancel route, with no exception: the player moved, the player cancelled, the player
	// re-armed onto another spell, the caster died, the caster warped. That is why all five go through one
	// helper server-side rather than clearing the cast in five places.
	//
	// Only the caster id rides, because that is all an observer needs: one arm at a time per caster, so the id
	// identifies the cast uniquely without a cast_id (which does not exist yet at arm time on the client).
	struct spell_cast_cancelled
	{
		static constexpr message_id id = message_id::spell_cast_cancelled;

		std::uint32_t caster_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_cast_cancelled> deserialize(const message& received);
	};

	// One beat of a resolved cast's schedule: WHERE a visual lands and WHEN, relative to the resolve. The
	// client sequences these locally, but every number it counts down arrived on the wire, and no outcome is
	// ever attached to a beat by the client - damage and status ride spell_hit / entity_status_effects
	// carrying the same cast_id.
	struct spell_beat
	{
		std::uint16_t tile_x = 0;
		std::uint16_t tile_y = 0;
		std::uint16_t offset_ms = 0; // from the RESOLVE, not from the begin
		std::uint8_t variant = 0;    // which of several authored looks; 0 = default
		std::uint32_t target_id = 0; // 0 = a ground beat. An id the viewer does not know is drawn at its tile
		                             // with the id ignored - it is an ANCHOR, never a hit list.
	};

	// Server -> everyone who can see either end: the cast landed, and here is its whole beat schedule in ONE
	// message. cast_id ties every later outcome to this cast, which is the reason this is a single message
	// rather than one per resolution (.claude/design/plans/spells.md 4.18).
	struct spell_cast_resolved
	{
		static constexpr message_id id = message_id::spell_cast_resolved;

		std::uint32_t cast_id = 0;   // ties every later spell_hit / status change to this cast
		std::uint32_t caster_id = 0;
		std::uint16_t spell_id = 0;
		std::uint16_t origin_x = 0;  // where the visuals launch from (the caster's tile at resolution)
		std::uint16_t origin_y = 0;
		std::uint8_t direction = 0;
		// THE RESOLVED AIM - the tile the cast was actually aimed at, after an entity target has been read
		// down to the tile it stands on NOW (retarget_each_tick). Added 2026-09-06 with the two-step cast,
		// because that split took the aim off the wire entirely: it used to ride spell_cast_begin, which is
		// now sent at ARM time when no aim exists.
		//
		// It CANNOT be recovered from the beats, which is why it is an explicit field rather than something
		// the client derives. The beats are the UNION of every outcome's tile set with nothing marking which
		// outcome contributed which tile, so for Blizzard the farthest beat from the origin is a CORNER of
		// the area rectangle - three tiles past the aim on a diagonal - and the centroid of the farthest
		// beats is the area's far edge midpoint, also past the aim. Both move with the cast angle. Any client
		// that tried to infer the aim would place aim-anchored visuals in the wrong place with no error.
		std::uint16_t aim_x = 0;
		std::uint16_t aim_y = 0;
		std::vector<spell_beat> beats; // u16 count, then each beat (<= max_spell_beats)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_cast_resolved> deserialize(const message& received);
	};

	// Server -> everyone who can see the target: <spell> struck <target>. A SIBLING of attack_event, not a
	// reuse of it - attack_event drives the attacker's swing animation on observers, and a spell has no
	// swing, so giving it a fake attack_type would make every observer play one. This drives only the
	// target's flinch and the floating number.
	//
	// The player's own HP/MP keep riding the existing entity_hp / vitals_update channels; no new pool message.
	struct spell_hit
	{
		static constexpr message_id id = message_id::spell_hit;

		std::uint32_t cast_id = 0;   // the cast that caused it
		std::uint32_t caster_id = 0;
		std::uint32_t target_id = 0;
		std::uint16_t spell_id = 0;
		// hb::shared::game::damage_element - 0 IS MAGIC (spells.md 4.73b), a real element, not "no element". The
		// spell's DERIVED display element (see spell_cache_row::element). A periodic status tick sends 0 with
		// spell_id 0, and there this field is UNREAD: spell_id says a hit is not a spell, never the element.
		std::uint8_t element = 0;
		std::uint8_t result = 0;     // hb::shared::game::spell_hit_result (resisted / landed / immune)
		std::uint8_t killed = 0;
		// WAS THIS HIT SPLASH? 0 = direct (the outcome's impact tile), 1 = splash (a tile around it, paid at
		// spell_outcomes.splash_damage_pct percent of the same roll). The client draws the two differently -
		// *"when we deal splash damage, we should indicate them on the left/right of the damage column above
		// the entities head"*, in a *"smaller font"* (user, 2026-09-07) - and has no other way to know.
		//
		// A SEPARATE AXIS FROM `result`, deliberately, and it must stay one: resisted / landed / immune says
		// whether the hit got through, this says which part of the footprint it came from, and a splash hit
		// can be any of the three. Folding it into the enum would make both unreadable.
		//
		// WHY IT IS ON THE WIRE AT ALL, against the cache-first rule (.claude/design/plans/spells.md 4.52): it is
		// PER-APPLICATION, not per-definition. Whether a given hit was splash depends on where that strike
		// landed relative to that victim on that cast, so nothing static can carry it and the content cache
		// is the wrong place to look for it. Do not move it there.
		//
		// AND IT IS NOT INFERABLE CLIENT-SIDE from the beat list, which is the shortcut it exists to close:
		// an `emits_beats 0` outcome draws no beats at all, and a corridor's direct set is its Bresenham path
		// rather than anything the beats describe. One byte on a message already carrying twenty-one.
		std::uint8_t splash = 0;
		std::int32_t amount = 0;     // damage, or healing as a NEGATIVE

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_hit> deserialize(const message& received);
	};

	// Server -> the owning client: a spell was acquired (NPC purchase, quest, item). Sent on ACQUISITION
	// ONLY - it NEVER revokes (.claude/design/plans/spells.md 4.17). Losing the INT for a spell DISABLES it (the
	// book greys the row, the server refuses the cast with int_too_low) and restoring the points re-enables
	// it with nothing to re-learn, because castability is DERIVED and never stored.
	struct spell_learned
	{
		static constexpr message_id id = message_id::spell_learned;

		std::uint16_t spell_id = 0;
		std::uint8_t result = 0; // hb::shared::game::spell_learn_result (0 learned; 1-8 why a learn was refused)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_learned> deserialize(const message& received);
	};

	// One live status on an entity, as the client needs it: which status, how long it has left, how many
	// stacks, and - for a status that ticks - how hard and how often. remaining_ms is a DISPLAY HINT for an
	// icon countdown ring - never a timer that decides anything. The server's next entity_status_effects is the
	// truth, and the client must not drop a status on its own when its countdown reaches zero; it holds the last
	// known state until told otherwise.
	//
	// remaining_ms is 64-BIT (user, 2026-09-06; .claude/design/plans/spells.md 4.41). It was a u16, which saturates
	// at 65535 ms, so any status past ~65 s reported a countdown that was simply WRONG and did so silently -
	// and the first 60 s aura sat one authored tweak away from that edge. Nothing about the field's meaning
	// changed: it is still a hint, still recomputed server-side on every broadcast, still never a timer.
	//
	// --- magnitude AND tick_ms: WHAT A TICKING STATUS TICKS FOR (.claude/design/plans/spells.md 4.78) ---
	//
	// APPENDED AFTER stacks, in this order, by the contract the PM set before either side was written. Poison and
	// Burn told their victim how long was left and never how hard they bite, and no description can say it: the
	// strength belongs to the INSTANCE, not the catalogue row - Poison lands at 12 and Cloud Kill at 18, each scaled
	// by its own caster. So it rides per entry, beside the other per-instance numbers.
	//
	//   magnitude  THE APPLIED MAGNITUDE, exactly as the server holds it on the live status: already stat-scaled
	//              when it landed and, on the cast path, already cut by the target's tile coverage - never
	//              re-derived from the catalogue. A row that authors a magnitude never lands below 1, so 0 always
	//              means the status carries none.
	//   tick_ms    THE TICK INTERVAL in whole milliseconds, rounded to nearest from the live status's interval,
	//              which recovers exactly the tick_ms the applying row (or the status's default_tick_ms) authored.
	//              0 means NOT PERIODIC.
	//
	// A tick rolls [1, magnitude] (hb::shared::game::status_tick_roll_min), so a band describing it binds only when
	// BOTH fields are above 0: a ward carries a clock and no tick, and a magnitude with no interval never takes a
	// point of health. The band is the one BEFORE the victim's wards, which act at tick time - the entry describes the
	// status, not what a ward will leave of it.
	//
	// DISPLAY HINTS, exactly as remaining_ms is. Nothing client-side may roll, predict or schedule a tick from these
	// two; the server's spell_hit for each tick that took health is the truth.
	struct active_status_entry
	{
		std::uint16_t status_effect_id = 0; // world.db status_effects(id)
		std::uint64_t remaining_ms = 0;     // milliseconds left; no saturation at any reachable duration
		std::uint8_t stacks = 1;
		std::int32_t magnitude = 0;         // applied and stat-scaled; 0 = none (spells.md 4.78)
		std::uint32_t tick_ms = 0;          // tick interval; 0 = not periodic (spells.md 4.78)
	};

	// Server -> everyone who can see the entity: its status set changed. An EXPLICIT LIST, not a bitfield,
	// and always the COMPLETE current set - the client replaces its view wholesale and never accumulates. An
	// empty list means "nothing on them", which is how an expiry is announced.
	//
	// Named entity_status_effectS, plural, because entity_status_changed is already taken by the message that
	// carries an entity's mutable IDENTITY (faction, engagement, criminal count, pose, dead). The two are
	// different things and must not be confused: that one says WHO this is, this one says WHAT IS ON THEM.
	struct entity_status_effects
	{
		static constexpr message_id id = message_id::entity_status_effects;

		std::uint32_t object_id = 0;
		std::vector<active_status_entry> statuses; // u16 count, then 19 bytes each (<= max_active_statuses)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_status_effects> deserialize(const message& received);
	};

	// --- PERSISTENT GROUND FIELDS (.claude/design/plans/ground_fields.md 8; frozen with the client 2026-09-07) ---
	//
	// Server -> client: ONE BURNING CELL of a placed field. Sent on PLACEMENT and on STREAM-IN, as the same
	// message - which is the whole reason `age_ms` exists. Nothing here is a request; a field is entirely
	// server-owned and the client renders what it is told.
	//
	// THE DEFINITION DOES NOT RIDE THE WIRE. `spell_id` names the spell and the client resolves its
	// `display_id` from its own spells cache row - the identical rule ground_item_appeared follows for an
	// item's icon. Never pre-resolve a display key or a localized name server-side.
	struct ground_field_appeared
	{
		static constexpr message_id id = message_id::ground_field_appeared;

		std::uint32_t field_cell_id = 0; // keys the client's live-instance registry; unique per CELL
		std::uint32_t field_id = 0;      // the placement all these cells belong to (shared by its cells)
		std::int16_t x = 0;              // tile position of this one cell
		std::int16_t y = 0;
		std::uint16_t spell_id = 0;      // world.db spells(id) - the client resolves display_id from its cache
		// HOW LONG THIS CELL HAS ALREADY BURNED. 0 = placed NOW, so the intro stage plays; non-zero = the
		// observer is arriving late and the instance must be entered mid-loop at this offset. This is 1999's
		// `bIsEvent` boolean done honestly with a number, and it is the reason placement and stream-in can be
		// one message instead of two.
		std::uint32_t age_ms = 0;
		// A DISPLAY HINT, NEVER A TIMER. The server decides when a cell dies and says so with
		// ground_field_vanished; this only lets the client size a hold stage so the art does not visibly loop
		// past the end. Clamp it, do not trust it.
		//
		// BOTH OF THESE ARE u32 AND THAT IS DELIBERATE. 30 s fits in a u16, and that is EXACTLY the reasoning
		// that shipped entity_status_effects' remaining_ms as a u16 and made every status past ~65 s report a
		// wrong countdown (.claude/design/plans/spells.md 4.41). The two extra bytes cost nothing next to being wrong.
		std::uint32_t remaining_ms = 0;
		// PRESENTATION ONLY, and 0 when the caster is gone. A field outlives its caster - it keeps burning
		// and keeps ticking after they log out - so this can never be a lookup the client depends on.
		std::uint32_t caster_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ground_field_appeared> deserialize(const message& received);
	};

	// Server -> client: a known field cell is gone. `reason` is hb::shared::game::field_vanish_reason and
	// it is the field that ground_item_vanished did not need: an icon has no outro, a fire does, and
	// playing the outro for a cell that merely left the interest area shows a wall dying while it is still
	// burning behind you.
	struct ground_field_vanished
	{
		static constexpr message_id id = message_id::ground_field_vanished;

		std::uint32_t field_cell_id = 0;
		std::uint8_t reason = 0; // hb::shared::game::field_vanish_reason: 0 expired, 1 removed, 2 left the AOI

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ground_field_vanished> deserialize(const message& received);
	};

	//============================================================================
	// resurrection consent (.claude/design/plans/spells.md 4.50 item 8; frozen with the client 2026-09-08)
	//============================================================================

	// Server -> the DEAD player ALONE, NEVER BROADCAST. Resurrection is *"a request revive not a forced
	// revive"* (the user), so the cast puts a QUESTION on the target's screen and the answer is theirs. The
	// caster is told nothing: they watch the body stand up or they do not, which is the whole of what a
	// refusal and an unanswered prompt have in common, and telling them apart is not information the spell
	// owes anybody.
	//
	// A SECOND OFFER REPLACES THE FIRST server-side, so the client replaces the dialog rather than queueing:
	// the newest offer's caster is the one most likely still standing there. Refusing a second offer instead
	// would turn one cast on a body into a LOCK on it, which is a griefing route rather than a rule.
	struct resurrect_offer
	{
		static constexpr message_id id = message_id::resurrect_offer;

		std::uint32_t caster_id = 0; // for the dialog line and for anchoring it to the caster's sprite
		// RAW, and that is the rule rather than an oversight: a character name is SERVER-AUTHORED content and
		// travels as the internal name, resolved (or shown raw) by the client. Never pre-localized here.
		std::string caster_name; // <= character_name_size
		// HOW LONG THE OFFER STANDS, from the moment it was sent. A DISPLAY HINT for the dialog's countdown -
		// the server sweeps the offer itself and an answer to a lapsed one is dropped, so the client must not
		// treat this as the authority on whether the offer is still live.
		//
		// u32 AND NOT u16, deliberately. 30000 fits a u16 today and that is EXACTLY the reasoning that shipped
		// entity_status_effects' remaining_ms as a u16 and made every status past ~65 s report a wrong
		// countdown (.claude/design/plans/spells.md 4.41); the ground-field times are u32 for the same reason. The two
		// extra bytes cost nothing next to being wrong, and the value is now a config dial that can be raised.
		std::uint32_t expires_ms = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<resurrect_offer> deserialize(const message& received);
	};

	// Client -> server: my answer. `accept != 0` raises the player WHERE THEY LIE (never their recall point);
	// 0 clears the offer and nothing happens.
	//
	// IT NAMES NO OFFER, and it does not have to: the session says who is answering and the server holds
	// exactly one standing offer per dead player. An answer naming no standing offer is DROPPED AND LOGGED -
	// the 1999 server treated the same shape as a hack and disconnected for it (Game.cpp:46868); our rule for
	// a forged client message is the silent drop plus a log, so a modified client learns nothing.
	struct resurrect_answer
	{
		static constexpr message_id id = message_id::resurrect_answer;

		std::uint8_t accept = 0; // 0 = no, 1 = yes (any non-zero is a yes)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<resurrect_answer> deserialize(const message& received);
	};

	//============================================================================
	// the Scan answer (.claude/design/plans/spells.md 4.60; frozen with the client 2026-09-08)
	//============================================================================

	// Server -> the CASTER ALONE, NEVER BROADCAST. A SNAPSHOT taken at the moment the beat resolved, not a
	// subscription: nothing re-sends it when the target's hp moves afterwards, and the client must render it
	// as a reading rather than as a bar it keeps up to date.
	//
	// 4.60 originally concluded the spell needed NO new message, because 1999 answered down its ordinary
	// client-message channel (Game.cpp:19379-19398). The caster-only, snapshot half of that reasoning holds
	// and is what this message implements; the CHANNEL is what does not exist here. action_notice is a bare
	// u16 code with no payload, and chat_message carries free text - which would mean composing
	// " Player: %s HP:%d MP:%d." server-side, exactly the pre-resolved localized string our rule forbids.
	// 1999 had no such rule to violate. So the VALUES ride and the client composes them from a lang.json
	// template.
	//
	// target_name is VARIABLE-LENGTH rather than a padded character_name_size field, because it is either a
	// character's name OR a creature's internal_name - and a creature name is not bounded by the player-name
	// cap. RAW in both cases: server-authored content resolved by the client's content cache, or shown raw.
	struct spell_scan_result
	{
		static constexpr message_id id = message_id::spell_scan_result;

		std::uint32_t target_id = 0;
		std::string target_name;
		// SIGNED, matching entity_hp and vitals_update rather than narrowing here. A pool is never negative
		// in practice, but every other vitals message on this wire is i32 and one that disagreed would be the
		// odd reader out on the day something does go below zero.
		std::int32_t hp = 0, max_hp = 0;
		std::int32_t mp = 0, max_mp = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_scan_result> deserialize(const message& received);
	};

	//============================================================================
	// login <-> world server channel (internal; never sent by a client)
	//============================================================================

	// The login server, after authenticating an enter-game request and confirming ownership,
	// asks the world server to expect this character with a single-use ticket. The world
	// server reads the character's stored position, validates the spawn against the map,
	// reserves a slot, and answers. (The login server is trusted, but the world server still
	// re-confirms ownership against player.db - defense in depth.)
	struct preload_request
	{
		static constexpr message_id id = message_id::preload_request;

		std::string ticket;            // ticket_hex_size
		std::uint64_t account_id = 0;
		std::uint64_t character_id = 0;
		std::string character_name;    // <= character_name_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<preload_request> deserialize(const message& received);
	};

	enum class preload_result : std::uint8_t
	{
		ok = 0,
		position_invalid = 1,
		character_not_found = 2,
		world_full = 3,
		server_error = 4,
	};

	struct preload_response
	{
		static constexpr message_id id = message_id::preload_response;

		std::string ticket; // echoes the request ticket so the login server can correlate
		preload_result result = preload_result::server_error;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<preload_response> deserialize(const message& received);
	};

	// Frees a reservation the client will never claim (the login server saw the client drop
	// before it could be told to proceed). Fire-and-forget; the TTL sweep is the backstop.
	struct preload_cancel
	{
		static constexpr message_id id = message_id::preload_cancel;

		std::string ticket; // ticket_hex_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<preload_cancel> deserialize(const message& received);
	};

	// IS THIS CHARACTER IN THE WORLD? Asked by the login server before it deletes a character (standards
	// wave, 2026-09-16): a delete that races a live session leaves the world saving a character whose rows
	// are gone, and a reservation that is claimed after the delete enters a character that no longer exists.
	// The world answers from its own memory - entered sessions and unclaimed preload reservations - and never
	// from the database. 22 bytes: id + u32 query_id + u64 account_id + u64 character_id.
	struct character_presence_request
	{
		static constexpr message_id id = message_id::character_presence_request;

		std::uint32_t query_id = 0; // chosen by the login server; echoed so a stale reply is never matched
		std::uint64_t account_id = 0;
		std::uint64_t character_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_presence_request> deserialize(const message& received);
	};

	enum class character_presence : std::uint8_t
	{
		absent = 0,   // neither entered nor reserved - safe to delete
		in_world = 1, // an entered session holds this character
		entering = 2, // a preload reservation for this character has not been claimed or expired yet
	};

	// 7 bytes: id + u32 query_id + u8 presence.
	struct character_presence_response
	{
		static constexpr message_id id = message_id::character_presence_response;

		std::uint32_t query_id = 0; // echoes the request
		character_presence presence = character_presence::in_world; // the refusing value unless set

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_presence_response> deserialize(const message& received);
	};

	// True for exactly schema_library_hash_size lowercase hex digits.
	[[nodiscard]] bool is_schema_library_hash(std::string_view text);

	// Both servers must run one hb_schema build (P4): well-formed and equal, never one side's word alone.
	[[nodiscard]] bool schema_library_hashes_agree(std::string_view ours, std::string_view theirs);

	// The login server's FIRST message on every new link. 66 bytes: id + the fixed 64-byte hash.
	struct interserver_hello
	{
		static constexpr message_id id = message_id::interserver_hello;

		std::string schema_hash; // schema_library_hash_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<interserver_hello> deserialize(const message& received);
	};

	enum class interserver_verdict : std::uint8_t
	{
		accepted = 0,
		refused_schema_mismatch = 1,
	};

	// The world's answer, carrying its own hash so the login server compares too. 67 bytes: id + u8 verdict +
	// the fixed 64-byte hash. A refusal is followed by the world closing the link.
	struct interserver_hello_response
	{
		static constexpr message_id id = message_id::interserver_hello_response;

		interserver_verdict verdict = interserver_verdict::refused_schema_mismatch; // refusing unless set
		std::string schema_hash;                                                   // schema_library_hash_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<interserver_hello_response> deserialize(const message& received);
	};

	// The world's verdict on a hello: accepted only when both hashes agree; always carries the world's own hash.
	[[nodiscard]] interserver_hello_response answer_interserver_hello(const interserver_hello& hello,
	                                                                  std::string_view world_hash);

	// The login server's own check of the verdict: the world must accept AND echo a hash equal to ours.
	[[nodiscard]] bool interserver_hello_accepted(const interserver_hello_response& response, std::string_view login_hash);

	// A wire hash made safe to log: the hash itself when well-formed, else a note of its length.
	[[nodiscard]] std::string printable_schema_hash(std::string_view text);

} // namespace hb::shared::net
