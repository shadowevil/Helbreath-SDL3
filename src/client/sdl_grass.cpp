#include "sdl_grass.h"

#include "grass_compute_shaders.h"

#include "shared/util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>
#include <limits>

namespace hb::client
{
	namespace
	{
		[[nodiscard]] std::uint32_t aligned(std::size_t bytes, std::uint32_t alignment)
		{
			return static_cast<std::uint32_t>((bytes + alignment - 1) / alignment * alignment);
		}

		template <typename record>
		[[nodiscard]] std::span<const std::byte> bytes_of(std::span<const record> records)
		{
			return std::as_bytes(records);
		}

		[[nodiscard]] std::uint32_t groups_for(std::uint32_t items, std::uint32_t per_group)
		{
			return (items + per_group - 1) / per_group;
		}
	}

	sdl_grass::sdl_grass(SDL_GPUDevice* device)
		: m_device(device)
	{
	}

	sdl_grass::~sdl_grass()
	{
		release();
		for (SDL_GPUComputePipeline* const pipeline :
		     {m_press, m_prepare, m_claim_standard, m_write_standard, m_claim_high, m_write_high})
		{
			if (pipeline != nullptr)
			{
				SDL_ReleaseGPUComputePipeline(m_device, pipeline);
			}
		}
	}

	void sdl_grass::release()
	{
		forget(); // the chunks and the pool
		release_textures();
		release_buffers();
	}

	void sdl_grass::release_buffers()
	{
		// the frame's buffers, released once the GPU is done with them (SDL defers it)
		for (growable_buffer* const grown :
		     {&m_runs, &m_press_jobs, &m_pressers, &m_shapes, &m_flags, &m_prepared, &m_press_map})
		{
			if (grown->buffer != nullptr)
			{
				SDL_ReleaseGPUBuffer(m_device, grown->buffer);
				grown->buffer = nullptr;
			}
			grown->bytes = 0;
		}
		m_press_stamp = 0; // the map went with them: the field's next pass remakes every page
#ifdef DEF_CLAUDE_TESTING
		release_press_readback();
#endif
		if (m_transfer != nullptr)
		{
			SDL_ReleaseGPUTransferBuffer(m_device, m_transfer);
			m_transfer = nullptr;
		}
		m_transfer_bytes = 0;
	}

	SDL_GPUComputePipeline* sdl_grass::create_pipeline(const compute_shader& shader)
	{
		const shader_blob& code = shader.blobs.front();
		const std::string entry(shader.entry_point);
		SDL_GPUComputePipelineCreateInfo info{};
		info.code = code.code;
		info.code_size = code.size;
		info.entrypoint = entry.c_str();
		info.format = SDL_GPU_SHADERFORMAT_SPIRV;
		info.num_readonly_storage_buffers = readonly_buffers;
		info.num_readwrite_storage_textures = readwrite_textures;
		info.num_readwrite_storage_buffers = readwrite_buffers;
		info.num_uniform_buffers = uniform_buffers;
		info.threadcount_x = threads_per_group;
		info.threadcount_y = 1;
		info.threadcount_z = 1;
		SDL_GPUComputePipeline* const pipeline = SDL_CreateGPUComputePipeline(m_device, &info);
		if (pipeline == nullptr)
		{
			log::warning("grass: compute pipeline '{}' failed: {}", shader.entry_point, SDL_GetError());
		}
		return pipeline;
	}

	bool sdl_grass::ready()
	{
		if (m_failed || m_device == nullptr)
		{
			return false;
		}
		if (m_prepare == nullptr)
		{
			if ((SDL_GetGPUShaderFormats(m_device) & SDL_GPU_SHADERFORMAT_SPIRV) == 0)
			{
				log::info("grass blades unavailable: device '{}' takes no SPIR-V compute", SDL_GetGPUDeviceDriver(m_device));
				m_failed = true;
				return false;
			}
			m_press = create_pipeline(grass_press_shader);
			m_prepare = create_pipeline(grass_prepare_shader);
			m_claim_standard = create_pipeline(grass_claim_standard_shader);
			m_write_standard = create_pipeline(grass_write_standard_shader);
			m_claim_high = create_pipeline(grass_claim_high_shader);
			m_write_high = create_pipeline(grass_write_high_shader);
			if (m_press == nullptr || m_prepare == nullptr || m_claim_standard == nullptr || m_write_standard == nullptr
			    || m_claim_high == nullptr || m_write_high == nullptr)
			{
				m_failed = true;
				return false;
			}
		}
		// the pool, made on first use and again after a release
		if (m_pool == nullptr && !grow_pool(initial_pool_blades))
		{
			m_failed = true;
			return false;
		}
		return true;
	}

