#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client::audio
{

	// A fully-decoded PCM clip: interleaved signed 16-bit samples plus its format. All game sounds are
	// short/medium OGG (Vorbis) files decoded whole into RAM at load (the 1999 client kept every WAV
	// resident the same way), so playback never streams or seeks a decoder.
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

	// Decodes an in-memory OGG (Vorbis) blob into 16-bit PCM via stb_vorbis (compiled as a C translation
	// unit; this wrapper is the only C/C++ seam). This is the primary path: the client reads the ogg
	// bytes from the archive VFS and decodes them here, never touching the filesystem. Returns false on
	// empty/corrupt input (logged) - the recoverable-error convention, so a bad sound asset never takes
	// the client down. source_label names the entry in log lines.
	[[nodiscard]] bool decode_ogg_bytes(std::span<const std::uint8_t> bytes, pcm_clip& out_clip,
	                                    std::string_view source_label);

	// Filesystem convenience wrapper: reads the whole file then decodes it via decode_ogg_bytes. Kept for
	// path-based callers/tools; the client's runtime audio now decodes straight from archive bytes.
	[[nodiscard]] bool decode_ogg_file(const std::filesystem::path& ogg_path, pcm_clip& out_clip);

} // namespace hb::client::audio
