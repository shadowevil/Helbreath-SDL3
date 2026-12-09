#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace hb::client
{
	// HB-0905: a bounds-checked little-endian reader over a baked snow table (data/snow_caps.bin, data/snow_bases.bin).
	// A read past the end throws std::runtime_error("truncated"); the loaders catch it and log.
	class snow_byte_reader
	{
	public:
		explicit snow_byte_reader(std::span<const std::uint8_t> bytes) : m_bytes(bytes) {}

		[[nodiscard]] std::span<const std::uint8_t> take(std::size_t count)
		{
			if (count > m_bytes.size() - m_at)
			{
				throw std::runtime_error("truncated");
			}
			const std::span<const std::uint8_t> out = m_bytes.subspan(m_at, count);
			m_at += count;
			return out;
		}

		[[nodiscard]] std::uint8_t u8() { return take(1)[0]; }

		[[nodiscard]] std::uint16_t u16()
		{
			const std::span<const std::uint8_t> b = take(sizeof(std::uint16_t));
			return static_cast<std::uint16_t>(b[0] | (b[1] << 8));
		}

		[[nodiscard]] std::int16_t i16() { return static_cast<std::int16_t>(u16()); }

		[[nodiscard]] std::uint32_t u32()
		{
			const std::uint32_t low = u16();
			const std::uint32_t high = u16();
			return low | (high << 16);
		}

		// count bytes as a plane of T (each byte converted)
		template <typename T>
		[[nodiscard]] std::vector<T> plane(std::size_t count)
		{
			const std::span<const std::uint8_t> bytes = take(count);
			std::vector<T> out(count);
			std::transform(bytes.begin(), bytes.end(), out.begin(), [](std::uint8_t b) { return static_cast<T>(b); });
			return out;
		}

	private:
		std::span<const std::uint8_t> m_bytes;
		std::size_t m_at = 0;
	};
}
