#include "ogg_decode.h"

#include "shared/util/log.h"

#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>

// stb_vorbis is its own C translation unit (client.vcxproj), so its one entry point is declared here
// with C linkage rather than pulling the 5k-line header into C++.
extern "C" int stb_vorbis_decode_memory(const unsigned char* mem, int len, int* channels,
                                        int* sample_rate, short** output);

namespace hb::client::audio
{

	bool decode_ogg_bytes(std::span<const std::uint8_t> bytes, pcm_clip& out_clip,
	                      std::string_view source_label)
	{
		out_clip = pcm_clip{};

		if (bytes.empty() || bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
		{
			log::error("sound data has invalid size ({} bytes): {}", bytes.size(),
			           std::string(source_label));
			return false;
		}

		int channels = 0;
		int sample_rate = 0;
		short* decoded = nullptr;
		const int frames = stb_vorbis_decode_memory(reinterpret_cast<const unsigned char*>(bytes.data()),
		                                            static_cast<int>(bytes.size()), &channels, &sample_rate,
		                                            &decoded);
		if (frames <= 0 || decoded == nullptr || channels <= 0 || sample_rate <= 0)
		{
			log::error("ogg decode failed (not a valid Vorbis stream?): {}", std::string(source_label));
			return false;
		}

		// copy into a std::vector so ownership follows the codebase's RAII rules, then release the
		// malloc'd buffer stb_vorbis handed us (its documented contract; the sole free() in the client)
		const std::size_t sample_count = static_cast<std::size_t>(frames) * static_cast<std::size_t>(channels);
		out_clip.samples.assign(decoded, decoded + sample_count);
		std::free(decoded);

		out_clip.channels = static_cast<std::uint32_t>(channels);
		out_clip.sample_rate = static_cast<std::uint32_t>(sample_rate);
		out_clip.frame_count = static_cast<std::uint64_t>(frames);
		return true;
	}

} // namespace hb::client::audio
