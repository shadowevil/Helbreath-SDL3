#pragma once

#include "model_gpu.h"
#include "renderer.h" // model_draw, model_cell
#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

struct SDL_GPUDevice;
struct SDL_GPUBuffer;
struct SDL_GPUTexture;
struct SDL_GPUTransferBuffer;
struct SDL_GPUGraphicsPipeline;
struct SDL_GPURenderPass;
struct SDL_GPUShader;
struct SDL_GPUSampler;
struct SDL_GPUCommandBuffer;

namespace hb::client
{
	struct graphics_shader;

	// The 3D player models' GPU half (wave 5), on the SDL renderer's own GPU device: each uploaded mesh's buffers and
	// textures, and the skinned-mesh pipeline (skinned_mesh.hlsl) that draws posed models into the square cells of
	// the atlas pages. A row of cells at a time is drawn into a strip, 4x multisampled where the device can (D16
	// depth), resolved and copied into its page row: the cells' edges are anti-aliased, so a page holds PREMULTIPLIED
	// colour (the resolve averages each edge with the clear). The pages are the SDL renderer's own target textures, BORROWED per
	// call: SDL creates and destroys them, so each is released exactly once (never here). Each frame's pre-pass goes
	// in its own command buffer, submitted before the renderer's, so the draws that sample a page always follow it on
	// the queue (sdl_grass's seam).
	class sdl_model
	{
	public:
		explicit sdl_model(SDL_GPUDevice* device);
		~sdl_model();
		sdl_model(const sdl_model&) = delete;
		sdl_model& operator=(const sdl_model&) = delete;

		// The pipeline and its depth target, built on first use; false (latched) when the device cannot run them.
		[[nodiscard]] bool ready();

		// Uploads a whole mesh once (vertices, indices, its images); no_model_mesh on failure.
		[[nodiscard]] model_mesh_id upload(const model_gpu_mesh& mesh);

		// How many cells of `cell_side` texels one page holds.
		[[nodiscard]] static std::size_t cells_per_page(int cell_side);

		// One pre-pass: each page cleared, then draws[i] posed into cell i (cells_per_page per page, in order), as many
		// as the pages hold. `pages`: model_page_side square RGBA8 target textures, borrowed for the call. Returns how
		// many were drawn; cells[i] is filled for each (cells must be at least that long).
		[[nodiscard]] std::size_t render(std::span<const model_draw> draws, std::span<model_cell> cells,
		                                 std::span<SDL_GPUTexture* const> pages, int cell_side);

#ifdef DEF_CLAUDE_TESTING
		// The bridge's showcase: render() into a private page, so the live pages the frame's queued body draws sample
		// are never touched, then that page read back (waits on the GPU). False on any failure, or nothing drawn.
		[[nodiscard]] bool render_showcase(std::span<const model_draw> draws, std::span<model_cell> cells,
		                                   int cell_side, std::size_t& drawn, std::vector<std::uint8_t>& rgba);
#endif

	private:
		static constexpr std::uint32_t vertex_storage_buffers = 1; // the bone palette
		static constexpr std::uint32_t vertex_uniform_buffers = 1;
		static constexpr std::uint32_t fragment_samplers = 1;      // the submesh's base colour
		static constexpr std::uint32_t fragment_uniform_buffers = 1;
		static constexpr std::uint32_t vertex_attributes = 5;      // position, normal, uv, joints, weights
		static constexpr float depth_clear = 1.0f;                 // the far plane: every model fragment is nearer
		// a buffer made bigger takes half again what it needs, so a growing crowd does not remake it every frame
		static constexpr std::size_t headroom_divisor = 2;

		// skinned_mesh.hlsl model_vertex_params / model_fragment_params
		struct vertex_params
		{
			std::array<float, 4> view_x{};
			std::array<float, 4> view_y{};
			std::array<float, 4> view_z{};
			std::array<float, 4> project{};
			std::array<float, 4> cell{};
		};
		static_assert(sizeof(vertex_params) == 80, "skinned_mesh.hlsl model_vertex_params is 80 bytes");
		struct fragment_params
		{
			std::array<float, 4> tint{};
			std::array<std::array<float, 4>, max_model_lights> light_direction{}; // xyz; w unused
			std::array<std::array<float, 4>, max_model_lights> light_share{};     // rgb; a unused
		};
		static_assert(sizeof(fragment_params) == 16 * (1 + 2 * max_model_lights),
		              "skinned_mesh.hlsl model_fragment_params is a tint line, then a direction and a share per light");
		// model_straighten.hlsl straighten_params
		struct straighten_params
		{
			std::array<float, 4> row{}; // x, y, width, cell side (page px)
		};
		static_assert(sizeof(straighten_params) == 16, "model_straighten.hlsl straighten_params is one float4");

