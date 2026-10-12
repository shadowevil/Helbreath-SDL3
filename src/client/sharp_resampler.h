#pragma once

#include "worker_pool.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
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

	// How a frame is ENLARGED by a factor that is not a whole number (whole factors are nearest, except where the
	// filter says otherwise). Painted high-resolution UI art takes the smooth cubic; the 1x item icons take sharp
	// bilinear (one blended output pixel per source boundary) and then an unsharp mask (HB-0396).
	enum class enlarge_filter : std::uint8_t
	{
		catmull_rom,
		sharp_unsharp,
#ifdef DEF_CLAUDE_TESTING
		// the item-upscaler candidates the Debug tab switches between (HB-0396): promoting one moves it, and the code
		// behind it, above this gate
		nearest,        // nearest for every size, reductions too: the GPU look before HB-0396
		sharp_bilinear, // sharp_unsharp without the unsharp mask
		scale_nx,       // the EPX family (Scale2x / Scale3x) to a whole factor, then a Lanczos reduction
		xbr,            // xBR to a whole factor, then a Lanczos reduction
#endif
	};

#ifdef DEF_CLAUDE_TESTING
	// the Debug tab's item-upscaler choices, in its segmented control's order (settings_catalog's option list)
	inline constexpr std::array<enlarge_filter, 5> item_upscaler_choices{
		enlarge_filter::nearest, enlarge_filter::sharp_bilinear, enlarge_filter::sharp_unsharp,
		enlarge_filter::scale_nx, enlarge_filter::xbr};
