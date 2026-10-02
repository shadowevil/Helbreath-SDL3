#include "ogg_decode.h"

#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string>
#include <utility>

// stb_vorbis is its own C translation unit (client.vcxproj); only its declarations are taken here.
#define STB_VORBIS_HEADER_ONLY
#include <stb/stb_vorbis.c>

namespace hb::client::audio
{
	namespace
	{
		// used by the free decode functions and ogg_stream alike, so no one class owns it

		// stb_vorbis sizes everything in int; a file past that is refused rather than truncated.
		[[nodiscard]] bool fits_decoder(std::span<const std::uint8_t> bytes)
		{
			return !bytes.empty() && bytes.size() <= static_cast<std::size_t>(std::numeric_limits<int>::max());
		}
	}

	bool decode_ogg_bytes(std::span<const std::uint8_t> bytes, pcm_clip& out_clip,
	                      std::string_view source_label)
	{
		out_clip = pcm_clip{};

		if (!fits_decoder(bytes))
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

	double ogg_length_seconds(std::span<const std::uint8_t> bytes, std::string_view source_label)
	{
		if (!fits_decoder(bytes))
		{
			return 0.0;
		}
		int error = 0;
		const std::unique_ptr<stb_vorbis, vorbis_close> probe(
			stb_vorbis_open_memory(bytes.data(), static_cast<int>(bytes.size()), &error, nullptr));
		if (probe == nullptr)
		{
			log::error("ogg header read failed (error {}): {}", error, std::string(source_label));
			return 0.0;
		}
		const stb_vorbis_info info = stb_vorbis_get_info(probe.get());
		if (info.sample_rate == 0)
		{
			return 0.0;
		}
		const unsigned int frames = stb_vorbis_stream_length_in_samples(probe.get());
		return static_cast<double>(frames) / static_cast<double>(info.sample_rate);
	}

	void vorbis_close::operator()(stb_vorbis* decoder) const
	{
		stb_vorbis_close(decoder);
	}

	bool ogg_stream::open(std::vector<std::uint8_t> bytes, std::string_view source_label)
	{
		m_decoder.reset();
		m_bytes = std::move(bytes);
		if (!fits_decoder(m_bytes))
		{
			log::error("sound data has invalid size ({} bytes): {}", m_bytes.size(), std::string(source_label));
			return false;
		}
		int error = 0;
		m_decoder.reset(stb_vorbis_open_memory(m_bytes.data(), static_cast<int>(m_bytes.size()), &error, nullptr));
		if (m_decoder == nullptr)
		{
			log::error("ogg stream open failed (error {}, not a valid Vorbis stream?): {}", error,
			           std::string(source_label));
			return false;
		}
		const stb_vorbis_info info = stb_vorbis_get_info(m_decoder.get());
		if (info.channels <= 0 || info.sample_rate == 0)
		{
			log::error("ogg stream has no playable format: {}", std::string(source_label));
			m_decoder.reset();
			return false;
		}
		m_channels = static_cast<std::uint32_t>(info.channels);
		m_sample_rate = info.sample_rate;
		m_length_frames = stb_vorbis_stream_length_in_samples(m_decoder.get());
		m_cursor_frames = 0;
		return true;
	}

	std::uint64_t ogg_stream::read(std::int16_t* out, std::uint64_t frame_count)
	{
		if (m_decoder == nullptr || frame_count == 0)
		{
			return 0;
		}
		const int channels = static_cast<int>(m_channels);
		std::uint64_t produced = 0;
		while (produced < frame_count)
		{
			// a skip decodes into scratch in blocks; a fill decodes straight into the caller's buffer
			const std::uint64_t wanted = out != nullptr ? frame_count - produced
			                                            : std::min(frame_count - produced, skip_block_frames);
			const std::uint64_t capped =
				std::min<std::uint64_t>(wanted, static_cast<std::uint64_t>(std::numeric_limits<int>::max() / channels));
			std::int16_t* target = out;
			if (out != nullptr)
			{
				target = out + produced * m_channels;
			}
			else
			{
				m_skip_scratch.resize(static_cast<std::size_t>(capped) * m_channels);
				target = m_skip_scratch.data();
			}
			const int got = stb_vorbis_get_samples_short_interleaved(m_decoder.get(), channels, target,
			                                                         static_cast<int>(capped) * channels);
			if (got <= 0)
			{
				break; // end of stream
			}
			produced += static_cast<std::uint64_t>(got);
		}
		m_cursor_frames += produced;
		return produced;
	}

	bool ogg_stream::seek(std::uint64_t frame)
	{
		if (m_decoder == nullptr || frame > std::numeric_limits<unsigned int>::max())
		{
			return false;
		}
		const int ok = frame == 0 ? stb_vorbis_seek_start(m_decoder.get())
		                          : stb_vorbis_seek(m_decoder.get(), static_cast<unsigned int>(frame));
		if (ok == 0)
		{
			return false;
		}
		m_cursor_frames = frame;
		return true;
	}

} // namespace hb::client::audio
