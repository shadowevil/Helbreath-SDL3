#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace hb::shared::util
{

	// Thin zlib wrapper over the vendored stb codecs, the one place shared compiles them (internal linkage); callers
	// use these, never stb directly (.claude/design/decisions.md).

	// Default deflate effort, stb_image_write's PNG level: map sections are written once offline
	inline constexpr int default_deflate_quality = 8;

	// Compresses raw bytes to a standard zlib stream. Throws std::runtime_error on failure.
	[[nodiscard]] std::vector<std::uint8_t> deflate(std::span<const std::uint8_t> raw,
	                                                int quality = default_deflate_quality);

	// Inflates a zlib stream that must decompress to exactly expected_raw_size (from the section table); throws
	// std::runtime_error on a decode failure or a size mismatch.
	[[nodiscard]] std::vector<std::uint8_t> inflate(std::span<const std::uint8_t> compressed,
	                                                std::size_t expected_raw_size);

} // namespace hb::shared::util