	bool sdl_grass::grow_pool(std::uint32_t at_least)
	{
		std::uint32_t blades = std::max(m_pool_blades * pool_growth, initial_pool_blades);
		while (blades < at_least)
		{
			blades *= pool_growth;
		}
		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		info.size = blades * static_cast<std::uint32_t>(sizeof(grass_gpu_blade));
		SDL_GPUBuffer* const grown = SDL_CreateGPUBuffer(m_device, &info);
		if (grown == nullptr)
		{
			log::warning("grass: a {}-blade pool failed: {}", blades, SDL_GetError());
			return false;
		}
		if (m_pool != nullptr)
		{
			// the held chunks keep their offsets: the next run copies the old pool across before anything else
			if (m_old_pool != nullptr)
			{
				SDL_ReleaseGPUBuffer(m_device, grown);
				log::warning("grass: the blade pool grew twice before a run");
				return false;
			}
			m_old_pool = m_pool;
			m_old_pool_blades = m_pool_blades;
		}
		const std::uint32_t added_from = m_pool_blades;
		m_pool = grown;
		m_pool_blades = blades;
		release_range(added_from, blades - added_from);
		return true;
	}

	bool sdl_grass::allocate(std::uint32_t count, std::uint32_t& offset)
	{
		for (auto range = m_free.begin(); range != m_free.end(); ++range)
		{
			if (range->second < count)
			{
				continue;
			}
			offset = range->first;
			const std::uint32_t left = range->second - count;
			m_free.erase(range);
			if (left > 0)
			{
				m_free.emplace(offset + count, left);
			}
			m_pool_used += count;
			return true;
		}
		return false;
	}

	void sdl_grass::release_range(std::uint32_t offset, std::uint32_t count)
	{
		if (count == 0)
		{
			return;
		}
		auto next = m_free.lower_bound(offset);
		if (next != m_free.begin())
		{
			const auto previous = std::prev(next);
			if (previous->first + previous->second == offset)
			{
				offset = previous->first;
				count += previous->second;
				m_free.erase(previous);
			}
		}
		if (next != m_free.end() && offset + count == next->first)
		{
			count += next->second;
			m_free.erase(next);
		}
		m_free.emplace(offset, count);
	}

	bool sdl_grass::evict_one()
	{
		// the least recently drawn chunk the coming run does not use
		auto oldest = m_chunks.end();
		for (auto chunk = m_chunks.begin(); chunk != m_chunks.end(); ++chunk)
		{
			// idle past every run that may still be on the GPU: its range is rewritten by an uncycled partial upload
			const bool idle = chunk->second.last_used + runs_in_flight < m_frame;
			if (idle && (oldest == m_chunks.end() || chunk->second.last_used < oldest->second.last_used))
			{
				oldest = chunk;
			}
		}
		if (oldest == m_chunks.end())
		{
			return false;
		}
		release_range(oldest->second.offset, oldest->second.count);
		m_pool_used -= oldest->second.count;
		std::erase_if(m_staged, [&oldest](const staged_chunk& staged) { return staged.offset == oldest->second.offset; });
		m_chunks.erase(oldest);
		return true;
	}

	bool sdl_grass::hold(int chunk)
	{
		const auto found = m_chunks.find(chunk);
		if (found == m_chunks.end())
		{
			return false;
		}
		found->second.last_used = m_frame;
		return true;
	}

	void sdl_grass::upload(int chunk, std::span<const grass_gpu_blade> blades)
	{
		if (!ready() || blades.empty() || m_chunks.contains(chunk))
		{
			return;
		}
		const auto count = static_cast<std::uint32_t>(blades.size());
		std::uint32_t offset = 0;
		while (!allocate(count, offset))
		{
			// room from an unused chunk first, then a bigger pool
			if (!evict_one() && (m_old_pool != nullptr || !grow_pool(m_pool_used + count)))
			{
				return; // no room this frame: the chunk stays off the GPU and grows no blades until a later try
			}
		}
		m_chunks.insert_or_assign(chunk, resident_chunk{offset, count, m_frame});
		m_staged.push_back(staged_chunk{offset, std::vector<grass_gpu_blade>(blades.begin(), blades.end())});
	}

