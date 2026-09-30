#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

// stb_vorbis's decoder handle (its own C translation unit, client.vcxproj).
struct stb_vorbis;

namespace hb::client::audio
{

	// A fully-decoded clip of interleaved signed 16-bit PCM, for the short one-shots; music and ambiance
	// loops stream through ogg_stream instead.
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
		[[nodiscard]] std::size_t bytes() const { return samples.size() * sizeof(std::int16_t); }
	};

	// Decodes in-memory OGG (Vorbis) archive bytes via stb_vorbis, the only C/C++ seam. False on empty or
	// corrupt input (logged), so a bad asset never takes the client down; source_label names it in logs.
	[[nodiscard]] bool decode_ogg_bytes(std::span<const std::uint8_t> bytes, pcm_clip& out_clip,
	                                    std::string_view source_label);

	// A clip's length in seconds from its headers and last page, without decoding it; 0 when unreadable.
	[[nodiscard]] double ogg_length_seconds(std::span<const std::uint8_t> bytes, std::string_view source_label);

	// Closes an stb_vorbis decoder handle.
	struct vorbis_close
	{
		void operator()(stb_vorbis* decoder) const;
	};

	// An OGG file decoded a block at a time as it plays, so a long track never decodes whole. It owns the
	// compressed bytes. Opened on the game thread; read by the audio thread alone once playing.
	class ogg_stream
	{
	public:
		// Takes the file's bytes; false (logged) when they are not a Vorbis stream.
		[[nodiscard]] bool open(std::vector<std::uint8_t> bytes, std::string_view source_label);

		[[nodiscard]] std::uint32_t channels() const { return m_channels; }
		[[nodiscard]] std::uint32_t sample_rate() const { return m_sample_rate; }
		[[nodiscard]] std::uint64_t length_frames() const { return m_length_frames; }
		[[nodiscard]] std::uint64_t cursor_frames() const { return m_cursor_frames; }

		// Decodes up to frame_count frames of interleaved PCM into out (nullptr skips them); returns the
		// frames produced, 0 at the end.
		std::uint64_t read(std::int16_t* out, std::uint64_t frame_count);

		// Moves the decode position; false when the stream cannot seek there.
		bool seek(std::uint64_t frame);

	private:
		// Frames decoded per call when read() is asked to skip rather than fill.
		static constexpr std::uint64_t skip_block_frames = 1024;

		std::vector<std::uint8_t> m_bytes; // the decoder reads these in place
		std::unique_ptr<stb_vorbis, vorbis_close> m_decoder;
		std::vector<std::int16_t> m_skip_scratch;
		std::uint32_t m_channels = 0;
		std::uint32_t m_sample_rate = 0;
		std::uint64_t m_length_frames = 0;
		std::uint64_t m_cursor_frames = 0;
	};

} // namespace hb::client::audio
