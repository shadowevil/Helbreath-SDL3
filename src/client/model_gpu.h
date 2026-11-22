#pragma once

#include "model_lab.h"
#include "model_math.h"

#include <algorithm>
#include <array>
#include <cmath>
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
		// the body zone this vertex belongs to (glTF _COVER_ZONE, 0..max_cover_zone; 0 = none); wave 3 hides by it
		std::uint32_t cover_zone = 0;
		// glTF TANGENT (xyz + handedness w) for the normal map; (1,0,0,1) where the mesh has none
		std::array<float, 4> tangent{1.0f, 0.0f, 0.0f, 1.0f};
	};
	static_assert(sizeof(model_gpu_vertex) == 72, "skinned_mesh.hlsl vertex_input is 72 bytes");
	// zone ids are 0 (none) and 1..31, so a zone set fits one u32 mask
	inline constexpr std::uint32_t max_cover_zone = 31;

	// One embedded image (a material's base colour), decoded to RGBA8.
	struct model_gpu_image
	{
		std::vector<std::uint8_t> rgba;
		int width = 0;
		int height = 0;
	};

	// The material name the glb authors (the export's contract): the body, one material with its tint mask.
	inline constexpr std::string_view model_material_skin = "skin";
	// materials[0].extras key naming the glTF texture of the tint mask (R = skin region, G = underwear region)
	inline constexpr std::string_view model_tint_mask_extra = "tint_mask_texture";
	// materials[0].extras key holding each region's mean sRGB byte colour over the painted island texels
	inline constexpr std::string_view model_tint_means_extra = "tint_region_mean_rgb";
	inline constexpr std::string_view model_tint_region_skin = "skin";
	inline constexpr std::string_view model_tint_region_underwear = "underwear";

	// THE BODY RECOLOUR: the painted texture carries skin and underwear colours; two masks pick those regions out and a
	// Lab shift per region moves each toward its target, keeping every texel's shading (region_colour.py's look). Both
	// zero = the texture as painted. skinned_mesh.hlsl model_fragment_params recolor_* (keep in step).
	struct model_recolor
	{
		std::array<float, 4> skin{};      // L, a, b shift of the skin region; w unused
		std::array<float, 4> underwear{}; // the same for the underwear region

		[[nodiscard]] bool operator==(const model_recolor&) const = default;
	};

	// How far a garment's depth is pulled toward the camera, model metres: skin pokes through the hems by up to
	// 13 mm in deep hip bends (measured on the export), so cloth always wins there. Depth only: the outline holds.
	inline constexpr float model_cloth_depth_bias_metres = 0.015f;

	// THE WORN ITEM MESHES (3D items, dormant until items return): a draw carries one piece per equip slot as overlays on
	// the body's palette. The equip positions run 0..15 (shared/game/item.h equip_position), so a worn list has this
	// many slots.
	inline constexpr std::size_t model_worn_slot_count = 16;
	inline constexpr std::size_t max_model_overlays = model_worn_slot_count;
	// Each rank of an item draws this much nearer the camera (model metres) on top of the cloth bias, so a residual
	// poke of an inner layer through an outer one draws behind it (rank 0: the body).
	inline constexpr float model_rank_depth_bias_metres = 0.004f;
	// zone bit 0 is "no zone": never hidden, whatever a covers mask says
	inline constexpr std::uint32_t model_hideable_zones = ~1U;

	// How an item's colour reaches its albedo (item_art::tint_for's tint_spec; skinned_mesh.hlsl tint_offset.w).
	enum class model_tint_mode : std::uint8_t
	{
		none = 0,      // the texture as authored
		add = 1,       // signed offsets laid over the albedo (the 1999 item colour)
		luminance = 2, // the target hue at the texture's own brightness (tint_recolor::recolor_pixel)
	};
	// A tint offset as the fragment stage takes it: add = signed channels / 255; luminance = the target colour, 0..1
	struct model_tint
	{
		model_tint_mode mode = model_tint_mode::none;
		std::array<float, 3> rgb{};
		[[nodiscard]] bool operator==(const model_tint&) const = default;
	};

	// The CPU mirror of skinned_mesh.hlsl's apply_item_tint (the self-test holds it to tint_recolor::recolor_pixel):
	// `albedo` is the texel, 0..1; `exponent` is tint_recolor::luma_exponent of the texture's mean luminance.
	namespace model_tint_math
	{
		inline constexpr float luma_red = 0.3f; // the W3C "color" blend's weights, as tint_recolor.cpp
		inline constexpr float luma_green = 0.59f;
		inline constexpr float luma_blue = 0.11f;

		[[nodiscard]] inline float luminance(const std::array<float, 3>& c)
		{
			return luma_red * c[0] + luma_green * c[1] + luma_blue * c[2];
		}

		[[nodiscard]] inline std::array<float, 3> with_luminance(const std::array<float, 3>& c, float target)
		{
			constexpr float min_span = 1.0e-6f;
			const float shift = target - luminance(c);
			std::array<float, 3> out{c[0] + shift, c[1] + shift, c[2] + shift};
			const float lum = luminance(out);
			const float low = std::min({out[0], out[1], out[2]});
			const float high = std::max({out[0], out[1], out[2]});
			if (low < 0.0f)
			{
				const float span = std::max(lum - low, min_span);
				for (float& channel : out)
				{
					channel = lum + (channel - lum) * lum / span;
				}
			}
			if (high > 1.0f)
			{
				const float span = std::max(high - lum, min_span);
				for (float& channel : out)
				{
					channel = lum + (channel - lum) * (1.0f - lum) / span;
				}
			}
			return out;
		}

		[[nodiscard]] inline std::array<float, 3> apply(const model_tint& tint, float exponent,
		                                                const std::array<float, 3>& albedo)
		{
			std::array<float, 3> out = albedo;
			if (tint.mode == model_tint_mode::add)
			{
				for (std::size_t channel = 0; channel < out.size(); ++channel)
				{
					out[channel] = std::clamp(albedo[channel] + tint.rgb[channel], 0.0f, 1.0f);
				}
			}
			else if (tint.mode == model_tint_mode::luminance)
			{
				out = with_luminance(tint.rgb, std::pow(luminance(albedo), exponent));
				for (float& channel : out)
				{
					channel = std::clamp(channel, 0.0f, 1.0f);
				}
			}
			return out;
		}
	}

	// The CPU mirror of skinned_mesh.hlsl's apply_body_recolor (the self-test holds the two shifts and the passthrough to
	// it): the texel's Lab moved by each region's shift at its mask strength, L clamped to 0..100.
	namespace model_recolor_math
	{
		[[nodiscard]] inline std::array<float, 3> shift_between(const model_lab::lab& target, const model_lab::lab& mean)
		{
			return {target[0] - mean[0], target[1] - mean[1], target[2] - mean[2]};
		}

		[[nodiscard]] inline std::array<float, 3> apply(const model_recolor& recolor, float skin_mask, float underwear_mask,
		                                                const std::array<float, 3>& texel)
		{
			if (recolor == model_recolor{})
			{
				return texel; // the identity row: the texture as painted, bit for bit
			}
			model_lab::lab colour = model_lab::from_srgb(texel);
			for (std::size_t axis = 0; axis < colour.size(); ++axis)
			{
				colour[axis] += skin_mask * recolor.skin[axis] + underwear_mask * recolor.underwear[axis];
			}
			colour[0] = std::clamp(colour[0], 0.0f, model_lab::lightness_max);
			return model_lab::to_srgb(colour);
		}
	}

	// One run of the index list drawn with one material; image indexes the mesh's images, -1 = untextured.
	struct model_gpu_submesh
	{
		std::uint32_t first_index = 0;
		std::uint32_t index_count = 0;
		std::int32_t image = -1;
		std::int32_t normal_image = -1; // the tangent-space normal map; -1 = flat (the body alone carries one)
		std::int32_t mask_image = -1;   // the tint mask (R skin, G underwear); -1 = none (the body alone carries one)
		float depth_bias_metres = 0.0f; // toward the camera: model_cloth_depth_bias_metres on every non-skin piece
	};

	// A model's shape keys (glTF morph targets, by their extras.targetNames names): each a rest-space POSITION offset per
	// vertex, added before skinning at the draw's weight for it: pose correctives (data/player_models.json
	// "correctives"), weighted by the pose.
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

	// A model draws at most this many submeshes.
	inline constexpr std::size_t max_model_submeshes = 8;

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

	// THE FIXED RIG (lighting study 2026-11-16): the 1999 bake's ONE key fixed to the camera (the lit side stays
	// screen right while the figure turns) over a flat floor; Lambert in display space, no fill, no specular.
	// skinned_mesh.hlsl rig_key / rig_ambient (keep in step)
	// toward the key in view space (x right, y up, z toward the viewer), unit: 42 deg right of the view axis, 38 up
	inline constexpr std::array<float, 3> model_key_direction{0.5273f, 0.6157f, 0.5856f};
	inline constexpr float model_key_strength = 1.0f;
	// the floor every surface keeps (fitted 0.213)
	inline constexpr float model_ambient_strength = 0.21f;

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
