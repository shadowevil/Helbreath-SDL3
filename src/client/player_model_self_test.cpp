// 3D player models, waves 3-4: both .glb load from models.hba, and the pose sampler's bind pose, ends and loops hold.

#include "player_model.h"
#include "player_model_library.h" // the material names

#include "asset_archives.h"
#include "model_math.h"
#include "model_pose.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::client
{
	namespace
	{
		namespace math = model_math;

		// The export's report (working/player_renders/glb/player_<sex>.json): the same for both sexes.
		constexpr std::size_t expected_joint_count = 65;
		constexpr std::size_t expected_body_triangle_count = 8000;
		constexpr std::size_t expected_direction_count = 8; // the 1999 game's eight facings
		constexpr std::size_t expected_rgb_channels = 3;    // skin_base_color: red, green, blue
		// the clips every export carries; their lengths are the source animations' own (a re-export may change one), so
		// the check is that each has a length and both sexes agree on it, not a number written here
		constexpr auto expected_clips = std::to_array<std::string_view>({
			"stand_peace",
			"stand_combat",
			"walking_peace",
			"walking_combat",
			"running",
			"attack_melee",
			"attack_bow",
			"attack_bowing_peace",
			"spell_cast_windup",
			"being_hit",
			"dying",
		});
		constexpr auto sexes = std::to_array<std::string_view>({"male", "female"});
		constexpr float duration_tolerance_seconds = 0.001f;
		constexpr float matrix_tolerance = 1e-4f; // the plan's wave 4 bar: bind pose bones within 1e-4
		constexpr float pose_tolerance = 1e-4f;
		constexpr float loop_probe_fraction = 0.37f; // an arbitrary mid-clip point, off any key at 30 fps
		constexpr std::size_t triangle_corners = 3;

		[[nodiscard]] bool palette_is_identity(const std::vector<math::mat4>& palette)
		{
			const math::mat4 identity{};
			for (const math::mat4& matrix : palette)
			{
				for (std::size_t element = 0; element < identity.m.size(); ++element)
				{
					if (!(std::abs(matrix.m[element] - identity.m[element]) <= matrix_tolerance))
					{
						return false;
					}
				}
			}
			return !palette.empty();
		}

		[[nodiscard]] bool palette_is_finite(const std::vector<math::mat4>& palette)
		{
			for (const math::mat4& matrix : palette)
			{
				for (const float element : matrix.m)
				{
					if (!std::isfinite(element))
					{
						return false;
					}
				}
			}
			return !palette.empty();
		}

		[[nodiscard]] bool near(const math::vec3& a, const math::vec3& b)
		{
			return std::abs(a.x - b.x) <= pose_tolerance && std::abs(a.y - b.y) <= pose_tolerance &&
			       std::abs(a.z - b.z) <= pose_tolerance;
		}

		// q and -q are the same rotation
		[[nodiscard]] bool near(const math::quat& a, const math::quat& b)
		{
			return std::abs(std::abs(math::dot(a, b)) - 1.0f) <= pose_tolerance;
		}

		[[nodiscard]] bool poses_match(const model_pose& a, const model_pose& b)
		{
			if (a.local.size() != b.local.size() || a.local.empty())
			{
				return false;
			}
			for (std::size_t index = 0; index < a.local.size(); ++index)
			{
				const math::joint_transform& left = a.local[index];
				const math::joint_transform& right = b.local[index];
				if (!near(left.translation, right.translation) || !near(left.rotation, right.rotation) ||
				    !near(left.scale, right.scale))
				{
					return false;
				}
			}
			return true;
		}

		// Hand-built tracks and poses, so each sampling rule is checked against a value worked out by hand.
		void check_sampling_rules(const std::function<void(bool, std::string_view)>& expect)
		{
			constexpr float quarter_turn = 1.5707963f; // 90 degrees
			const math::vec3 up{0.0f, 1.0f, 0.0f};
			player_model::track<math::vec3> stepped{};
			stepped.times = {1.0f, 2.0f};
			stepped.values = {math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{3.0f, 0.0f, 0.0f}};
			stepped.mode = player_model::interpolation::step;
			expect(near(model_pose_sampler::sample_track(stepped, 1.75f), stepped.values[0]),
			       "player model: a STEP track holds its key until the next");
			expect(near(model_pose_sampler::sample_track(stepped, 0.25f), stepped.values[0]),
			       "player model: a time before the first key reads the first key");
			player_model::track<math::vec3> linear = stepped;
			linear.mode = player_model::interpolation::linear;
			expect(near(model_pose_sampler::sample_track(linear, 1.5f), math::vec3{2.0f, 0.0f, 0.0f}),
			       "player model: a LINEAR track lerps between its keys");

			// the second key stored on the far hemisphere (-q): the shortest arc still turns 45 degrees at the midpoint
			player_model::track<math::quat> turning{};
			turning.times = {0.0f, 1.0f};
			const math::quat quarter = math::axis_angle(up, quarter_turn);
			turning.values = {math::quat{}, math::quat{-quarter.x, -quarter.y, -quarter.z, -quarter.w}};
			expect(near(model_pose_sampler::sample_track(turning, 0.5f), math::axis_angle(up, quarter_turn * 0.5f)),
			       "player model: a rotation track takes the shortest arc across the hemisphere flip");

			model_pose from{};
			model_pose to{};
			from.local.resize(1);
			to.local.resize(1);
			to.local[0].translation = {2.0f, 4.0f, 0.0f};
			to.local[0].rotation = quarter;
			model_pose mixed{};
			model_pose_sampler::blend(from, to, 0.5f, mixed);
			expect(near(mixed.local[0].translation, math::vec3{1.0f, 2.0f, 0.0f}) &&
			           near(mixed.local[0].rotation, math::axis_angle(up, quarter_turn * 0.5f)),
			       "player model: a half-weight crossfade lands halfway in translation and rotation");
		}
	}

	bool player_model_self_test(const asset_archives& archives)
	{
		static bool s_ran = false; // once per process, however many screens are built
		if (s_ran)
		{
			return true;
		}
		s_ran = true;
		hb::shared::util::self_test_checks check;
		std::uint32_t passed = 0;
		std::uint32_t total = 0;
		const auto expect = [&](bool condition, std::string_view what)
		{
			++total;
			passed += condition ? 1u : 0u;
			check(condition, what);
		};

		check_sampling_rules(expect);

		const std::vector<std::uint8_t> config_bytes = archives.read_data(player_models_entry);
		const nlohmann::json config = nlohmann::json::parse(config_bytes.begin(), config_bytes.end(), nullptr, false);
		expect(config.is_object(), std::format("player model: {} parses", player_models_entry));

		std::vector<std::string> loaded;
		// the first loaded sex's clip lengths, which the other must match (the same animations retargeted)
		std::vector<std::pair<std::string_view, float>> first_durations;
		for (const std::string_view sex : sexes)
		{
			const nlohmann::json side = config.is_object() ? config.value(std::string(sex), nlohmann::json::object())
			                                               : nlohmann::json::object();
			const std::string path = side.value("model", std::string());
			expect(!path.empty(), std::format("player model {}: {} names its model", sex, player_models_entry));
			const nlohmann::json yaws = side.value("direction_yaw_offsets_degrees", nlohmann::json::array());
			expect(yaws.is_array() && yaws.size() == expected_direction_count,
			       std::format("player model {}: {} direction yaw offsets", sex, expected_direction_count));
			expect(side.value("px_per_metre", 0.0) > 0.0 && side.contains("camera_pitch_degrees"),
			       std::format("player model {}: camera pitch and px_per_metre set", sex));
			const nlohmann::json skin_base = side.value("skin_base_color", nlohmann::json::array());
			expect(skin_base.is_array() && skin_base.size() == expected_rgb_channels,
			       std::format("player model {}: skin_base_color is an rgb triple", sex));

			const std::unique_ptr<player_model> model = player_model::load(archives, path);
			expect(model != nullptr, std::format("player model {}: {} loads", sex, path));
			if (model == nullptr)
			{
				continue;
			}
			expect(model->joints().size() == expected_joint_count,
			       std::format("player model {}: {} joints (got {})", sex, expected_joint_count, model->joints().size()));
			// the body alone, however it is split (body, body_under_<slot>): every submesh drawn in skin; what it
			// wears (underwear, later gear) adds submeshes of its own
			std::size_t body_triangles = 0;
			for (std::size_t part = 0; part < model->submeshes().size(); ++part)
			{
				if (model->submeshes()[part].material == model_material_skin)
				{
					body_triangles += model->gpu_submeshes()[part].index_count / triangle_corners;
				}
			}
			expect(body_triangles == expected_body_triangle_count,
			       std::format("player model {}: the body has {} triangles (got {})", sex, expected_body_triangle_count,
			                   body_triangles));
			expect(model->clips().size() == expected_clips.size(),
			       std::format("player model {}: {} clips (got {})", sex, expected_clips.size(), model->clips().size()));
			const bool first_sex = first_durations.empty();
			for (const std::string_view name : expected_clips)
			{
				const player_model::clip* clip = model->find_clip(name);
				const float duration = clip != nullptr ? clip->duration_seconds : 0.0f;
				expect(duration > 0.0f, std::format("player model {}: clip {} is there and lasts over 0 s (got {})", sex,
				                                    name, duration));
				if (first_sex)
				{
					first_durations.emplace_back(name, duration);
					continue;
				}
				const auto other = std::ranges::find(first_durations, name, &std::pair<std::string_view, float>::first);
				expect(other != first_durations.end() &&
				           std::abs(other->second - duration) <= duration_tolerance_seconds,
				       std::format("player model {}: clip {} lasts as long as in the first model ({} s, got {})", sex, name,
				                   other != first_durations.end() ? other->second : 0.0f, duration));
			}
			// named first: items() over value()'s temporary would iterate a destroyed object (the wave 6 crash)
			const nlohmann::json clip_map = side.value("clips", nlohmann::json::object());
			for (const auto& [action, clip_name] : clip_map.items())
			{
				expect(clip_name.is_string() && model->find_clip(clip_name.get<std::string>()) != nullptr,
				       std::format("player model {}: action {} maps to a clip the model has", sex, action));
			}
			// wave 7: the distance-driven loops name clips the model has, each with ground to cover
			const nlohmann::json loops = side.value("loop_metres", nlohmann::json::object());
			expect(loops.is_object() && !loops.empty(), std::format("player model {}: loop_metres is set", sex));
			for (const auto& [clip_name, metres] : loops.items())
			{
				expect(model->find_clip(clip_name) != nullptr && metres.is_number() && metres.get<double>() > 0.0,
				       std::format("player model {}: loop_metres {} is a clip it has, over 0 m", sex, clip_name));
			}
			// the gait cycles per loop (the walk <-> run phase carry): clips the model has, a whole count of 1 or more
			const nlohmann::json strides = side.value("loop_strides", nlohmann::json::object());
			for (const auto& [clip_name, count] : strides.items())
			{
				expect(model->find_clip(clip_name) != nullptr && count.is_number_integer() && count.get<int>() >= 1,
				       std::format("player model {}: loop_strides {} is a clip it has, 1 or more", sex, clip_name));
			}
			expect(side.value("turn_degrees_per_second", 0.0) > 0.0,
			       std::format("player model {}: turn_degrees_per_second is over 0", sex));
			// every transition row joins two actions the clip map knows (or "*"), with a blend of 0 ms or more
			const nlohmann::json transitions = side.value("transitions", nlohmann::json::array());
			expect(transitions.is_array(), std::format("player model {}: transitions is a list", sex));
			constexpr std::string_view any_action = "*"; // the table's wildcard end
			const auto known_action = [&clip_map, any_action](const std::string& name)
			{
				return name == any_action || clip_map.contains(name);
			};
			for (const nlohmann::json& row : transitions)
			{
				const bool valid = row.is_object() && known_action(row.value("from", std::string()))
				                   && known_action(row.value("to", std::string())) && row.value("blend_ms", -1.0) >= 0.0;
				expect(valid, std::format("player model {}: transition {} joins known actions", sex, row.dump()));
			}

			model_pose_sampler sampler;
			model_pose pose;
			std::vector<math::mat4> palette;
			model_pose_sampler::rest_pose(*model, pose);
			sampler.compute_palette(*model, pose, palette);
			expect(palette_is_identity(palette), std::format("player model {}: bind pose palette is identity", sex));

			for (const player_model::clip& clip : model->clips())
			{
				const float duration = clip.duration_seconds;
				model_pose_sampler::sample(*model, clip, 0.0f, false, pose);
				sampler.compute_palette(*model, pose, palette);
				const bool start_finite = palette_is_finite(palette);
				model_pose_sampler::sample(*model, clip, duration, false, pose);
				sampler.compute_palette(*model, pose, palette);
				expect(start_finite && palette_is_finite(palette),
				       std::format("player model {}: clip {} is finite at 0 and at its end", sex, clip.name));

				model_pose inside;
				model_pose wrapped;
				model_pose behind;
				const float probe = duration * loop_probe_fraction;
				model_pose_sampler::sample(*model, clip, probe, true, inside);
				model_pose_sampler::sample(*model, clip, probe + duration, true, wrapped);
				model_pose_sampler::sample(*model, clip, probe - duration, true, behind);
				expect(poses_match(inside, wrapped) && poses_match(inside, behind),
				       std::format("player model {}: clip {} wraps when looped", sex, clip.name));

				model_pose end;
				model_pose past;
				model_pose_sampler::sample(*model, clip, duration, false, end);
				model_pose_sampler::sample(*model, clip, duration + duration, false, past);
				expect(poses_match(end, past), std::format("player model {}: clip {} holds its end unlooped", sex,
				                                           clip.name));

				model_pose mixed;
				model_pose_sampler::sample(*model, clip, 0.0f, false, pose);
				model_pose_sampler::blend(pose, end, 0.0f, mixed);
				const bool from_holds = poses_match(mixed, pose);
				model_pose_sampler::blend(pose, end, 1.0f, mixed);
				expect(from_holds && poses_match(mixed, end),
				       std::format("player model {}: clip {} crossfade ends on its two poses", sex, clip.name));
			}
			loaded.push_back(std::format("{} {} joints {} clips", sex, model->joints().size(), model->clips().size()));
		}

		const std::string models = loaded.empty() ? std::string("none loaded")
		                                          : (loaded.size() == 1 ? loaded[0] : loaded[0] + ", " + loaded[1]);
		if (passed == total)
		{
			log::info("player model self-test PASSED ({}/{}): {}", passed, total, models);
		}
		else
		{
			log::error("player model self-test FAILED ({}/{} passed): {}", passed, total, models);
		}
		return check.ok();
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
