#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client::audio
{

	// A fully-decoded clip of interleaved signed 16-bit PCM. Every sound is decoded whole into RAM (the 1999
	// client kept every WAV resident too), so playback never streams or seeks a decoder.
	struct pcm_clip
	{
		std::vector<std::int16_t> samples; // interleaved (frame_count * channels entries)
		std::uint32_t channels = 0;
		std::uint32_t sample_rate = 0;
		std::uint64_t frame_count = 0;

		[[nodiscard]] bool empty() const { return samples.empty(); }
		[[nodiscard]] double seconds() const
		{
			return sample_rate == 0 ? 0.0 : static_cast<double>(frame_count) / static_cast<double>(sample_rate);
		}
	};

	// Decodes in-memory OGG (Vorbis) archive bytes via stb_vorbis, the only C/C++ seam. False on empty or
	// corrupt input (logged), so a bad asset never takes the client down; source_label names it in logs.
	[[nodiscard]] bool decode_ogg_bytes(std::span<const std::uint8_t> bytes, pcm_clip& out_clip,
	                                    std::string_view source_label);

} // namespace hb::client::audio
