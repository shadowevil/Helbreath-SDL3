#pragma once

namespace hb::shared::units
{

	// One definition per unit conversion, for every area (server, login, shared, client).

	// seconds <-> milliseconds; a double so a fractional-second clock converts without truncation
	inline constexpr double milliseconds_per_second = 1000.0;

	// minutes -> seconds
	inline constexpr double seconds_per_minute = 60.0;

	// the shift between adjacent bytes of a multi-byte value (little-endian codecs, SHA-256 words, CRC tables)
	inline constexpr int bits_per_byte = 8;

} // namespace hb::shared::units
