#include "player_model_library.h"

#include "asset_archives.h"

#include "shared/game/animation_table.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	namespace
	{
		constexpr std::size_t rgb_channels = 3;
		constexpr int channel_max = 255;

		// a multiply tint over a base colour, per channel (255 x 255 stays 255)
		color multiplied(const color& base, const color& tint)
		{
			const auto channel = [](std::uint8_t a, std::uint8_t b)
			{
				return static_cast<std::uint8_t>((static_cast<int>(a) * static_cast<int>(b)) / channel_max);
			};
			return color{channel(base.r, tint.r), channel(base.g, tint.g), channel(base.b, tint.b), base.a};
		}

		constexpr std::size_t axis_components = 3;

		// one sex's "correctives" rows (a malformed one logged and skipped)
		void read_correctives(const nlohmann::json& side, std::string_view sex_name, model_sex_config& config)
		{
			config.correctives.clear();
			const nlohmann::json rows = side.value("correctives", nlohmann::json::array());
			for (const nlohmann::json& row : rows)
			{
				const nlohmann::json axis = row.is_object() ? row.value("axis", nlohmann::json::array())
				                                            : nlohmann::json::array();
				const auto is_string = [&row](const char* key) { return row.value(key, nlohmann::json()).is_string(); };
				const bool numbers = row.is_object() && row.value("angle_start_deg", nlohmann::json()).is_number()
				                     && row.value("angle_full_deg", nlohmann::json()).is_number()
				                     && is_string("target") && is_string("bone") && is_string("parent");
				const bool axis_ok = axis.is_array() && axis.size() == axis_components
				                     && std::ranges::all_of(axis, [](const nlohmann::json& v) { return v.is_number(); });
				model_corrective_config entry{};
				if (numbers && axis_ok)
				{
					entry.target = row.value("target", std::string());
					entry.bone = row.value("bone", std::string());
					entry.parent = row.value("parent", std::string());
					entry.axis = {axis[0].get<float>(), axis[1].get<float>(), axis[2].get<float>()};
					entry.angle_start_degrees = row["angle_start_deg"].get<float>();
					entry.angle_full_degrees = row["angle_full_deg"].get<float>();
				}
				const float length = std::sqrt(entry.axis.x * entry.axis.x + entry.axis.y * entry.axis.y
				                               + entry.axis.z * entry.axis.z);
				if (entry.target.empty() || entry.bone.empty() || entry.parent.empty() || !(length > 0.0f)
				    || entry.angle_start_degrees == entry.angle_full_degrees)
				{
					log::warning("player models: {} {}: a corrective is malformed (skipped): {}", player_models_entry,
					             sex_name, row.dump());
					continue;
				}
				entry.axis = {entry.axis.x / length, entry.axis.y / length, entry.axis.z / length};
				config.correctives.push_back(std::move(entry));
			}
		}
	} // namespace

	bool player_model_library::read_config(const asset_archives& archives)
	{
		const std::vector<std::uint8_t> bytes = archives.read_data(player_models_entry);
		const nlohmann::json document = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false);
		if (!document.is_object())
		{
			log::warning("player models: {} is missing or not an object", player_models_entry);
			return false;
		}
		for (std::size_t sex = 0; sex < model_sex_count; ++sex)
		{
			const nlohmann::json side = document.value(std::string(sex_names[sex]), nlohmann::json::object());
			model_sex_config& config = m_sexes[sex].config;
			config.model_entry = side.value("model", std::string());
			config.hair_entry = side.value("hair_model", std::string());
			config.camera_pitch_degrees = side.value("camera_pitch_degrees", config.camera_pitch_degrees);
			config.px_per_metre = side.value("px_per_metre", config.px_per_metre);
			const nlohmann::json yaws = side.value("direction_yaw_offsets_degrees", nlohmann::json::array());
			for (std::size_t direction = 0; direction < model_direction_count && direction < yaws.size(); ++direction)
			{
				config.direction_yaw_offsets_degrees[direction] = yaws[direction].is_number() ? yaws[direction].get<float>()
				                                                                              : 0.0f;
			}
			const nlohmann::json base = side.value("skin_base_color", nlohmann::json::array());
			if (base.is_array() && base.size() == rgb_channels &&
			    std::ranges::all_of(base, [](const nlohmann::json& channel) { return channel.is_number(); }))
			{
				// integer or float 0..255, rounded and clamped
				const auto channel = [&base](std::size_t index)
				{
					const long rounded = std::lround(base[index].get<double>());
					return static_cast<std::uint8_t>(std::clamp(rounded, 0L, static_cast<long>(channel_max)));
				};
				config.skin_base = color{channel(0), channel(1), channel(2), channel_max};
			}
			config.turn_degrees_per_second =
				std::max(0.0f, side.value("turn_degrees_per_second", default_turn_degrees_per_second));
			// named first: items() over value()'s temporary would iterate a destroyed object
			const nlohmann::json loops = side.value("loop_metres", nlohmann::json::object());
			config.loop_metres.clear();
			for (const auto& [clip_name, metres] : loops.items())
			{
				if (metres.is_number() && metres.get<float>() > 0.0f)
				{
					config.loop_metres.emplace_back(clip_name, metres.get<float>());
				}
			}
			const nlohmann::json strides = side.value("loop_strides", nlohmann::json::object());
			config.loop_strides.clear();
			for (const auto& [clip_name, count] : strides.items())
			{
				if (count.is_number() && count.get<float>() > 0.0f)
				{
					config.loop_strides.emplace_back(clip_name, count.get<float>());
				}
			}
			const nlohmann::json transitions = side.value("transitions", nlohmann::json::array());
			config.transitions.clear();
			for (const nlohmann::json& row : transitions)
			{
				model_transition transition{};
				if (!row.is_object() || !action_or_any(row.value("from", std::string()), transition.from)
				    || !action_or_any(row.value("to", std::string()), transition.to))
				{
					log::warning("player models: {} {}: a transition names an unknown action (skipped)",
					             player_models_entry, sex_names[sex]);
					continue;
				}
				transition.blend_seconds = std::max(0.0f, row.value("blend_ms", 0.0f)) / milliseconds_per_second;
				config.transitions.push_back(transition);
			}
			read_correctives(side, sex_names[sex], config);
			const nlohmann::json clips = side.value("clips", nlohmann::json::object());
			for (const auto& [name, action] : action_names)
			{
				const auto found = clips.find(std::string(name));
				if (found != clips.end() && found->is_string())
				{
					config.clips[static_cast<std::size_t>(action)] = found->get<std::string>();
				}
			}
			// not an action: the clip a herb pick's open hold loops (empty / absent = the pickup action's own clip)
			const auto gather = clips.find(std::string(gather_clip_key));
			config.gather_clip = gather != clips.end() && gather->is_string() ? gather->get<std::string>() : std::string();
		}
		return true;
	}

	bool player_model_library::load(const asset_archives& archives)
	{
		if (!read_config(archives))
		{
			return false;
		}
		bool any = false;
		for (std::size_t sex = 0; sex < model_sex_count; ++sex)
		{
			sex_slot& slot = m_sexes[sex];
			slot.model = slot.config.model_entry.empty() ? nullptr : player_model::load(archives, slot.config.model_entry);
			any = any || slot.model != nullptr;
			slot.worn_visibility = all_model_submeshes;
			slot.head_joint = no_head_joint;
			if (slot.model != nullptr)
			{
				const std::span<const player_model::joint> joints = slot.model->joints();
				for (const std::string_view wanted : {head_top_joint_name, head_joint_name})
				{
					const auto found = std::ranges::find(joints, wanted, &player_model::joint::name);
					if (found != joints.end())
					{
						slot.head_joint = static_cast<std::int32_t>(found - joints.begin());
						break;
					}
				}
				find_crown(slot);
			}
			resolve_correctives(slot, sex_names[sex]);
			derive_foot_contacts(slot);
			derive_pickup_low_phase(slot);
			load_hair(archives, slot);
			for (const auto& [covered, garment] : model_covered_body)
			{
				if (slot.model != nullptr && slot.model->submesh_mask(garment) != 0)
				{
					slot.worn_visibility &= ~slot.model->submesh_mask(covered);
				}
			}
		}
		m_items.load(archives, {m_sexes[0].model.get(), m_sexes[1].model.get()});
		return any;
	}

	void player_model_library::derive_foot_contacts(sex_slot& slot)
	{
		slot.foot_contacts.clear();
		if (slot.model == nullptr)
		{
			return;
		}
		const std::span<const player_model::joint> joints = slot.model->joints();
		std::vector<std::uint16_t> feet;
		for (const std::string_view wanted : {left_foot_joint_name, right_foot_joint_name})
		{
			const auto found = std::ranges::find(joints, wanted, &player_model::joint::name);
			if (found != joints.end())
			{
				feet.push_back(static_cast<std::uint16_t>(found - joints.begin()));
			}
		}
		model_pose_sampler sampler;
		for (const auto& [clip_name, metres] : slot.config.loop_metres)
		{
			const player_model::clip* const clip = slot.model->find_clip(clip_name);
			if (clip != nullptr && metres > 0.0f)
			{
				// a foot lands once per gait cycle, so a loop of n cycles holds n touchdowns per foot
				const auto strides = std::ranges::find(slot.config.loop_strides, clip_name,
				                                       [](const auto& entry) { return std::string_view(entry.first); });
				const float cycles = strides == slot.config.loop_strides.end() ? 1.0f : strides->second;
				// one foot alone would time half the steps, so a body without both feet derives none
				std::vector<float> phases;
				if (feet.size() == expected_feet)
				{
					phases = sampler.foot_contact_phases(
						*slot.model, *clip, feet, static_cast<std::size_t>(std::max(1.0f, std::round(cycles))));
				}
				if (phases.empty())
				{
					// a capability report: that clip's footsteps stay on the sprite steps
					log::warning("player models: clip {} yields no foot contacts ({} of {} foot joints found); its "
					             "footsteps stay on the sprite steps", clip_name, feet.size(), expected_feet);
				}
				slot.foot_contacts.emplace_back(clip_name, std::move(phases));
			}
		}
	}

	void player_model_library::derive_pickup_low_phase(sex_slot& slot)
	{
		slot.pickup_low_phase = default_pickup_low_phase;
		if (slot.model == nullptr)
		{
			return;
		}
		const std::string& name = slot.config.clips[static_cast<std::size_t>(hb::shared::game::entity_action::pickup)];
		if (name.empty())
		{
			return; // no pickup clip authored: the sprites draw the pickup
		}
		const player_model::clip* const clip = slot.model->find_clip(name);
		const std::span<const player_model::joint> joints = slot.model->joints();
		const auto hips = std::ranges::find(joints, hips_joint_name, &player_model::joint::name);
		std::optional<float> low;
		if (clip != nullptr && hips != joints.end())
		{
			model_pose_sampler sampler;
			low = sampler.lowest_phase(*slot.model, *clip, static_cast<std::uint16_t>(hips - joints.begin()));
		}
		if (!low)
		{
			// a capability report: the stand-up starts from the middle of the pickup clip
			log::warning("player models: pickup clip {} has no findable low point (clip {}, hips {}, or the hips never "
			             "move); the stand-up starts at {}", name, clip != nullptr ? "found" : "missing",
			             hips != joints.end() ? "found" : "missing", default_pickup_low_phase);
			return;
		}
		slot.pickup_low_phase = *low;
	}

	std::span<const float> player_model_library::foot_contacts(model_sex sex, std::string_view clip) const
	{
		const auto& all = m_sexes[static_cast<std::size_t>(sex)].foot_contacts;
		const auto found = std::ranges::find(all, clip, [](const auto& entry) { return std::string_view(entry.first); });
		return found == all.end() ? std::span<const float>{} : std::span<const float>(found->second);
	}

	void player_model_library::resolve_correctives(sex_slot& slot, std::string_view sex_name)
	{
		slot.correctives.clear();
		if (slot.model == nullptr)
		{
			return;
		}
		const player_model& model = *slot.model;
		const std::span<const player_model::joint> joints = model.joints();
		const auto joint_named = [&joints](std::string_view name)
		{
			const auto found = std::ranges::find(joints, name, &player_model::joint::name);
			return found == joints.end() ? -1 : static_cast<std::int32_t>(found - joints.begin());
		};
		for (const model_corrective_config& row : slot.config.correctives)
		{
			const std::int32_t slot_index = model.morph_slot(row.target);
			const std::int32_t bone = joint_named(row.bone);
			const std::int32_t parent = joint_named(row.parent);
			model_corrective resolved{};
			// the bone up to (not including) the parent; the parent must be an ancestor
			bool under_parent = false;
			for (std::int32_t at = bone; at >= 0 && parent >= 0; at = joints[static_cast<std::size_t>(at)].parent)
			{
				if (at == parent)
				{
					under_parent = true;
					break;
				}
				resolved.chain.insert(resolved.chain.begin(), static_cast<std::uint16_t>(at));
			}
			if (slot_index < 0 || bone < 0 || !under_parent || resolved.chain.empty())
			{
				log::warning("player models: {} {}: corrective {} (bone {} under {}) does not fit {} (skipped)",
				             player_models_entry, sex_name, row.target, row.bone, row.parent, slot.config.model_entry);
				continue;
			}
			model_math::quat rest{};
			for (const std::uint16_t joint : resolved.chain)
			{
				rest = model_math::multiply(rest, joints[joint].rest.rotation);
			}
			resolved.slot = static_cast<std::size_t>(slot_index);
			resolved.rest_inverse = model_math::inverse(model_math::normalize(rest));
			resolved.axis = row.axis;
			resolved.angle_start_degrees = row.angle_start_degrees;
			resolved.angle_full_degrees = row.angle_full_degrees;
			slot.correctives.push_back(std::move(resolved));
		}
	}

	model_morph_weights player_model_library::pose_morphs(model_sex sex, const model_pose& pose) const
	{
		model_morph_weights weights{};
		model_pose_sampler::corrective_weights(correctives(sex), pose, weights);
		return weights;
	}

	bool player_model_library::same_skeleton(const player_model& body, const player_model& hair,
	                                         std::string_view label, std::size_t* tail)
	{
		const std::span<const player_model::joint> mine = hair.joints();
		const std::span<const player_model::joint> wanted = body.joints();
		if (mine.size() < wanted.size() || (tail == nullptr && mine.size() != wanted.size()))
		{
			log::error("player models: {} has {} joints, the body {}; refused", label, mine.size(), wanted.size());
			return false;
		}
		if (tail != nullptr)
		{
			*tail = mine.size() - wanted.size();
		}
		for (std::size_t index = 0; index < wanted.size(); ++index)
		{
			const auto close = [](float a, float b) { return std::abs(a - b) <= inverse_bind_tolerance; };
			if (mine[index].name != wanted[index].name
			    || !std::ranges::equal(mine[index].inverse_bind.m, wanted[index].inverse_bind.m, close))
			{
				log::error("player models: {} joint {} ({}) is not the body's ({}); refused", label, index,
				           mine[index].name, wanted[index].name);
				return false;
			}
		}
		return true;
	}

	void player_model_library::load_hair(const asset_archives& archives, sex_slot& slot)
	{
		slot.hair.reset();
		slot.hair_piece_of_style.clear();
		if (slot.model == nullptr || slot.config.hair_entry.empty())
		{
			return;
		}
		std::unique_ptr<player_model> hair = player_model::load(archives, slot.config.hair_entry);
		if (hair == nullptr || !same_skeleton(*slot.model, *hair, slot.config.hair_entry))
		{
			log::warning("player models: {} is not usable on the body; the sprite hair stays", slot.config.hair_entry);
			return;
		}
		// each hair_<n> node is style n; a style with no node is bald
		const std::span<const player_model::submesh> parts = hair->submeshes();
		for (std::size_t index = 0; index < parts.size(); ++index)
		{
			const std::string_view node = parts[index].node;
			std::uint32_t style = 0;
			const std::string_view digits = node.substr(std::min(node.size(), model_hair_node_prefix.size()));
			const auto [end, fault] = std::from_chars(digits.data(), digits.data() + digits.size(), style);
			if (!node.starts_with(model_hair_node_prefix) || digits.empty() || fault != std::errc()
			    || end != digits.data() + digits.size() || style > std::numeric_limits<std::uint8_t>::max())
			{
				log::warning("player models: {} node {} is not hair_<style> (skipped)", slot.config.hair_entry, node);
				continue;
			}
			if (slot.hair_piece_of_style.size() <= style)
			{
				slot.hair_piece_of_style.resize(style + 1, no_hair_piece);
			}
			slot.hair_piece_of_style[style] = static_cast<std::int32_t>(index);
		}
		slot.hair = std::move(hair);
	}

	bool player_model_library::upload(renderer& target)
	{
		if (!target.models_available())
		{
			return false;
		}
		bool any = false;
		for (sex_slot& slot : m_sexes)
		{
			if (slot.model != nullptr && slot.mesh == no_model_mesh)
			{
				slot.mesh = target.upload_model_mesh(slot.model->gpu_mesh());
			}
			if (slot.hair != nullptr && slot.mesh != no_model_mesh && slot.hair_mesh == no_model_mesh)
			{
				slot.hair_mesh = target.upload_model_mesh(slot.hair->gpu_mesh()); // none: the sprite hair stays
			}
			any = any || slot.mesh != no_model_mesh;
		}
		m_items.attach(target); // the item meshes upload on their first request
		return any;
	}

	const player_model* player_model_library::model(model_sex sex) const
	{
		return m_sexes[static_cast<std::size_t>(sex)].model.get();
	}

	bool player_model_library::ready(model_sex sex) const
	{
		const sex_slot& slot = m_sexes[static_cast<std::size_t>(sex)];
		return slot.model != nullptr && slot.mesh != no_model_mesh;
	}

	std::uint32_t player_model_library::worn_visibility(model_sex sex) const
	{
		return m_sexes[static_cast<std::size_t>(sex)].worn_visibility;
	}

	void player_model_library::find_crown(sex_slot& slot)
	{
		slot.crown_local.clear();
		const std::span<const player_model::joint> joints = slot.model->joints();
		const std::span<const player_model::vertex> vertices = slot.model->vertices();
		if (slot.head_joint < 0 || static_cast<std::size_t>(slot.head_joint) >= joints.size() || vertices.empty())
		{
			return;
		}
		// the bind pose stands upright (a T-pose: the arms level, the head highest), so the cap is the top of y
		const auto by_height = [](const player_model::vertex& v) { return v.position.y; };
		const float top = std::ranges::max_element(vertices, {}, by_height)->position.y;
		// into the joint's bind space, so the palette carries it with the head (skinned_mesh.hlsl: global * ibm * v;
		// both are the skin's space, which glTF keeps free of the mesh node's own transform)
		const model_math::mat4& to_joint = joints[static_cast<std::size_t>(slot.head_joint)].inverse_bind;
		for (const player_model::vertex& v : vertices)
		{
			if (v.position.y >= top - crown_band_metres)
			{
				slot.crown_local.push_back(model_math::transform_point(to_joint, v.position));
			}
		}
	}

	std::optional<model_head_top> player_model_library::head_top_of(const sex_slot& slot,
	                                                               const model_math::mat4& head,
	                                                               const model_camera& camera) const
	{
		if (slot.crown_local.empty())
		{
			return std::nullopt;
		}
		// each cap point posed with the head, then turned exactly as skinned_mesh.hlsl projects it (view y up); the
		// highest is the silhouette's top
		const model_math::mat4 view = model_view_rotation(camera);
		float best_x = 0.0f;
		float best_y = -std::numeric_limits<float>::infinity();
		const model_math::vec3 right{view.at(0, 0), view.at(0, 1), view.at(0, 2)};
		const model_math::vec3 up{view.at(1, 0), view.at(1, 1), view.at(1, 2)};
		// transform_point written out over raw floats (column-major: column c at m[4c]): the same terms in the same
		// order, without its per-element calls, which dominated this loop in Debug
		const float* const m = head.m.data();
		constexpr std::size_t column_y = model_math::mat4_rows;
		constexpr std::size_t column_z = 2 * model_math::mat4_rows;
		constexpr std::size_t column_w = 3 * model_math::mat4_rows;
		const model_math::vec3* const crown = slot.crown_local.data();
		for (std::size_t index = 0; index < slot.crown_local.size(); ++index)
		{
			const model_math::vec3& p = crown[index];
			const model_math::vec3 point{m[0] * p.x + m[column_y] * p.y + m[column_z] * p.z + m[column_w],
			                             m[1] * p.x + m[column_y + 1] * p.y + m[column_z + 1] * p.z + m[column_w + 1],
			                             m[2] * p.x + m[column_y + 2] * p.y + m[column_z + 2] * p.z + m[column_w + 2]};
			const float view_y = up.x * point.x + up.y * point.y + up.z * point.z;
			if (view_y > best_y)
			{
				best_y = view_y;
				best_x = right.x * point.x + right.y * point.y + right.z * point.z;
			}
		}
		return model_head_top{best_x * camera.px_per_metre, -best_y * camera.px_per_metre};
	}

	bool player_model_library::has_hair(model_sex sex) const
	{
		const sex_slot& slot = m_sexes[static_cast<std::size_t>(sex)];
		return slot.hair != nullptr && slot.hair_mesh != no_model_mesh;
	}

	std::int32_t player_model_library::hair_piece(model_sex sex, std::uint8_t hair_style) const
	{
		if (!has_hair(sex))
		{
			return no_hair_piece;
		}
		const std::vector<std::int32_t>& pieces = m_sexes[static_cast<std::size_t>(sex)].hair_piece_of_style;
		const std::size_t roster = std::max<std::size_t>(1, hb::shared::game::animations().hair_style_count);
		const std::size_t style = hair_style % roster;
		return style < pieces.size() ? pieces[style] : no_hair_piece;
	}

	const player_model* player_model_library::hair_model(model_sex sex) const
	{
		return m_sexes[static_cast<std::size_t>(sex)].hair.get();
	}

	const model_sex_config& player_model_library::config(model_sex sex) const
	{
		return m_sexes[static_cast<std::size_t>(sex)].config;
	}

	bool player_model_library::action_or_any(std::string_view name,
	                                         std::optional<hb::shared::game::entity_action>& out)
	{
		if (name == any_action)
		{
			out.reset();
			return true;
		}
		const auto found = std::ranges::find(action_names, name, [](const auto& entry) { return entry.first; });
		if (found == action_names.end())
		{
			return false;
		}
		out = found->second;
		return true;
	}

	std::string_view player_model_library::gather_clip(model_sex sex) const
	{
		const sex_slot& slot = m_sexes[static_cast<std::size_t>(sex)];
		return slot.model != nullptr && slot.model->find_clip(slot.config.gather_clip) != nullptr
		           ? std::string_view(slot.config.gather_clip)
		           : std::string_view();
	}

	float player_model_library::loop_metres(model_sex sex, std::string_view clip) const
	{
		const auto& loops = config(sex).loop_metres;
		const auto found = std::ranges::find(loops, clip, [](const auto& entry) { return std::string_view(entry.first); });
		return found == loops.end() ? 0.0f : found->second;
	}

	float player_model_library::loop_strides(model_sex sex, std::string_view clip) const
	{
		constexpr float one_stride = 1.0f; // a loop with no count holds one gait cycle
		const auto& strides = config(sex).loop_strides;
		const auto found =
			std::ranges::find(strides, clip, [](const auto& entry) { return std::string_view(entry.first); });
		return found == strides.end() ? one_stride : found->second;
	}

	float player_model_library::blend_seconds(model_sex sex, hb::shared::game::entity_action from,
	                                          hb::shared::game::entity_action to) const
	{
		const std::vector<model_transition>& rows = config(sex).transitions;
		// most specific first: the exact switch, then "from this to anything", then "from anything to this"
		const auto pick = [&rows](const std::optional<hb::shared::game::entity_action>& want_from,
		                          const std::optional<hb::shared::game::entity_action>& want_to)
		{
			const auto found = std::ranges::find_if(rows, [&](const model_transition& row)
			                                        { return row.from == want_from && row.to == want_to; });
			return found == rows.end() ? std::optional<float>() : std::optional<float>(found->blend_seconds);
		};
		for (const std::optional<float> blend : {pick(from, to), pick(from, std::nullopt), pick(std::nullopt, to)})
		{
			if (blend.has_value())
			{
				return *blend;
			}
		}
		return 0.0f;
	}

	std::string_view player_model_library::clip_for(model_sex sex, hb::shared::game::entity_action action) const
	{
		const auto index = static_cast<std::size_t>(action);
		return index < hb::shared::game::entity_action_count ? std::string_view(config(sex).clips[index])
		                                                     : std::string_view();
	}

	model_camera player_model_library::camera_for(const model_sex_config& config, float facing_degrees)
	{
		constexpr float full_turn = 360.0f;
		float facing = std::fmod(facing_degrees, full_turn);
		if (!(facing >= 0.0f))
		{
			facing = std::isfinite(facing) ? facing + full_turn : 0.0f;
		}
		// the yaw offset between the two directions either side of a turning facing
		const float steps = facing / model_degrees_per_direction;
		const auto below = static_cast<std::size_t>(std::floor(steps)) % model_direction_count;
		const std::size_t above = (below + 1) % model_direction_count;
		const float share = steps - std::floor(steps);
		const float offset = config.direction_yaw_offsets_degrees[below] * (1.0f - share) +
		                     config.direction_yaw_offsets_degrees[above] * share;
		model_camera camera{};
		camera.pitch_degrees = config.camera_pitch_degrees;
		camera.px_per_metre = config.px_per_metre;
		// south shows the bind pose's face (yaw 0); east turns the figure to screen right (+90)
		camera.yaw_degrees = south_degrees - facing + offset;
		return camera;
	}

	void player_model_library::sample_into(const player_model& model, const model_clip_sample& sample,
	                                       model_pose& out) const
	{
		const player_model::clip* clip = sample.clip.empty() ? nullptr : model.find_clip(sample.clip);
		if (clip == nullptr)
		{
			model_pose_sampler::rest_pose(model, out); // the bind pose, or a clip this model lacks
			return;
		}
		model_pose_sampler::sample(model, *clip, sample.time_seconds, sample.loop, out);
	}

	void player_model_library::sample_instance(const player_model& model, const model_instance& instance)
	{
		sample_into(model, instance.pose, m_pose);
		if (instance.blend_weight < 1.0f)
		{
			sample_into(model, instance.blend_from, m_from_pose);
			model_pose_sampler::blend(m_from_pose, m_pose, instance.blend_weight, m_pose);
		}
	}

	std::array<color, max_model_submeshes> player_model_library::tints_for(const player_model& model,
	                                                                       const model_sex_config& config,
	                                                                       const model_instance& instance)
	{
		// the body takes the skin colour; each underwear piece recolours its near-white texture (one mesh, many
		// colours); a hair piece the hair colour; anything else (later gear) draws as authored
		std::array<color, max_model_submeshes> tints{};
		tints.fill(untinted_color);
		const std::span<const player_model::submesh> parts = model.submeshes();
		for (std::size_t index = 0; index < parts.size() && index < max_model_submeshes; ++index)
		{
			const std::string& material = parts[index].material;
			if (material == model_material_skin)
			{
				tints[index] = multiplied(config.skin_base, instance.tints.skin);
			}
			else if (material == model_material_underwear_top || material == model_material_underwear_bottom)
			{
				tints[index] = instance.tints.underwear;
			}
			else if (material == model_material_hair)
			{
				tints[index] = instance.tints.hair; // the seam for the 3D hair piece: the sprite hair's colour
			}
		}
		return tints;
	}