	void sdl_grass::forget()
	{
		m_chunks.clear();
		m_staged.clear();
		m_free.clear();
		m_pool_used = 0;
		// a fresh pool rather than the old one's ranges, which runs still on the GPU may be reading: SDL releases the
		// old one once they finish, and the next run makes the new one (ready)
		for (SDL_GPUBuffer** const pool : {&m_pool, &m_old_pool})
		{
			if (*pool != nullptr)
			{
				SDL_ReleaseGPUBuffer(m_device, *pool);
				*pool = nullptr;
			}
		}
		m_pool_blades = 0;
		m_old_pool_blades = 0;
	}

	bool sdl_grass::ensure_buffer(growable_buffer& target, std::size_t bytes, std::uint32_t usage)
	{
		const std::uint32_t wanted = std::max(aligned(bytes, upload_alignment), min_buffer_bytes);
		if (target.buffer != nullptr && target.bytes >= wanted)
		{
			return true;
		}
		if (target.buffer != nullptr)
		{
			SDL_ReleaseGPUBuffer(m_device, target.buffer); // released once the GPU is done with it
		}
		const std::uint32_t size = wanted + wanted / headroom_divisor;
		SDL_GPUBufferCreateInfo info{};
		info.usage = usage;
		info.size = size;
		target.buffer = SDL_CreateGPUBuffer(m_device, &info);
		target.bytes = target.buffer != nullptr ? size : 0;
		if (target.buffer == nullptr)
		{
			log::warning("grass: a {}-byte buffer failed: {}", size, SDL_GetError());
		}
		return target.buffer != nullptr;
	}

	bool sdl_grass::ensure_press_map(std::uint32_t pages)
	{
		// at least one page, so the binding always has a buffer
		const std::size_t bytes = static_cast<std::size_t>(std::max(pages, 1U)) * grass_press_page_px * grass_press_px_bytes;
		if (m_press_map.buffer != nullptr && m_press_map.bytes >= bytes)
		{
			return true;
		}
		if (bytes > std::numeric_limits<std::uint32_t>::max())
		{
			return false;
		}
		if (m_press_map.buffer != nullptr)
		{
			SDL_ReleaseGPUBuffer(m_device, m_press_map.buffer); // released once the GPU is done with it
		}
		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		info.size = static_cast<std::uint32_t>(bytes);
		m_press_map.buffer = SDL_CreateGPUBuffer(m_device, &info);
		m_press_map.bytes = m_press_map.buffer != nullptr ? info.size : 0;
		m_press_map_fresh = true;
		if (m_press_map.buffer == nullptr)
		{
			log::warning("grass: a {}-page press map failed: {}", pages, SDL_GetError());
		}
		return m_press_map.buffer != nullptr;
	}

	void sdl_grass::release_textures()
	{
		for (SDL_GPUTexture** const texture : {&m_owner_front, &m_owner_back, &m_out_front, &m_out_back})
		{
			if (*texture != nullptr)
			{
				SDL_ReleaseGPUTexture(m_device, *texture);
				*texture = nullptr;
			}
		}
	}

	bool sdl_grass::ensure_textures(const layout& where)
	{
		if (m_out_front != nullptr && m_layout.quality == where.quality && m_layout.width == where.width
		    && m_layout.height == where.height)
		{
			return true;
		}
		release_textures();
		const auto make = [this](SDL_GPUTextureFormat format, std::uint32_t usage, int width, int height)
		{
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = format;
			info.usage = usage;
			info.width = static_cast<std::uint32_t>(width);
			info.height = static_cast<std::uint32_t>(height);
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			return SDL_CreateGPUTexture(m_device, &info);
		};
		// the owners take atomics and a clear; the layers are written by compute, cleared, and sampled by a draw
		constexpr std::uint32_t owner_usage =
			SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE;
		constexpr std::uint32_t out_usage =
			SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		constexpr int stand_in_px = 1;
		m_back_stand_in = where.quality == grass_quality::standard;
		const int back_width = m_back_stand_in ? stand_in_px : where.width;
		const int back_height = m_back_stand_in ? stand_in_px : where.height;
		m_owner_front = make(SDL_GPU_TEXTUREFORMAT_R32_UINT, owner_usage, where.width, where.height);
		m_owner_back = make(SDL_GPU_TEXTUREFORMAT_R32_UINT, owner_usage, back_width, back_height);
		m_out_front = make(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, out_usage, where.width, where.height);
		m_out_back = make(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, out_usage, back_width, back_height);
		if (m_owner_front == nullptr || m_owner_back == nullptr || m_out_front == nullptr || m_out_back == nullptr)
		{
			log::warning("grass: {}x{} blade layers failed: {}", where.width, where.height, SDL_GetError());
			release_textures();
			return false;
		}
		m_layout = where;
		return true;
	}

