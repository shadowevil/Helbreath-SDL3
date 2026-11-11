#include "player_model_doll.h"

#include "appearance_colors.h"
#include "asset_archives.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace hb::client
{

	namespace
	{
		// the data's sex keys, in model_sex order
		constexpr auto doll_sex_names = std::to_array<std::string_view>({"male", "female"});
		static_assert(doll_sex_names.size() == model_sex_count, "one doll block name per model sex");
		constexpr std::string_view doll_key = "doll";

		// the breath and sway repeat together after this many seconds (4 s and 6.5 s meet at 52 s), so the clock can
		// wrap there and keep its float precision however long the sheet stays open
		constexpr double motion_cycle_seconds = 52.0;

		constexpr model_math::vec3 model_right{1.0f, 0.0f, 0.0f};   // the figure's left, screen right
		constexpr model_math::vec3 model_forward{0.0f, 0.0f, 1.0f}; // toward the viewer

		using model_math::inverse;
		using model_math::multiply;

		// the rotation of an affine transform (any scale divided out of its columns)
		[[nodiscard]] model_math::quat rotation_of(const model_math::mat4& m)
		{
			std::array<model_math::vec3, 3> axis{};
			for (std::size_t col = 0; col < axis.size(); ++col)
			{
				const model_math::vec3 v{m.at(0, col), m.at(1, col), m.at(2, col)};
				const float length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
				axis[col] = length > 0.0f ? model_math::vec3{v.x / length, v.y / length, v.z / length} : v;
			}
			// r(row, col) = axis[col] component row; the trace method, largest diagonal first for stability
			const float r00 = axis[0].x, r11 = axis[1].y, r22 = axis[2].z;
			const float r01 = axis[1].x, r02 = axis[2].x, r10 = axis[0].y;
			const float r12 = axis[2].y, r20 = axis[0].z, r21 = axis[1].z;
			const float trace = r00 + r11 + r22;
			model_math::quat q{};
			if (trace > 0.0f)
			{
				const float s = std::sqrt(trace + 1.0f) * 2.0f;
				q = {(r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25f * s};
			}
			else if (r00 > r11 && r00 > r22)
			{
				const float s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f;
				q = {0.25f * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s};
			}
			else if (r11 > r22)
			{
				const float s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f;
				q = {(r01 + r10) / s, 0.25f * s, (r12 + r21) / s, (r02 - r20) / s};
			}
			else
			{
				const float s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f;
				q = {(r02 + r20) / s, (r12 + r21) / s, 0.25f * s, (r10 - r01) / s};
			}
			return model_math::normalize(q);
		}

		[[nodiscard]] std::int32_t joint_named(const player_model& model, std::string_view name)
		{
			const std::span<const player_model::joint> joints = model.joints();
			const auto found = std::ranges::find(joints, name, &player_model::joint::name);
			return found == joints.end() ? -1 : static_cast<std::int32_t>(found - joints.begin());
		}

		[[nodiscard]] model_math::vec3 joint_origin(const model_math::mat4& global)
		{
			constexpr std::size_t translation_col = 3;
			return {global.at(0, translation_col), global.at(1, translation_col), global.at(2, translation_col)};
		}
	} // namespace

	void player_model_doll::read_configs(const asset_archives& archives)
	{
		m_configs_read = true;
		const std::vector<std::uint8_t> bytes = archives.read_data(player_models_entry);
		const nlohmann::json document = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false);
		if (!document.is_object())
		{
			return; // the library has logged it
		}
		for (std::size_t sex = 0; sex < model_sex_count; ++sex)
		{
			const nlohmann::json side = document.value(std::string(doll_sex_names[sex]), nlohmann::json::object());
			const nlohmann::json block = side.value(std::string(doll_key), nlohmann::json::object());
			doll_config& config = m_sexes[sex].config;
			config.clip = block.value("clip", std::string());
			config.camera_pitch_degrees = block.value("camera_pitch_degrees", 0.0f);
			config.centre_x = block.value("centre_x", 0.0f);
			config.top = block.value("top", 0.0f);
			config.bottom = block.value("bottom", 0.0f);
		}
	}

	model_camera player_model_doll::camera_of(const sex_doll& doll)
	{
		model_camera camera{};
		camera.pitch_degrees = doll.config.camera_pitch_degrees;
		camera.yaw_degrees = 0.0f; // facing the viewer, as the doll art does
		camera.px_per_metre = doll.art_px_per_metre / art_px_per_cell_unit;
		return camera;
	}

	model_morph_weights player_model_doll::doll_morphs(const player_model& model, const player_model_library& library,
	                                                   model_sex sex, const model_pose& pose)
	{
		model_morph_weights weights = library.pose_morphs(sex, pose);
		const std::int32_t doll_slot = model.morph_slot(model_morph_doll);
		if (doll_slot >= 0)
		{
			weights[static_cast<std::size_t>(doll_slot)] = doll_morph_weight;
		}
		return weights;
	}

	bool player_model_doll::prepare(sex_doll& doll, const player_model& model, const player_model_library& library,
	                                model_sex sex)
	{
		const player_model::clip* const clip = doll.config.clip.empty() ? nullptr : model.find_clip(doll.config.clip);
		if (clip == nullptr || doll.config.bottom <= doll.config.top)
		{
			log::warning("player models: no doll clip or framing for '{}'; the character sheet keeps the sprite doll",
			             doll.config.clip);
			return false;
		}
		model_pose_sampler::sample(model, *clip, 0.0f, false, doll.base);
		// the palette composes the globals first, so both are this pose's
		m_sampler.compute_palette(model, doll.base, m_palette);
		const std::vector<model_math::mat4>& globals = m_sampler.globals();
		const std::span<const player_model::joint> joints = model.joints();

		// the layer joints, each under its nearest layered ancestor (else the motion is left off: a static doll)
		doll.layered = true;
		for (std::size_t index = 0; index < layer_count; ++index)
		{
			const std::int32_t joint = joint_named(model, layer_joints[index].name);
			doll.joints[index] = joint;
			const std::int32_t parent = joint >= 0 ? joints[static_cast<std::size_t>(joint)].parent : -1;
			if (parent < 0)
			{
				doll.layered = false;
				continue;
			}
			doll.parent_rotation[index] = rotation_of(globals[static_cast<std::size_t>(parent)]);
			const std::size_t above = layer_joints[index].parent_layer;
			if (above == no_layer)
			{
				continue;
			}
			bool found = false;
			for (std::int32_t at = parent; at >= 0 && !found; at = joints[static_cast<std::size_t>(at)].parent)
			{
				found = at == doll.joints[above];
			}
			doll.layered = doll.layered && found;
		}

		// the figure's extent along the camera's up, as the fit measured it (every posed vertex)
		const model_math::mat4 view = model_view_rotation(model_camera{doll.config.camera_pitch_degrees, 0.0f, 1.0f});
		const model_math::vec3 up{view.at(1, 0), view.at(1, 1), view.at(1, 2)};
		doll.up_min = std::numeric_limits<float>::infinity();
		doll.up_max = -std::numeric_limits<float>::infinity();
		const std::span<const player_model::vertex> vertices = model.vertices();
		const model_morph_weights morphs = doll_morphs(model, library, sex, doll.base);
		const std::size_t keys = model.morph_targets().size();
		const bool keyed = model.morph_offsets().size() == vertices.size() * keys;
		for (std::size_t vertex = 0; vertex < vertices.size(); ++vertex)
		{
			const player_model::vertex& v = vertices[vertex];
			// the shape keys as the draw applies them, before skinning
			model_math::vec3 rest = v.position;
			for (std::size_t key = 0; keyed && key < keys; ++key)
			{
				const model_morph_offset& offset = model.morph_offset(vertex, key);
				rest = {rest.x + offset[0] * morphs[key], rest.y + offset[1] * morphs[key],
				        rest.z + offset[2] * morphs[key]};
			}
			model_math::vec3 skinned{};
			for (std::size_t slot = 0; slot < player_model::influences_per_vertex; ++slot)
			{
				const float weight = v.weights[slot];
				if (weight <= 0.0f || v.joints[slot] >= m_palette.size())
				{
					continue;
				}
				const model_math::vec3 p = model_math::transform_point(m_palette[v.joints[slot]], rest);
				skinned = {skinned.x + p.x * weight, skinned.y + p.y * weight, skinned.z + p.z * weight};
			}
			const float along = up.x * skinned.x + up.y * skinned.y + up.z * skinned.z;
			doll.up_min = std::min(doll.up_min, along);
			doll.up_max = std::max(doll.up_max, along);
		}
		if (!(doll.up_max > doll.up_min))
		{
			return false;
		}
		doll.art_px_per_metre = (doll.config.bottom - doll.config.top) / (doll.up_max - doll.up_min);
#ifdef DEF_CLAUDE_TESTING
		constexpr std::array<std::string_view, 2> sides{"Right", "Left"};
		for (std::size_t hand = 0; hand < sides.size(); ++hand)
		{
			const std::string prefix = std::string("mixamorig:") + std::string(sides[hand]) + "Hand";
			for (std::size_t finger = 0; finger < grip_middle_joints; ++finger)
			{
				doll.grips[hand].middle[finger] = joint_named(model, prefix + "Middle" + std::to_string(finger + 1));
			}
			doll.grips[hand].index = joint_named(model, prefix + "Index1");
			doll.grips[hand].pinky = joint_named(model, prefix + "Pinky1");
		}
#endif
		return true;
	}

	float player_model_doll::clock_seconds()
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_fixed_time.has_value())
		{
			return *m_fixed_time;
		}
