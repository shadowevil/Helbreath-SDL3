#pragma once

#include "model_math.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace hb::client
{
	// The 3D player models' GPU data (wave 5): what the loader hands the renderer, laid out as
	// shaders/skinned_mesh.hlsl reads it (keep in step). Free of SDL, like grass_gpu.h.

	// Skinning takes this many joint influences per vertex (JOINTS_0 / WEIGHTS_0 only; the export caps it).
	inline constexpr std::size_t model_influences = 4;

	// One skinned vertex, interleaved for a single upload; uv is 0 where the mesh has none (the body).
	struct model_gpu_vertex
	{
		model_math::vec3 position{};
		model_math::vec3 normal{};
		std::array<float, 2> uv{};
		std::array<std::uint8_t, model_influences> joints{};
		std::array<float, model_influences> weights{};
	};
	static_assert(sizeof(model_gpu_vertex) == 52, "skinned_mesh.hlsl vertex_input is 52 bytes");

	// One embedded image (a material's base colour), decoded to RGBA8.
	struct model_gpu_image
	{
		std::vector<std::uint8_t> rgba;
		int width = 0;
		int height = 0;
	};

	// The material names the glb authors (the export's contract): the body, and the underwear pieces it wears.
	inline constexpr std::string_view model_material_skin = "skin";
	inline constexpr std::string_view model_material_underwear_top = "underwear_top";       // female only
	inline constexpr std::string_view model_material_underwear_bottom = "underwear_bottom";
	// the 3D hair's material (models/hair_<sex>.glb, every style's piece): tinted by the hair colour
	inline constexpr std::string_view model_material_hair = "hair";

	// How far a garment's depth is pulled toward the camera, model metres: skin pokes through the hems by up to
	// 13 mm in deep hip bends (measured on the export), so cloth always wins there. Depth only: the outline holds.
	inline constexpr float model_cloth_depth_bias_metres = 0.015f;

	// One run of the index list drawn with one material; image indexes the mesh's images, -1 = untextured.
	struct model_gpu_submesh
	{
		std::uint32_t first_index = 0;
		std::uint32_t index_count = 0;
		std::int32_t image = -1;
		float depth_bias_metres = 0.0f; // toward the camera: model_cloth_depth_bias_metres on every non-skin piece
	};

	// A model's shape keys (glTF morph targets, by their extras.targetNames names): each a rest-space POSITION offset per
	// vertex, added before skinning at the draw's weight for it. The doll pose's key, which only the character sheet's
	// doll weights; the others are pose correctives (data/player_models.json "correctives"), weighted by the pose.
	inline constexpr std::string_view model_morph_doll = "doll_groin";
	// the shape keys one model carries, at most: skinned_mesh.hlsl's MAX_MODEL_MORPHS (keep in step), one weight lane each
	inline constexpr std::size_t max_model_morphs = 4;
	// a draw's weight per shape key, in the mesh's key order (player_model::morph_targets); all 0 reads no offset
	using model_morph_weights = std::array<float, max_model_morphs>;
	// one vertex's offset for one key as skinned_mesh.hlsl reads it (a float4, w unused); zero on a piece without it
	using model_morph_offset = std::array<float, 4>;

	// A whole model to upload once: borrowed for the call only.
	struct model_gpu_mesh
	{
		// vertex-major: vertex v's offset for key k at [v * morph_count + k] (a vertex's keys side by side, so a draw
		// weighting several reads them together); empty when the model has no key that moves anything
		std::span<const model_morph_offset> morph_offsets;
		std::uint32_t morph_count = 0;
		std::span<const model_gpu_vertex> vertices;
		std::span<const std::uint32_t> indices;
		std::span<const model_gpu_submesh> submeshes;
		std::span<const model_gpu_image> images;
		std::uint32_t joint_count = 0;
	};

	// The renderer's name for an uploaded mesh; 0 = none (the upload failed or the backend has no model path).
	using model_mesh_id = std::uint32_t;
	inline constexpr model_mesh_id no_model_mesh = 0;

	// A model draws at most this many submeshes: the per-instance tints and the visibility mask's bits.
	inline constexpr std::size_t max_model_submeshes = 8;
	inline constexpr std::uint32_t all_model_submeshes = (1U << max_model_submeshes) - 1;

	// THE POINT LIGHTS (wave 7b): a body is shaded from at most this many nearby lights (lamps, spell light), the
	// strongest; skinned_mesh.hlsl model_fragment_params holds this many (keep in step).
	inline constexpr std::size_t max_model_lights = 4;
	// One of them, as the cell is lit: the unit direction toward it in view space (x right, y up, z toward the
	// viewer), and the share of the light reaching the body that it brings, per channel (0..1, the shares summing to
	// at most 1; all zero = unused). The world light layer still sets HOW bright the body is (the composite multiplies
	// by it, as for a sprite); a share only moves that light to the side facing its source.
	struct model_light
	{
		std::array<float, 3> direction{};
		std::array<float, 3> share{};
	};
	// where a light is aimed at on the body: the model origin is the feet, so about the waist of a 1.76 m figure
	inline constexpr float model_light_aim_metres = 1.0f;

	// THE CELL: one posed model's box, in WORLD px. 1.76 m at 33.25 px/m is ~59 px tall; the cell leaves room for a
	// raised arm, a lunge, a body lying down. It is rendered at the window's resolution (the world layer's upscale
	// factor), so its texels are cell_side / model_cell_width per world px, and composited over the upscaled world.
	inline constexpr int model_cell_width = 128;
	inline constexpr int model_cell_height = 128;
	inline constexpr int model_cell_anchor_x = 64;  // the feet (the model origin) in the cell
	inline constexpr int model_cell_anchor_y = 108;
	// ONE atlas page, square (16 MB of RGBA8): a crowd adds pages, so a body never falls back for want of room
	inline constexpr int model_page_side = 2048;
	// the depth range a cell keeps, metres either side of the model origin (a body lying down reaches ~1.8 m)
	inline constexpr float model_depth_range_metres = 6.0f;

	// The orthographic camera one cell is drawn with (data/player_models.json, per sex).
	struct model_camera
	{
		float pitch_degrees = 27.0f;  // how far the view looks down
		float yaw_degrees = 0.0f;     // the figure's turn about its up axis; 0 faces the viewer (south)
		float px_per_metre = 33.25f;
	};

	// The view rotation (model metres -> view metres: x right, y up, z toward the viewer): yaw about Y, then pitch
	// about X, so a positive pitch shows the top of the head and puts what is in front of the figure lower on screen.
	[[nodiscard]] inline model_math::mat4 model_view_rotation(const model_camera& camera)
	{
		constexpr float degrees_to_radians = 3.14159265358979f / 180.0f;
		const model_math::vec3 up{0.0f, 1.0f, 0.0f};
		const model_math::vec3 right{1.0f, 0.0f, 0.0f};
		model_math::joint_transform yaw{};
		yaw.rotation = model_math::axis_angle(up, camera.yaw_degrees * degrees_to_radians);
		model_math::joint_transform pitch{};
		pitch.rotation = model_math::axis_angle(right, camera.pitch_degrees * degrees_to_radians);
		return model_math::multiply(model_math::from_transform(pitch), model_math::from_transform(yaw));
	}

} // namespace hb::client