	bool sdl_grass::send(SDL_GPUCommandBuffer* commands, std::span<const upload_part> parts)
	{
		std::size_t total = 0;
		for (const upload_part& part : parts)
		{
			total += aligned(part.bytes.size(), upload_alignment);
		}
		if (total == 0 && m_old_pool == nullptr)
		{
			return true;
		}
		if (total > std::numeric_limits<std::uint32_t>::max())
		{
			return false;
		}
		if (total > m_transfer_bytes)
		{
			if (m_transfer != nullptr)
			{
				SDL_ReleaseGPUTransferBuffer(m_device, m_transfer);
			}
			const std::uint32_t size = aligned(total + total / headroom_divisor, upload_alignment);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = size;
			m_transfer = SDL_CreateGPUTransferBuffer(m_device, &info);
			m_transfer_bytes = m_transfer != nullptr ? size : 0;
			if (m_transfer == nullptr)
			{
				log::warning("grass: a {}-byte upload buffer failed: {}", size, SDL_GetError());
				return false;
			}
		}
		SDL_GPUCopyPass* const copy = SDL_BeginGPUCopyPass(commands);
		if (m_old_pool != nullptr)
		{
			// the grown pool takes the held chunks first, at the same offsets
			const SDL_GPUBufferLocation from{m_old_pool, 0};
			const SDL_GPUBufferLocation to{m_pool, 0};
			SDL_CopyGPUBufferToBuffer(copy, &from, &to, m_old_pool_blades * static_cast<std::uint32_t>(sizeof(grass_gpu_blade)),
			                          false);
		}
		if (total > 0)
		{
			// cycled: last frame's bytes may still be in flight
			auto* const mapped = static_cast<std::byte*>(SDL_MapGPUTransferBuffer(m_device, m_transfer, true));
			if (mapped == nullptr)
			{
				SDL_EndGPUCopyPass(copy);
				log::warning("grass: the upload buffer would not map: {}", SDL_GetError());
				return false;
			}
			std::uint32_t at = 0;
			for (const upload_part& part : parts)
			{
				std::memcpy(mapped + at, part.bytes.data(), part.bytes.size());
				at += aligned(part.bytes.size(), upload_alignment);
			}
			SDL_UnmapGPUTransferBuffer(m_device, m_transfer);
			at = 0;
			for (const upload_part& part : parts)
			{
				if (!part.bytes.empty())
				{
					const SDL_GPUTransferBufferLocation source{m_transfer, at};
					const SDL_GPUBufferRegion destination{part.buffer, part.destination,
					                                      static_cast<std::uint32_t>(part.bytes.size())};
					// a whole rewrite cycles past last frame's reads; the pool's partial writes cannot (its other chunks
					// must stay), so they rest on the backend ordering a write after the reads before it (Vulkan's
					// barriers per resource use), which the SDL API does not itself promise
					SDL_UploadToGPUBuffer(copy, &source, &destination, part.whole);
				}
				at += aligned(part.bytes.size(), upload_alignment);
			}
		}
		SDL_EndGPUCopyPass(copy);
		if (m_old_pool != nullptr)
		{
			SDL_ReleaseGPUBuffer(m_device, m_old_pool); // released once the copy has run
			m_old_pool = nullptr;
			m_old_pool_blades = 0;
		}
		return true;
	}