#endif
		const auto now = std::chrono::steady_clock::now();
		if (!m_has_started)
		{
			m_started = now;
			m_has_started = true;
		}
		const double elapsed = std::chrono::duration<double>(now - m_started).count();
		return static_cast<float>(std::fmod(elapsed, motion_cycle_seconds));
	}

	void player_model_doll::layered_pose(const sex_doll& doll, float seconds)
	{
		m_pose.local = doll.base.local;
		if (!doll.layered)
		{
			return;
		}
		const float breath = std::sin(full_turn_radians * seconds / breath_seconds);
		const float sway_right = std::sin(full_turn_radians * seconds / sway_seconds);
		const float sway_left = std::sin(full_turn_radians * seconds / sway_seconds + sway_left_phase);
		const auto turn = [](const model_math::vec3& axis, float degrees)
		{ return model_math::axis_angle(axis, degrees * degrees_to_radians); };

		// each layer's subtree, turned in model space; the neck turns back to level, so the head rides the chest
		// without nodding, and the arms keep their fitted angle plus their own sway
		std::array<model_math::quat, layer_count> world{};
		const auto at = [&world](layer which) -> model_math::quat& { return world[static_cast<std::size_t>(which)]; };
		at(layer::spine) = turn(model_right, breath * spine_breath_degrees);
		at(layer::chest) = turn(model_right, breath * (spine_breath_degrees + chest_breath_degrees));
		at(layer::neck) = model_math::quat{};
		at(layer::left_shoulder) = multiply(at(layer::chest), turn(model_forward, breath * shoulder_breath_degrees));
		at(layer::right_shoulder) = multiply(at(layer::chest), turn(model_forward, -breath * shoulder_breath_degrees));
		at(layer::left_arm) = turn(model_right, sway_left * arm_sway_degrees);
		at(layer::right_arm) = turn(model_right, sway_right * arm_sway_degrees);
		at(layer::left_forearm) = multiply(at(layer::left_arm), turn(model_right, sway_left * elbow_sway_degrees));
		at(layer::right_forearm) = multiply(at(layer::right_arm), turn(model_right, sway_right * elbow_sway_degrees));

		// a joint's local turn that gives its subtree that model-space rotation, under whatever its ancestors turned:
		// the change from the nearest layered ancestor's, carried into the parent's frame
		for (std::size_t index = 0; index < layer_count; ++index)
		{
			const std::size_t above = layer_joints[index].parent_layer;
			const model_math::quat inherited = above == no_layer ? model_math::quat{} : world[above];
			const model_math::quat change = multiply(inverse(inherited), world[index]);
			const model_math::quat& parent = doll.parent_rotation[index];
			const model_math::quat local_change = multiply(multiply(inverse(parent), change), parent);
			model_math::joint_transform& joint = m_pose.local[static_cast<std::size_t>(doll.joints[index])];
			joint.rotation = model_math::normalize(multiply(local_change, joint.rotation));
		}
	}

