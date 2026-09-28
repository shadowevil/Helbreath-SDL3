#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace hb::shared::util
{

	// Thin zlib wrapper over the vendored stb single-header libraries (stb_image's zlib
	// decoder, stb_image_write's zlib encoder). This is the ONLY translation unit in the
	// shared library that compiles the stb implementations, and it does so with internal
	// linkage (STB_IMAGE_STATIC) so it never collides with the client's / assetc's own stb
	// implementation when shared is linked into them. Callers use these wrappers, never stb
	// directly. Zero new dependencies (stb is already vendored) - see .claude/design/decisions.md.

	// Default deflate effort. Mirrors stb_image_write's PNG compression level; higher packs
	// tighter at the cost of compile time. Map sections are written once offline, so a solid
	// default is fine.
	inline constexpr int default_deflate_quality = 8;

	// Compresses raw bytes to a standard zlib stream. Throws std::runtime_error on failure.
	[[nodiscard]] std::vector<std::uint8_t> deflate(std::span<const std::uint8_t> raw,
	                                                int quality = default_deflate_quality);

	// Inflates a zlib stream. expected_raw_size is the known decompressed length (from the
	// container's section table); the result must match it exactly or the data is treated as
	// corrupt. Throws std::runtime_error on a decode failure or a size mismatch.
	[[nodiscard]] std::vector<std::uint8_t> inflate(std::span<const std::uint8_t> compressed,
	                                                std::size_t expected_raw_size);

} // namespace hb::shared::util
