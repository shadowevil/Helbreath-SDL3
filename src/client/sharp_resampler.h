#pragma once

#include "worker_pool.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace hb::client
{

	// How a frame's colour relates to its alpha: straight art, or the PREMULTIPLIED screen overlays.
	enum class alpha_model : std::uint8_t
	{
		straight,
		premultiplied,
	};

	// What a filter tap past the frame's edge reads: the edge pixel, or the far side (a tile that repeats).
	enum class edge_mode : std::uint8_t
	{
		clamp,
		wrap,
	};

	// A frame-local region of a tightly packed RGBA8 atlas (non-owning).
	struct resample_source
	{
		const std::uint8_t* atlas = nullptr;
		int atlas_width = 0; // the row stride, in pixels
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;
	};

	// The UI art's quality rule (HB-0295): a frame drawn at a size other than its own is resampled ONCE on the
	// CPU to that exact pixel size - Lanczos-3 to reduce, nearest for a whole-number enlargement, Catmull-Rom for
	// any other enlargement - so the GPU only ever blits it 1:1. Separable, in premultiplied space. Every rebuild
	// is costed (coding_standards/ui-kit.md sect. 14) and logged once per burst at info. A large frame's rows are
	// split across a worker pool (HB-0349): the same bytes, a fraction of the wall time on the frame that asked.
	class sharp_resampler
	{
	public:
		// `label` names the sheet and frame in the cost report.
		[[nodiscard]] std::vector<std::uint8_t> resample(const resample_source& source, int dest_width,
		                                                 int dest_height, alpha_model model, edge_mode edge_x,
		                                                 edge_mode edge_y, const std::string& label);

		// Once per rendered frame: logs the cost line when a burst of rebuilds has just ended.
		void end_frame();

	private:
		// One output sample: `count` taps starting at `first` into the shared index/weight arrays.
		struct tap_span
		{
			std::size_t first = 0;
			std::size_t count = 0;
		};

		// The per-output taps of one axis, normalised to sum 1.
		struct axis_taps
		{
			std::vector<tap_span> spans;
			std::vector<int> indices;
			std::vector<float> weights;
		};

		[[nodiscard]] static axis_taps build_taps(int source_size, int dest_size, edge_mode edge);
		[[nodiscard]] static float lanczos3(float x);
		[[nodiscard]] static float catmull_rom(float x);
		// Runs body(first_row, end_row) over [0, rows) in chunks on the workers and this thread; returns when every
		// chunk has. `row_pixels` sizes the work, so a small frame is not split at all.
		void for_row_chunks(int rows, int row_pixels, const std::function<void(int, int)>& body);

		static constexpr float lanczos_lobes = 3.0f;       // Lanczos-3: three lobes each side
		static constexpr float catmull_rom_support = 2.0f; // the cubic's reach each side
		static constexpr float pixel_centre = 0.5f;        // a pixel's sample sits at its centre
		static constexpr float channel_full = 255.0f;
		static constexpr float round_bias = 0.5f; // added before truncation: rounds a non-negative channel to nearest
		static constexpr float weight_floor = 1.0e-6f; // taps below this carry nothing and are dropped
		static constexpr int channels = 4;             // RGBA
		static constexpr double bytes_per_megabyte = 1024.0 * 1024.0;
		static constexpr double pixels_per_megapixel = 1.0e6;
		// A burst reports its cost only past these (user, 2026-10-07: "report only when costly"). Routine bursts
		// top out near 57 ms / 12 MB (a full-window backdrop at 1440p); past this it is a hitch of several frames.
		static constexpr double costly_burst_ms = 100.0;
		static constexpr double costly_burst_output_megabytes = 32.0;
		// below 128 x 128 pixels of a pass, the hand-off to the workers costs more than the split saves
		static constexpr std::int64_t parallel_min_pixels = 128 * 128;
		// no chunk thinner than this many rows: each one is a queued job
		static constexpr int min_rows_per_chunk = 16;

		// the burst being accumulated (a run of consecutive frames that rebuilt something)
		std::size_t m_burst_frames = 0;
		std::size_t m_burst_rebuilds = 0;
		std::uint64_t m_burst_input_pixels = 0;
		std::uint64_t m_burst_output_bytes = 0;
		std::chrono::nanoseconds m_burst_time{0};
		std::chrono::nanoseconds m_slowest_time{0};
		std::string m_slowest_label;
		bool m_rebuilt_this_frame = false;

		// the row workers, last so they are joined before anything they could touch goes away
		std::size_t m_worker_count = worker_pool::default_worker_count();
		worker_pool m_workers{m_worker_count};
	};

} // namespace hb::client
