#include "sdl_model.h"

#include "model_shaders.h"

#include "shared/util/log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <span>
#include <string>

namespace hb::client
{
	namespace
	{
		constexpr std::uint32_t white_side = 1;          // the untextured stand-in is one texel
		constexpr std::size_t texel_bytes = 4;           // RGBA8
		constexpr std::size_t stand_in_texels = 3;       // the white, flat-normal and empty-mask defaults, uploaded together
		constexpr std::array<std::uint8_t, texel_bytes> white_texel{255, 255, 255, 255};
		// the tint mask of a mesh without one: black, so no region recolours
		constexpr std::array<std::uint8_t, texel_bytes> empty_mask_texel{0, 0, 0, 255};
		constexpr std::size_t empty_mask_offset = texel_bytes * 2; // the third texel of the stand-in upload
		// the normal map of a mesh without one: tangent-space (0, 0, 1) as 128,128,255 (the shader reads * 2 - 1)
		constexpr std::array<std::uint8_t, texel_bytes> flat_normal_texel{128, 128, 255, 255};
		constexpr float channel_max = 255.0f;
		constexpr float flat_on = 1.0f; // skinned_mesh.hlsl tint.a: the flat white footprint
		constexpr float flat_off = 0.0f;
		constexpr float max_sampled_lod = 16.0f; // every level a texture has (a 65536 px side): no clamp in practice
		constexpr std::size_t overlay_mask_bits = 32; // model_overlay::submesh_mask is a u32
		constexpr std::size_t depth_bias_lane = 3; // skinned_mesh.hlsl cell.w
		constexpr std::size_t morph_count_lane = 3; // skinned_mesh.hlsl view_x.w
		constexpr SDL_GPUTextureFormat atlas_format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		constexpr SDL_GPUTextureFormat depth_format = SDL_GPU_TEXTUREFORMAT_D16_UNORM; // guaranteed as a depth target

		[[nodiscard]] std::array<float, 4> row_of(const model_math::mat4& matrix, std::size_t row)
		{
			return {matrix.at(row, 0), matrix.at(row, 1), matrix.at(row, 2), 0.0f};
		}

		// one copy pass's worth of bytes into a fresh upload buffer, released once the GPU has it (SDL defers it)
		[[nodiscard]] SDL_GPUTransferBuffer* staged_upload(SDL_GPUDevice* device, std::span<const std::byte> bytes)
		{
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = static_cast<std::uint32_t>(bytes.size());
			SDL_GPUTransferBuffer* const transfer = SDL_CreateGPUTransferBuffer(device, &info);
			if (transfer == nullptr)
			{
				return nullptr;
			}
			void* const mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
			if (mapped == nullptr)
			{
				SDL_ReleaseGPUTransferBuffer(device, transfer);
				return nullptr;
			}
			std::memcpy(mapped, bytes.data(), bytes.size());
			SDL_UnmapGPUTransferBuffer(device, transfer);
			return transfer;
		}
	}

	sdl_model::sdl_model(SDL_GPUDevice* device)
		: m_device(device)
	{
	}

	sdl_model::~sdl_model()
	{
		for (gpu_mesh& mesh : m_meshes)
		{
			release_mesh(mesh);
		}
		release_strip(m_strip);
		release_strip(m_doll_strip);
		for (SDL_GPUTexture* const texture : {m_white, m_flat_normal, m_no_mask}) // never a page: SDL owns those
		{
			if (texture != nullptr)
			{
				SDL_ReleaseGPUTexture(m_device, texture);
			}
		}
#ifdef DEF_CLAUDE_TESTING
		if (m_showcase != nullptr)
		{
			SDL_ReleaseGPUTexture(m_device, m_showcase);
		}
#endif
		if (m_palette != nullptr)
		{
			SDL_ReleaseGPUBuffer(m_device, m_palette);
		}
		if (m_palette_transfer != nullptr)
		{
			SDL_ReleaseGPUTransferBuffer(m_device, m_palette_transfer);
		}
		if (m_sampler != nullptr)
		{
			SDL_ReleaseGPUSampler(m_device, m_sampler);
		}
		for (SDL_GPUGraphicsPipeline* const pipeline : {m_pipeline, m_straighten})
		{
			if (pipeline != nullptr)
			{
				SDL_ReleaseGPUGraphicsPipeline(m_device, pipeline);
			}
		}
	}

	void sdl_model::release_mesh(gpu_mesh& mesh)
	{
		for (SDL_GPUBuffer* const buffer : {mesh.vertices, mesh.indices, mesh.morph})
		{
			if (buffer != nullptr)
			{
				SDL_ReleaseGPUBuffer(m_device, buffer);
			}
		}
		for (SDL_GPUTexture* const texture : mesh.textures)
		{
			SDL_ReleaseGPUTexture(m_device, texture);
		}
		mesh = gpu_mesh{};
	}

	SDL_GPUShader* sdl_model::create_shader(const graphics_shader& shader, bool vertex_stage,
	                                        const shader_resources& resources)
	{
		const std::string entry(shader.entry_point);
		SDL_GPUShaderCreateInfo info{};
		info.code = shader.blob.code;
		info.code_size = shader.blob.size;
		info.entrypoint = entry.c_str();
		info.format = SDL_GPU_SHADERFORMAT_SPIRV;
		info.stage = vertex_stage ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
		info.num_samplers = resources.samplers;
		info.num_storage_buffers = resources.storage_buffers;
		info.num_uniform_buffers = resources.uniform_buffers;
		SDL_GPUShader* const created = SDL_CreateGPUShader(m_device, &info);
		if (created == nullptr)
		{
			log::warning("player models: shader '{}' failed: {}", shader.entry_point, SDL_GetError());
		}
		return created;
	}