	void sdl_grass::clear_textures(SDL_GPUCommandBuffer* commands)
	{
		// every owner back to "no blade" and every layer to transparent, before the claim; front pair first, so the
		// stand-in case clears only the first two
		std::array<SDL_GPUTexture*, readwrite_textures> cleared{m_owner_front, m_out_front, m_owner_back, m_out_back};
		const std::size_t count = m_back_stand_in ? 2 : cleared.size();
		// HB-0884: one pass clears them all, its targets all the layout's size (the 1 px stand-ins are left out)
		std::array<SDL_GPUColorTargetInfo, readwrite_textures> targets{};
		for (std::size_t i = 0; i < count; ++i)
		{
			targets[i].texture = cleared[i];
			targets[i].load_op = SDL_GPU_LOADOP_CLEAR;
			targets[i].store_op = SDL_GPU_STOREOP_STORE;
			targets[i].cycle = true; // the frame's first write: past last frame's draw still sampling it
		}
		const auto target_count = static_cast<std::uint32_t>(count);
		SDL_EndGPURenderPass(SDL_BeginGPURenderPass(commands, targets.data(), target_count, nullptr));
	}

	void sdl_grass::dispatch(SDL_GPUCommandBuffer* commands, SDL_GPUComputePipeline* pipeline, std::uint32_t groups,
	                         std::uint32_t group_rows, std::span<const float> uniforms, bool first_write)
	{
		if (groups == 0 || group_rows == 0)
		{
			return;
		}
		// the layers are never cycled here: the clear already did, and each pass builds on the one before
		std::array<SDL_GPUStorageTextureReadWriteBinding, readwrite_textures> textures{};
		textures[0].texture = m_owner_front;
		textures[1].texture = m_owner_back;
		textures[2].texture = m_out_front;
		textures[3].texture = m_out_back;
		std::array<SDL_GPUStorageBufferReadWriteBinding, readwrite_buffers> written{};
		written[0].buffer = m_prepared.buffer;
		written[0].cycle = first_write;
		written[1].buffer = m_press_map.buffer;
		SDL_GPUComputePass* const pass =
			SDL_BeginGPUComputePass(commands, textures.data(), readwrite_textures, written.data(), readwrite_buffers);
		SDL_BindGPUComputePipeline(pass, pipeline);
		const std::array<SDL_GPUBuffer*, readonly_buffers> read{m_pool, m_runs.buffer, m_press_jobs.buffer,
		                                                        m_pressers.buffer, m_shapes.buffer, m_flags.buffer};
		SDL_BindGPUComputeStorageBuffers(pass, 0, read.data(), readonly_buffers);
		SDL_PushGPUComputeUniformData(commands, 0, uniforms.data(), static_cast<std::uint32_t>(uniforms.size_bytes()));
		SDL_DispatchGPUCompute(pass, std::min(groups, max_groups), std::min(group_rows, max_groups), 1);
		SDL_EndGPUComputePass(pass);
	}

