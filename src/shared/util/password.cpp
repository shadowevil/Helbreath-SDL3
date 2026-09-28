#include "shared/util/password.h"

#include "shared/util/log.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <random>
#include <vector>

namespace hb::shared::password
{
	namespace
	{

		//============================================================================
		// SHA-256 (FIPS 180-4)
		//============================================================================

		constexpr std::array<std::uint32_t, 64> sha_k = {
			0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
			0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
			0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
			0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
			0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
			0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
			0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
			0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

		struct sha256_state
		{
			std::array<std::uint32_t, 8> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
			                                  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
			std::array<std::uint8_t, 64> block{};
			std::size_t block_used = 0;
			std::uint64_t total_bytes = 0;
		};

		void sha256_compress(sha256_state& state, const std::uint8_t* block)
		{
			std::array<std::uint32_t, 64> w{};
			for (int i = 0; i < 16; ++i)
			{
				w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
				       (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
				       (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
				       static_cast<std::uint32_t>(block[i * 4 + 3]);
			}
			for (int i = 16; i < 64; ++i)
			{
				const std::uint32_t s0 = std::rotr(w[i - 15], 7) ^ std::rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
				const std::uint32_t s1 = std::rotr(w[i - 2], 17) ^ std::rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
				w[i] = w[i - 16] + s0 + w[i - 7] + s1;
			}

			auto [a, b, c, d, e, f, g, h] = state.h;
			for (int i = 0; i < 64; ++i)
			{
				const std::uint32_t s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
				const std::uint32_t ch = (e & f) ^ (~e & g);
				const std::uint32_t temp1 = h + s1 + ch + sha_k[i] + w[i];
				const std::uint32_t s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
				const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
				const std::uint32_t temp2 = s0 + maj;
				h = g;
				g = f;
				f = e;
				e = d + temp1;
				d = c;
				c = b;
				b = a;
				a = temp1 + temp2;
			}
			state.h[0] += a;
			state.h[1] += b;
			state.h[2] += c;
			state.h[3] += d;
			state.h[4] += e;
			state.h[5] += f;
			state.h[6] += g;
			state.h[7] += h;
		}

		void sha256_update(sha256_state& state, std::span<const std::uint8_t> data)
		{
			if (data.empty())
			{
				return;
			}
			state.total_bytes += data.size();
			std::size_t offset = 0;

			// finish a partially filled block first
			if (state.block_used != 0)
			{
				const std::size_t take = std::min(data.size(), state.block.size() - state.block_used);
				std::memcpy(state.block.data() + state.block_used, data.data(), take);
				state.block_used += take;
				offset = take;
				if (state.block_used == state.block.size())
				{
					sha256_compress(state, state.block.data());
					state.block_used = 0;
				}
			}

			// whole blocks compress straight from the input; PBKDF2 lives in this loop,
			// so it must not degrade to per-byte work
			while (data.size() - offset >= state.block.size())
			{
				sha256_compress(state, data.data() + offset);
				offset += state.block.size();
			}

			if (offset < data.size())
			{
				std::memcpy(state.block.data(), data.data() + offset, data.size() - offset);
				state.block_used = data.size() - offset;
			}
		}

		sha256_digest sha256_finish(sha256_state& state)
		{
			const std::uint64_t bit_length = state.total_bytes * 8;
			const std::uint8_t pad_one = 0x80;
			sha256_update(state, std::span<const std::uint8_t>(&pad_one, 1));
			const std::uint8_t zero = 0;
			while (state.block_used != 56)
			{
				sha256_update(state, std::span<const std::uint8_t>(&zero, 1));
			}
			std::array<std::uint8_t, 8> length_bytes{};
			for (int i = 0; i < 8; ++i)
			{
				length_bytes[i] = static_cast<std::uint8_t>(bit_length >> (56 - i * 8));
			}
			// bypass total_bytes accounting for the length block itself
			for (const std::uint8_t byte : length_bytes)
			{
				state.block[state.block_used++] = byte;
				if (state.block_used == 64)
				{
					sha256_compress(state, state.block.data());
					state.block_used = 0;
				}
			}

			sha256_digest digest{};
			for (int i = 0; i < 8; ++i)
			{
				digest[i * 4] = static_cast<std::uint8_t>(state.h[i] >> 24);
				digest[i * 4 + 1] = static_cast<std::uint8_t>(state.h[i] >> 16);
				digest[i * 4 + 2] = static_cast<std::uint8_t>(state.h[i] >> 8);
				digest[i * 4 + 3] = static_cast<std::uint8_t>(state.h[i]);
			}
			return digest;
		}

		std::string to_hex(std::span<const std::uint8_t> bytes)
		{
			static constexpr std::array<char, 16> digits = {'0', '1', '2', '3', '4', '5', '6', '7',
			                                                '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
			std::string text;
			text.reserve(bytes.size() * 2);
			for (const std::uint8_t byte : bytes)
			{
				text.push_back(digits[byte >> 4]);
				text.push_back(digits[byte & 0x0f]);
			}
			return text;
		}

		std::vector<std::uint8_t> from_hex(std::string_view text)
		{
			const auto nibble = [](char character) -> int
			{
				if (character >= '0' && character <= '9')
				{
					return character - '0';
				}
				if (character >= 'a' && character <= 'f')
				{
					return character - 'a' + 10;
				}
				if (character >= 'A' && character <= 'F')
				{
					return character - 'A' + 10;
				}
				return -1;
			};
			std::vector<std::uint8_t> bytes;
			if (text.size() % 2 != 0)
			{
				return bytes;
			}
			bytes.reserve(text.size() / 2);
			for (std::size_t i = 0; i < text.size(); i += 2)
			{
				const int high = nibble(text[i]);
				const int low = nibble(text[i + 1]);
				if (high < 0 || low < 0)
				{
					bytes.clear();
					return bytes;
				}
				bytes.push_back(static_cast<std::uint8_t>((high << 4) | low));
			}
			return bytes;
		}

		std::span<const std::uint8_t> as_bytes(std::string_view text)
		{
			return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
		}

		// HMAC key schedule: the two pad states depend only on the key, so callers that
		// HMAC repeatedly with one key (PBKDF2) absorb the pads once and clone the states
		struct hmac_states
		{
			sha256_state inner;
			sha256_state outer;
		};

		hmac_states derive_hmac_states(std::span<const std::uint8_t> key)
		{
			std::array<std::uint8_t, 64> key_block{};
			if (key.size() > 64)
			{
				const auto reduced = sha256(key);
				std::memcpy(key_block.data(), reduced.data(), reduced.size());
			}
			else
			{
				std::memcpy(key_block.data(), key.data(), key.size());
			}

			std::array<std::uint8_t, 64> inner_pad{};
			std::array<std::uint8_t, 64> outer_pad{};
			for (int i = 0; i < 64; ++i)
			{
				inner_pad[i] = key_block[i] ^ 0x36;
				outer_pad[i] = key_block[i] ^ 0x5c;
			}

			hmac_states states;
			sha256_update(states.inner, inner_pad);
			sha256_update(states.outer, outer_pad);
			return states;
		}

		sha256_digest hmac_from_states(const hmac_states& states,
		                                              std::span<const std::uint8_t> data)
		{
			sha256_state inner = states.inner;
			sha256_update(inner, data);
			const auto inner_digest = sha256_finish(inner);

			sha256_state outer = states.outer;
			sha256_update(outer, inner_digest);
			return sha256_finish(outer);
		}

	} // namespace

	sha256_digest sha256(std::span<const std::uint8_t> data)
	{
		sha256_state state;
		sha256_update(state, data);
		return sha256_finish(state);
	}

	sha256_digest hmac_sha256(std::span<const std::uint8_t> key,
	                                         std::span<const std::uint8_t> data)
	{
		return hmac_from_states(derive_hmac_states(key), data);
	}

	sha256_digest pbkdf2_sha256(std::string_view password,
	                                           std::span<const std::uint8_t> salt, int iterations)
	{
		const hmac_states states = derive_hmac_states(as_bytes(password));

		// single 32-byte block (block index 1) - exactly one SHA-256 output needed. PBKDF2 appends the block
		// index as a 4-byte big-endian integer; here that is INT(1).
		std::vector<std::uint8_t> salted(salt.begin(), salt.end());
		constexpr std::array<std::uint8_t, 4> pbkdf2_block_index_one{0, 0, 0, 1};
		salted.insert(salted.end(), pbkdf2_block_index_one.begin(), pbkdf2_block_index_one.end());

		sha256_digest block = hmac_from_states(states, salted);
		sha256_digest result = block;
		for (int i = 1; i < iterations; ++i)
		{
			block = hmac_from_states(states, block);
			for (std::size_t b = 0; b < sha256_digest_bytes; ++b)
			{
				result[b] ^= block[b];
			}
		}
		return result;
	}

	std::string generate_salt_hex()
	{
		std::random_device source;
		std::array<std::uint8_t, salt_bytes> salt{};
		for (std::size_t i = 0; i < salt.size(); i += 4)
		{
			const std::uint32_t word = source();
			salt[i] = static_cast<std::uint8_t>(word);
			salt[i + 1] = static_cast<std::uint8_t>(word >> 8);
			salt[i + 2] = static_cast<std::uint8_t>(word >> 16);
			salt[i + 3] = static_cast<std::uint8_t>(word >> 24);
		}
		return to_hex(salt);
	}

	std::string hash_password(std::string_view password, std::string_view salt_hex, std::string_view pepper)
	{
		std::vector<std::uint8_t> salt = from_hex(salt_hex);
		salt.insert(salt.end(), pepper.begin(), pepper.end());
		const auto digest = pbkdf2_sha256(password, salt, pbkdf2_iterations);
		return std::format("pbkdf2sha256${}${}", pbkdf2_iterations, to_hex(digest));
	}

	bool verify_password(std::string_view password, std::string_view salt_hex, std::string_view pepper,
	                     std::string_view stored_hash)
	{
		// parse "pbkdf2sha256$<iterations>$<hex>"
		constexpr std::string_view prefix = "pbkdf2sha256$";
		if (!stored_hash.starts_with(prefix))
		{
			return false;
		}
		const std::size_t digest_separator = stored_hash.find('$', prefix.size());
		if (digest_separator == std::string_view::npos)
		{
			return false;
		}
		int iterations = 0;
		for (const char character : stored_hash.substr(prefix.size(), digest_separator - prefix.size()))
		{
			if (character < '0' || character > '9')
			{
				return false;
			}
			iterations = iterations * 10 + (character - '0');
		}

		std::vector<std::uint8_t> salt = from_hex(salt_hex);
		salt.insert(salt.end(), pepper.begin(), pepper.end());
		const auto digest = pbkdf2_sha256(password, salt, iterations);
		const std::string computed = to_hex(digest);
		const std::string_view stored_digest = stored_hash.substr(digest_separator + 1);

		// constant-time comparison
		if (computed.size() != stored_digest.size())
		{
			return false;
		}
		std::uint8_t difference = 0;
		for (std::size_t i = 0; i < computed.size(); ++i)
		{
			difference |= static_cast<std::uint8_t>(computed[i] ^ stored_digest[i]);
		}
		return difference == 0;
	}

	bool self_test()
	{
		// FIPS 180-4: SHA-256("abc") and SHA-256("")
		if (to_hex(sha256(as_bytes("abc"))) !=
		    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
		{
			log::error("password self-test failed: sha256(abc)");
			return false;
		}
		if (to_hex(sha256(as_bytes(""))) !=
		    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")
		{
			log::error("password self-test failed: sha256(empty)");
			return false;
		}

		// RFC 4231 test case 1
		const std::vector<std::uint8_t> rfc_key(20, 0x0b);
		if (to_hex(hmac_sha256(rfc_key, as_bytes("Hi There"))) !=
		    "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7")
		{
			log::error("password self-test failed: hmac-sha256 rfc4231-1");
			return false;
		}

		// PBKDF2-HMAC-SHA256 reference vectors (password/salt, c=1 and c=2)
		if (to_hex(pbkdf2_sha256("password", as_bytes("salt"), 1)) !=
		    "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b")
		{
			log::error("password self-test failed: pbkdf2 c=1");
			return false;
		}
		if (to_hex(pbkdf2_sha256("password", as_bytes("salt"), 2)) !=
		    "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43")
		{
			log::error("password self-test failed: pbkdf2 c=2");
			return false;
		}

		return true;
	}

} // namespace hb::shared::password