#endif

	// Where an anti-aliasing pair bake stands (sharp_resampler::poll_pair).
	enum class pair_status : std::uint8_t
	{
		baking,  // still on the pair worker
		ready,   // finished: the pixels were handed over
		unknown, // no such ticket (never issued, already taken, or dropped unclaimed)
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
	// CPU to that exact pixel size - Lanczos-3 to reduce, nearest for a whole-number enlargement, the sprite's
	// enlarge_filter for any other enlargement - so the GPU only ever blits it 1:1. Separable, in premultiplied
	// space. Every rebuild is costed (coding_standards/ui-kit.md sect. 14) and logged once per costly burst at info.
	// A large frame's rows are split across a worker pool (HB-0349): the same bytes, a fraction of the wall time.
	class sharp_resampler
	{
	public:
		// `label` names the sheet and frame in the cost report.
		[[nodiscard]] std::vector<std::uint8_t> resample(const resample_source& source, int dest_width,
		                                                 int dest_height, alpha_model model, edge_mode edge_x,
		                                                 edge_mode edge_y, enlarge_filter enlarge,
		                                                 const std::string& label);

		// UI anti-aliasing's pair (HB-0396): a straight-alpha `source` resampled to dest_width x dest_height twice -
		// as resample() would (left half), and enlarged by xBR then sharpened the same way (right half) - into one
		// 2 * dest_width wide image. The right half differs from the left only in the band along the frame's
		// silhouette (keep_edge_band): the art's interior is the left half byte for byte. It bakes on the pair
		// worker from a copy of the region, so the caller never waits; poll_pair hands it over.
		[[nodiscard]] std::uint64_t request_pair(const resample_source& source, int dest_width, int dest_height,
		                                         enlarge_filter enlarge, std::string label);
		// The pair for `ticket`: `ready` moves its pixels into `pixels` once and forgets the ticket.
		[[nodiscard]] pair_status poll_pair(std::uint64_t ticket, std::vector<std::uint8_t>& pixels);

		// The pair's halves side by side, synchronously: the work request_pair runs on the pair worker.
		[[nodiscard]] std::vector<std::uint8_t> bake_pair(const resample_source& source, int dest_width,
		                                                  int dest_height, enlarge_filter enlarge);

		// Once per rendered frame: logs the cost line when a burst of rebuilds has just ended.
		void end_frame();

	private:
		// resample's work without the cost accounting, the sharpening included (thread-safe: the pair worker runs it)
		[[nodiscard]] std::vector<std::uint8_t> resample_core(const resample_source& source, int dest_width,
		                                                      int dest_height, alpha_model model, edge_mode edge_x,
		                                                      edge_mode edge_y, enlarge_filter enlarge);
		// Drops finished pairs nobody claimed (their sprite went away) once they have waited pair_unclaimed_frames.
		void drop_unclaimed_pairs();

		// One pair bake: its own copy of the region, then the result, written by the pair worker before `done`.
		struct pair_job
		{
			std::vector<std::uint8_t> source;
			int width = 0;
			int height = 0;
			int dest_width = 0;
			int dest_height = 0;
			enlarge_filter enlarge = enlarge_filter::catmull_rom;
			std::string label;
			std::vector<std::uint8_t> pixels;
			std::chrono::nanoseconds cost{0};
			std::atomic<bool> done{false};
			std::uint64_t done_seen_frame = 0; // render thread only: the frame it was first seen finished
		};

		// resample's work, without the cost accounting: the separable passes, source to destination
		[[nodiscard]] std::vector<std::uint8_t> resample_pixels(const resample_source& source, int dest_width,
		                                                        int dest_height, alpha_model model, edge_mode edge_x,
		                                                        edge_mode edge_y, enlarge_filter enlarge);
		// Sharpens straight RGBA8 in place: a Gaussian blur of every channel, then each channel pushed away from its
		// blur by unsharp_amount wherever the two differ by at least unsharp_threshold levels.
		void unsharp_mask(std::vector<std::uint8_t>& rgba, int width, int height);
		// Whether resample() sharpens this draw: an enlarged straight-alpha frame under sharp_unsharp.
		[[nodiscard]] static bool sharpens(const resample_source& source, int dest_width, int dest_height,
		                                   alpha_model model, enlarge_filter enlarge);
		// Keeps `smooth` only in the band along the silhouette of straight-alpha `source` - within edge_band_texels
		// of a source texel on the other side of the alpha edge (the frame's border counts as outside), fading out
		// over edge_feather_texels - and makes it `plain` byte for byte everywhere else. Colour edges inside the art
		// are not silhouette, so its interior never changes.
		void keep_edge_band(const resample_source& source, const std::vector<std::uint8_t>& plain,
		                    std::vector<std::uint8_t>& smooth, int dest_width, int dest_height);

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

		// The source pixel a tap at `index` reads: the edge pixel past either end, or the far side of a repeating tile.
		[[nodiscard]] static int source_index(int index, int source_size, edge_mode edge);
		[[nodiscard]] static axis_taps build_taps(int source_size, int dest_size, edge_mode edge,
		                                          enlarge_filter enlarge);
		// The sharp-bilinear enlargement of one axis: nearest everywhere except the output pixel a source boundary
		// crosses, which mixes its two neighbours by how much of it each covers.
		[[nodiscard]] static axis_taps build_sharp_bilinear_taps(int source_size, int dest_size, edge_mode edge);
		// The unsharp mask's blur: a normalised Gaussian of unsharp_sigma, out to unsharp_reach_sigmas each side.
		[[nodiscard]] static std::vector<float> gaussian_kernel();
#ifdef DEF_CLAUDE_TESTING
		// Nearest for any size: each output pixel copies the source pixel under its centre.
		[[nodiscard]] static axis_taps build_nearest_taps(int source_size, int dest_size, edge_mode edge);
#endif
		[[nodiscard]] static float lanczos3(float x);
		[[nodiscard]] static float catmull_rom(float x);
		// Runs body(first_row, end_row) over [0, rows) in chunks on the workers and this thread; returns when every
		// chunk has. `row_pixels` sizes the work, so a small frame is not split at all.
		void for_row_chunks(int rows, int row_pixels, const std::function<void(int, int)>& body);

		static constexpr float lanczos_lobes = 3.0f;       // Lanczos-3: three lobes each side
		static constexpr float catmull_rom_support = 2.0f; // the cubic's reach each side
		static constexpr float pixel_centre = 0.5f;        // a pixel's sample sits at its centre
		// The edge band (HB-0396): a source texel at or above this alpha is inside the silhouette.
		static constexpr std::uint8_t silhouette_alpha = 128;
		// xBR in full within one source texel of the silhouette edge - the reach of an enlarged staircase step,
		// either side - then fading to the sharp resample over half a texel more.
		static constexpr float edge_band_texels = 1.0f;
		static constexpr float edge_feather_texels = 0.5f;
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
		// A pair bake reports its cost only past this: a whole icon taking longer is slow enough to look at, even off
		// the render thread, since the icon shows unsmoothed until it lands.
		static constexpr double costly_pair_ms = 250.0;
		// a finished pair unclaimed this many frames belongs to a sprite that is gone
		static constexpr std::uint64_t pair_unclaimed_frames = 600;
		// one pair worker: the bakes queue behind each other, so at most one bake's row chunks share the row workers
		static constexpr std::size_t pair_worker_count = 1;
		// The item icons' unsharp mask, the user's pick from the HB-0396 mockup (Pillow UnsharpMask(2, 80, 2)): a blur
		// of standard deviation 2 px, the difference added back at 80%, and differences under 2 levels left alone.
		static constexpr float unsharp_sigma = 2.0f;
		static constexpr float unsharp_amount = 0.8f;
		static constexpr float unsharp_threshold = 2.0f;
		static constexpr float unsharp_reach_sigmas = 3.0f; // the Gaussian is cut where it has fallen to ~1%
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

		// the pair bakes in flight or unclaimed, by ticket (render thread only; a job touches only its own entry)
		std::unordered_map<std::uint64_t, std::unique_ptr<pair_job>> m_pair_jobs;
		std::uint64_t m_next_pair_ticket = 1;
		std::uint64_t m_frame = 0;

		// the row workers, then the pair worker: it is joined first, while the row workers its bake uses still run,
		// and both before anything they could touch goes away
		std::size_t m_worker_count = worker_pool::default_worker_count();
		worker_pool m_workers{m_worker_count};
		worker_pool m_pair_worker{pair_worker_count};
	};

} // namespace hb::client