	bool sdl_model::create_pipeline()
	{
		SDL_GPUShader* const vertex =
			create_shader(skinned_mesh_vertex_shader, true, {0, vertex_storage_buffers, vertex_uniform_buffers});
		SDL_GPUShader* const fragment =
			create_shader(skinned_mesh_fragment_shader, false, {fragment_samplers, 0, fragment_uniform_buffers});
		if (vertex == nullptr || fragment == nullptr)
		{
			for (SDL_GPUShader* const shader : {vertex, fragment})
			{
				if (shader != nullptr)
				{
					SDL_ReleaseGPUShader(m_device, shader);
				}
			}
			return false;
		}
		const SDL_GPUVertexBufferDescription buffer{0, sizeof(model_gpu_vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
		const std::array<SDL_GPUVertexAttribute, vertex_attributes> attributes{{
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, static_cast<std::uint32_t>(offsetof(model_gpu_vertex, position))},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, static_cast<std::uint32_t>(offsetof(model_gpu_vertex, normal))},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, static_cast<std::uint32_t>(offsetof(model_gpu_vertex, uv))},
			{3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, static_cast<std::uint32_t>(offsetof(model_gpu_vertex, joints))},
			{4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, static_cast<std::uint32_t>(offsetof(model_gpu_vertex, weights))},
			{5, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, static_cast<std::uint32_t>(offsetof(model_gpu_vertex, cover_zone))},
			{6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, static_cast<std::uint32_t>(offsetof(model_gpu_vertex, tangent))},
		}};
		SDL_GPUColorTargetDescription colour{};
		colour.format = atlas_format; // no blend: each fragment replaces the cleared cell, opaque
		// 4x MSAA where colour and depth both take it: the edges' stair-steps are what made the body look choppy
		const bool multisampled = SDL_GPUTextureSupportsSampleCount(m_device, atlas_format, SDL_GPU_SAMPLECOUNT_4)
		                          && SDL_GPUTextureSupportsSampleCount(m_device, depth_format, SDL_GPU_SAMPLECOUNT_4);
		m_sample_count = static_cast<std::uint32_t>(multisampled ? SDL_GPU_SAMPLECOUNT_4 : SDL_GPU_SAMPLECOUNT_1);
		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.vertex_shader = vertex;
		info.fragment_shader = fragment;
		info.vertex_input_state.vertex_buffer_descriptions = &buffer;
		info.vertex_input_state.num_vertex_buffers = 1;
		info.vertex_input_state.vertex_attributes = attributes.data();
		info.vertex_input_state.num_vertex_attributes = vertex_attributes;
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; // the glb's materials are double-sided
		info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
		info.rasterizer_state.enable_depth_clip = true;
		info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
		info.depth_stencil_state.enable_depth_test = true;
		info.depth_stencil_state.enable_depth_write = true;
		info.target_info.color_target_descriptions = &colour;
		info.target_info.num_color_targets = 1;
		info.target_info.depth_stencil_format = depth_format;
		info.target_info.has_depth_stencil_target = true;
		info.multisample_state.sample_count = static_cast<SDL_GPUSampleCount>(m_sample_count);
		m_pipeline = SDL_CreateGPUGraphicsPipeline(m_device, &info);
		SDL_ReleaseGPUShader(m_device, vertex); // the pipeline keeps what it needs
		SDL_ReleaseGPUShader(m_device, fragment);
		if (m_pipeline == nullptr)
		{
			log::warning("player models: pipeline failed: {}", SDL_GetError());
			return false;
		}
		if (!create_straighten_pipeline())
		{
			SDL_ReleaseGPUGraphicsPipeline(m_device, m_pipeline);
			m_pipeline = nullptr;
			return false;
		}
		return true;
	}

	bool sdl_model::create_straighten_pipeline()
	{
		constexpr std::uint32_t straighten_samplers = 1;        // the resolve
		constexpr std::uint32_t straighten_uniform_buffers = 1; // the row line
		SDL_GPUShader* const vertex = create_shader(model_straighten_vertex_shader, true, {});
		SDL_GPUShader* const fragment = create_shader(model_straighten_fragment_shader, false,
		                                              {straighten_samplers, 0, straighten_uniform_buffers});
		SDL_GPUColorTargetDescription colour{};
		colour.format = atlas_format; // no blend: the row replaces what the page held there
		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.vertex_shader = vertex;
		info.fragment_shader = fragment;
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; // one triangle, either winding
		info.target_info.color_target_descriptions = &colour;
		info.target_info.num_color_targets = 1;
		m_straighten = vertex != nullptr && fragment != nullptr ? SDL_CreateGPUGraphicsPipeline(m_device, &info) : nullptr;
		for (SDL_GPUShader* const shader : {vertex, fragment})
		{
			if (shader != nullptr)
			{
				SDL_ReleaseGPUShader(m_device, shader); // the pipeline keeps what it needs
			}
		}
		if (m_straighten == nullptr)
		{
			log::warning("player models: the straighten pipeline failed: {}", SDL_GetError());
			return false;
		}
		return true;
	}

	bool sdl_model::straighten_row(SDL_GPUCommandBuffer* commands, const cell_strip& strip, SDL_GPUTexture* page,
	                               int row_y, int row_width, int cell_side, bool page_start)
	{
		constexpr std::uint32_t fullscreen_triangle_vertices = 3;
		SDL_GPUColorTargetInfo target{};
		target.texture = page;
		target.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
		target.load_op = page_start ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = page_start;
		SDL_GPURenderPass* const pass = SDL_BeginGPURenderPass(commands, &target, 1, nullptr);
		if (pass == nullptr)
		{
			report_render_fault("no straighten pass");
			return false;
		}
		SDL_BindGPUGraphicsPipeline(pass, m_straighten);
		const SDL_GPUViewport viewport{0.0f, static_cast<float>(row_y), static_cast<float>(row_width),
		                               static_cast<float>(cell_side), 0.0f, 1.0f};
		SDL_SetGPUViewport(pass, &viewport);
		const SDL_Rect scissor{0, row_y, row_width, cell_side};
		SDL_SetGPUScissor(pass, &scissor);
		const SDL_GPUTextureSamplerBinding resolved{strip.resolve, m_sampler};
		SDL_BindGPUFragmentSamplers(pass, 0, &resolved, 1);
		const straighten_params params{{0.0f, static_cast<float>(row_y), static_cast<float>(row_width),
		                                static_cast<float>(cell_side)}};
		SDL_PushGPUFragmentUniformData(commands, 0, &params, static_cast<std::uint32_t>(sizeof(params)));
		SDL_DrawGPUPrimitives(pass, fullscreen_triangle_vertices, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	std::uint32_t sdl_model::mip_levels(int width, int height)
	{
		std::uint32_t levels = 1;
		for (int side = std::max(width, height); side > 1; side /= 2)
		{
			++levels;
		}
		return levels;
	}

	SDL_GPUTexture* sdl_model::create_sampled_texture(int width, int height, bool mipmapped)
	{
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = atlas_format;
		// mipmap generation renders each level from the last, so it needs the colour-target usage too
		info.usage = mipmapped ? SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET
		                       : SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = static_cast<std::uint32_t>(width);
		info.height = static_cast<std::uint32_t>(height);
		info.layer_count_or_depth = 1;
		info.num_levels = mipmapped ? mip_levels(width, height) : 1;
		return SDL_CreateGPUTexture(m_device, &info);
	}

	void sdl_model::report_render_fault(std::string_view what)
	{
		if (!m_render_fault_logged)
		{
			log::warning("player models: {}: {} (logged once until a pre-pass succeeds)", what, SDL_GetError());
			m_render_fault_logged = true;
		}
	}

	bool sdl_model::create_targets()
	{
		// the depth (and colour) the cells are drawn over live in the strip, made at the first pre-pass's cell size
		m_white = create_sampled_texture(white_side, white_side, false);
		m_flat_normal = create_sampled_texture(white_side, white_side, false);
		m_no_mask = create_sampled_texture(white_side, white_side, false);
		SDL_GPUSamplerCreateInfo sampler{};
		// LINEAR: the base colour is minified onto a ~60 px figure; the atlas itself is drawn 1:1 (scale-ok: texture
		// filtering inside a 3D draw, not art scaling)
		sampler.min_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
		// the 1024 px garment images land on a ~60 px figure: trilinear over their mip chain, so they never shimmer
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
		sampler.max_lod = max_sampled_lod;
		sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
		sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
		sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
		m_sampler = SDL_CreateGPUSampler(m_device, &sampler);
		if (m_white == nullptr || m_flat_normal == nullptr || m_no_mask == nullptr || m_sampler == nullptr)
		{
			log::warning("player models: atlas targets failed: {}", SDL_GetError());
			return false;
		}
		// the white, flat-normal and empty-mask texels, uploaded once (one buffer, a texel apart)
		constexpr std::array<std::uint8_t, stand_in_texels * texel_bytes> stand_ins{
			white_texel[0], white_texel[1], white_texel[2], white_texel[3],
			flat_normal_texel[0], flat_normal_texel[1], flat_normal_texel[2], flat_normal_texel[3],
			empty_mask_texel[0], empty_mask_texel[1], empty_mask_texel[2], empty_mask_texel[3]};
		SDL_GPUTransferBuffer* const transfer = staged_upload(m_device, std::as_bytes(std::span(stand_ins)));
		SDL_GPUCommandBuffer* const commands = transfer != nullptr ? SDL_AcquireGPUCommandBuffer(m_device) : nullptr;
		if (commands == nullptr)
		{
			if (transfer != nullptr)
			{
				SDL_ReleaseGPUTransferBuffer(m_device, transfer);
			}
			return false;
		}
		SDL_GPUCopyPass* const copy = SDL_BeginGPUCopyPass(commands);
		SDL_GPUTextureTransferInfo source{};
		source.transfer_buffer = transfer;
		SDL_GPUTextureRegion region{};
		region.texture = m_white;
		region.w = white_side;
		region.h = white_side;
		region.d = 1;
		SDL_UploadToGPUTexture(copy, &source, &region, false);
		SDL_GPUTextureTransferInfo flat_source{};
		flat_source.transfer_buffer = transfer;
		flat_source.offset = texel_bytes;
		SDL_GPUTextureRegion flat_region = region;
		flat_region.texture = m_flat_normal;
		SDL_UploadToGPUTexture(copy, &flat_source, &flat_region, false);
		SDL_GPUTextureTransferInfo mask_source{};
		mask_source.transfer_buffer = transfer;
		mask_source.offset = empty_mask_offset;
		SDL_GPUTextureRegion mask_region = region;
		mask_region.texture = m_no_mask;
		SDL_UploadToGPUTexture(copy, &mask_source, &mask_region, false);
		SDL_EndGPUCopyPass(copy);
		const bool submitted = SDL_SubmitGPUCommandBuffer(commands);
		SDL_ReleaseGPUTransferBuffer(m_device, transfer);
		return submitted;
	}

	bool sdl_model::ready()
	{
		if (m_failed || m_device == nullptr)
		{
			return false;
		}
		if (m_pipeline != nullptr)
		{
			return true;
		}
		if ((SDL_GetGPUShaderFormats(m_device) & SDL_GPU_SHADERFORMAT_SPIRV) == 0)
		{
			log::info("player models unavailable: device '{}' takes no SPIR-V", SDL_GetGPUDeviceDriver(m_device));
			m_failed = true;
			return false;
		}
		if (!create_pipeline() || !create_targets())
		{
			m_failed = true;
			return false;
		}
		return true;
	}

	model_mesh_id sdl_model::upload(const model_gpu_mesh& mesh)
	{
		if (!ready() || mesh.vertices.empty() || mesh.indices.empty())
		{
			return no_model_mesh;
		}
		gpu_mesh made{};
		made.joint_count = mesh.joint_count;
		SDL_GPUBufferCreateInfo vertex_info{};
		vertex_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
		vertex_info.size = static_cast<std::uint32_t>(mesh.vertices.size_bytes());
		made.vertices = SDL_CreateGPUBuffer(m_device, &vertex_info);
		SDL_GPUBufferCreateInfo index_info{};
		index_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
		index_info.size = static_cast<std::uint32_t>(mesh.indices.size_bytes());
		made.indices = SDL_CreateGPUBuffer(m_device, &index_info);
		// one upload buffer for everything: vertices, indices, then each image, each at its own offset
		std::vector<std::byte> bytes;
		const auto append = [&bytes](std::span<const std::byte> part)
		{
			const std::size_t at = bytes.size();
			bytes.insert(bytes.end(), part.begin(), part.end());
			return static_cast<std::uint32_t>(at);
		};
		const std::uint32_t vertex_at = append(std::as_bytes(mesh.vertices));
		const std::uint32_t index_at = append(std::as_bytes(mesh.indices));
		// the morph offsets, a storage buffer the vertex stage reads by vertex index (only while a draw weights them)
		const bool morphed = !mesh.morph_offsets.empty() && mesh.morph_count > 0 && mesh.morph_count <= max_model_morphs;
		made.morph_count = morphed ? mesh.morph_count : 0;
		SDL_GPUBufferCreateInfo morph_info{};
		morph_info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		morph_info.size = static_cast<std::uint32_t>(mesh.morph_offsets.size_bytes());
		made.morph = morphed ? SDL_CreateGPUBuffer(m_device, &morph_info) : nullptr;
		const std::uint32_t morph_at = morphed ? append(std::as_bytes(mesh.morph_offsets)) : 0;
		std::vector<std::uint32_t> image_at;
		for (const model_gpu_image& image : mesh.images)
		{
			image_at.push_back(append(std::as_bytes(std::span(image.rgba))));
			made.textures.push_back(create_sampled_texture(image.width, image.height, true));
		}
		const bool made_all = made.vertices != nullptr && made.indices != nullptr && (!morphed || made.morph != nullptr) &&
		                      std::ranges::find(made.textures, nullptr) == made.textures.end();
		SDL_GPUTransferBuffer* const transfer = made_all ? staged_upload(m_device, bytes) : nullptr;
		SDL_GPUCommandBuffer* const commands = transfer != nullptr ? SDL_AcquireGPUCommandBuffer(m_device) : nullptr;
		if (commands == nullptr)
		{
			log::warning("player models: mesh upload failed: {}", SDL_GetError());
			if (transfer != nullptr)
			{
				SDL_ReleaseGPUTransferBuffer(m_device, transfer);
			}
			release_mesh(made);
			return no_model_mesh;
		}
		SDL_GPUCopyPass* const copy = SDL_BeginGPUCopyPass(commands);
		const SDL_GPUTransferBufferLocation vertex_source{transfer, vertex_at};
		const SDL_GPUBufferRegion vertex_region{made.vertices, 0, vertex_info.size};
		SDL_UploadToGPUBuffer(copy, &vertex_source, &vertex_region, false);
		const SDL_GPUTransferBufferLocation index_source{transfer, index_at};
		const SDL_GPUBufferRegion index_region{made.indices, 0, index_info.size};
		SDL_UploadToGPUBuffer(copy, &index_source, &index_region, false);
		if (morphed)
		{
			const SDL_GPUTransferBufferLocation morph_source{transfer, morph_at};
			const SDL_GPUBufferRegion morph_region{made.morph, 0, morph_info.size};
			SDL_UploadToGPUBuffer(copy, &morph_source, &morph_region, false);
		}
		for (std::size_t index = 0; index < mesh.images.size(); ++index)
		{
			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = transfer;
			source.offset = image_at[index];
			SDL_GPUTextureRegion region{};
			region.texture = made.textures[index];
			region.w = static_cast<std::uint32_t>(mesh.images[index].width);
			region.h = static_cast<std::uint32_t>(mesh.images[index].height);
			region.d = 1;
			SDL_UploadToGPUTexture(copy, &source, &region, false);
		}
		SDL_EndGPUCopyPass(copy);
		// each image's smaller levels from its top one, outside any pass, after the upload on the same buffer
		for (std::size_t index = 0; index < made.textures.size(); ++index)
		{
			if (mip_levels(mesh.images[index].width, mesh.images[index].height) > 1)
			{
				SDL_GenerateMipmapsForGPUTexture(commands, made.textures[index]);
			}
		}
		const bool submitted = SDL_SubmitGPUCommandBuffer(commands);
		SDL_ReleaseGPUTransferBuffer(m_device, transfer);
		if (!submitted)
		{
			log::warning("player models: mesh upload submit failed: {}", SDL_GetError());
			release_mesh(made);
			return no_model_mesh;
		}
		for (const model_gpu_submesh& part : mesh.submeshes)
		{
			const bool textured = part.image >= 0 && static_cast<std::size_t>(part.image) < made.textures.size();
			const bool bumped =
				part.normal_image >= 0 && static_cast<std::size_t>(part.normal_image) < made.textures.size();
			const bool masked = part.mask_image >= 0 && static_cast<std::size_t>(part.mask_image) < made.textures.size();
			made.submeshes.push_back(
				gpu_submesh{part.first_index, part.index_count,
			                textured ? made.textures[static_cast<std::size_t>(part.image)] : m_white,
			                bumped ? made.textures[static_cast<std::size_t>(part.normal_image)] : m_flat_normal,
			                masked ? made.textures[static_cast<std::size_t>(part.mask_image)] : m_no_mask,
			                part.depth_bias_metres});
		}
		m_meshes.push_back(std::move(made));
		return static_cast<model_mesh_id>(m_meshes.size()); // index + 1: 0 stays "none"
	}

	bool sdl_model::ensure_palette(std::size_t bytes)
	{
		if (bytes <= m_palette_bytes && m_palette != nullptr)
		{
			return true;
		}
		const std::size_t grown = bytes + bytes / headroom_divisor;
		if (grown > std::numeric_limits<std::uint32_t>::max())
		{
			SDL_SetError("the palette would need %zu bytes", grown); // what the caller's once-per-streak report says
			return false;
		}
		if (m_palette != nullptr)
		{
			SDL_ReleaseGPUBuffer(m_device, m_palette); // deferred by SDL until last frame's reads are done
		}
		if (m_palette_transfer != nullptr)
		{
			SDL_ReleaseGPUTransferBuffer(m_device, m_palette_transfer);
		}
		m_palette_bytes = static_cast<std::uint32_t>(grown);
		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		info.size = m_palette_bytes;
		m_palette = SDL_CreateGPUBuffer(m_device, &info);
		SDL_GPUTransferBufferCreateInfo transfer{};
		transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transfer.size = m_palette_bytes;
		m_palette_transfer = SDL_CreateGPUTransferBuffer(m_device, &transfer);
		if (m_palette == nullptr || m_palette_transfer == nullptr)
		{
			m_palette_bytes = 0;
			return false; // the caller reports it, once per streak
		}
		return true;
	}

	void sdl_model::release_strip(cell_strip& strip)
	{
		for (SDL_GPUTexture** const texture : {&strip.colour, &strip.depth, &strip.resolve})
		{
			if (*texture != nullptr)
			{
				SDL_ReleaseGPUTexture(m_device, *texture);
				*texture = nullptr;
			}
		}
		strip.width = 0;
		strip.cell_side = 0;
	}

	bool sdl_model::ensure_strip(cell_strip& strip, int width, int cell_side)
	{
		if (strip.cell_side == cell_side && strip.width == width && strip.resolve != nullptr && strip.depth != nullptr)
		{
			return true;
		}
		release_strip(strip);
		const bool multisampled = m_sample_count != static_cast<std::uint32_t>(SDL_GPU_SAMPLECOUNT_1);
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.width = static_cast<std::uint32_t>(width);
		info.height = static_cast<std::uint32_t>(cell_side);
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		// the resolve: single-sampled, what straighten_row reads (drawn directly at 1x)
		info.format = atlas_format;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		strip.resolve = SDL_CreateGPUTexture(m_device, &info);
		if (multisampled)
		{
			info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			info.sample_count = static_cast<SDL_GPUSampleCount>(m_sample_count);
			strip.colour = SDL_CreateGPUTexture(m_device, &info);
		}
		info.format = depth_format;
		info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
		info.sample_count = static_cast<SDL_GPUSampleCount>(m_sample_count);
		strip.depth = SDL_CreateGPUTexture(m_device, &info);
		if (strip.resolve == nullptr || strip.depth == nullptr || (multisampled && strip.colour == nullptr))
		{
			release_strip(strip);
			return false;
		}
		strip.width = width;
		strip.cell_side = cell_side;
		return true;
	}

	std::size_t sdl_model::cells_per_page(int cell_side)
	{
		const std::size_t across = static_cast<std::size_t>(model_page_side / std::max(cell_side, 1));
		return across * across;
	}

	model_cell sdl_model::cell_at(std::size_t index, int cell_side, int page_side)
	{
		const std::size_t across = static_cast<std::size_t>(page_side / cell_side);
		const std::size_t per_page = across * across;
		const std::size_t local = index % per_page;
		const float texels_per_pixel = static_cast<float>(cell_side) / static_cast<float>(model_cell_width);
		model_cell cell{};
		cell.page = index / per_page;
		cell.source = rect{static_cast<int>(local % across) * cell_side, static_cast<int>(local / across) * cell_side,
		                   cell_side, cell_side};
		cell.anchor_x = static_cast<int>(std::lround(static_cast<float>(model_cell_anchor_x) * texels_per_pixel));
		cell.anchor_y = static_cast<int>(std::lround(static_cast<float>(model_cell_anchor_y) * texels_per_pixel));
		cell.texels_per_pixel = texels_per_pixel;
		return cell;
	}

	void sdl_model::draw_cell(SDL_GPUCommandBuffer* commands, SDL_GPURenderPass* pass, const model_draw& draw,
	                          const gpu_mesh& mesh, std::uint32_t palette_base, const model_cell& cell, int target_x,
	                          int target_y)
	{
		const SDL_GPUViewport viewport{static_cast<float>(target_x), static_cast<float>(target_y),
		                               static_cast<float>(cell.source.width), static_cast<float>(cell.source.height),
		                               0.0f, 1.0f};
		SDL_SetGPUViewport(pass, &viewport);
		const SDL_Rect scissor{target_x, target_y, cell.source.width, cell.source.height};
		SDL_SetGPUScissor(pass, &scissor);
		const model_math::mat4 view = model_view_rotation(draw.camera);
		vertex_params params{};
		params.view_x = row_of(view, 0);
		params.view_y = row_of(view, 1);
		params.view_z = row_of(view, 2);
		params.project = {draw.camera.px_per_metre * cell.texels_per_pixel, static_cast<float>(cell.anchor_x),
		                  static_cast<float>(cell.anchor_y), static_cast<float>(palette_base)};
		params.cell = {1.0f / static_cast<float>(cell.source.width), 1.0f / static_cast<float>(cell.source.height),
		               1.0f / model_depth_range_metres, 0.0f};
		// the body's own pieces: its joints only, and the zones the worn items above it cover dropped
		params.item = {mesh.joint_count, 0, draw.hidden_zones & model_hideable_zones, 0};
		bind_mesh(pass, mesh, draw.morph_weights, params);
		// the body's lights are the same for every piece; only the tint changes
		fragment_params shade{};
		for (std::size_t light = 0; light < max_model_lights; ++light)
		{
			const model_light& source = draw.lights[light];
			shade.light_direction[light] = {source.direction[0], source.direction[1], source.direction[2], 0.0f};
			shade.light_share[light] = {source.share[0], source.share[1], source.share[2], 0.0f};
		}
		shade.rig_key = {model_key_direction[0], model_key_direction[1], model_key_direction[2], model_key_strength};
		shade.rig_ambient = {model_ambient_strength, 0.0f, 0.0f, 0.0f};
		for (std::size_t index = 0; index < mesh.submeshes.size() && index < max_model_submeshes; ++index)
		{
			part_look look{};
			look.recolor = draw.recolor;
			draw_part(commands, pass, mesh.submeshes[index], look, draw.flat, params, shade);
		}
		// the overlays (the worn items) on the same palette
		for (const model_overlay& overlay : draw.overlay_span())
		{
			static_cast<void>(draw_overlay(commands, pass, draw, overlay, mesh, params, shade));
		}
	}

	void sdl_model::report_overlay_fault(model_mesh_id mesh, overlay_fault reason)
	{
		// once per (mesh, reason): a frame's worth of the same fault would flood the log
		const std::pair<model_mesh_id, overlay_fault> key{mesh, reason};
		if (std::ranges::find(m_overlay_faults, key) != m_overlay_faults.end())
		{
			return;
		}
		m_overlay_faults.push_back(key);
		constexpr std::array<std::string_view, 3> texts{"is not an uploaded mesh",
		                                                "holds a joint count other than the body's plus its tail",
		                                                "has tail joints outside the draw's palette"};
		log::warning("player models: overlay mesh {} {} (not drawn)", mesh, texts[static_cast<std::size_t>(reason)]);
	}

	bool sdl_model::draw_overlay(SDL_GPUCommandBuffer* commands, SDL_GPURenderPass* pass, const model_draw& draw,
	                             const model_overlay& overlay, const gpu_mesh& body, vertex_params& params,
	                             fragment_params& shade)
	{
		// a piece is posed by the body's palette: its joints are the body's, then tail_count of its own that the draw's
		// palette holds from tail_base on
		const bool known = overlay.mesh != no_model_mesh && overlay.mesh <= m_meshes.size();
		if (!known)
		{
			report_overlay_fault(overlay.mesh, overlay_fault::unknown_mesh);
			return false;
		}
		const gpu_mesh& piece = m_meshes[overlay.mesh - 1];
		if (piece.joint_count != body.joint_count + overlay.tail_count)
		{
			report_overlay_fault(overlay.mesh, overlay_fault::joint_count);
			return false;
		}
		if (overlay.tail_count != 0
		    && (overlay.tail_base < body.joint_count
		        || static_cast<std::size_t>(overlay.tail_base) + overlay.tail_count > draw.palette.size()))
		{
			report_overlay_fault(overlay.mesh, overlay_fault::tail_outside_palette);
			return false;
		}
		params.item = {body.joint_count, overlay.tail_base, overlay.hidden_zones & model_hideable_zones, 0};
		// the weights follow the body's key order, not the overlay's: the overlay takes none
		bind_mesh(pass, piece, model_morph_weights{}, params);
		const float rank_bias = static_cast<float>(overlay.rank) * model_rank_depth_bias_metres;
		// a piece may hold many submeshes, so the mask runs the width of its type, not max_model_submeshes
		for (std::size_t index = 0; index < piece.submeshes.size() && index < overlay_mask_bits; ++index)
		{
			if ((overlay.submesh_mask & (1U << index)) == 0)
			{
				continue;
			}
			part_look look{};
			look.tint = overlay.tint;
			if (index < max_model_submeshes && (overlay.tint_mask & (1U << index)) != 0)
			{
				look.item_tint = overlay.item_tint;
				look.exponent = overlay.tint_exponent[index];
			}
			look.rank_bias_metres = rank_bias;
			draw_part(commands, pass, piece.submeshes[index], look, draw.flat, params, shade);
		}
		return true;
	}

	void sdl_model::bind_mesh(SDL_GPURenderPass* pass, const gpu_mesh& mesh, const model_morph_weights& weights,
	                          vertex_params& params) const
	{
		// the key count rides view_x.w, 0 when no key is weighted, so an unweighted draw never reads the buffer; a mesh
		// without offsets binds the palette in their slot
		const bool weighted = mesh.morph != nullptr
		                      && std::ranges::any_of(std::span(weights).first(mesh.morph_count),
		                                             [](float weight) { return weight != 0.0f; });
		params.view_x[morph_count_lane] = weighted ? static_cast<float>(mesh.morph_count) : 0.0f;
		params.morph_weights = weighted ? weights : model_morph_weights{};
		SDL_GPUBuffer* const morph = mesh.morph != nullptr ? mesh.morph : m_palette;
		SDL_BindGPUVertexStorageBuffers(pass, morph_slot, &morph, 1);
		const SDL_GPUBufferBinding vertices{mesh.vertices, 0};
		SDL_BindGPUVertexBuffers(pass, 0, &vertices, 1);
		const SDL_GPUBufferBinding indices{mesh.indices, 0};
		SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
	}

	void sdl_model::draw_part(SDL_GPUCommandBuffer* commands, SDL_GPURenderPass* pass, const gpu_submesh& part,
	                          const part_look& look, bool flat, vertex_params& params, fragment_params& shade)
	{
		// per piece: cloth wins its hems against skin, and a higher rank wins against a lower one
		params.cell[depth_bias_lane] = part.depth_bias_metres + look.rank_bias_metres;
		SDL_PushGPUVertexUniformData(commands, 0, &params, sizeof(params));
		const std::array<SDL_GPUTextureSamplerBinding, fragment_samplers> bindings{
			{{part.texture, m_sampler}, {part.normal, m_sampler}, {part.mask, m_sampler}}};
		SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), fragment_samplers);
		const color& tint = look.tint;
		shade.tint = {static_cast<float>(tint.r) / channel_max, static_cast<float>(tint.g) / channel_max,
		              static_cast<float>(tint.b) / channel_max, flat ? flat_on : flat_off};
		shade.tint_offset = {look.item_tint.rgb[0], look.item_tint.rgb[1], look.item_tint.rgb[2],
		                     static_cast<float>(look.item_tint.mode)};
		shade.tint_curve = {look.exponent, 0.0f, 0.0f, 0.0f};
		shade.recolor_skin = look.recolor.skin;
		shade.recolor_underwear = look.recolor.underwear;
		SDL_PushGPUFragmentUniformData(commands, 0, &shade, sizeof(shade));
		SDL_DrawGPUIndexedPrimitives(pass, part.index_count, 1, part.first_index, 0, 0);
	}

	SDL_GPUTexture* sdl_model::create_page_texture()
	{
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = atlas_format;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = model_page_side;
		info.height = model_page_side;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		return SDL_CreateGPUTexture(m_device, &info);
	}

	std::size_t sdl_model::render(std::span<const model_draw> draws, std::span<model_cell> cells,
	                              std::span<SDL_GPUTexture* const> pages, int cell_side)
	{
		return render_rows(draws, cells, pages, cell_side, m_strip, model_page_side);
	}

	bool sdl_model::render_doll(const model_draw& draw, model_cell& cell, SDL_GPUTexture* target, int cell_side)
	{
		if (target == nullptr)
		{
			return false;
		}
		// one cell on a page exactly its size: the strip is one cell wide
		return render_rows(std::span<const model_draw>(&draw, 1), std::span<model_cell>(&cell, 1),
		                   std::span<SDL_GPUTexture* const>(&target, 1), cell_side, m_doll_strip, cell_side) == 1;
	}

	std::size_t sdl_model::render_rows(std::span<const model_draw> draws, std::span<model_cell> cells,
	                                   std::span<SDL_GPUTexture* const> pages, int cell_side, cell_strip& strip,
	                                   int strip_width)
	{
		if (!ready() || pages.empty() || cell_side <= 0 || cell_side > strip_width || strip_width > model_page_side)
		{
			return 0;
		}
		if (!ensure_strip(strip, strip_width, cell_side))
		{
			report_render_fault("the cell strip failed");
			return 0;
		}
		// which draws get a cell: those with a known mesh and a whole palette, in order, as many as the pages hold
		const std::size_t across = static_cast<std::size_t>(strip_width / cell_side);
		const std::size_t per_page = across * across;
		const std::size_t limit = std::min({draws.size(), cells.size(), per_page * pages.size()});
		std::size_t joints = 0;
		std::size_t drawn = 0;
		m_palette_bases.clear();
		for (std::size_t index = 0; index < limit; ++index)
		{
			const model_draw& draw = draws[index];
			// the body's joints, then any tail joints its worn items append: never fewer than the body's
			const bool known = draw.mesh != no_model_mesh && draw.mesh <= m_meshes.size() &&
			                   draw.palette.size() >= m_meshes[draw.mesh - 1].joint_count;
			if (!known)
			{
				break; // cells are handed out in draw order, so the first unusable draw ends the run
			}
			m_palette_bases.push_back(static_cast<std::uint32_t>(joints));
			joints += draw.palette.size();
			drawn = index + 1;
		}
		const std::size_t palette_bytes = joints * sizeof(model_math::mat4);
		if (drawn > 0 && !ensure_palette(palette_bytes))
		{
			report_render_fault("palette buffer failed");
			return 0;
		}
		SDL_GPUCommandBuffer* const commands = SDL_AcquireGPUCommandBuffer(m_device);
		if (commands == nullptr)
		{
			report_render_fault("no command buffer");
			return 0;
		}
		if (drawn > 0)
		{
			// the frame's palettes, every draw's skeleton after the last; the buffer is rewritten whole, so cycled
			auto* const mapped = static_cast<std::byte*>(SDL_MapGPUTransferBuffer(m_device, m_palette_transfer, true));
			if (mapped == nullptr)
			{
				report_render_fault("palette map failed");
				SDL_CancelGPUCommandBuffer(commands);
				return 0;
			}
			for (std::size_t index = 0; index < drawn; ++index)
			{
				const std::span<const std::byte> palette = std::as_bytes(draws[index].palette);
				std::memcpy(mapped + static_cast<std::size_t>(m_palette_bases[index]) * sizeof(model_math::mat4),
				            palette.data(), palette.size());
			}
			SDL_UnmapGPUTransferBuffer(m_device, m_palette_transfer);
			SDL_GPUCopyPass* const copy = SDL_BeginGPUCopyPass(commands);
			const SDL_GPUTransferBufferLocation source{m_palette_transfer, 0};
			const SDL_GPUBufferRegion region{m_palette, 0, static_cast<std::uint32_t>(palette_bytes)};
			SDL_UploadToGPUBuffer(copy, &source, &region, true);
			SDL_EndGPUCopyPass(copy);
		}
		// Row by row: the strip cleared (cycled: the last row's pass may still read it), the row's cells drawn into it
		// (4x, resolved), then the resolve straightened into its page row (the resolve is premultiplied on the rim;
		// every reader of a page takes straight alpha). A page's first row cycles the page, as its old cells may
		// still be sampled by last frame's draws; every cell this frame lands in a row written now.
		const bool multisampled = strip.colour != nullptr;
		for (std::size_t row_first = 0; row_first < drawn; row_first += across)
		{
			const std::size_t row_last = std::min(drawn, row_first + across);
			const bool page_start = row_first % per_page == 0;
			SDL_GPUColorTargetInfo colour{};
			colour.texture = multisampled ? strip.colour : strip.resolve;
			colour.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
			colour.load_op = SDL_GPU_LOADOP_CLEAR;
			colour.store_op = multisampled ? SDL_GPU_STOREOP_RESOLVE : SDL_GPU_STOREOP_STORE;
			colour.resolve_texture = multisampled ? strip.resolve : nullptr;
			colour.cycle = true;
			colour.cycle_resolve_texture = multisampled;
			SDL_GPUDepthStencilTargetInfo depth{};
			depth.texture = strip.depth;
			depth.clear_depth = depth_clear;
			depth.load_op = SDL_GPU_LOADOP_CLEAR;
			depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
			depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
			depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
			depth.cycle = true;
			SDL_GPURenderPass* const pass = SDL_BeginGPURenderPass(commands, &colour, 1, &depth);
			if (pass == nullptr)
			{
				report_render_fault("no render pass");
				SDL_CancelGPUCommandBuffer(commands);
				return 0;
			}
			SDL_BindGPUGraphicsPipeline(pass, m_pipeline);
			SDL_BindGPUVertexStorageBuffers(pass, 0, &m_palette, 1);
			for (std::size_t index = row_first; index < row_last; ++index)
			{
				cells[index] = cell_at(index, cell_side, strip_width);
				draw_cell(commands, pass, draws[index], m_meshes[draws[index].mesh - 1], m_palette_bases[index],
				          cells[index], static_cast<int>(index - row_first) * cell_side, 0);
			}
			SDL_EndGPURenderPass(pass);
			// the row's resolve, straight, into its page row (a row starts at the page's left edge)
			const model_cell& first_cell = cells[row_first];
			if (!straighten_row(commands, strip, pages[first_cell.page], first_cell.source.y,
			                    static_cast<int>(row_last - row_first) * cell_side, cell_side, page_start))
			{
				SDL_CancelGPUCommandBuffer(commands); // a row's cells would point at a page row never written
				return 0;
			}
		}
		if (!SDL_SubmitGPUCommandBuffer(commands))
		{
			report_render_fault("the pre-pass submit failed");
			return 0;
		}
		m_render_fault_logged = false; // a later failure starts a new streak, logged again
		return drawn;
	}