		// one submesh's GPU form: its index range and the texture it samples (the white stand-in when untextured)
		struct gpu_submesh
		{
			std::uint32_t first_index = 0;
			std::uint32_t index_count = 0;
			SDL_GPUTexture* texture = nullptr;
			float depth_bias_metres = 0.0f;
		};
		struct gpu_mesh
		{
			SDL_GPUBuffer* vertices = nullptr;
			SDL_GPUBuffer* indices = nullptr;
			std::vector<SDL_GPUTexture*> textures; // owned: one per image
			std::vector<gpu_submesh> submeshes;
			std::uint32_t joint_count = 0;
		};

		// what one shader stage binds (SDL_GPUShaderCreateInfo's counts)
		struct shader_resources
		{
			std::uint32_t samplers = 0;
			std::uint32_t storage_buffers = 0;
			std::uint32_t uniform_buffers = 0;
		};
		[[nodiscard]] SDL_GPUShader* create_shader(const graphics_shader& shader, bool vertex_stage,
		                                           const shader_resources& resources);
		[[nodiscard]] bool create_pipeline();
		// model_straighten.hlsl: no vertex input, one sampled texture and one uniform line in the fragment stage
		[[nodiscard]] bool create_straighten_pipeline();
		// The row just resolved into the strip, straightened into its page row at `row_y`, `row_width` x cell_side;
		// a page's first row cycles and clears the page (last frame's draws may still read its old cells). False
		// when the pass could not begin: the frame is cancelled, as for the cells' own pass.
		[[nodiscard]] bool straighten_row(SDL_GPUCommandBuffer* commands, SDL_GPUTexture* page, int row_y, int row_width,
		                    int cell_side, bool page_start);
		[[nodiscard]] bool create_targets();
		// A page-sized colour target: drawn by the pipeline, then read back (the showcase).
		[[nodiscard]] SDL_GPUTexture* create_page_texture();
		// `mipmapped`: every level down to 1x1 (filled by SDL_GenerateMipmapsForGPUTexture after the upload)
		[[nodiscard]] SDL_GPUTexture* create_sampled_texture(int width, int height, bool mipmapped);
		[[nodiscard]] static std::uint32_t mip_levels(int width, int height);
		// A failure is logged once per streak: the first frame it happens, again only after a frame that succeeded.
		void report_render_fault(std::string_view what);
		[[nodiscard]] bool ensure_palette(std::size_t bytes);
		void release_mesh(gpu_mesh& mesh);
		// one cell, drawn at (target_x, target_y) of the bound target (the strip), its size and anchor the cell's
		void draw_cell(SDL_GPUCommandBuffer* commands, SDL_GPURenderPass* pass, const model_draw& draw,
		               const gpu_mesh& mesh, std::uint32_t palette_base, const model_cell& cell, int target_x,
		               int target_y);
		static void bind_mesh(SDL_GPURenderPass* pass, const gpu_mesh& mesh);
		// one submesh of the bound mesh, with its depth bias and tint, under the cell's camera and lights
		void draw_part(SDL_GPUCommandBuffer* commands, SDL_GPURenderPass* pass, const gpu_submesh& part,
		               const color& tint, bool flat, vertex_params& params, fragment_params& shade);
		// The strip one row of cells is drawn in: model_page_side x cell_side, multisampled colour and depth and its
		// single-sample resolve (what straighten_row reads). Remade when the cell size changes.
		[[nodiscard]] bool ensure_strip(int cell_side);
		void release_strip();
		[[nodiscard]] static model_cell cell_at(std::size_t index, int cell_side);

		SDL_GPUDevice* m_device = nullptr;
		bool m_failed = false;
		SDL_GPUGraphicsPipeline* m_pipeline = nullptr;
		SDL_GPUGraphicsPipeline* m_straighten = nullptr;
		SDL_GPUSampler* m_sampler = nullptr;
		bool m_render_fault_logged = false;
		SDL_GPUTexture* m_white = nullptr; // the 1x1 base colour of an untextured submesh
		std::uint32_t m_sample_count = 0;  // an SDL_GPUSampleCount: 4x where the device takes it, else 1x
		SDL_GPUTexture* m_strip_colour = nullptr;  // multisampled (nullptr at 1x: the resolve is drawn directly)
		SDL_GPUTexture* m_strip_depth = nullptr;
		SDL_GPUTexture* m_strip_resolve = nullptr;
		int m_strip_cell_side = 0;
#ifdef DEF_CLAUDE_TESTING
		SDL_GPUTexture* m_showcase = nullptr; // owned: the bridge's showcase target, made on its first use
#endif

		std::vector<gpu_mesh> m_meshes; // a model_mesh_id is its index + 1
		SDL_GPUBuffer* m_palette = nullptr;
		std::uint32_t m_palette_bytes = 0;
		SDL_GPUTransferBuffer* m_palette_transfer = nullptr;
		std::vector<std::uint32_t> m_palette_bases; // this frame's: each draw's first joint in the palette
	};
}
