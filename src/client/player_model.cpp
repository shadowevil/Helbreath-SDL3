#include "player_model.h"

#include "asset_archives.h"

#include "shared/util/log.h"

#include <cgltf/cgltf.h>
#include <nlohmann/json.hpp>
#include <stb/stb_image.h>

#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	// cgltf adapters: private to this file so cgltf's C types never reach player_model.h.
	namespace
	{
		namespace math = model_math;

		constexpr std::size_t vec3_floats = 3;
		constexpr std::size_t quat_floats = 4;
		constexpr std::size_t triangle_corners = 3;
		// A CUBICSPLINE key stores in-tangent, value, out-tangent; only the value is kept (sampled as LINEAR).
		constexpr std::size_t cubic_values_per_key = 3;
		constexpr std::size_t cubic_value_slot = 1;
		constexpr int rgba_channels = 4; // every embedded image decodes to RGBA8
		constexpr std::size_t byte_values = 256;
		constexpr float byte_max = 255.0f;
		constexpr std::size_t mask_channels = 2; // the tint mask's R (skin) and G (underwear)
		constexpr std::size_t rgb_components = 3;
		// the region means read every Nth texel each way: a mean over ~a quarter million texels is the same to a
		// tenth of a Lab unit, and a Debug load stays quick
		constexpr std::size_t tint_measure_stride = 4;
		constexpr double min_region_weight = 1.0; // a region lighter than this in total is empty (region_colour.py)
		constexpr float tint_measure_report_ms = 250.0f; // a load-time bake reports only past this

		using document = std::unique_ptr<cgltf_data, decltype(&cgltf_free)>;

		[[nodiscard]] std::string node_name(const cgltf_node* node)
		{
			return node != nullptr && node->name != nullptr ? std::string(node->name) : std::string();
		}

		[[nodiscard]] bool read_value(const cgltf_accessor* accessor, std::size_t index, math::vec3& out)
		{
			std::array<float, vec3_floats> raw{};
			if (!cgltf_accessor_read_float(accessor, index, raw.data(), raw.size()))
			{
				return false;
			}
			out = {raw[0], raw[1], raw[2]};
			return true;
		}

		[[nodiscard]] bool read_value(const cgltf_accessor* accessor, std::size_t index, math::quat& out)
		{
			std::array<float, quat_floats> raw{};
			if (!cgltf_accessor_read_float(accessor, index, raw.data(), raw.size()))
			{
				return false;
			}
			out = math::normalize({raw[0], raw[1], raw[2], raw[3]});
			return true;
		}

		[[nodiscard]] bool same_value(const math::vec3& a, const math::vec3& b)
		{
			return a.x == b.x && a.y == b.y && a.z == b.z;
		}

		[[nodiscard]] bool same_value(const math::quat& a, const math::quat& b)
		{
			return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
		}

		// Below this a track's keys share one instant: no usable key rate, so the sampler searches.
		constexpr float min_key_span_seconds = 1.0e-6f;

		// The sampler's shortcuts: the key rate and whether the track never changes.
		template <typename value_type>
		void finish_track(player_model::track<value_type>& out)
		{
			const std::size_t count = out.times.size();
			const float span = out.times.back() - out.times.front();
			out.keys_per_second =
				count > 1 && span >= min_key_span_seconds ? static_cast<float>(count - 1) / span : 0.0f;
			out.constant = std::ranges::all_of(out.values, [&out](const value_type& value)
			                                   { return same_value(value, out.values.front()); });
		}

		// One sampler's keys into out, stretching duration to its last key; false (logged) on a malformed sampler.
		template <typename value_type>
		[[nodiscard]] bool read_track(const cgltf_animation_sampler& sampler, player_model::track<value_type>& out,
		                              float& duration, std::string_view label, std::string_view clip_name)
		{
			const cgltf_accessor* input = sampler.input;
			const cgltf_accessor* output = sampler.output;
			const bool cubic = sampler.interpolation == cgltf_interpolation_type_cubic_spline;
			const std::size_t per_key = cubic ? cubic_values_per_key : 1;
			if (input == nullptr || output == nullptr || input->count == 0 || output->count != input->count * per_key)
			{
				log::error("player model {}: clip {} has a sampler whose keys and values do not match", label, clip_name);
				return false;
			}
			out.mode = sampler.interpolation == cgltf_interpolation_type_step ? player_model::interpolation::step
			                                                                    : player_model::interpolation::linear;
			out.times.resize(input->count);
			out.values.resize(input->count);
			for (std::size_t key = 0; key < input->count; ++key)
			{
				const std::size_t slot = key * per_key + (cubic ? cubic_value_slot : 0);
				if (!cgltf_accessor_read_float(input, key, &out.times[key], 1) || !read_value(output, slot, out.values[key]))
				{
					log::error("player model {}: clip {} has an unreadable key", label, clip_name);
					return false;
				}
				// a NaN would pass the order test below and send the sampler's key search past the end
				if (!std::isfinite(out.times[key]))
				{
					log::error("player model {}: clip {} has a non-finite key time", label, clip_name);
					return false;
				}
				if (key > 0 && out.times[key] < out.times[key - 1])
				{
					log::error("player model {}: clip {} has key times out of order", label, clip_name);
					return false;
				}
			}
			duration = std::max(duration, out.times.back());
			finish_track(out);
			return true;
		}

		// The custom vertex attribute naming a vertex's body zone (UNSIGNED_BYTE, SCALAR; absent = zone 0).
		constexpr std::string_view cover_zone_attribute = "_COVER_ZONE";

		// The primitive's _COVER_ZONE accessor, or nullptr when it has none or a wrong shape (logged, ignored).
		[[nodiscard]] const cgltf_accessor* find_cover_zone(const cgltf_primitive& primitive, std::size_t count,
		                                                    std::string_view node, std::string_view label)
		{
			for (std::size_t index = 0; index < primitive.attributes_count; ++index)
			{
				const cgltf_attribute& attribute = primitive.attributes[index];
				if (attribute.name == nullptr || attribute.name != cover_zone_attribute)
				{
					continue;
				}
				const cgltf_accessor* accessor = attribute.data;
				if (accessor == nullptr || accessor->component_type != cgltf_component_type_r_8u
				    || accessor->type != cgltf_type_scalar || accessor->count != count)
				{
					log::warning("player model {}: {} of {} is not one u8 per vertex (ignored)", label,
					             cover_zone_attribute, node);
					return nullptr;
				}
				return accessor;
			}
			return nullptr;
		}

		// The material's {"skin": [r, g, b], "underwear": [r, g, b]} (sRGB bytes, 0..255 floats, over the painted island
		// texels only) into regions as Lab means; false when absent or malformed (both regions are needed).
		[[nodiscard]] bool read_declared_means(const nlohmann::json& extras, player_model::tint_regions_info& regions)
		{
			const auto declared = extras.find(model_tint_means_extra);
			if (declared == extras.end() || !declared->is_object())
			{
				return false;
			}
			const auto read = [&declared](std::string_view region, model_lab::lab& out)
			{
				const auto found = declared->find(region);
				if (found == declared->end() || !found->is_array() || found->size() != rgb_components
				    || !std::ranges::all_of(*found, [](const nlohmann::json& v) { return v.is_number(); }))
				{
					return false;
				}
				const model_lab::rgb encoded{(*found)[0].get<float>() / byte_max, (*found)[1].get<float>() / byte_max,
				                             (*found)[2].get<float>() / byte_max};
				out = model_lab::from_srgb(encoded);
				return true;
			};
			regions.has_skin = read(model_tint_region_skin, regions.skin);
			regions.has_underwear = read(model_tint_region_underwear, regions.underwear);
			return regions.has_skin && regions.has_underwear;
		}

		// Skin joint index per document node (-1 for a node outside the skeleton).
		[[nodiscard]] std::vector<std::int32_t> map_nodes_to_joints(const cgltf_data& data, const cgltf_skin& skin)
		{
			std::vector<std::int32_t> node_to_joint(data.nodes_count, -1);
			for (std::size_t index = 0; index < skin.joints_count; ++index)
			{
				node_to_joint[cgltf_node_index(&data, skin.joints[index])] = static_cast<std::int32_t>(index);
			}
			return node_to_joint;
		}

		// Whether any ancestor of node (the node itself excluded) is a skeleton joint.
		[[nodiscard]] bool has_joint_ancestor(const cgltf_data& data, const cgltf_node* node,
		                                      const std::vector<std::int32_t>& node_to_joint)
		{
			for (const cgltf_node* walk = node->parent; walk != nullptr; walk = walk->parent)
			{
				if (node_to_joint[cgltf_node_index(&data, walk)] >= 0)
				{
					return true;
				}
			}
			return false;
		}
	}

	std::unique_ptr<player_model> player_model::load(const asset_archives& archives, std::string_view entry_path)
	{
		const std::vector<std::uint8_t> bytes = archives.read_data(entry_path);
		if (bytes.empty())
		{
			log::warning("player model: no {} in the archive set", entry_path);
			return nullptr;
		}
		std::unique_ptr<player_model> model = std::make_unique<player_model>();
		if (!model->parse(bytes, entry_path))
		{
			return nullptr;
		}
		return model;
	}

	const player_model::clip* player_model::find_clip(std::string_view name) const
	{
		for (const clip& candidate : m_clips)
		{
			if (candidate.name == name)
			{
				return &candidate;
			}
		}
		return nullptr;
	}

	void player_model::clear()
	{
		m_vertices.clear();
		m_indices.clear();
		m_morph_targets.clear();
		m_morph_offsets.clear();
		m_submeshes.clear();
		m_gpu_submeshes.clear();
		m_images.clear();
		m_image_of_document.clear();
		m_joints.clear();
		m_evaluation_order.clear();
		m_clips.clear();
		m_tint_regions = {};
		m_tint_means_declared = false;
	}

	bool player_model::parse(std::span<const std::uint8_t> glb, std::string_view label)
	{
		clear();
		cgltf_options options{};
		options.type = cgltf_file_type_glb;
		cgltf_data* raw = nullptr;
		const cgltf_result parsed = cgltf_parse(&options, glb.data(), glb.size(), &raw);
		document doc(raw, &cgltf_free); // the BIN chunk borrows glb, which outlives doc
		if (parsed != cgltf_result_success)
		{
			log::error("player model {}: not a readable .glb (cgltf result {})", label, static_cast<std::int32_t>(parsed));
			return false;
		}
		for (std::size_t index = 0; index < doc->buffers_count; ++index)
		{
			if (doc->buffers[index].uri != nullptr)
			{
				log::error("player model {}: buffer {} is external; a .glb must carry its data", label, index);
				return false;
			}
		}
		const cgltf_result loaded = cgltf_load_buffers(&options, doc.get(), nullptr);
		const cgltf_result valid = loaded == cgltf_result_success ? cgltf_validate(doc.get()) : loaded;
		if (valid != cgltf_result_success)
		{
			log::error("player model {}: invalid glTF data (cgltf result {})", label, static_cast<std::int32_t>(valid));
			return false;
		}
		if (doc->skins_count != 1 || doc->skins[0].joints_count == 0)
		{
			// every mesh shares one skeleton: a second skin would be a second set of joints to pose
			log::error("player model {}: {} skins; a player model has exactly one", label, doc->skins_count);
			return false;
		}
		const std::vector<std::int32_t> node_to_joint = map_nodes_to_joints(*doc, doc->skins[0]);
		if (!read_skeleton(*doc, node_to_joint, label) || !read_mesh(*doc, label) ||
		    !read_clips(*doc, node_to_joint, label))
		{
			clear();
			return false;
		}
		return true;
	}

	bool player_model::read_skeleton(const cgltf_data& data, const std::vector<std::int32_t>& node_to_joint,
	                                 std::string_view label)
	{
		const cgltf_skin& skin = data.skins[0];
		if (skin.joints_count > max_joints)
		{
			log::error("player model {}: {} joints, more than the {} a u8 joint index holds", label, skin.joints_count,
			           max_joints);
			return false;
		}
		const cgltf_accessor* inverse_binds = skin.inverse_bind_matrices;
		if (inverse_binds != nullptr && inverse_binds->count < skin.joints_count)
		{
			log::error("player model {}: fewer inverse bind matrices than joints", label);
			return false;
		}
		m_joints.resize(skin.joints_count);
		for (std::size_t index = 0; index < skin.joints_count; ++index)
		{
			const cgltf_node* node = skin.joints[index];
			joint& out = m_joints[index];
			out.name = node_name(node);
			if (node->has_matrix)
			{
				log::error("player model {}: joint {} uses a matrix, not translation / rotation / scale", label, out.name);
				return false;
			}
			if (node->has_translation)
			{
				out.rest.translation = {node->translation[0], node->translation[1], node->translation[2]};
			}
			if (node->has_rotation)
			{
				out.rest.rotation = math::normalize({node->rotation[0], node->rotation[1], node->rotation[2],
				                                     node->rotation[3]});
			}
			if (node->has_scale)
			{
				out.rest.scale = {node->scale[0], node->scale[1], node->scale[2]};
			}
			if (node->parent != nullptr)
			{
				out.parent = node_to_joint[cgltf_node_index(&data, node->parent)];
			}
			if (out.parent < 0 && node->parent != nullptr)
			{
				if (has_joint_ancestor(data, node->parent, node_to_joint))
				{
					log::error("player model {}: joint {} hangs under a non-joint node inside the skeleton", label,
					           out.name);
					return false;
				}
				cgltf_node_transform_world(node->parent, out.root_parent_world.m.data());
			}
			if (inverse_binds != nullptr && !cgltf_accessor_read_float(inverse_binds, index, out.inverse_bind.m.data(),
			                                                           out.inverse_bind.m.size()))
			{
				log::error("player model {}: joint {} has an unreadable inverse bind matrix", label, out.name);
				return false;
			}
		}
		return build_evaluation_order(label);
	}

	bool player_model::build_evaluation_order(std::string_view label)
	{
		std::vector<bool> placed(m_joints.size(), false);
		m_evaluation_order.reserve(m_joints.size());
		while (m_evaluation_order.size() < m_joints.size())
		{
			const std::size_t before = m_evaluation_order.size();
			for (std::size_t index = 0; index < m_joints.size(); ++index)
			{
				const std::int32_t parent = m_joints[index].parent;
				if (!placed[index] && (parent < 0 || placed[static_cast<std::size_t>(parent)]))
				{
					placed[index] = true;
					m_evaluation_order.push_back(static_cast<std::uint16_t>(index));
				}
			}
			if (m_evaluation_order.size() == before)
			{
				log::error("player model {}: the joint hierarchy has a cycle", label);
				return false;
			}
		}
		return true;
	}

	bool player_model::read_mesh(const cgltf_data& data, std::string_view label)
	{
		// every mesh node bound to the skin, in file order: the body, then what it wears (later gear)
		m_image_of_document.assign(data.images_count, -1);
		read_morph_names(data);
		for (std::size_t index = 0; index < data.nodes_count; ++index)
		{
			const cgltf_node& node = data.nodes[index];
			if (node.mesh == nullptr || node.skin != &data.skins[0])
			{
				continue;
			}
			// the shape keys by name (extras.targetNames): a mesh's targets are shared by its primitives
			morph_targets_of_mesh targets(m_morph_targets.size(), -1);
			for (std::size_t target = 0; target < node.mesh->target_names_count; ++target)
			{
				const std::int32_t slot =
					node.mesh->target_names[target] != nullptr ? morph_slot(node.mesh->target_names[target]) : -1;
				if (slot >= 0)
				{
					targets[static_cast<std::size_t>(slot)] = static_cast<std::int32_t>(target);
				}
			}
			for (std::size_t primitive = 0; primitive < node.mesh->primitives_count; ++primitive)
			{
				if (!read_primitive(data, node.mesh->primitives[primitive], node_name(&node), targets, label))
				{
					return false;
				}
				m_submeshes.back().mesh = node.mesh->name != nullptr ? std::string(node.mesh->name) : std::string();
			}
		}
		drop_still_morphs(label);
		if (m_indices.empty())
		{
			log::error("player model {}: no mesh uses the skin", label);
			return false;
		}
		if (m_gpu_submeshes.size() > max_model_submeshes)
		{
			log::error("player model {}: {} submeshes, more than the {} a model draws", label, m_gpu_submeshes.size(),
			           max_model_submeshes);
			return false;
		}
		measure_tint_regions(label);
		return true;
	}

	bool player_model::read_image(const cgltf_data& data, const cgltf_primitive& primitive, bool normal_map,
	                              std::int32_t& out, std::string_view label)
	{
		out = -1;
		const cgltf_material* material = primitive.material;
		if (material == nullptr || (!normal_map && !material->has_pbr_metallic_roughness))
		{
			return true;
		}
		const cgltf_texture_view& view =
			normal_map ? material->normal_texture : material->pbr_metallic_roughness.base_color_texture;
		if (view.texture == nullptr || view.texture->image == nullptr)
		{
			return true;
		}
		if (view.texcoord != 0)
		{
			log::error("player model {}: material {} has an image that is not on TEXCOORD_0", label,
			           material->name != nullptr ? std::string_view(material->name) : std::string_view());
			return false;
		}
		return decode_image(data, *view.texture->image, material->name != nullptr ? material->name : "", out, label);
	}

	bool player_model::read_tint_mask(const cgltf_data& data, const cgltf_primitive& primitive, std::int32_t& out,
	                                  std::string_view label)
	{
		out = -1;
		const cgltf_material* const material = primitive.material;
		if (material == nullptr || material->extras.data == nullptr)
		{
			return true; // no mask authored: the body draws as painted
		}
		const nlohmann::json extras = nlohmann::json::parse(material->extras.data, nullptr, false);
		const auto named = extras.is_object() ? extras.find(model_tint_mask_extra) : extras.end();
		if (!extras.is_object() || named == extras.end())
		{
			return true;
		}
		const std::int64_t index = named->is_number_integer() ? named->get<std::int64_t>() : -1;
		const std::size_t texture = static_cast<std::size_t>(index);
		if (index < 0 || texture >= data.textures_count || data.textures[texture].image == nullptr)
		{
			log::error("player model {}: material {} names tint mask texture {}, which does not exist", label,
			           material->name != nullptr ? material->name : "", named->dump());
			return false;
		}
		m_tint_means_declared = read_declared_means(extras, m_tint_regions);
		return decode_image(data, *data.textures[texture].image, model_tint_mask_extra, out, label);
	}

	bool player_model::decode_image(const cgltf_data& data, const cgltf_image& source, std::string_view what,
	                                std::int32_t& out, std::string_view label)
	{
		const cgltf_image* const image = &source;
		const std::size_t document_index = cgltf_image_index(&data, image);
		if (m_image_of_document[document_index] >= 0)
		{
			out = m_image_of_document[document_index];
			return true;
		}
		const std::uint8_t* bytes = image->buffer_view != nullptr ? cgltf_buffer_view_data(image->buffer_view) : nullptr;
		if (bytes == nullptr)
		{
			log::error("player model {}: {} has an image that is not embedded", label, what);
			return false;
		}
		int width = 0;
		int height = 0;
		int channels = 0;
		const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
			stbi_load_from_memory(bytes, static_cast<int>(image->buffer_view->size), &width, &height, &channels,
			                      rgba_channels),
			&stbi_image_free);
		if (pixels == nullptr || width <= 0 || height <= 0)
		{
			log::error("player model {}: an embedded image does not decode", label);
			return false;
		}
		model_gpu_image decoded{};
		decoded.width = width;
		decoded.height = height;
		const std::size_t size = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * rgba_channels;
		decoded.rgba.assign(pixels.get(), pixels.get() + size);
		out = static_cast<std::int32_t>(m_images.size());
		m_image_of_document[document_index] = out;
		m_images.push_back(std::move(decoded));
		return true;
	}

	bool player_model::read_primitive(const cgltf_data& data, const cgltf_primitive& primitive, std::string_view node,
	                                  const morph_targets_of_mesh& targets, std::string_view label)
	{
		const cgltf_accessor* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
		const cgltf_accessor* normals = cgltf_find_accessor(&primitive, cgltf_attribute_type_normal, 0);
		const cgltf_accessor* joint_ids = cgltf_find_accessor(&primitive, cgltf_attribute_type_joints, 0);
		const cgltf_accessor* weights = cgltf_find_accessor(&primitive, cgltf_attribute_type_weights, 0);
		const cgltf_accessor* uvs = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 0);
		const cgltf_accessor* tangents = cgltf_find_accessor(&primitive, cgltf_attribute_type_tangent, 0);
		if (primitive.type != cgltf_primitive_type_triangles || positions == nullptr || normals == nullptr ||
		    joint_ids == nullptr || weights == nullptr)
		{
			log::error("player model {}: a primitive of {} is not skinned triangles with positions and normals", label,
			           node);
			return false;
		}
		const std::size_t count = positions->count;
		if (normals->count != count || joint_ids->count != count || weights->count != count ||
		    (uvs != nullptr && uvs->count != count) || (tangents != nullptr && tangents->count != count))
		{
			log::error("player model {}: a primitive of {} has vertex attributes that differ in count", label, node);
			return false;
		}
		if (primitive.indices != nullptr && primitive.indices->is_sparse)
		{
			log::error("player model {}: a primitive of {} has sparse indices", label, node);
			return false;
		}
		model_gpu_submesh range{};
		if (!read_image(data, primitive, false, range.image, label) ||
		    !read_image(data, primitive, true, range.normal_image, label) ||
		    !read_tint_mask(data, primitive, range.mask_image, label))
		{
			return false;
		}
		const cgltf_accessor* zones = find_cover_zone(primitive, count, node, label);
		std::size_t clamped_zones = 0;
		const std::size_t base = m_vertices.size();
		m_vertices.resize(base + count);
		for (std::size_t index = 0; index < count; ++index)
		{
			vertex& out = m_vertices[base + index];
			std::array<cgltf_uint, influences_per_vertex> ids{};
			if (!read_value(positions, index, out.position) || !read_value(normals, index, out.normal) ||
			    !cgltf_accessor_read_uint(joint_ids, index, ids.data(), ids.size()) ||
			    !cgltf_accessor_read_float(weights, index, out.weights.data(), out.weights.size()) ||
			    (uvs != nullptr && !cgltf_accessor_read_float(uvs, index, out.uv.data(), out.uv.size())) ||
			    (tangents != nullptr &&
			     !cgltf_accessor_read_float(tangents, index, out.tangent.data(), out.tangent.size())))
			{
				log::error("player model {}: vertex {} is unreadable", label, base + index);
				return false;
			}
			for (std::size_t slot = 0; slot < influences_per_vertex; ++slot)
			{
				if (ids[slot] >= m_joints.size())
				{
					log::error("player model {}: vertex {} names joint {} of {}", label, base + index, ids[slot],
					           m_joints.size());
					return false;
				}
				out.joints[slot] = static_cast<std::uint8_t>(ids[slot]);
			}
			if (zones != nullptr)
			{
				cgltf_uint zone = 0;
				if (!cgltf_accessor_read_uint(zones, index, &zone, 1))
				{
					log::error("player model {}: vertex {} has an unreadable {}", label, base + index,
					           cover_zone_attribute);
					return false;
				}
				if (zone > max_cover_zone)
				{
					++clamped_zones;
					zone = 0;
				}
				out.cover_zone = zone;
			}
		}
		if (clamped_zones != 0)
		{
			log::warning("player model {}: {} vertices of {} name a cover zone past {} (set to 0)", label,
			             clamped_zones, node, max_cover_zone);
		}
		if (!read_morph(primitive, targets, count, node, label))
		{
			return false;
		}
		range.first_index = static_cast<std::uint32_t>(m_indices.size());
		const std::size_t index_count = primitive.indices != nullptr ? primitive.indices->count : count;
		if (index_count % triangle_corners != 0)
		{
			log::error("player model {}: a primitive of {} is not whole triangles", label, node);
			return false;
		}
		for (std::size_t index = 0; index < index_count; ++index)
		{
			const std::size_t local = primitive.indices != nullptr ? cgltf_accessor_read_index(primitive.indices, index)
			                                                       : index;
			if (local >= count)
			{
				log::error("player model {}: index {} of {} points past its vertices", label, index, node);
				return false;
			}
			m_indices.push_back(static_cast<std::uint32_t>(base + local));
		}
		range.index_count = static_cast<std::uint32_t>(index_count);
		submesh named{};
		named.material = primitive.material != nullptr && primitive.material->name != nullptr
		                     ? std::string(primitive.material->name)
		                     : std::string();
		// every piece over the skin is cloth (later the armour)
		range.depth_bias_metres = named.material == model_material_skin ? 0.0f : model_cloth_depth_bias_metres;
		m_gpu_submeshes.push_back(range);
		named.node = std::string(node);
		m_submeshes.push_back(std::move(named));
		return true;
	}

	void player_model::read_morph_names(const cgltf_data& data)
	{
		for (std::size_t index = 0; index < data.nodes_count; ++index)
		{
			const cgltf_node& node = data.nodes[index];
			if (node.mesh == nullptr || node.skin != &data.skins[0])
			{
				continue;
			}
			for (std::size_t target = 0; target < node.mesh->target_names_count; ++target)
			{
				const char* const name = node.mesh->target_names[target];
				if (name != nullptr && morph_slot(name) < 0)
				{
					m_morph_targets.emplace_back(name);
				}
			}
		}
	}

	std::int32_t player_model::morph_slot(std::string_view name) const
	{
		const auto found = std::ranges::find(m_morph_targets, name);
		return found == m_morph_targets.end() ? -1 : static_cast<std::int32_t>(found - m_morph_targets.begin());
	}

	bool player_model::read_morph(const cgltf_primitive& primitive, const morph_targets_of_mesh& targets,
	                              std::size_t count, std::string_view node, std::string_view label)
	{
		// zero offsets first, so a piece without a key leaves its vertices where they are
		const std::size_t keys = m_morph_targets.size();
		const std::size_t base = m_morph_offsets.size();
		m_morph_offsets.resize(base + count * keys, model_morph_offset{});
		for (std::size_t slot = 0; slot < keys; ++slot)
		{
			const std::int32_t target_index = targets[slot];
			if (target_index < 0 || static_cast<std::size_t>(target_index) >= primitive.targets_count)
			{
				continue;
			}
			const cgltf_morph_target& target = primitive.targets[static_cast<std::size_t>(target_index)];
			const cgltf_accessor* offsets = nullptr;
			for (std::size_t index = 0; index < target.attributes_count; ++index)
			{
				if (target.attributes[index].type == cgltf_attribute_type_position)
				{
					offsets = target.attributes[index].data;
				}
			}
			if (offsets == nullptr)
			{
				continue; // the key moves no position here (normals only): nothing to add
			}
			const std::string& name = m_morph_targets[slot];
			if (offsets->count != count)
			{
				log::error("player model {}: {}'s {} offsets differ in count from its vertices", label, node, name);
				return false;
			}
			constexpr std::size_t position_axes = 3;
			for (std::size_t index = 0; index < count; ++index)
			{
				float* const out = m_morph_offsets[base + index * keys + slot].data();
				if (!cgltf_accessor_read_float(offsets, index, out, position_axes))
				{
					log::error("player model {}: {} offset {} of {} is unreadable", label, name, index, node);
					return false;
				}
			}
		}
		return true;
	}

	void player_model::drop_still_morphs(std::string_view label)
	{
		const std::size_t keys = m_morph_targets.size();
		const std::size_t vertex_count = keys == 0 ? 0 : m_morph_offsets.size() / keys;
		const auto moved = [](const model_morph_offset& offset)
		{ return offset[0] != 0.0f || offset[1] != 0.0f || offset[2] != 0.0f; };
		std::vector<std::size_t> kept;
		for (std::size_t slot = 0; slot < keys; ++slot)
		{
			for (std::size_t vertex = 0; vertex < vertex_count; ++vertex)
			{
				if (moved(m_morph_offsets[vertex * keys + slot]))
				{
					kept.push_back(slot);
					break;
				}
			}
		}
		// the cap counts only keys that move something, so a still one never pushes a real one out
		for (std::size_t lane = max_model_morphs; lane < kept.size(); ++lane)
		{
			log::warning("player model {}: shape key {} is past the {} a model carries (dropped)", label,
			             m_morph_targets[kept[lane]], max_model_morphs);
		}
		kept.resize(std::min(kept.size(), max_model_morphs));
		if (kept.size() == keys)
		{
			return;
		}
		// a key no piece moves costs a read per vertex for nothing: repack without it
		std::vector<std::string> names;
		std::vector<model_morph_offset> offsets(vertex_count * kept.size());
		for (std::size_t lane = 0; lane < kept.size(); ++lane)
		{
			names.push_back(std::move(m_morph_targets[kept[lane]]));
			for (std::size_t vertex = 0; vertex < vertex_count; ++vertex)
			{
				offsets[vertex * kept.size() + lane] = m_morph_offsets[vertex * keys + kept[lane]];
			}
		}
		m_morph_targets = std::move(names);
		m_morph_offsets = std::move(offsets);
	}

	model_gpu_mesh player_model::gpu_mesh() const
	{
		model_gpu_mesh mesh{};
		mesh.morph_offsets = m_morph_offsets;
		mesh.morph_count = static_cast<std::uint32_t>(m_morph_targets.size());
		mesh.vertices = m_vertices;
		mesh.indices = m_indices;
		mesh.submeshes = m_gpu_submeshes;
		mesh.images = m_images;
		mesh.joint_count = static_cast<std::uint32_t>(m_joints.size());
		return mesh;
	}

	void player_model::measure_tint_regions(std::string_view label)
	{
		if (m_tint_means_declared)
		{
			return;
		}
		m_tint_regions = {};
		const auto started = std::chrono::steady_clock::now();
		// encoded byte -> linear light, once
		static const std::array<float, byte_values> linear_of_byte = []
		{
			std::array<float, byte_values> table{};
			for (std::size_t value = 0; value < table.size(); ++value)
			{
				table[value] = model_lab::linear_of(static_cast<float>(value) / byte_max);
			}
			return table;
		}();
		for (const model_gpu_submesh& part : m_gpu_submeshes)
		{
			if (part.image < 0 || part.mask_image < 0)
			{
				continue;
			}
			const model_gpu_image& base = m_images[static_cast<std::size_t>(part.image)];
			const model_gpu_image& mask = m_images[static_cast<std::size_t>(part.mask_image)];
			log::warning("player model {}: the material declares no {}; the region means are measured over the mask",
			             label, model_tint_means_extra);
			if (base.width != mask.width || base.height != mask.height)
			{
				log::error("player model {}: the tint mask is {}x{}, the painted texture {}x{}; no recolour", label,
				           mask.width, mask.height, base.width, base.height);
				return;
			}
			// the mask-weighted mean Lab of each region, as region_colour.py's weighted_mean_lab
			std::array<std::array<double, 3>, mask_channels> sums{};
			std::array<double, mask_channels> weights{};
			const std::size_t width = static_cast<std::size_t>(base.width);
			for (std::size_t y = 0; y < static_cast<std::size_t>(base.height); y += tint_measure_stride)
			{
				for (std::size_t x = 0; x < width; x += tint_measure_stride)
				{
					const std::size_t at = (y * width + x) * static_cast<std::size_t>(rgba_channels);
					const std::array<float, mask_channels> strength{static_cast<float>(mask.rgba[at]) / byte_max,
					                                                 static_cast<float>(mask.rgba[at + 1]) / byte_max};
					if (strength[0] <= 0.0f && strength[1] <= 0.0f)
					{
						continue;
					}
					const model_lab::lab colour = model_lab::from_linear(
						{linear_of_byte[base.rgba[at]], linear_of_byte[base.rgba[at + 1]], linear_of_byte[base.rgba[at + 2]]});
					for (std::size_t region = 0; region < mask_channels; ++region)
					{
						weights[region] += strength[region];
						for (std::size_t axis = 0; axis < colour.size(); ++axis)
						{
							sums[region][axis] += static_cast<double>(strength[region]) * colour[axis];
						}
					}
				}
			}
			const auto mean_of = [&sums, &weights](std::size_t region, model_lab::lab& out)
			{
				if (weights[region] < min_region_weight)
				{
					return false;
				}
				for (std::size_t axis = 0; axis < out.size(); ++axis)
				{
					out[axis] = static_cast<float>(sums[region][axis] / weights[region]);
				}
				return true;
			};
			m_tint_regions.has_skin = mean_of(0, m_tint_regions.skin);
			m_tint_regions.has_underwear = mean_of(1, m_tint_regions.underwear);
			break; // the body's own image; a later piece has its own, never a second region set
		}
		const float elapsed_ms =
			std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
		if (elapsed_ms > tint_measure_report_ms)
		{
			log::info("player model {}: tint regions measured in {:.0f} ms", label, elapsed_ms);
		}
	}

	std::int32_t player_model::find_submesh(std::string_view material) const
	{
		for (std::size_t index = 0; index < m_submeshes.size(); ++index)
		{
			if (m_submeshes[index].material == material)
			{
				return static_cast<std::int32_t>(index);
			}
		}
		return -1;
	}

	bool player_model::read_clips(const cgltf_data& data, const std::vector<std::int32_t>& node_to_joint,
	                              std::string_view label)
	{
		std::size_t cubic_channels = 0;
		for (std::size_t index = 0; index < data.animations_count; ++index)
		{
			for (std::size_t sampler = 0; sampler < data.animations[index].samplers_count; ++sampler)
			{
				if (data.animations[index].samplers[sampler].interpolation == cgltf_interpolation_type_cubic_spline)
				{
					++cubic_channels;
				}
			}
		}
		if (cubic_channels > 0)
		{
			log::warning("player model {}: {} CUBICSPLINE channels sampled as LINEAR (their tangents dropped)", label,
			             cubic_channels);
		}
		m_clips.resize(data.animations_count);
		for (std::size_t index = 0; index < data.animations_count; ++index)
		{
			const cgltf_animation& animation = data.animations[index];
			clip& out = m_clips[index];
			out.name = animation.name != nullptr ? std::string(animation.name) : std::string();
			out.joints.resize(m_joints.size());
			for (std::size_t channel_index = 0; channel_index < animation.channels_count; ++channel_index)
			{
				if (!read_channel(data, animation.channels[channel_index], node_to_joint, out, label))
				{
					return false;
				}
			}
		}
		return true;
	}

	bool player_model::read_channel(const cgltf_data& data, const cgltf_animation_channel& channel,
	                                const std::vector<std::int32_t>& node_to_joint, clip& out, std::string_view label)
	{
		// a channel with no target, or on a node outside the skeleton, has nothing to drive here
		if (channel.target_node == nullptr || channel.sampler == nullptr)
		{
			return true;
		}
		const std::int32_t joint_index = node_to_joint[cgltf_node_index(&data, channel.target_node)];
		if (joint_index < 0)
		{
			return true;
		}
		joint_tracks& tracks = out.joints[static_cast<std::size_t>(joint_index)];
		switch (channel.target_path)
		{
		case cgltf_animation_path_type_translation:
			return read_track(*channel.sampler, tracks.translation, out.duration_seconds, label, out.name);
		case cgltf_animation_path_type_rotation:
			return read_track(*channel.sampler, tracks.rotation, out.duration_seconds, label, out.name);
		case cgltf_animation_path_type_scale:
			return read_track(*channel.sampler, tracks.scale, out.duration_seconds, label, out.name);
		default:
			return true; // morph weights: this model has none to drive
		}
	}

} // namespace hb::client
