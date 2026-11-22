#pragma once

#include "model_gpu.h"
#include "model_lab.h"
#include "model_math.h"

#include "shared/util/claude_testing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// cgltf's document types, named only by the private parse stages below (player_model.cpp includes cgltf).
struct cgltf_data;
struct cgltf_primitive;
struct cgltf_animation_channel;
struct cgltf_image;

namespace hb::client
{

	class asset_archives;

	// models.hba: per sex, the model entry, camera pitch, px per metre, per-direction yaw offsets and the
	// entity_action -> clip map.
	constexpr std::string_view player_models_entry = "data/player_models.json";

	// A glTF 2.0 .glb player model, CPU side (models.hba models/player_<sex>.glb): the skinned mesh, its skeleton
	// and every animation clip, copied out of cgltf at load so nothing borrows the file afterwards. No GPU state.
	class player_model
	{
	public:
		static constexpr std::size_t influences_per_vertex = model_influences;
		// Joint indices are stored as u8, so a skeleton past this is refused at load.
		static constexpr std::size_t max_joints = 256;

		using vertex = model_gpu_vertex;

		// What a submesh is, beside its index range (gpu_submeshes(), same order): one per glTF primitive of every
		// mesh node bound to the skin, the body first in file order.
		struct submesh
		{
			std::string material; // the glTF material name ("skin"); empty when it has none
			std::string node;     // the mesh node's name ("body")
			std::string mesh;     // the glTF mesh's name
		};

		struct joint
		{
			std::string name;                 // the Mixamo bone name ("mixamorig:Hips")
			std::int32_t parent = -1;         // a joint index, or -1 for a skeleton root
			model_math::mat4 inverse_bind{};  // model space -> this joint's bind space
			model_math::joint_transform rest{}; // the node's own TRS: what an unanimated channel holds
			// Roots only: the world transform of the non-joint node above this joint (identity when none).
			model_math::mat4 root_parent_world{};
		};

		enum class interpolation : std::uint8_t
		{
			linear, // lerp for translation / scale, slerp for rotation
			step,   // hold each key until the next
		};

		// One animated property of one joint; empty times = the channel is not animated (the rest value holds).
		template <typename value_type>
		struct track
		{
			std::vector<float> times;
			std::vector<value_type> values; // one per time
			interpolation mode = interpolation::linear;
			float keys_per_second = 0.0f; // set at load: the key index guess (0 = binary search)
			bool constant = false;        // set at load: every value equal, so any time reads the first

			[[nodiscard]] bool empty() const
			{
				return times.empty();
			}
		};

		struct joint_tracks
		{
			track<model_math::vec3> translation;
			track<model_math::quat> rotation;
			track<model_math::vec3> scale;
		};

		struct clip
		{
			std::string name;
			float duration_seconds = 0.0f;   // the last key time over every channel
			std::vector<joint_tracks> joints; // one per skeleton joint, in joint order
		};

		// Reads and parses entry_path from the archive set; nullptr (logged) when absent or malformed.
		[[nodiscard]] static std::unique_ptr<player_model> load(const asset_archives& archives,
		                                                       std::string_view entry_path);

		// Parses a .glb held in memory; label names it in log lines. False (logged) on any fault, leaving the
		// model empty.
		[[nodiscard]] bool parse(std::span<const std::uint8_t> glb, std::string_view label);

		[[nodiscard]] std::span<const vertex> vertices() const
		{
			return m_vertices;
		}

		[[nodiscard]] std::span<const std::uint32_t> indices() const
		{
			return m_indices;
		}

		// The shape keys that move some vertex, in key order (a draw's model_morph_weights lanes): every skinned mesh's
		// targets by name, first seen first, at most max_model_morphs.
		[[nodiscard]] std::span<const std::string> morph_targets() const
		{
			return m_morph_targets;
		}

		// A shape key's place in morph_targets(), or -1 when the model has none of that name.
		[[nodiscard]] std::int32_t morph_slot(std::string_view name) const;

		// Each key's rest-space offset per vertex, vertex-major (model_gpu_mesh::morph_offsets), or empty: no keys.
		[[nodiscard]] std::span<const model_morph_offset> morph_offsets() const
		{
			return m_morph_offsets;
		}

		// vertex v's offset for key `slot` (a morph_targets() index)
		[[nodiscard]] const model_morph_offset& morph_offset(std::size_t vertex, std::size_t slot) const
		{
			return m_morph_offsets[vertex * m_morph_targets.size() + slot];
		}

		[[nodiscard]] std::span<const submesh> submeshes() const
		{
			return m_submeshes;
		}

		// Each submesh's index range and image, in submeshes() order.
		[[nodiscard]] std::span<const model_gpu_submesh> gpu_submeshes() const
		{
			return m_gpu_submeshes;
		}

		// The embedded base-colour images, decoded once at load (a submesh's image indexes them).
		[[nodiscard]] std::span<const model_gpu_image> images() const
		{
			return m_images;
		}

		// The whole mesh for the renderer's one upload; borrows this model.
		[[nodiscard]] model_gpu_mesh gpu_mesh() const;