#ifdef DEF_CLAUDE_TESTING
	void player_model_library::stand_in_meshes()
	{
		model_mesh_id next = no_model_mesh;
		for (sex_slot& slot : m_sexes)
		{
			if (slot.model != nullptr)
			{
				slot.mesh = ++next;
			}
			if (slot.hair != nullptr)
			{
				slot.hair_mesh = ++next;
			}
		}
	}
#endif

	bool player_model_library::same_pose(const posed_sample& posed, const model_instance& instance,
	                                     std::span<const std::uint32_t> tails)
	{
		const auto same_sample = [](const model_clip_sample& a, const model_clip_sample& b)
		{
			return a.time_seconds == b.time_seconds && a.loop == b.loop && a.clip == b.clip;
		};
		if (posed.sex != instance.sex || posed.blend_weight != instance.blend_weight
		    || !same_sample(posed.pose, instance.pose) || !std::ranges::equal(posed.tail_ids, tails))
		{
			return false;
		}
		return instance.blend_weight >= 1.0f || same_sample(posed.blend_from, instance.blend_from);
	}

	std::uint32_t player_model_library::hidden_zones_above(std::span<const model_cover> worn, std::int32_t rank)
	{
		std::uint32_t hidden = 0;
		for (const model_cover& piece : worn)
		{
			if (piece.rank > rank)
			{
				hidden |= piece.covers;
			}
		}
		return hidden & model_hideable_zones;
	}

	model_tint player_model_library::item_tint_of(const tint_recolor::tint_spec& spec)
	{
		constexpr float channel_scale = 255.0f; // the palette's channels are 0..255 (offsets -255..255)
		const std::array<int, 3> channels{spec.r, spec.g, spec.b};
		model_tint tint;
		if (spec.mode == hb::shared::game::tint_blend::add)
		{
			tint.mode = model_tint_mode::add;
			for (std::size_t channel = 0; channel < channels.size(); ++channel)
			{
				tint.rgb[channel] = static_cast<float>(channels[channel]) / channel_scale;
			}
			return tint;
		}
		tint.mode = model_tint_mode::luminance;
		for (std::size_t channel = 0; channel < channels.size(); ++channel)
		{
			tint.rgb[channel] = static_cast<float>(std::clamp(channels[channel], 0, channel_max)) / channel_scale;
		}
		return tint;
	}

	void player_model_library::add_item_overlays(const instance_pieces& pieces, model_sex sex, std::size_t body_joints,
	                                             model_draw& draw)
	{
		if (pieces.count == 0)
		{
			return;
		}
		const std::span<const resolved_piece> worn = std::span<const resolved_piece>(m_pieces).subspan(pieces.first, pieces.count);
		m_covers.clear();
		for (const resolved_piece& piece : worn)
		{
			m_covers.push_back(model_cover{piece.view->info->rank_order, piece.view->info->covers[static_cast<std::size_t>(sex)]});
		}
		draw.hidden_zones = hidden_zones_above(m_covers, 0); // the body is rank 0
		for (std::size_t index = 0; index < worn.size(); ++index)
		{
			const resolved_piece& piece = worn[index];
			model_overlay overlay;
			overlay.mesh = piece.view->mesh;
			overlay.item_display_id = piece.worn.display_id + 1; // how the renderer learns the piece was drawn
			overlay.submesh_mask = piece.view->submesh_mask;
			if (piece.worn.tinted)
			{
				overlay.item_tint = item_tint_of(piece.worn.tint);
				overlay.tint_mask = piece.view->tint_mask;
				// the tint colour as tint_recolor::recolor_frame reads the spec: each channel clamped to a byte
				const auto byte_of = [](int value)
				{
					return static_cast<std::uint8_t>(std::clamp(value, 0, channel_max));
				};
				const color target{byte_of(piece.worn.tint.r), byte_of(piece.worn.tint.g), byte_of(piece.worn.tint.b),
				                   static_cast<std::uint8_t>(channel_max)};
				for (std::size_t submesh = 0; submesh < piece.view->mean_luma.size(); ++submesh)
				{
					overlay.tint_exponent[submesh] = tint_recolor::luma_exponent(piece.view->mean_luma[submesh], target);
				}
			}
			overlay.tail_base = static_cast<std::uint32_t>(body_joints) + piece.tail_offset;
			overlay.tail_count = piece.view->tail_joints;
			overlay.hidden_zones = hidden_zones_above(m_covers, m_covers[index].rank);
			overlay.rank = static_cast<std::uint32_t>(m_covers[index].rank); // never negative (refused at load)
			static_cast<void>(draw.add_overlay(overlay));
		}
	}

	player_model_library::instance_pieces player_model_library::resolve_pieces(const model_instance& instance)
	{
		instance_pieces out;
		out.first = m_pieces.size();
		out.tail_first = m_tail_pool.size();
		for (const model_worn_piece& worn : instance.worn)
		{
			if (m_pieces.size() - out.first >= model_worn_slot_count)
			{
				break; // the overlay list holds the hair and one piece per slot
			}
			const item_view* const view = m_items.view(worn.display_id, instance.sex);
			if (view == nullptr)
			{
				continue; // not drawable here: the renderer keeps such a piece a sprite
			}
			resolved_piece& piece = m_pieces.emplace_back();
			piece.view = view;
			piece.worn = worn;
			piece.tail_offset = out.tail_joints;
			if (view->tail_joints > 0)
			{
				out.tail_joints += view->tail_joints;
				m_tail_pool.push_back(worn.display_id);
			}
		}
		out.count = m_pieces.size() - out.first;
		out.tail_count = m_tail_pool.size() - out.tail_first;
		return out;
	}

	void player_model_library::resolve(std::span<const model_instance> instances, std::vector<model_draw>& draws,
	                                   std::vector<std::size_t>& sources)
	{
		draws.clear();
		sources.clear();
		m_head_tops.clear();
		m_posed.clear();
		m_pieces.clear();
		m_tail_pool.clear();
		m_instance_pieces.clear();
		// every palette lands in m_palettes before any span is taken, so no growth moves one under a draw; an
		// instance's palette is its body's joints, then the tail joints of its worn pieces (an upper bound: a pose
		// shared with an earlier one takes no room)
		std::size_t joints = 0;
		for (const model_instance& instance : instances)
		{
			const sex_slot& slot = m_sexes[static_cast<std::size_t>(instance.sex)];
			const bool drawable = slot.model != nullptr && slot.mesh != no_model_mesh;
			const instance_pieces pieces = drawable ? resolve_pieces(instance) : instance_pieces{};
			m_instance_pieces.push_back(pieces);
			joints += drawable ? slot.model->joints().size() + pieces.tail_joints : 0;
		}
		m_palettes.resize(joints);
		std::size_t at = 0;
		for (std::size_t index = 0; index < instances.size(); ++index)
		{
			const model_instance& instance = instances[index];
			const sex_slot& slot = m_sexes[static_cast<std::size_t>(instance.sex)];
			if (slot.model == nullptr || slot.mesh == no_model_mesh)
			{
				continue;
			}
			const player_model& model = *slot.model;
			const instance_pieces& pieces = m_instance_pieces[index];
			const std::span<const std::uint32_t> tails =
				std::span<const std::uint32_t>(m_tail_pool).subspan(pieces.tail_first, pieces.tail_count);
			const auto shared = std::ranges::find_if(m_posed, [&instance, tails](const posed_sample& posed)
			                                         { return same_pose(posed, instance, tails); });
			std::size_t posed_index = static_cast<std::size_t>(shared - m_posed.begin());
			if (shared == m_posed.end())
			{
				sample_instance(model, instance);
				m_sampler.compute_palette(model, m_pose, m_palette_scratch);
				std::ranges::copy(m_palette_scratch, m_palettes.begin() + static_cast<std::ptrdiff_t>(at));
				posed_sample& posed = m_posed.emplace_back();
				posed.sex = instance.sex;
				posed.pose = instance.pose;
				posed.blend_from = instance.blend_from;
				posed.blend_weight = instance.blend_weight;
				posed.palette_at = at;
				const std::size_t body_joints = m_palette_scratch.size();
				posed.joints = body_joints + pieces.tail_joints;
				posed.tail_ids.assign(tails.begin(), tails.end());
				model_pose_sampler::corrective_weights(slot.correctives, m_pose, posed.morphs);
				const std::vector<model_math::mat4>& globals = m_sampler.globals();
				if (slot.head_joint >= 0 && static_cast<std::size_t>(slot.head_joint) < globals.size())
				{
					posed.head = globals[static_cast<std::size_t>(slot.head_joint)];
				}
				// each tail piece's own joints, sampled on its skeleton at the same clips (after the body's reads of
				// m_pose and the sampler's globals above, which this overwrites)
				for (std::size_t at_piece = 0; at_piece < pieces.count; ++at_piece)
				{
					const resolved_piece& piece = m_pieces[pieces.first + at_piece];
					if (piece.view->tail_joints == 0)
					{
						continue;
					}
					sample_instance(*piece.view->model, instance);
					m_sampler.compute_palette(*piece.view->model, m_pose, m_palette_scratch);
					const std::span<const model_math::mat4> tail =
						std::span<const model_math::mat4>(m_palette_scratch).subspan(body_joints, piece.view->tail_joints);
					std::ranges::copy(tail, m_palettes.begin() + static_cast<std::ptrdiff_t>(
												at + body_joints + piece.tail_offset));
				}
				at += posed.joints;
				posed_index = m_posed.size() - 1;
			}
			const posed_sample& posed = m_posed[posed_index];
			model_draw draw{};
			draw.mesh = slot.mesh;
			draw.palette = std::span<const model_math::mat4>(m_palettes).subspan(posed.palette_at, posed.joints);
			draw.camera = camera_for(slot.config, instance.facing_degrees);
			draw.tints = tints_for(model, slot.config, instance);
			draw.visible_submeshes = instance.visible_submeshes;
			draw.morph_weights = posed.morphs;
			constexpr std::int32_t mask_bits = 32; // model_overlay::submesh_mask is a u32
			if (instance.hair_piece != no_hair_piece && instance.hair_piece < mask_bits && slot.hair_mesh != no_model_mesh)
			{
				model_overlay hair;
				hair.mesh = slot.hair_mesh;
				hair.submesh_mask = 1U << static_cast<std::uint32_t>(instance.hair_piece);
				hair.tint = instance.tints.hair;
				static_cast<void>(draw.add_overlay(hair));
			}
			add_item_overlays(pieces, instance.sex, slot.model->joints().size(), draw);
			draws.push_back(draw);
			sources.push_back(index);
			m_head_tops.push_back(posed.head.has_value() ? head_top_of(slot, *posed.head, draw.camera)
			                                             : std::nullopt);
		}
	}

} // namespace hb::client
