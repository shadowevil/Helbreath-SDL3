#pragma once

#include "grass_bake.h" // intrusion_depth_px, the front-row band (HB-0808)
#include "grass_gpu.h"
#include "shared/util/claude_testing.h" // the stats members: one layout in every translation unit

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <unordered_map>
#include <vector>

struct SDL_GPUDevice;
struct SDL_GPUBuffer;
struct SDL_GPUTexture;
struct SDL_GPUTransferBuffer;
struct SDL_GPUComputePipeline;
struct SDL_GPUCommandBuffer;
struct SDL_GPUFence;

namespace hb::client
{
	struct compute_shader;

	// The grass blades' compute half (HB-0745), on the SDL renderer's own GPU device: the baked blades held in one
	// pool buffer by chunk, this frame's runs and presses, and the passes (grass_compute.hlsl) that lay the blades out
	// into textures the renderer's fragment states sample. Each frame's work goes in its own command buffer, submitted
	// before the renderer's, so the draws that read the textures always follow it on the queue.
	class sdl_grass
	{
	public:
		// Where this frame's blades are laid out: Standard at the world layer's size (scale 1), High in output px, the
		// layer's px p showing target px p / scale + shift, per axis (a stretched world is scaled more across).
		struct layout
		{
			grass_quality quality = grass_quality::standard;
			int width = 0;
			int height = 0;
			float scale_x = 1.0f;
			float scale_y = 1.0f;
			float shift_x = 0.0f;
			float shift_y = 0.0f;
			int target_width = 0; // the world layer
			int target_height = 0;
		};

#ifdef DEF_CLAUDE_TESTING
		struct stats
		{
			std::size_t resident_chunks = 0;
			std::size_t pool_blades = 0;
			std::size_t pool_used = 0;
			std::size_t upload_bytes = 0;
		};
#endif

		explicit sdl_grass(SDL_GPUDevice* device);
		~sdl_grass();
		sdl_grass(const sdl_grass&) = delete;
		sdl_grass& operator=(const sdl_grass&) = delete;

		// The pipelines, built on first use; false (latched) when the device cannot run them.
		[[nodiscard]] bool ready();

		// Whether the pool holds the chunk; a held one is marked in use by the coming run, so no upload before it
		// evicts it.
		[[nodiscard]] bool hold(int chunk);
		void upload(int chunk, std::span<const grass_gpu_blade> blades);
		// The renderer's frame ended (present): holds and uploads from here on belong to the next.
		void next_frame() { ++m_frame; }
		// Every chunk dropped (a map change): the pool is let go whole and made fresh, never rewritten under a run.
		void forget();
		// Every GPU buffer and texture let go (grass turned off); the pipelines stay, and the next run makes them again.
		void release();

		// Records the frame's uploads, clears and passes and submits them. False = nothing laid out (the textures are
		// left as they were and must not be drawn).
		[[nodiscard]] bool run(const grass_pass& pass, const layout& where);

		// HB-0884: the stamp of the last pass whose press jobs were recorded over an intact press map (0 = none, or the
		// map was lost); the field remakes every page when it is not the stamp it last sent.
		[[nodiscard]] std::uint64_t press_stamp() const { return m_press_stamp; }

		// The laid-out blades: the front layer and (High) the one under it; Standard's back is a 1x1 stand-in.
		[[nodiscard]] SDL_GPUTexture* front() const { return m_out_front; }
		[[nodiscard]] SDL_GPUTexture* back() const { return m_out_back; }

#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] const stats& last_stats() const { return m_stats; }
		// HB-0884's press map overlay: the next run copies the whole map back (one at a time, never waited on), and
		// press_readback hands out the newest copy that has arrived, page after page of tile px float4s
		void want_press_readback() { m_press_read_wanted = true; }
		[[nodiscard]] std::span<const float> press_readback(std::uint64_t& serial);
#endif

	private:
		static constexpr std::uint32_t threads_per_group = 64;   // grass_compute.hlsl `threads`
		static constexpr std::uint32_t max_groups = 65535;        // one dispatch dimension
		static constexpr std::uint32_t one_row = 1;               // a dispatch one group high (the per-blade passes)
		static constexpr std::uint32_t high_claim_lanes = 8;      // grass_compute.hlsl claim_lanes (HB-0818)
		static constexpr std::uint32_t initial_pool_blades = 1U << 19;
		static constexpr std::uint32_t pool_growth = 2;
		static constexpr std::uint32_t min_buffer_bytes = 256;    // SDL refuses an empty buffer
		static constexpr std::uint32_t upload_alignment = 16;
		static constexpr std::uint32_t readonly_buffers = 6;      // blades, runs, press jobs, pressers, shapes, flags
		static constexpr std::uint32_t readwrite_textures = 4;    // owner front, owner back, out front, out back
		static constexpr std::uint32_t readwrite_buffers = 2;     // the prepared blades, the press map
		static constexpr std::uint32_t uniform_buffers = 1;
		static constexpr std::size_t uniform_floats = 36;
		// HB-0808: how far up from its bottom a front-row tile keeps its roots (grass_compute.hlsl root_blocked)
		static constexpr float front_row_band_px = static_cast<float>(grass_bake::intrusion_depth_px);
		// a buffer made bigger takes half again what it needs, so a growing crowd does not remake it every frame
		static constexpr std::uint32_t headroom_divisor = 2;
		// the runs whose compute may still be on the GPU when the next is recorded: SDL keeps up to 2 frames in flight
		// by default (SDL_SetGPUAllowedFramesInFlight), one run each, and one more for margin. UNVERIFIED: this assumes
		// the renderer's present throttles our separate compute submissions the same way (they ride its frames).
		static constexpr std::uint64_t runs_in_flight = 3;