#ifdef DEF_CLAUDE_TESTING
	player_model_doll::grip_probe player_model_doll::grip_of(const sex_doll& doll, const grip_joints& grip) const
	{
		const std::vector<model_math::mat4>& globals = m_sampler.globals();
		const auto valid = [&globals](std::int32_t joint)
		{ return joint >= 0 && static_cast<std::size_t>(joint) < globals.size(); };
		if (!valid(grip.index) || !valid(grip.pinky) || !std::ranges::all_of(grip.middle, valid))
		{
			return {};
		}
		model_math::vec3 centre{};
		for (const std::int32_t joint : grip.middle)
		{
			const model_math::vec3 p = joint_origin(globals[static_cast<std::size_t>(joint)]);
			centre = {centre.x + p.x, centre.y + p.y, centre.z + p.z};
		}
		const float count = static_cast<float>(grip_middle_joints);
		centre = {centre.x / count, centre.y / count, centre.z / count};
		const model_math::vec3 a = joint_origin(globals[static_cast<std::size_t>(grip.index)]);
		const model_math::vec3 b = joint_origin(globals[static_cast<std::size_t>(grip.pinky)]);
		const model_math::vec3 line{a.x - b.x, a.y - b.y, a.z - b.z};
		const model_math::mat4 view = model_view_rotation(camera_of(doll));
		const auto view_of = [&view](const model_math::vec3& p, std::size_t row)
		{ return view.at(row, 0) * p.x + view.at(row, 1) * p.y + view.at(row, 2) * p.z; };
		const float line_up = view_of(line, 1);
		const float sign = line_up >= 0.0f ? 1.0f : -1.0f; // the line's upward end, as the fit read it
		grip_probe out{};
		out.x = doll.config.centre_x + view_of(centre, 0) * doll.art_px_per_metre;
		out.y = doll.config.bottom - (view_of(centre, 1) - doll.up_min) * doll.art_px_per_metre;
		out.degrees = std::atan2(sign * view_of(line, 0), sign * line_up) / degrees_to_radians;
		return out;
	}
