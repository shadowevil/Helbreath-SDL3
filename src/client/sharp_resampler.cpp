#include "sharp_resampler.h"

#include "frame_timing.h"       // gated internally by DEF_CLAUDE_TESTING
#include "pixel_art_upscaler.h"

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

	int sharp_resampler::source_index(int index, int source_size, edge_mode edge)
	{
		if (edge == edge_mode::wrap)
		{
			return ((index % source_size) + source_size) % source_size;
		}
		return std::clamp(index, 0, source_size - 1);
	}

	sharp_resampler::axis_taps sharp_resampler::build_sharp_bilinear_taps(int source_size, int dest_size,
	                                                                    edge_mode edge)
	{
		// sharp bilinear with the nearest prescale taken all the way to the output grid: an output pixel inside one
		// source pixel copies it, and the one pixel a source boundary crosses mixes the two by coverage, so every
		// edge is a single pixel of transition at any factor (a floor() prescale is plain linear below 2x)
		axis_taps taps;
		taps.spans.resize(static_cast<std::size_t>(dest_size));
		const double step = static_cast<double>(source_size) / static_cast<double>(dest_size); // source px per output
		for (int i = 0; i < dest_size; ++i)
		{
			const double left = static_cast<double>(i) * step;
			const int first_pixel = static_cast<int>(std::floor(left));
			// an enlargement's footprint is under one source pixel wide, so it crosses at most the next boundary
			const float next_share = static_cast<float>((left + step - static_cast<double>(first_pixel + 1)) / step);
			const std::size_t first = taps.indices.size();
			if (next_share < weight_floor)
			{
				taps.indices.push_back(source_index(first_pixel, source_size, edge));
				taps.weights.push_back(1.0f);
				taps.spans[static_cast<std::size_t>(i)] = tap_span{first, 1};
				continue;
			}
			taps.indices.push_back(source_index(first_pixel, source_size, edge));
			taps.weights.push_back(1.0f - next_share);
			taps.indices.push_back(source_index(first_pixel + 1, source_size, edge));
			taps.weights.push_back(next_share);
			taps.spans[static_cast<std::size_t>(i)] = tap_span{first, 2};
		}
		return taps;
	}

	sharp_resampler::axis_taps sharp_resampler::build_taps(int source_size, int dest_size, edge_mode edge,
	                                                       enlarge_filter enlarge)
	{
#ifdef DEF_CLAUDE_TESTING
		if (enlarge == enlarge_filter::nearest)
		{
			return build_nearest_taps(source_size, dest_size, edge);
		}
#endif
		axis_taps taps;
		taps.spans.resize(static_cast<std::size_t>(dest_size));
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
		bool sharp_seams = enlarge == enlarge_filter::sharp_unsharp;
#ifdef DEF_CLAUDE_TESTING
		sharp_seams = sharp_seams || enlarge == enlarge_filter::sharp_bilinear;
#endif
		if (!reduce && sharp_seams)
		{
			return build_sharp_bilinear_taps(source_size, dest_size, edge);
		}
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
				taps.indices.push_back(source_index(j, source_size, edge));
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
	                                                    edge_mode edge_y, enlarge_filter enlarge,
	                                                    const std::string& label)
	{
		const auto started = std::chrono::steady_clock::now();
		std::vector<std::uint8_t> out =
			resample_core(source, dest_width, dest_height, model, edge_x, edge_y, enlarge);

		const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now() - started);
		m_rebuilt_this_frame = true;
		++m_burst_rebuilds;
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::sharp_resamples);
#endif
		m_burst_input_pixels += static_cast<std::uint64_t>(source.width) * source.height;
		m_burst_output_bytes += out.size();
		m_burst_time += elapsed;
		if (elapsed > m_slowest_time)
		{
			m_slowest_time = elapsed;
			m_slowest_label = label;
		}
		return out;
	}

	std::vector<std::uint8_t> sharp_resampler::resample_core(const resample_source& source, int dest_width,
	                                                         int dest_height, alpha_model model, edge_mode edge_x,
	                                                         edge_mode edge_y, enlarge_filter enlarge)
	{
		resample_source from = source;
#ifdef DEF_CLAUDE_TESTING
		// a pre-upscaling candidate first enlarges by a whole factor, so the passes below only ever reduce
		const pixel_art_upscaler::image upscaled =
			pixel_art_upscaler::for_filter(source, dest_width, dest_height, enlarge);
		if (!upscaled.rgba.empty())
		{
			from = resample_source{upscaled.rgba.data(), upscaled.width, 0, 0, upscaled.width, upscaled.height};
		}
#endif
		std::vector<std::uint8_t> out = resample_pixels(from, dest_width, dest_height, model, edge_x, edge_y, enlarge);
		if (sharpens(source, dest_width, dest_height, model, enlarge))
		{
			unsharp_mask(out, dest_width, dest_height);
		}
		return out;
	}

	bool sharp_resampler::sharpens(const resample_source& source, int dest_width, int dest_height, alpha_model model,
	                               enlarge_filter enlarge)
	{
		const bool enlarged = dest_width > source.width || dest_height > source.height;
		return enlarge == enlarge_filter::sharp_unsharp && enlarged && model == alpha_model::straight;
	}

	std::vector<std::uint8_t> sharp_resampler::bake_pair(const resample_source& source, int dest_width,
	                                                     int dest_height, enlarge_filter enlarge)
	{
		const std::vector<std::uint8_t> plain = resample_core(source, dest_width, dest_height, alpha_model::straight,
		                                                      edge_mode::clamp, edge_mode::clamp, enlarge);
		// xBR to a whole factor, then the Lanczos reduction to the draw size (a reduction ignores `enlarge`), sharpened
		// as the plain half is, and kept only along the silhouette
		const pixel_art_upscaler::image upscaled = pixel_art_upscaler::xbr_for(source, dest_width, dest_height);
		std::vector<std::uint8_t> smooth = plain;
		if (!upscaled.rgba.empty())
		{
			smooth = resample_pixels(resample_source{upscaled.rgba.data(), upscaled.width, 0, 0, upscaled.width,
			                                         upscaled.height},
			                         dest_width, dest_height, alpha_model::straight, edge_mode::clamp, edge_mode::clamp,
			                         enlarge);
			if (sharpens(source, dest_width, dest_height, alpha_model::straight, enlarge))
			{
				unsharp_mask(smooth, dest_width, dest_height);
			}
			keep_edge_band(source, plain, smooth, dest_width, dest_height);
		}
		const std::size_t half_row = static_cast<std::size_t>(dest_width) * channels;
		std::vector<std::uint8_t> out(half_row * 2 * static_cast<std::size_t>(dest_height));
		for (int y = 0; y < dest_height; ++y)
		{
			const std::size_t from_row = static_cast<std::size_t>(y) * half_row;
			const auto out_row = out.begin() + static_cast<std::ptrdiff_t>(from_row * 2);
			std::copy_n(plain.begin() + static_cast<std::ptrdiff_t>(from_row), half_row, out_row);
			std::copy_n(smooth.begin() + static_cast<std::ptrdiff_t>(from_row), half_row,
			            out_row + static_cast<std::ptrdiff_t>(half_row));
		}
		return out;
	}

	void sharp_resampler::keep_edge_band(const resample_source& source, const std::vector<std::uint8_t>& plain,
	                                     std::vector<std::uint8_t>& smooth, int dest_width, int dest_height)
	{
		const int sw = source.width;
		const int sh = source.height;
		const float reach = edge_band_texels + edge_feather_texels;
		const int search = static_cast<int>(std::ceil(reach));
		// each source texel's side of the silhouette, then whether any texel within `search` is on the other side
		// (off the frame counts as outside): a pixel over a texel far from every edge is plain without a search
		std::vector<std::uint8_t> inside(static_cast<std::size_t>(sw) * sh, 0);
		for (int y = 0; y < sh; ++y)
		{
			const std::uint8_t* row =
				source.atlas + (static_cast<std::size_t>(source.y + y) * source.atlas_width + source.x) * channels;
			for (int x = 0; x < sw; ++x)
			{
				inside[static_cast<std::size_t>(y) * sw + x] = row[x * channels + 3] >= silhouette_alpha ? 1 : 0;
			}
		}
		const std::uint8_t* sides = inside.data();
		const auto side_at = [sides, sw, sh](int x, int y) -> std::uint8_t
		{
			return x < 0 || y < 0 || x >= sw || y >= sh ? 0 : sides[static_cast<std::size_t>(y) * sw + x];
		};
		std::vector<std::uint8_t> near_edge(static_cast<std::size_t>(sw) * sh, 0);
		for (int y = 0; y < sh; ++y)
		{
			for (int x = 0; x < sw; ++x)
			{
				const std::uint8_t side = side_at(x, y);
				bool found = false;
				for (int dy = -search; dy <= search && !found; ++dy)
				{
					for (int dx = -search; dx <= search && !found; ++dx)
					{
						found = side_at(x + dx, y + dy) != side;
					}
				}
				near_edge[static_cast<std::size_t>(y) * sw + x] = found ? 1 : 0;
			}
		}

		const float step_x = static_cast<float>(sw) / static_cast<float>(dest_width);
		const float step_y = static_cast<float>(sh) / static_cast<float>(dest_height);
		const std::uint8_t* plain_pixels = plain.data();
		std::uint8_t* smooth_pixels = smooth.data();
		const std::uint8_t* near = near_edge.data();
		for_row_chunks(dest_height, dest_width, [&](int first_row, int end_row)
		{
			for (int y = first_row; y < end_row; ++y)
			{
				const float v = (static_cast<float>(y) + pixel_centre) * step_y;
				const int ty = static_cast<int>(v) < sh ? static_cast<int>(v) : sh - 1;
				for (int x = 0; x < dest_width; ++x)
				{
					const std::size_t at = (static_cast<std::size_t>(y) * dest_width + x) * channels;
					const float u = (static_cast<float>(x) + pixel_centre) * step_x;
					const int tx = static_cast<int>(u) < sw ? static_cast<int>(u) : sw - 1;
					float nearest = reach;
					if (near[static_cast<std::size_t>(ty) * sw + tx] != 0)
					{
						// the distance from this pixel's centre, in source texels, to the nearest texel box across
						// the silhouette
						const std::uint8_t side = side_at(tx, ty);
						for (int ny = ty - search; ny <= ty + search; ++ny)
						{
							for (int nx = tx - search; nx <= tx + search; ++nx)
							{
								if (side_at(nx, ny) == side)
								{
									continue;
								}
								const float gap_x = u < nx ? nx - u : (u > nx + 1 ? u - (nx + 1) : 0.0f);
								const float gap_y = v < ny ? ny - v : (v > ny + 1 ? v - (ny + 1) : 0.0f);
								const float distance = std::sqrt(gap_x * gap_x + gap_y * gap_y);
								nearest = distance < nearest ? distance : nearest;
							}
						}
					}
					if (nearest >= reach)
					{
						std::copy_n(plain_pixels + at, channels, smooth_pixels + at);
						continue;
					}
					if (nearest <= edge_band_texels)
					{
						continue; // the xBR pixel, whole
					}
					// the feather: premultiplied, so a transparent side never darkens the other
					const float keep = 1.0f - (nearest - edge_band_texels) / edge_feather_texels;
					const std::uint8_t* p = plain_pixels + at;
					std::uint8_t* s = smooth_pixels + at;
					const float pa = p[3];
					const float sa = s[3];
					const float a = pa + (sa - pa) * keep;
					if (a < round_bias)
					{
						std::fill_n(s, channels, std::uint8_t{0});
						continue;
					}
					for (int c = 0; c < 3; ++c)
					{
						const float mixed = (p[c] * pa + (s[c] * sa - p[c] * pa) * keep) / a;
						s[c] = static_cast<std::uint8_t>((mixed > channel_full ? channel_full : mixed) + round_bias);
					}
					s[3] = static_cast<std::uint8_t>(a + round_bias);
				}
			}
		});
	}

	std::uint64_t sharp_resampler::request_pair(const resample_source& source, int dest_width, int dest_height,
	                                            enlarge_filter enlarge, std::string label)
	{
		auto job = std::make_unique<pair_job>();
		job->width = source.width;
		job->height = source.height;
		job->dest_width = dest_width;
		job->dest_height = dest_height;
		job->enlarge = enlarge;
		job->label = std::move(label);
		const std::size_t row_bytes = static_cast<std::size_t>(source.width) * channels;
		job->source.resize(row_bytes * static_cast<std::size_t>(source.height));
		for (int y = 0; y < source.height; ++y)
		{
			const std::uint8_t* row =
				source.atlas + (static_cast<std::size_t>(source.y + y) * source.atlas_width + source.x) * channels;
			std::copy_n(row, row_bytes, job->source.begin() + static_cast<std::ptrdiff_t>(row_bytes * y));
		}
		pair_job* const work = job.get();
		const std::uint64_t ticket = m_next_pair_ticket++;
		m_pair_jobs.emplace(ticket, std::move(job));
		m_pair_worker.submit([this, work]()
		{
			const auto started = std::chrono::steady_clock::now();
			const resample_source copy{work->source.data(), work->width, 0, 0, work->width, work->height};
			work->pixels = bake_pair(copy, work->dest_width, work->dest_height, work->enlarge);
			work->cost = std::chrono::duration_cast<std::chrono::nanoseconds>(
				std::chrono::steady_clock::now() - started);
			work->done.store(true, std::memory_order_release);
		});
		return ticket;
	}

	pair_status sharp_resampler::poll_pair(std::uint64_t ticket, std::vector<std::uint8_t>& pixels)
	{
		const auto found = m_pair_jobs.find(ticket);
		if (found == m_pair_jobs.end())
		{
			return pair_status::unknown;
		}
		pair_job& job = *found->second;
		if (!job.done.load(std::memory_order_acquire))
		{
			return pair_status::baking;
		}
		const double ms = std::chrono::duration<double, std::milli>(job.cost).count();
		if (ms >= costly_pair_ms)
		{
			log::info("UI anti-aliasing: {} baked at {}x{} in {:.1f} ms on the pair worker", job.label,
			          job.dest_width, job.dest_height, ms);
		}
		pixels = std::move(job.pixels);
		m_pair_jobs.erase(found);
		return pair_status::ready;
	}

	void sharp_resampler::drop_unclaimed_pairs()
	{
		for (auto it = m_pair_jobs.begin(); it != m_pair_jobs.end();)
		{
			pair_job& job = *it->second;
			if (!job.done.load(std::memory_order_acquire))
			{
				++it;
				continue;
			}
			if (job.done_seen_frame == 0)
			{
				job.done_seen_frame = m_frame;
			}
			if (m_frame - job.done_seen_frame >= pair_unclaimed_frames)
			{
				it = m_pair_jobs.erase(it);
				continue;
			}
			++it;
		}
	}

	std::vector<std::uint8_t> sharp_resampler::resample_pixels(const resample_source& source, int dest_width,
	                                                           int dest_height, alpha_model model, edge_mode edge_x,
	                                                           edge_mode edge_y, enlarge_filter enlarge)
	{
		const int sw = source.width;
		const int sh = source.height;
		std::vector<std::uint8_t> out(static_cast<std::size_t>(dest_width) * dest_height * channels, 0);
		if (sw <= 0 || sh <= 0 || dest_width <= 0 || dest_height <= 0 || source.atlas == nullptr)
		{
			return out;
		}

		// the frame in premultiplied float, so a transparent neighbour never bleeds its colour into an edge, then the
		// horizontal pass (sw x sh -> dest_width x sh); both are per source row, so the rows split across the workers
		const axis_taps tx = build_taps(sw, dest_width, edge_x, enlarge);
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
		const axis_taps ty = build_taps(sh, dest_height, edge_y, enlarge);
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
		return out;
	}

	std::vector<float> sharp_resampler::gaussian_kernel()
	{
		const int reach = static_cast<int>(std::ceil(unsharp_sigma * unsharp_reach_sigmas));
		std::vector<float> kernel(static_cast<std::size_t>(reach) * 2 + 1);
		const float two_sigma_squared = 2.0f * unsharp_sigma * unsharp_sigma;
		float sum = 0.0f;
		for (int i = -reach; i <= reach; ++i)
		{
			const float w = std::exp(-static_cast<float>(i * i) / two_sigma_squared);
			kernel[static_cast<std::size_t>(i + reach)] = w;
			sum += w;
		}
		for (float& w : kernel)
		{
			w /= sum;
		}
		return kernel;
	}

	void sharp_resampler::unsharp_mask(std::vector<std::uint8_t>& rgba, int width, int height)
	{
		if (width <= 0 || height <= 0)
		{
			return;
		}
		// every channel of the STRAIGHT pixels, alpha included, edges clamped: the mockup the user chose was made so
		static const std::vector<float> kernel = gaussian_kernel();
		const int reach = static_cast<int>(kernel.size() / 2);
		const std::size_t row_stride = static_cast<std::size_t>(width) * channels;
		std::vector<float> across(rgba.size());
		std::vector<float> blurred(rgba.size());
		// raw pointers and plain compares in the per-pixel loops: a Debug build checks every subscript and call
		const float* taps = kernel.data();
		const std::uint8_t* pixels = rgba.data();
		float* across_pixels = across.data();
		float* blurred_pixels = blurred.data();
		for_row_chunks(height, width, [&](int first_row, int end_row)
		{
			for (int y = first_row; y < end_row; ++y)
			{
				const std::uint8_t* row = pixels + static_cast<std::size_t>(y) * row_stride;
				float* dst = across_pixels + static_cast<std::size_t>(y) * row_stride;
				for (int x = 0; x < width; ++x, dst += channels)
				{
					float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
					for (int k = -reach; k <= reach; ++k)
					{
						const int sx = x + k < 0 ? 0 : (x + k >= width ? width - 1 : x + k);
						const std::uint8_t* p = row + static_cast<std::size_t>(sx) * channels;
						const float w = taps[k + reach];
						r += p[0] * w;
						g += p[1] * w;
						b += p[2] * w;
						a += p[3] * w;
					}
					dst[0] = r;
					dst[1] = g;
					dst[2] = b;
					dst[3] = a;
				}
			}
		});
		// the vertical pass reads every row of the horizontal one, so it starts once that has finished
		for_row_chunks(height, width, [&](int first_row, int end_row)
		{
			for (int y = first_row; y < end_row; ++y)
			{
				float* dst = blurred_pixels + static_cast<std::size_t>(y) * row_stride;
				for (std::size_t i = 0; i < row_stride; ++i)
				{
					float sum = 0.0f;
					for (int k = -reach; k <= reach; ++k)
					{
						const int sy = y + k < 0 ? 0 : (y + k >= height ? height - 1 : y + k);
						sum += across_pixels[static_cast<std::size_t>(sy) * row_stride + i] * taps[k + reach];
					}
					dst[i] = sum;
				}
			}
		});
		std::uint8_t* out = rgba.data();
		const std::size_t count = rgba.size();
		for (std::size_t i = 0; i < count; ++i)
		{
			// the blur rounded to a whole level first, as the mockup's 8-bit blur was
			const float level = static_cast<float>(out[i]);
			const float diff = level - std::floor(blurred_pixels[i] + round_bias);
			if ((diff < 0.0f ? -diff : diff) < unsharp_threshold)
			{
				continue;
			}
			const float sharpened = level + diff * unsharp_amount;
			out[i] = static_cast<std::uint8_t>(
				(sharpened < 0.0f ? 0.0f : (sharpened > channel_full ? channel_full : sharpened)) + round_bias);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	sharp_resampler::axis_taps sharp_resampler::build_nearest_taps(int source_size, int dest_size, edge_mode edge)
	{
		axis_taps taps;
		taps.spans.resize(static_cast<std::size_t>(dest_size));
		const double step = static_cast<double>(source_size) / static_cast<double>(dest_size);
		for (int i = 0; i < dest_size; ++i)
		{
			const int under = static_cast<int>(std::floor((static_cast<double>(i) + pixel_centre) * step));
			taps.spans[static_cast<std::size_t>(i)] = tap_span{taps.indices.size(), 1};
			taps.indices.push_back(source_index(under, source_size, edge));
			taps.weights.push_back(1.0f);
		}
		return taps;
	}
#endif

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
		++m_frame;
		drop_unclaimed_pairs();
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
