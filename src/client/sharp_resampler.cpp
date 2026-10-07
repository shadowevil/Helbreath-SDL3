#include "sharp_resampler.h"

#include "frame_timing.h" // gated internally by DEF_CLAUDE_TESTING

#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <latch>
#include <numbers>

namespace hb::client
{
	float sharp_resampler::lanczos3(float x)
	{
		const float ax = std::fabs(x);
		if (ax < weight_floor)
		{
			return 1.0f;
		}
		if (ax >= lanczos_lobes)
		{
			return 0.0f;
		}
		const float px = std::numbers::pi_v<float> * ax;
		return lanczos_lobes * std::sin(px) * std::sin(px / lanczos_lobes) / (px * px);
	}

	float sharp_resampler::catmull_rom(float x)
	{
		// the cubic convolution kernel at a = -0.5: interpolating (passes every source pixel) and sharp
		constexpr float a = -0.5f;
		const float ax = std::fabs(x);
		if (ax < 1.0f)
		{
			return ((a + 2.0f) * ax - (a + 3.0f)) * ax * ax + 1.0f;
		}
		if (ax < catmull_rom_support)
		{
			return ((a * ax - 5.0f * a) * ax + 8.0f * a) * ax - 4.0f * a;
		}
		return 0.0f;
	}

	sharp_resampler::axis_taps sharp_resampler::build_taps(int source_size, int dest_size, edge_mode edge)
	{
		axis_taps taps;
		taps.spans.resize(static_cast<std::size_t>(dest_size));
		const auto source_index = [source_size, edge](int i)
		{
			if (edge == edge_mode::wrap)
			{
				return ((i % source_size) + source_size) % source_size;
			}
			return std::clamp(i, 0, source_size - 1);
		};
		// the same size, or a whole-number enlargement: each output pixel IS one source pixel
		if (dest_size == source_size || (dest_size > source_size && dest_size % source_size == 0))
		{
			const int factor = dest_size / source_size;
			for (int i = 0; i < dest_size; ++i)
			{
				taps.spans[static_cast<std::size_t>(i)] = tap_span{taps.indices.size(), 1};
				taps.indices.push_back(i / factor);
				taps.weights.push_back(1.0f);
			}
			return taps;
		}
		const bool reduce = dest_size < source_size;
		const float scale = static_cast<float>(source_size) / static_cast<float>(dest_size);
		// a reduction widens the kernel to the source footprint of one output pixel; an enlargement does not
		const float filter_scale = reduce ? scale : 1.0f;
		const float support = (reduce ? lanczos_lobes : catmull_rom_support) * filter_scale;
		for (int i = 0; i < dest_size; ++i)
		{
			const float centre = (static_cast<float>(i) + pixel_centre) * scale - pixel_centre;
			const int lo = static_cast<int>(std::floor(centre - support));
			const int hi = static_cast<int>(std::ceil(centre + support));
			const std::size_t first = taps.indices.size();
			float sum = 0.0f;
			for (int j = lo; j <= hi; ++j)
			{
				const float x = (static_cast<float>(j) - centre) / filter_scale;
				const float w = reduce ? lanczos3(x) : catmull_rom(x);
				if (std::fabs(w) < weight_floor)
				{
					continue;
				}
				taps.indices.push_back(source_index(j));
				taps.weights.push_back(w);
				sum += w;
			}
			const std::size_t count = taps.indices.size() - first;
			if (sum != 0.0f)
			{
				for (std::size_t k = first; k < first + count; ++k)
				{
					taps.weights[k] /= sum;
				}
			}
			taps.spans[static_cast<std::size_t>(i)] = tap_span{first, count};
		}
		return taps;
	}