		// grass_compute.hlsl's gpu_run
		struct gpu_run
		{
			std::uint32_t first = 0;
			std::uint32_t count = 0;
			std::uint32_t key_base = 0;
			std::array<std::uint32_t, 5> unused{};
		};
		static_assert(sizeof(gpu_run) == 32, "grass_compute.hlsl gpu_run is 32 bytes");
		static constexpr std::uint32_t prepared_bytes = 16; // grass_compute.hlsl prepared_blade, packed (HB-0818)

		struct resident_chunk
		{
			std::uint32_t offset = 0;
			std::uint32_t count = 0;
			std::uint64_t last_used = 0;
		};
		// a chunk's blades waiting for the next run's copy pass
		struct staged_chunk
		{
			std::uint32_t offset = 0;
			std::vector<grass_gpu_blade> blades;
		};
		// a storage buffer that grows to what a frame needs
		struct growable_buffer
		{
			SDL_GPUBuffer* buffer = nullptr;
			std::uint32_t bytes = 0;
		};
		// one upload into a buffer: the bytes, where they go, and whether they rewrite the buffer whole (so the copy may
		// cycle it rather than wait on last frame's reads)
		struct upload_part
		{
			SDL_GPUBuffer* buffer = nullptr;
			std::uint32_t destination = 0;
			std::span<const std::byte> bytes;
			bool whole = false;
		};

		[[nodiscard]] SDL_GPUComputePipeline* create_pipeline(const compute_shader& shader);
		[[nodiscard]] bool allocate(std::uint32_t count, std::uint32_t& offset);
		void release_range(std::uint32_t offset, std::uint32_t count);
		[[nodiscard]] bool evict_one();
		[[nodiscard]] bool grow_pool(std::uint32_t at_least);
		[[nodiscard]] bool ensure_buffer(growable_buffer& target, std::size_t bytes, std::uint32_t usage);
		// the press map at `pages` pages, kept across frames; a bigger one is made fresh (m_press_map_fresh)
		[[nodiscard]] bool ensure_press_map(std::uint32_t pages);
		[[nodiscard]] bool ensure_textures(const layout& where);
		void release_textures();
		void release_buffers();
		[[nodiscard]] bool send(SDL_GPUCommandBuffer* commands, std::span<const upload_part> parts);
		void clear_textures(SDL_GPUCommandBuffer* commands);
		// `groups` across by `group_rows` down; `first_write`: the frame's first pass, which may cycle the prepared
		// blades (prepare rewrites them whole); the press map is never cycled, its pages kept across frames
		void dispatch(SDL_GPUCommandBuffer* commands, SDL_GPUComputePipeline* pipeline, std::uint32_t groups,
		              std::uint32_t group_rows, std::span<const float> uniforms, bool first_write);

		SDL_GPUDevice* m_device = nullptr;
		bool m_failed = false;
		SDL_GPUComputePipeline* m_press = nullptr;
		SDL_GPUComputePipeline* m_prepare = nullptr;
		SDL_GPUComputePipeline* m_claim_standard = nullptr;
		SDL_GPUComputePipeline* m_write_standard = nullptr;
		SDL_GPUComputePipeline* m_claim_high = nullptr;
		SDL_GPUComputePipeline* m_write_high = nullptr;

		SDL_GPUBuffer* m_pool = nullptr;
		std::uint32_t m_pool_blades = 0;
		SDL_GPUBuffer* m_old_pool = nullptr; // copied into m_pool by the next run, then released
		std::uint32_t m_old_pool_blades = 0;
		std::map<std::uint32_t, std::uint32_t> m_free; // offset -> count, coalesced
		std::uint32_t m_pool_used = 0;
		std::unordered_map<int, resident_chunk> m_chunks;
		std::vector<staged_chunk> m_staged;
		// this frame (advanced at present): its holds, uploads and run are stamped with it, and only a chunk idle past
		// runs_in_flight frames is evicted
		std::uint64_t m_frame = 0;

		growable_buffer m_runs;
		growable_buffer m_press_jobs;
		growable_buffer m_pressers;
		growable_buffer m_shapes;
		growable_buffer m_flags;
		growable_buffer m_prepared;
		growable_buffer m_press_map; // HB-0884: exactly the pages asked for, kept across frames
		bool m_press_map_fresh = false; // made this run: only a full set of jobs fills it
		std::uint64_t m_press_stamp = 0;
		SDL_GPUTransferBuffer* m_transfer = nullptr;
		std::uint32_t m_transfer_bytes = 0;
		std::vector<gpu_run> m_gpu_runs; // this frame's runs, their chunks placed in the pool
		std::vector<upload_part> m_parts; // this frame's uploads, reused so a frame allocates nothing

		layout m_layout{};
		SDL_GPUTexture* m_owner_front = nullptr;
		SDL_GPUTexture* m_owner_back = nullptr;
		SDL_GPUTexture* m_out_front = nullptr;
		SDL_GPUTexture* m_out_back = nullptr;
		bool m_back_stand_in = false; // Standard: the back textures are 1x1, never cleared or drawn

#ifdef DEF_CLAUDE_TESTING
		stats m_stats{};
		// the press map overlay's copy: asked for, in flight (its fence), and the newest arrived
		void record_press_readback(SDL_GPUCommandBuffer* commands);
		void release_press_readback();
		bool m_press_read_wanted = false;
		SDL_GPUTransferBuffer* m_press_down = nullptr;
		std::uint32_t m_press_down_bytes = 0;
		std::uint32_t m_press_down_used = 0;
		SDL_GPUFence* m_press_fence = nullptr;
		std::vector<float> m_press_read;
		std::uint64_t m_press_read_serial = 0;
#endif
	};
}