		// The first submesh drawn with material, or -1.
		[[nodiscard]] std::int32_t find_submesh(std::string_view material) const;

		// The painted body's two tint regions, measured at load: the mask-weighted mean colour of each (the origin the
		// recolour's Lab shift starts from). A region the mask leaves empty, or a body with no mask, has none.
		struct tint_regions_info
		{
			bool has_skin = false;
			bool has_underwear = false;
			model_lab::lab skin{};
			model_lab::lab underwear{};
		};
		[[nodiscard]] const tint_regions_info& tint_regions() const
		{
			return m_tint_regions;
		}

		[[nodiscard]] std::span<const joint> joints() const
		{
			return m_joints;
		}

		// Joint indices with every parent before its children: the order globals are composed in.
		[[nodiscard]] std::span<const std::uint16_t> evaluation_order() const
		{
			return m_evaluation_order;
		}

		[[nodiscard]] std::span<const clip> clips() const
		{
			return m_clips;
		}

		// The clip named name, or nullptr.
		[[nodiscard]] const clip* find_clip(std::string_view name) const;

	private:
		void clear();

		// The parse stages, in order; each logs its own fault. node_to_joint: the skin joint per document node.
		[[nodiscard]] bool read_skeleton(const cgltf_data& data, const std::vector<std::int32_t>& node_to_joint,
		                                 std::string_view label);
		[[nodiscard]] bool build_evaluation_order(std::string_view label);
		[[nodiscard]] bool read_mesh(const cgltf_data& data, std::string_view label);
		// Per model key (m_morph_targets order): the primitive's target index for it, -1 when its mesh has none.
		using morph_targets_of_mesh = std::vector<std::int32_t>;
		// m_morph_targets: every skinned mesh's target names, first seen first (capped later, by drop_still_morphs)
		void read_morph_names(const cgltf_data& data);
		// The primitive's offsets for every model key appended to m_morph_offsets (zero for a key it lacks).
		[[nodiscard]] bool read_morph(const cgltf_primitive& primitive, const morph_targets_of_mesh& targets,
		                              std::size_t count, std::string_view node, std::string_view label);
		// m_morph_targets and m_morph_offsets without the keys that move nothing (both empty when none moves), then
		// the first max_model_morphs of those left (any past them logged and dropped)
		void drop_still_morphs(std::string_view label);
		[[nodiscard]] bool read_primitive(const cgltf_data& data, const cgltf_primitive& primitive,
		                                  std::string_view node, const morph_targets_of_mesh& targets,
		                                  std::string_view label);
		// The primitive's base-colour image, or its normal map when normal_map (decoded on its first use), or -1 when it
		// has none; false on a fault.
		[[nodiscard]] bool read_image(const cgltf_data& data, const cgltf_primitive& primitive, bool normal_map,
		                              std::int32_t& out, std::string_view label);
		// The primitive's tint mask image (material extras "tint_mask_texture": a glTF texture index), or -1 when its
		// material names none; false on a fault.
		[[nodiscard]] bool read_tint_mask(const cgltf_data& data, const cgltf_primitive& primitive, std::int32_t& out,
		                                  std::string_view label);
		// One document image decoded to RGBA8 on its first use (m_images index in out); what names it is for the log.
		[[nodiscard]] bool decode_image(const cgltf_data& data, const cgltf_image& image, std::string_view what,
		                                std::int32_t& out, std::string_view label);
		// m_tint_regions measured from the body's painted image under its mask (stride-sampled): the fallback for a
		// material that declares no tint_region_mean_rgb
		void measure_tint_regions(std::string_view label);
		[[nodiscard]] bool read_clips(const cgltf_data& data, const std::vector<std::int32_t>& node_to_joint,
		                              std::string_view label);
		[[nodiscard]] bool read_channel(const cgltf_data& data, const cgltf_animation_channel& channel,
		                                const std::vector<std::int32_t>& node_to_joint, clip& out,
		                                std::string_view label);

		std::vector<vertex> m_vertices;
		std::vector<std::uint32_t> m_indices;
		std::vector<std::string> m_morph_targets;
		std::vector<model_morph_offset> m_morph_offsets;
		std::vector<submesh> m_submeshes;
		std::vector<model_gpu_submesh> m_gpu_submeshes;
		std::vector<model_gpu_image> m_images;
		std::vector<std::int32_t> m_image_of_document; // per document image: its m_images index, -1 not yet read
		std::vector<joint> m_joints;
		std::vector<std::uint16_t> m_evaluation_order;
		std::vector<clip> m_clips;
		tint_regions_info m_tint_regions;
		bool m_tint_means_declared = false; // m_tint_regions came from the material's tint_region_mean_rgb
	};

#ifdef DEF_CLAUDE_TESTING
	// Loads both player models from the archive set and checks skeleton, clips, bind pose and sampling. Once per
	// process; each check logs its own ok / FAIL line, then one summary line.
	bool player_model_self_test(const asset_archives& archives);
#endif

} // namespace hb::client