	std::vector<std::uint8_t> sharp_resampler::resample(const resample_source& source, int dest_width,
	                                                    int dest_height, alpha_model model, edge_mode edge_x,
	                                                    edge_mode edge_y, const std::string& label)
	{
		const auto started = std::chrono::steady_clock::now();
		const int sw = source.width;
		const int sh = source.height;
		std::vector<std::uint8_t> out(static_cast<std::size_t>(dest_width) * dest_height * channels, 0);
		if (sw <= 0 || sh <= 0 || dest_width <= 0 || dest_height <= 0 || source.atlas == nullptr)
		{
			return out;
		}

		// the frame in premultiplied float, so a transparent neighbour never bleeds its colour into an edge, then the
		// horizontal pass (sw x sh -> dest_width x sh); both are per source row, so the rows split across the workers
		const axis_taps tx = build_taps(sw, dest_width, edge_x);
		std::vector<float> premul(static_cast<std::size_t>(sw) * sh * channels);
		std::vector<float> wide(static_cast<std::size_t>(dest_width) * sh * channels);
		// raw pointers in the per-pixel loops: a Debug build checks every vector subscript
		const tap_span* x_spans = tx.spans.data();
		const int* x_indices = tx.indices.data();
		const float* x_weights = tx.weights.data();
		for_row_chunks(sh, dest_width, [&](int first_row, int end_row)
		{
			for (int y = first_row; y < end_row; ++y)
			{
				const std::uint8_t* row =
					source.atlas + (static_cast<std::size_t>(source.y + y) * source.atlas_width + source.x) * channels;
				float* const src_row = premul.data() + static_cast<std::size_t>(y) * sw * channels;
				float* converted = src_row;
				for (int x = 0; x < sw; ++x, row += channels, converted += channels)
				{
					const float a = row[3];
					const float m = model == alpha_model::straight ? a / channel_full : 1.0f;
					converted[0] = row[0] * m;
					converted[1] = row[1] * m;
					converted[2] = row[2] * m;
					converted[3] = a;
				}
				float* dst = wide.data() + static_cast<std::size_t>(y) * dest_width * channels;
				for (int x = 0; x < dest_width; ++x, dst += channels)
				{
					const tap_span span = x_spans[x];
					const int* idx = x_indices + span.first;
					const float* w = x_weights + span.first;
					float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
					for (std::size_t k = 0; k < span.count; ++k)
					{
						const float* p = src_row + static_cast<std::size_t>(idx[k]) * channels;
						r += p[0] * w[k];
						g += p[1] * w[k];
						b += p[2] * w[k];
						a += p[3] * w[k];
					}
					dst[0] = r;
					dst[1] = g;
					dst[2] = b;
					dst[3] = a;
				}
			}
		});

		// vertical pass: dest_width x sh -> dest_width x dest_height, back to 8-bit in the frame's own model. It
		// reads every wide row, so it starts only once the pass above has finished; then it splits by output row.
		const axis_taps ty = build_taps(sh, dest_height, edge_y);
		const std::size_t row_stride = static_cast<std::size_t>(dest_width) * channels;
		const tap_span* y_spans = ty.spans.data();
		const int* y_indices = ty.indices.data();
		const float* y_weights = ty.weights.data();
		for_row_chunks(dest_height, dest_width, [&](int first_row, int end_row)
		{
			for (int y = first_row; y < end_row; ++y)
			{
				const tap_span span = y_spans[y];
				const int* idx = y_indices + span.first;
				const float* w = y_weights + span.first;
				std::uint8_t* dst = out.data() + static_cast<std::size_t>(y) * row_stride;
				const float* wide_pixels = wide.data();
				for (int x = 0; x < dest_width; ++x, dst += channels)
				{
					float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
					const std::size_t column = static_cast<std::size_t>(x) * channels;
					for (std::size_t k = 0; k < span.count; ++k)
					{
						const float* p = wide_pixels + static_cast<std::size_t>(idx[k]) * row_stride + column;
						r += p[0] * w[k];
						g += p[1] * w[k];
						b += p[2] * w[k];
						a += p[3] * w[k];
					}
					// the kernels' negative lobes can overshoot: alpha into range, colour never above its alpha. Plain
					// compares, not std::clamp / std::lround: this runs per output pixel and a Debug build calls each
					// one
					a = a < 0.0f ? 0.0f : (a > channel_full ? channel_full : a);
					r = r < 0.0f ? 0.0f : (r > a ? a : r);
					g = g < 0.0f ? 0.0f : (g > a ? a : g);
					b = b < 0.0f ? 0.0f : (b > a ? a : b);
					if (model == alpha_model::straight)
					{
						if (a < round_bias)
						{
							continue; // rounds to fully transparent: the buffer is already zero
						}
						const float unmul = channel_full / a;
						r *= unmul;
						g *= unmul;
						b *= unmul;
					}
					dst[0] = static_cast<std::uint8_t>((r > channel_full ? channel_full : r) + round_bias);
					dst[1] = static_cast<std::uint8_t>((g > channel_full ? channel_full : g) + round_bias);
					dst[2] = static_cast<std::uint8_t>((b > channel_full ? channel_full : b) + round_bias);
					dst[3] = static_cast<std::uint8_t>(a + round_bias);
				}
			}
		});

		const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now() - started);
		m_rebuilt_this_frame = true;
		++m_burst_rebuilds;
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::sharp_resamples);
#endif
		m_burst_input_pixels += static_cast<std::uint64_t>(sw) * sh;
		m_burst_output_bytes += out.size();
		m_burst_time += elapsed;
		if (elapsed > m_slowest_time)
		{
			m_slowest_time = elapsed;
			m_slowest_label = label;
		}
		return out;
	}

	void sharp_resampler::for_row_chunks(int rows, int row_pixels, const std::function<void(int, int)>& body)
	{
		// one chunk per worker plus this thread, none thinner than min_rows_per_chunk; a small frame stays on this
		// thread, where the hand-off would cost more than it saves
		const int by_rows = std::max(1, rows / min_rows_per_chunk);
		const int chunks = std::min(by_rows, static_cast<int>(m_worker_count) + 1);
		if (chunks <= 1 || static_cast<std::int64_t>(rows) * row_pixels < parallel_min_pixels)
		{
			body(0, rows);
			return;
		}
		const auto chunk_start = [rows, chunks](int chunk)
		{
			return static_cast<int>(static_cast<std::int64_t>(rows) * chunk / chunks);
		};
		// every job references this frame's locals, so this call waits for all of them before returning
		std::latch finished(chunks - 1);
		for (int chunk = 1; chunk < chunks; ++chunk)
		{
			m_workers.submit([&body, &finished, first = chunk_start(chunk), end = chunk_start(chunk + 1)]()
			{
				body(first, end);
				finished.count_down();
			});
		}
		body(0, chunk_start(1));
		finished.wait();
	}

	void sharp_resampler::end_frame()
	{
		if (m_rebuilt_this_frame)
		{
			m_rebuilt_this_frame = false;
			++m_burst_frames;
			return;
		}
		if (m_burst_rebuilds == 0)
		{
			return;
		}
		const double ms = std::chrono::duration<double, std::milli>(m_burst_time).count();
		const double output_megabytes = static_cast<double>(m_burst_output_bytes) / bytes_per_megabyte;
		if (ms >= costly_burst_ms || output_megabytes >= costly_burst_output_megabytes)
		{
			const double slowest_ms = std::chrono::duration<double, std::milli>(m_slowest_time).count();
			log::info("sharp resample: {} frame(s) rebuilt over {} render frame(s), {:.3f} Mpx in, {:.2f} MB out, "
			          "{:.1f} ms (slowest {} {:.2f} ms)",
			          m_burst_rebuilds, m_burst_frames,
			          static_cast<double>(m_burst_input_pixels) / pixels_per_megapixel, output_megabytes, ms,
			          m_slowest_label, slowest_ms);
		}
		m_burst_frames = 0;
		m_burst_rebuilds = 0;
		m_burst_input_pixels = 0;
		m_burst_output_bytes = 0;
		m_burst_time = std::chrono::nanoseconds{0};
		m_slowest_time = std::chrono::nanoseconds{0};
		m_slowest_label.clear();
	}

} // namespace hb::client