#endif

	bool player_model_doll::draw(renderer& target, const asset_archives& archives, player_model_library& library,
	                             const hb::shared::game::appearance& look, int left, int top)
	{
#ifdef DEF_CLAUDE_TESTING
		m_probe.drawn = false;
#endif
		if (!m_configs_read)
		{
			read_configs(archives);
		}
		const auto sex = static_cast<model_sex>(look.sex % model_sex_count);
		const player_model* const model = library.model(sex);
		if (model == nullptr || !library.ready(sex))
		{
			return false;
		}
		sex_doll& doll = m_sexes[static_cast<std::size_t>(sex)];
		if (!doll.tried)
		{
			doll.tried = true;
			doll.ready = prepare(doll, *model, library, sex);
		}
		if (!doll.ready)
		{
			return false;
		}
		const float seconds = clock_seconds();
		layered_pose(doll, seconds);
		m_sampler.compute_palette(*model, m_pose, m_palette);

		model_instance instance{};
		instance.sex = sex;
		instance.tints = appearance::tints_for(look);
		model_draw draw{};
		draw.mesh = library.mesh(sex);
		draw.palette = m_palette;
		draw.camera = camera_of(doll);
		draw.tints = player_model_library::tints_for(*model, library.config(sex), instance);
		draw.visible_submeshes = library.worn_visibility(sex);
		draw.morph_weights = doll_morphs(*model, library, sex, m_pose);
		// the 3D hair, on the body's palette, where the sex has it (the sheet then skips the sprite hair)
		const std::int32_t hair_piece = library.hair_piece(sex, look.hair_style);
		if (hair_piece != no_hair_piece && library.hair_mesh(sex) != no_model_mesh)
		{
			model_overlay hair;
			hair.mesh = library.hair_mesh(sex);
			hair.submesh_mask = 1U << static_cast<std::uint32_t>(hair_piece);
			hair.tint = instance.tints.hair;
			static_cast<void>(draw.add_overlay(hair));
		}
#ifdef DEF_CLAUDE_TESTING
		if (!m_morph_enabled)
		{
			draw.morph_weights = model_morph_weights{};
		}
		if (!m_underwear_shown)
		{
			draw.visible_submeshes = all_model_submeshes;
			for (const auto& [covered, garment] : model_covered_body)
			{
				draw.visible_submeshes &= ~model->submesh_mask(garment);
			}
		}
#endif

		// the cell, square, with the model origin at its anchor: the origin sits at the art's centre_x and where the
		// figure's lowest point lands on the art's bottom row
		const float feet_x = static_cast<float>(left) + doll.config.centre_x;
		const float feet_y = static_cast<float>(top) + doll.config.bottom + doll.up_min * doll.art_px_per_metre;
		const float cell_side_art = static_cast<float>(model_cell_width) * art_px_per_cell_unit;
		rect pixels{};
		if (!target.ui_rect_to_pixels(feet_x - static_cast<float>(model_cell_anchor_x) * art_px_per_cell_unit,
		                              feet_y - static_cast<float>(model_cell_anchor_y) * art_px_per_cell_unit,
		                              cell_side_art, cell_side_art, pixels))
		{
			return false;
		}
		const int side = pixels.width;
		model_cell cell{};
		if (side <= 0 || side > model_page_side || !target.render_model_doll(draw, side, cell))
		{
			return false;
		}
		const texture* const page = target.model_doll_target();
		if (page == nullptr)
		{
			return false;
		}
		// texel for output pixel: the cell was rendered at exactly this size
		target.draw_at_pixels(*page, cell.source, rect{pixels.x, pixels.y, side, side}, untinted_color,
		                      pixel_blend::alpha, 0.0);
#ifdef DEF_CLAUDE_TESTING
		m_probe.drawn = true;
		m_probe.sex = static_cast<int>(sex);
		m_probe.cell_side = side;
		m_probe.pixels = rect{pixels.x, pixels.y, side, side};
		m_probe.art_px_per_metre = doll.art_px_per_metre;
		m_probe.feet_x = doll.config.centre_x;
		m_probe.feet_y = doll.config.bottom + doll.up_min * doll.art_px_per_metre;
		m_probe.time_seconds = seconds;
		const std::int32_t doll_slot = model->morph_slot(model_morph_doll);
		m_probe.morph_weight = doll_slot >= 0 ? draw.morph_weights[static_cast<std::size_t>(doll_slot)] : 0.0f;
		m_probe.morph_weights = draw.morph_weights;
		m_probe.right = grip_of(doll, doll.grips[0]);
		m_probe.left = grip_of(doll, doll.grips[1]);
#endif
		return true;
	}

} // namespace hb::client