	bool sdl_grass::run(const grass_pass& pass, const layout& where)
	{
		if (!ready() || where.width <= 0 || where.height <= 0 || !ensure_textures(where))
		{
			return false;
		}
		// the runs, their chunks placed in the pool (a run whose chunk is not held is left out)
		m_gpu_runs.clear();
		std::uint32_t keys = 0;
		constexpr std::uint32_t max_keys = max_groups * threads_per_group;
		for (const grass_run& run : pass.runs)
		{
			const auto found = m_chunks.find(run.chunk);
			if (found == m_chunks.end() || run.first + run.count > found->second.count || run.count == 0)
			{
				continue;
			}
			if (keys + run.count > max_keys || m_gpu_runs.size() >= max_groups)
			{
				break; // past one dispatch's reach: the farthest runs (the view's bottom) go undrawn
			}
			found->second.last_used = m_frame;
			m_gpu_runs.push_back(gpu_run{found->second.offset + run.first, run.count, keys, {}});
			keys += run.count;
		}
		const auto run_count = static_cast<std::uint32_t>(m_gpu_runs.size());
		constexpr std::uint32_t read_usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		if (!ensure_buffer(m_runs, m_gpu_runs.size() * sizeof(gpu_run), read_usage)
		    || !ensure_buffer(m_press_jobs, pass.press_jobs.size_bytes(), read_usage)
		    || !ensure_buffer(m_pressers, pass.pressers.size_bytes(), read_usage)
		    || !ensure_buffer(m_shapes, pass.shape_cells.size_bytes(), read_usage)
		    || !ensure_buffer(m_flags, pass.tile_flags.size_bytes(), read_usage)
		    || !ensure_buffer(m_prepared, static_cast<std::size_t>(keys) * prepared_bytes,
		                      SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE)
		    || !ensure_press_map(pass.press_pages))
		{
			m_press_stamp = 0; // this pass's jobs never run
			return false;
		}
		m_parts.clear();
		for (const staged_chunk& staged : m_staged)
		{
			m_parts.push_back(upload_part{m_pool, staged.offset * static_cast<std::uint32_t>(sizeof(grass_gpu_blade)),
			                              bytes_of(std::span<const grass_gpu_blade>(staged.blades)), false});
		}
		m_parts.push_back(upload_part{m_runs.buffer, 0, bytes_of(std::span<const gpu_run>(m_gpu_runs)), true});
		m_parts.push_back(upload_part{m_press_jobs.buffer, 0, bytes_of(pass.press_jobs), true});
		m_parts.push_back(upload_part{m_pressers.buffer, 0, bytes_of(pass.pressers), true});
		m_parts.push_back(upload_part{m_shapes.buffer, 0, bytes_of(pass.shape_cells), true});
		m_parts.push_back(upload_part{m_flags.buffer, 0, bytes_of(pass.tile_flags), true});
		const std::span<const upload_part> parts(m_parts);

		SDL_GPUCommandBuffer* const commands = SDL_AcquireGPUCommandBuffer(m_device);
		if (commands == nullptr)
		{
			log::warning("grass: no command buffer: {}", SDL_GetError());
			return false;
		}
		const bool sent = send(commands, parts);
#ifdef DEF_CLAUDE_TESTING
		m_stats.upload_bytes = 0;
		for (const upload_part& part : parts)
		{
			m_stats.upload_bytes += part.bytes.size();
		}
#endif
		if (sent)
		{
			m_staged.clear();
		}
		clear_textures(commands);
		const bool high = where.quality == grass_quality::high;
		const grass_wind& wind = pass.wind;
		const auto jobs = static_cast<std::uint32_t>(pass.press_jobs.size());
		const std::size_t flag_rows =
			pass.flag_width > 0 ? pass.tile_flags.size() / static_cast<std::size_t>(pass.flag_width) : 0;
		// a map made fresh this frame holds only this pass's pages: unless they are every page, none is read (the stamp
		// below has the next pass remake them all)
		const bool map_whole = !m_press_map_fresh || pass.press_full;
		const std::array<float, uniform_floats> uniforms{
			static_cast<float>(pass.origin_x), static_cast<float>(pass.origin_y),
			static_cast<float>(where.target_width), static_cast<float>(where.target_height),
			wind.phases[0], wind.phases[1], wind.phases[2], wind.phases[3],
			wind.phases[4], wind.gust, wind.base_dark, wind.tip_light,
			pass.keep_share, static_cast<float>(pass.flag_left), static_cast<float>(pass.flag_top),
			static_cast<float>(pass.flag_width),
			where.scale_x, where.shift_x, where.shift_y, where.scale_y,
			static_cast<float>(where.width), static_cast<float>(where.height), static_cast<float>(keys),
			static_cast<float>(run_count),
			pass.high.blade_width, pass.high.taper, pass.high.midrib, front_row_band_px,
			pass.density_share, pass.height_scale, pass.object_reach_px, pass.object_front_px,
			static_cast<float>(flag_rows), static_cast<float>(jobs), map_whole ? 1.0f : 0.0f, 0.0f};
		// HB-0884: the changed press map pages first, a group each (in rows of max_groups past one dimension's reach), so
		// the prepare below reads them
		const bool pressing = sent && jobs > 0;
		if (pressing)
		{
			dispatch(commands, m_press, std::min(jobs, max_groups), groups_for(jobs, max_groups), uniforms, true);
		}
		if (sent && keys > 0)
		{
			const std::uint32_t blade_groups = groups_for(keys, threads_per_group);
			// the write: a row of groups across each layer row
			const std::uint32_t row_groups = groups_for(static_cast<std::uint32_t>(where.width), threads_per_group);
			const auto rows = static_cast<std::uint32_t>(where.height);
			dispatch(commands, m_prepare, run_count, one_row, uniforms, !pressing);
			if (high)
			{
				// HB-0818: high_claim_lanes threads to a blade, in rows of max_groups groups past one dimension's reach
				const std::uint32_t lane_groups = groups_for(keys * high_claim_lanes, threads_per_group);
				dispatch(commands, m_claim_high, std::min(lane_groups, max_groups), groups_for(lane_groups, max_groups),
				         uniforms, false);
			}
			else
			{
				dispatch(commands, m_claim_standard, blade_groups, one_row, uniforms, false);
			}
			dispatch(commands, high ? m_write_high : m_write_standard, row_groups, rows, uniforms, false);
		}
#ifdef DEF_CLAUDE_TESTING
		const bool reading_back = m_press_read_wanted && m_press_fence == nullptr && m_press_map.buffer != nullptr;
		if (reading_back)
		{
			record_press_readback(commands);
		}
		m_press_read_wanted = false;
		bool submitted = false;
		if (reading_back && m_press_down_used > 0)
		{
			m_press_fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
			submitted = m_press_fence != nullptr;
		}
		else
		{
			submitted = SDL_SubmitGPUCommandBuffer(commands);
		}
#else
		const bool submitted = SDL_SubmitGPUCommandBuffer(commands);
#endif
		if (!submitted)
		{
			log::warning("grass: the compute submit failed: {}", SDL_GetError());
			m_press_stamp = 0;
			return false;
		}
		// a fresh map holds only what this pass's jobs wrote: whole if they remade every page, else lost until they do
		if (sent)
		{
			m_press_stamp = m_press_map_fresh && !pass.press_full ? 0 : pass.press_stamp;
			m_press_map_fresh = false;
		}
		else
		{
			m_press_stamp = 0;
		}
#ifdef DEF_CLAUDE_TESTING
		m_stats.resident_chunks = m_chunks.size();
		m_stats.pool_blades = m_pool_blades;
		m_stats.pool_used = m_pool_used;
#endif
		return sent;
	}

#ifdef DEF_CLAUDE_TESTING
	void sdl_grass::record_press_readback(SDL_GPUCommandBuffer* commands)
	{
		// after this frame's press jobs, the whole map as it stands
		const std::uint32_t bytes = m_press_map.bytes;
		if (bytes > m_press_down_bytes)
		{
			if (m_press_down != nullptr)
			{
				SDL_ReleaseGPUTransferBuffer(m_device, m_press_down);
			}
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = bytes;
			m_press_down = SDL_CreateGPUTransferBuffer(m_device, &info);
			m_press_down_bytes = m_press_down != nullptr ? bytes : 0;
		}
		m_press_down_used = 0;
		if (m_press_down == nullptr)
		{
			return;
		}
		SDL_GPUCopyPass* const copy = SDL_BeginGPUCopyPass(commands);
		const SDL_GPUBufferRegion from{m_press_map.buffer, 0, bytes};
		const SDL_GPUTransferBufferLocation to{m_press_down, 0};
		SDL_DownloadFromGPUBuffer(copy, &from, &to);
		SDL_EndGPUCopyPass(copy);
		m_press_down_used = bytes;
	}

