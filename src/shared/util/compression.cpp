#include "shared/util/compression.h"

// stb's zlib codec is compiled here with INTERNAL linkage (STB_IMAGE_STATIC /
// STB_IMAGE_WRITE_STATIC) so these symbols stay local to this object file and cannot
// clash with the non-static stb implementations the client and assetc each compile for
// their own image I/O. This file is built at a relaxed warning level via a per-file
// setting in shared.vcxproj (third-party headers), never via in-source pragmas.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

#include <cstdlib>
#include <format>
#include <stdexcept>

namespace hb::shared::util
{

	std::vector<std::uint8_t> deflate(std::span<const std::uint8_t> raw, int quality)
	{
		int out_length = 0;
		// stbi_zlib_compress does not modify its input but takes a non-const pointer.
		unsigned char* compressed = stbi_zlib_compress(const_cast<unsigned char*>(raw.data()),
		                                               static_cast<int>(raw.size()), &out_length, quality);
		if (compressed == nullptr || out_length < 0)
		{
			throw std::runtime_error("deflate failed");
		}

		std::vector<std::uint8_t> result(compressed, compressed + out_length);
		std::free(compressed); // stb allocates via the default allocator (STBIW_MALLOC)
		return result;
	}

	std::vector<std::uint8_t> inflate(std::span<const std::uint8_t> compressed, std::size_t expected_raw_size)
	{
		int out_length = 0;
		char* raw = stbi_zlib_decode_malloc(reinterpret_cast<const char*>(compressed.data()),
		                                    static_cast<int>(compressed.size()), &out_length);
		if (raw == nullptr || out_length < 0)
		{
			throw std::runtime_error("inflate failed");
		}

		if (static_cast<std::size_t>(out_length) != expected_raw_size)
		{
			std::free(raw); // stb allocates via the default allocator (STBI_MALLOC)
			throw std::runtime_error(std::format("inflate size mismatch: got {}, expected {}",
			                                     out_length, expected_raw_size));
		}

		std::vector<std::uint8_t> result(raw, raw + out_length);
		std::free(raw);
		return result;
	}

} // namespace hb::shared::util