#ifdef DEF_CLAUDE_TESTING
	bool sdl_model::render_showcase(std::span<const model_draw> draws, std::span<model_cell> cells, int cell_side,
	                                std::size_t& drawn, std::vector<std::uint8_t>& rgba)
	{
		drawn = 0;
		if (!ready())
		{
			return false;
		}
		if (m_showcase == nullptr)
		{
			m_showcase = create_page_texture();
			if (m_showcase == nullptr)
			{
				return false;
			}
		}
		drawn = render(draws, cells, std::span<SDL_GPUTexture* const>(&m_showcase, 1), cell_side);
		if (!draws.empty() && drawn == 0)
		{
			return false; // nothing reached the page: reading it back would only show the clear
		}
		const std::uint32_t bytes = static_cast<std::uint32_t>(model_page_side) *
		                            static_cast<std::uint32_t>(model_page_side) * rgba_bytes_per_pixel;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = bytes;
		SDL_GPUTransferBuffer* const download = SDL_CreateGPUTransferBuffer(m_device, &info);
		SDL_GPUCommandBuffer* const commands = download != nullptr ? SDL_AcquireGPUCommandBuffer(m_device) : nullptr;
		if (commands == nullptr)
		{
			if (download != nullptr)
			{
				SDL_ReleaseGPUTransferBuffer(m_device, download);
			}
			return false;
		}
		SDL_GPUCopyPass* const copy = SDL_BeginGPUCopyPass(commands);
		SDL_GPUTextureRegion region{};
		region.texture = m_showcase;
		region.w = model_page_side;
		region.h = model_page_side;
		region.d = 1;
		SDL_GPUTextureTransferInfo target{};
		target.transfer_buffer = download;
		SDL_DownloadFromGPUTexture(copy, &region, &target);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence* const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
		bool ok = fence != nullptr && SDL_WaitForGPUFences(m_device, true, &fence, 1);
		if (fence != nullptr)
		{
			SDL_ReleaseGPUFence(m_device, fence);
		}
		const auto* const mapped = ok ? static_cast<const std::uint8_t*>(SDL_MapGPUTransferBuffer(m_device, download, false))
		                              : nullptr;
		ok = mapped != nullptr;
		if (ok)
		{
			rgba.assign(mapped, mapped + bytes);
			SDL_UnmapGPUTransferBuffer(m_device, download);
		}
		SDL_ReleaseGPUTransferBuffer(m_device, download);
		return ok;
	}
#endif
}