	std::span<const float> sdl_grass::press_readback(std::uint64_t& serial)
	{
		if (m_press_fence != nullptr && SDL_QueryGPUFence(m_device, m_press_fence))
		{
			SDL_ReleaseGPUFence(m_device, m_press_fence);
			m_press_fence = nullptr;
			if (const auto* const mapped = static_cast<const float*>(SDL_MapGPUTransferBuffer(m_device, m_press_down, false));
			    mapped != nullptr)
			{
				m_press_read.assign(mapped, mapped + m_press_down_used / sizeof(float));
				SDL_UnmapGPUTransferBuffer(m_device, m_press_down);
				++m_press_read_serial;
			}
		}
		serial = m_press_read_serial;
		return m_press_read;
	}

	void sdl_grass::release_press_readback()
	{
		if (m_press_fence != nullptr)
		{
			SDL_WaitForGPUFences(m_device, true, &m_press_fence, 1); // its copy writes the transfer buffer let go below
			SDL_ReleaseGPUFence(m_device, m_press_fence);
			m_press_fence = nullptr;
		}
		if (m_press_down != nullptr)
		{
			SDL_ReleaseGPUTransferBuffer(m_device, m_press_down);
			m_press_down = nullptr;
		}
		m_press_down_bytes = 0;
		m_press_down_used = 0;
		m_press_read.clear();
	}
#endif
}
