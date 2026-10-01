#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace hb::shared::password
{

	// Password storage (.claude/design/decisions.md): PBKDF2-HMAC-SHA256 with a per-user salt and a config pepper,
	// stored self-describing as "pbkdf2sha256$<iterations>$<hex digest>". Plaintext is never stored.

	inline constexpr int pbkdf2_iterations = 100000;
	inline constexpr std::size_t salt_bytes = 16;

	// SHA-256's (and so HMAC-SHA256's) digest length, named once so no credential comparison can silently truncate
	inline constexpr std::size_t sha256_digest_bytes = 32;
	using sha256_digest = std::array<std::uint8_t, sha256_digest_bytes>;

	// SHA-256's shape (FIPS 180-4): 64-byte blocks of big-endian u32 words, an 8-word state, 64 rounds, and a
	// message closed by its u64 bit length in the block's last 8 bytes
	inline constexpr std::size_t sha256_block_bytes = 64;
	inline constexpr std::size_t sha256_word_bytes = sizeof(std::uint32_t);
	inline constexpr std::size_t sha256_block_words = sha256_block_bytes / sha256_word_bytes;
	inline constexpr std::size_t sha256_state_words = sha256_digest_bytes / sha256_word_bytes;
	inline constexpr std::size_t sha256_rounds = 64;
	inline constexpr std::size_t sha256_length_field_bytes = sizeof(std::uint64_t);
	inline constexpr std::size_t sha256_length_offset = sha256_block_bytes - sha256_length_field_bytes;
	// the first padding byte: a single 1 bit after the message (FIPS 180-4 5.1.1)
	inline constexpr std::uint8_t sha256_pad_marker = 0x80;
	// HMAC's key pads (RFC 2104)
	inline constexpr std::uint8_t hmac_inner_pad = 0x36;
	inline constexpr std::uint8_t hmac_outer_pad = 0x5c;
	// lowercase hex: two digits per byte, four bits per digit
	inline constexpr std::size_t hex_digits_per_byte = 2;
	inline constexpr int hex_digit_bits = 4;
	inline constexpr int hex_nibble_mask = (1 << hex_digit_bits) - 1;
	inline constexpr int decimal_radix = 10;

	// A SHA-256 in progress: the running state words, the block being filled, and the message length so far.
	struct sha256_state
	{
		std::array<std::uint32_t, sha256_state_words> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
		                                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
		std::array<std::uint8_t, sha256_block_bytes> block{};
		std::size_t block_used = 0;
		std::uint64_t total_bytes = 0;
	};

	// HMAC key schedule: the two pad states depend only on the key, so callers that
	// HMAC repeatedly with one key (PBKDF2) absorb the pads once and clone the states
	struct hmac_states
	{
		sha256_state inner;
		sha256_state outer;
	};

	// SHA-256 of arbitrary bytes (building block; also used by the future cache hashing).
	[[nodiscard]] sha256_digest sha256(std::span<const std::uint8_t> data);

	[[nodiscard]] sha256_digest hmac_sha256(std::span<const std::uint8_t> key,
	                                        std::span<const std::uint8_t> data);

	[[nodiscard]] sha256_digest pbkdf2_sha256(std::string_view password,
	                                          std::span<const std::uint8_t> salt, int iterations);

	// Random per-user salt as lowercase hex (2 * salt_bytes characters).
	[[nodiscard]] std::string generate_salt_hex();

	// Produces the self-describing stored hash for a password + salt(hex) + pepper.
	[[nodiscard]] std::string hash_password(std::string_view password, std::string_view salt_hex,
	                                        std::string_view pepper);

	// Constant-format verification against a stored hash string.
	[[nodiscard]] bool verify_password(std::string_view password, std::string_view salt_hex,
	                                   std::string_view pepper, std::string_view stored_hash);

	// Verifies the implementation against published test vectors (FIPS 180-4, RFC 4231,
	// PBKDF2-HMAC-SHA256 reference vectors). Servers refuse to start when this fails.
	[[nodiscard]] bool self_test();

} // namespace hb::shared::password
