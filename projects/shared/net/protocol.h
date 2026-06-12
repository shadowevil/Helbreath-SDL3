#pragma once

#include "shared/game/appearance.h"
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

// Protocol principles (docs/decisions.md): server authoritative; messages are numeric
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
};

// fixed wire widths (also the gameplay caps; the client's textboxes match)
inline constexpr std::size_t account_name_size = 10;
inline constexpr std::size_t account_password_size = 10;
inline constexpr std::size_t account_email_size = 50;
inline constexpr std::size_t character_name_size = 10;
// minimum lengths (validated server-side; the client pre-checks with the same values)
inline constexpr std::size_t account_name_min_size = 3;
inline constexpr std::size_t account_password_min_size = 4;
inline constexpr std::size_t character_slot_count = 4;
inline constexpr std::size_t character_stat_count = 6; // str, vit, dex, int, mag, chr
inline constexpr int character_stat_minimum = 10;
inline constexpr int character_stat_maximum = 14;
inline constexpr int character_stat_pool = 70;

// Sequential little-endian payload writer: the message id goes first, fields follow
// in declaration order.
class payload_writer
{
public:
	explicit payload_writer(message_id id);

	void write_u8(std::uint8_t value);
	void write_u16(std::uint16_t value);
	void write_u32(std::uint32_t value);
	void write_i32(std::int32_t value);
	void write_u64(std::uint64_t value);

	// zero-padded fixed field; over-length input is truncated (caps match gameplay)
	void write_fixed_string(std::string_view text, std::size_t field_size);

	[[nodiscard]] message take(delivery_class delivery = delivery_class::reliable_ordered);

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

// one character as the select screen needs it: name, the raw appearance bytes
// (per protocol principles: plain values, no bit-packing), and level
struct character_summary
{
	std::string name; // <= character_name_size
	hb::shared::game::appearance look{};
	std::uint16_t level = 1;
};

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
	std::array<std::uint8_t, character_stat_count> stats{}; // str, vit, dex, int, mag, chr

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

} // namespace hb::shared::net
