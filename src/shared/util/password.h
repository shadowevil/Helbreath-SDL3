#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace hb::shared::password
{

// Password storage (design/decisions.md): PBKDF2-HMAC-SHA256, high iteration count,
// per-user random salt plus a server-side pepper from config. Stored hashes are
// self-describing: "pbkdf2sha256$<iterations>$<hex digest>", so the scheme can be
// upgraded per-account later. Plaintext is never stored.

inline constexpr int pbkdf2_iterations = 100000;
inline constexpr std::size_t salt_bytes = 16;

// SHA-256 of arbitrary bytes (building block; also used by the future cache hashing).
[[nodiscard]] std::array<std::uint8_t, 32> sha256(std::span<const std::uint8_t> data);

[[nodiscard]] std::array<std::uint8_t, 32> hmac_sha256(std::span<const std::uint8_t> key,
                                                       std::span<const std::uint8_t> data);

[[nodiscard]] std::array<std::uint8_t, 32> pbkdf2_sha256(std::string_view password,
                                                         std::span<const std::uint8_t> salt,
                                                         int iterations);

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
