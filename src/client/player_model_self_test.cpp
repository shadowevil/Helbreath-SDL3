// 3D player models: both .glb load from models.hba (one textured body, a tint mask, 53 joints, 12 clips), and the
// pose sampler's bind pose, ends and loops hold; the body recolour's maths and the mask's regions; the pose
// correctives' driver reads a bone's turn and ramps it.

#include "player_model.h"
#include "player_model_library.h" // the material names
#include "tint_recolor.h"          // recolor_pixel: what the item tint maths is held to

#include "asset_archives.h"

#include "angles.h"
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
#include <limits>
#include <memory>
#include <optional>
#include <span>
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

		// The export's report (working/new_models/exported/reports/player_<sex>.report.json)
		constexpr std::size_t expected_joint_count = 53;
		// the body's triangles, per sex (male, female)
		constexpr std::array<std::size_t, 2> expected_body_triangle_counts{8772, 8961};
		constexpr std::size_t expected_direction_count = 8; // the 1999 game's eight facings
		// the clips every export carries; their lengths are the source animations' own (a re-export may change one), so
		// the check is that each has a length and both sexes agree on it, not a number written here
		constexpr auto expected_clips = std::to_array<std::string_view>({
			"stand_peace",
			"stand_combat",
			"walk_peace",
			"walk_combat",
			"run",
			"attack_peace",
			"attack_combat",
			"bow_attack",
			"spell_charge",
			"pickup",
			"hit",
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

			// the key-rate guess walks to the right key on uneven keys (a wrong guess either way), as the search does
			player_model::track<math::vec3> uneven{};
			uneven.times = {0.0f, 0.1f, 0.2f, 1.6f, 1.7f, 2.0f};
			uneven.values = {math::vec3{0.0f, 0.0f, 0.0f}, math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{2.0f, 0.0f, 0.0f},
			                 math::vec3{3.0f, 0.0f, 0.0f}, math::vec3{4.0f, 0.0f, 0.0f}, math::vec3{5.0f, 0.0f, 0.0f}};
			player_model::track<math::vec3> guessed = uneven;
			guessed.keys_per_second = static_cast<float>(uneven.times.size() - 1) / uneven.times.back();
			bool guess_matches = true;
			for (const float probe : {0.05f, 0.1f, 0.15f, 0.9f, 1.6f, 1.65f, 1.85f, 1.99f})
			{
				guess_matches = guess_matches && near(model_pose_sampler::sample_track(guessed, probe),
				                                      model_pose_sampler::sample_track(uneven, probe));
			}
			expect(guess_matches, "player model: the key-rate guess reads the same keys as the search");
			player_model::track<math::vec3> held = uneven;
			held.constant = true;
			expect(near(model_pose_sampler::sample_track(held, 1.65f), uneven.values[0]),
			       "player model: a constant track reads its first key at any time");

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

		// resolve's palette sharing: an instance posed exactly as an earlier one shares its palette (identical to its
		// own, head top unchanged); any difference in sex, clip, time, crossfade weight or source poses it apart
		void check_palette_sharing(const asset_archives& archives,
		                           const std::function<void(bool, std::string_view)>& expect)
		{
			player_model_library library;
			const bool loaded = library.load(archives);
			const player_model* const male = library.model(model_sex::male);
			const player_model* const female = library.model(model_sex::female);
			constexpr std::size_t clips_needed = 3;
			expect(loaded && male != nullptr && female != nullptr && male->clips().size() >= clips_needed,
			       "player model: palette sharing has both models and three clips to pose");
			if (!loaded || male == nullptr || female == nullptr || male->clips().size() < clips_needed)
			{
				return;
			}
			library.stand_in_meshes();
			const std::span<const player_model::clip> clips = male->clips();
			constexpr float base_share = 0.37f;  // the base pose's place in its clip
			constexpr float later_share = 0.47f; // a different time in the same clip
			constexpr float from_share = 0.2f;
			constexpr float other_from_share = 0.4f;
			constexpr float half_weight = 0.5f;
			constexpr float quarter_weight = 0.25f;
			constexpr float turned_degrees = 135.0f; // facing is per draw: never a reason to pose apart
			const auto at = [](const player_model::clip& clip, float share)
			{
				return model_clip_sample{clip.name, clip.duration_seconds * share, true};
			};
			model_instance base{};
			base.pose = at(clips[0], base_share);
			model_instance twin = base;
			twin.facing_degrees = turned_degrees;
			model_instance other_clip = base;
			other_clip.pose = at(clips[1], base_share);
			model_instance other_time = base;
			other_time.pose = at(clips[0], later_share);
			model_instance blended = base;
			blended.blend_from = at(clips[1], from_share);
			blended.blend_weight = half_weight;
			model_instance blended_twin = blended;
			blended_twin.facing_degrees = turned_degrees;
			model_instance other_weight = blended;
			other_weight.blend_weight = quarter_weight;
			model_instance other_from_time = blended;
			other_from_time.blend_from = at(clips[1], other_from_share);
			model_instance other_from_clip = blended;
			other_from_clip.blend_from = at(clips[2], from_share);
			model_instance other_sex = base;
			other_sex.sex = model_sex::female;
			const std::vector<model_instance> instances{base,         twin,         other_clip,      other_time,
			                                            blended,      blended_twin, other_weight,    other_from_time,
			                                            other_from_clip, other_sex};
			// each one's place in instances
			constexpr std::size_t base_at = 0;
			constexpr std::size_t twin_at = 1;
			constexpr std::size_t other_clip_at = 2;
			constexpr std::size_t other_time_at = 3;
			constexpr std::size_t blended_at = 4;
			constexpr std::size_t blended_twin_at = 5;
			constexpr std::size_t other_weight_at = 6;
			constexpr std::size_t other_from_clip_at = 8;
			constexpr std::size_t other_sex_at = 9;
			std::vector<model_draw> draws;
			std::vector<std::size_t> sources;
			library.resolve(instances, draws, sources);
			expect(draws.size() == instances.size(), "player model: palette sharing resolves every instance");
			if (draws.size() != instances.size())
			{
				return;
			}
			const auto shares = [&draws](std::size_t a, std::size_t b)
			{
				return draws[a].palette.data() == draws[b].palette.data();
			};
			expect(shares(twin_at, base_at) && shares(blended_twin_at, blended_at),
			       "player model: an instance posed as an earlier one shares its palette");
			bool apart = !shares(other_clip_at, base_at) && !shares(other_time_at, base_at)
			             && !shares(blended_at, base_at) && !shares(other_sex_at, base_at);
			for (std::size_t index = other_weight_at; index <= other_from_clip_at; ++index)
			{
				apart = apart && !shares(index, blended_at); // weight, crossfade time, crossfade clip
			}
			expect(apart, "player model: a different clip, time, weight, crossfade source or sex is posed apart");
			// a shared draw against the same instance resolved alone: the same palette
			const auto alone_matches = [&](std::size_t index)
			{
				const std::vector<math::mat4> shared(draws[index].palette.begin(), draws[index].palette.end());
				std::vector<model_draw> single;
				std::vector<std::size_t> single_sources;
				library.resolve(std::span<const model_instance>(&instances[index], 1), single, single_sources);
				if (single.size() != 1 || single[0].palette.size() != shared.size())
				{
					return false;
				}
				const auto same_matrix = [](const math::mat4& a, const math::mat4& b) { return a.m == b.m; };
				return std::ranges::equal(single[0].palette, shared, same_matrix);
			};
			const bool twin_alone = alone_matches(twin_at);
			library.resolve(instances, draws, sources); // the batch again: alone_matches replaced it
			expect(twin_alone && alone_matches(blended_twin_at),
			       "player model: a shared palette matches the instance posed alone");
		}

		// The item meshes (models/items/<key>_<sex>.glb, data/item_models.json): absent = an empty library; present =
		// every entry loads for both sexes on the body's skeleton, zones fit a 32-bit mask, display ids are unique and
		// the tint materials are real. The bodies' _COVER_ZONE (absent = 0) is read within the same range.
		void check_items(const asset_archives& archives, const std::function<void(bool, std::string_view)>& expect)
		{
			player_model_library library;
			const bool loaded = library.load(archives);
			item_model_library& items = library.items();
			for (std::size_t sex_index = 0; sex_index < sexes.size(); ++sex_index)
			{
				const player_model* body = library.model(static_cast<model_sex>(sex_index));
				if (body == nullptr)
				{
					continue;
				}
				std::size_t zoned = 0;
				bool in_range = true;
				for (const player_model::vertex& vertex : body->vertices())
				{
					zoned += vertex.cover_zone != 0 ? 1 : 0;
					in_range = in_range && vertex.cover_zone <= max_cover_zone;
				}
				expect(in_range, std::format("item models: the {} body's cover zones are all <= {} ({} of {} vertices "
				                             "zoned)", sexes[sex_index], max_cover_zone, zoned, body->vertices().size()));
			}
			if (archives.read_data(item_models_entry).empty())
			{
				expect(loaded && items.empty(), std::format("item models: {} is absent, so the library is empty",
				                                            item_models_entry));
				return;
			}
			expect(!items.empty(), std::format("item models: {} holds {} items", item_models_entry, items.item_count()));
			// the cover groups: each names real clips of both bodies, no clip sits in two groups, at most one group is
			// "*", and every clip of a body resolves to exactly one group
			const std::span<const cover_group> groups = items.cover_groups();
			const std::size_t rest_groups = static_cast<std::size_t>(
				std::ranges::count_if(groups, [](const cover_group& group) { return group.rest; }));
			expect(rest_groups <= 1, std::format("item models: at most one cover group is \"*\" (got {})", rest_groups));
			for (std::size_t sex_index = 0; sex_index < sexes.size() && !groups.empty(); ++sex_index)
			{
				const auto which = static_cast<model_sex>(sex_index);
				const player_model* body = library.model(which);
				if (body == nullptr)
				{
					continue;
				}
				bool real = true;
				for (const cover_group& group : groups)
				{
					real = real && std::ranges::all_of(group.clips, [body](const std::string& clip)
					                                   { return body->find_clip(clip) != nullptr; });
				}
				expect(real, std::format("item models: every clip a cover group names is a {} clip", sexes[sex_index]));
				bool single = true;
				for (const player_model::clip& clip : body->clips())
				{
					const auto named = static_cast<std::size_t>(std::ranges::count_if(
						groups, [&clip](const cover_group& group)
						{ return std::ranges::find(group.clips, clip.name) != group.clips.end(); }));
					// exactly one group: the one naming it, or (none naming it) the "*" group
					const cover_group& chosen = groups[items.cover_group_of(which, clip.name)];
					const bool names_it = std::ranges::find(chosen.clips, clip.name) != chosen.clips.end();
					single = single && ((named == 1 && names_it) || (named == 0 && rest_groups == 1 && chosen.rest));
				}
				expect(single, std::format("item models: every {} clip resolves to exactly one cover group", sexes[sex_index]));
			}
			std::vector<std::uint32_t> seen_ids;
			for (std::size_t index = 0; index < items.item_count(); ++index)
			{
				const item_model_info& info = items.item_at(index);
				bool unique = true;
				for (const std::uint32_t display_id : info.display_ids)
				{
					unique = unique && std::ranges::find(seen_ids, display_id) == seen_ids.end();
					seen_ids.push_back(display_id);
				}
				expect(unique, std::format("item models: {} display ids are on no other key", info.key));
				for (std::size_t sex_index = 0; sex_index < sexes.size(); ++sex_index)
				{
					const auto which = static_cast<model_sex>(sex_index);
					const player_model* body = library.model(which);
					const player_model* model = items.find_key(info.key, which);
					expect(model != nullptr && body != nullptr, std::format("item models: {} {} loads on the body's "
					                                                         "skeleton ({} tail joints)", info.key,
					                                                         sexes[sex_index],
					                                                         items.tail_joints(info.key, which)));
					if (model == nullptr || body == nullptr)
					{
						continue;
					}
					expect(model->joints().size() == body->joints().size() + items.tail_joints(info.key, which),
					       std::format("item models: {} {} joints are the body's {} plus its tail", info.key,
					                   sexes[sex_index], body->joints().size()));
					const std::size_t zone_count = std::max<std::size_t>(items.zone_names().size(), 1);
					expect(std::ranges::all_of(model->vertices(), [zone_count](const player_model::vertex& vertex)
					                           { return vertex.cover_zone < zone_count; }),
					       std::format("item models: {} {} vertices name only listed zones", info.key,
					                   sexes[sex_index]));
					// this sex's covers (a list serves both, an object names each) name only listed zones
					const std::uint32_t listed = zone_count >= 32 ? ~0U : (1U << zone_count) - 1;
					const auto within = [listed](const std::vector<std::uint32_t>& masks)
					{ return std::ranges::all_of(masks, [listed](std::uint32_t mask) { return (mask & ~listed) == 0; }); };
					expect(within(info.covers[sex_index]) && within(info.covers_doll[sex_index]),
					       std::format("item models: {} {} covers (every group) name only listed zones", info.key,
					                   sexes[sex_index]));
					// the body's one underwear region: hidden exactly when the item lists a piece to hide
					expect(info.hides_underwear[sex_index].empty() == (info.hides_underwear_mask[sex_index] == 0),
					       std::format("item models: {} {} hides the underwear region only when it lists a piece", info.key,
					                   sexes[sex_index]));
					const std::size_t group_total = std::max<std::size_t>(items.cover_groups().size(), 1);
					expect(info.covers[sex_index].size() == group_total && info.covers_doll[sex_index].size() == group_total,
					       std::format("item models: {} {} holds a covers mask per cover group ({})", info.key,
					                   sexes[sex_index], group_total));
					const bool real = std::ranges::all_of(info.tint_materials, [model](const std::string& material)
					                                      { return model->find_submesh(material) >= 0; });
					expect(real, std::format("item models: {} {} tint materials are materials of the mesh", info.key,
					                         sexes[sex_index]));
				}
			}
		}

		// Worn items' draw rules that need no assets: the luminance tint's maths (the HLSL port, mirrored in
		// model_tint_math) held to tint_recolor::recolor_pixel over sample pixels and tints, the add tint's clamp, and the
		// hidden-zone rule (the union of the covers of every piece of a HIGHER rank; zone 0 never hidden).
		void check_item_draw_maths(const std::function<void(bool, std::string_view)>& expect)
		{
			constexpr float channel_scale = 255.0f;
			constexpr int byte_tolerance = 1; // the CPU rounds to a byte, the mirror stays in float
			const std::array<color, 8> pixels{{{255, 255, 255, 255}, {0, 0, 0, 255}, {128, 128, 128, 255},
			                                   {200, 150, 100, 255}, {20, 40, 220, 255}, {240, 10, 10, 255},
			                                   {90, 200, 60, 255}, {250, 250, 5, 255}}};
			const std::array<color, 6> tints{{{255, 0, 0, 255}, {0, 0, 0, 255}, {255, 255, 255, 255},
			                                  {30, 60, 200, 255}, {240, 220, 40, 255}, {128, 128, 128, 255}}};
			const std::array<float, 3> exponents{0.5f, 1.0f, 2.0f};
			bool luminance_matches = true;
			for (const color& pixel : pixels)
			{
				for (const color& tint : tints)
				{
					for (const float exponent : exponents)
					{
						const color cpu = tint_recolor::recolor_pixel(pixel, tint, 1.0f, exponent);
						model_tint mirror;
						mirror.mode = model_tint_mode::luminance;
						mirror.rgb = {static_cast<float>(tint.r) / channel_scale, static_cast<float>(tint.g) / channel_scale,
						              static_cast<float>(tint.b) / channel_scale};
						const std::array<float, 3> texel{static_cast<float>(pixel.r) / channel_scale,
						                                 static_cast<float>(pixel.g) / channel_scale,
						                                 static_cast<float>(pixel.b) / channel_scale};
						const std::array<float, 3> gpu = model_tint_math::apply(mirror, exponent, texel);
						const std::array<int, 3> cpu_bytes{cpu.r, cpu.g, cpu.b};
						for (std::size_t channel = 0; channel < gpu.size(); ++channel)
						{
							const int gpu_byte = static_cast<int>(std::lround(gpu[channel] * channel_scale));
							luminance_matches = luminance_matches && std::abs(gpu_byte - cpu_bytes[channel]) <= byte_tolerance;
						}
					}
				}
			}
			expect(luminance_matches, "item tint: the shader's luminance tint matches tint_recolor::recolor_pixel (+-1)");
			// the add tint: the sprite adds the signed offset to the byte and clamps (recolor_frame's add mode)
			bool add_matches = true;
			for (const color& pixel : pixels)
			{
				for (const int offset : {-300, -90, 0, 60, 255})
				{
					model_tint add;
					add.mode = model_tint_mode::add;
					add.rgb = {static_cast<float>(offset) / channel_scale, 0.0f, 0.0f};
					const std::array<float, 3> texel{static_cast<float>(pixel.r) / channel_scale,
					                                 static_cast<float>(pixel.g) / channel_scale,
					                                 static_cast<float>(pixel.b) / channel_scale};
					const int gpu_red = static_cast<int>(std::lround(model_tint_math::apply(add, 1.0f, texel)[0] * channel_scale));
					add_matches = add_matches && gpu_red == std::clamp(static_cast<int>(pixel.r) + offset, 0, 255);
				}
			}
			expect(add_matches, "item tint: the shader's add tint is the sprite's signed offset, clamped");
			// the spec -> shader conversion: add keeps the sign, luminance clamps the target colour to a byte
			tint_recolor::tint_spec add_spec;
			add_spec.mode = hb::shared::game::tint_blend::add;
			add_spec.r = -51;
			add_spec.g = 102;
			add_spec.b = 0;
			const model_tint add_tint = player_model_library::item_tint_of(add_spec);
			tint_recolor::tint_spec lum_spec = add_spec;
			lum_spec.mode = hb::shared::game::tint_blend::luminance;
			const model_tint lum_tint = player_model_library::item_tint_of(lum_spec);
			expect(add_tint.mode == model_tint_mode::add && add_tint.rgb[0] < 0.0f && add_tint.rgb[1] > 0.0f
			           && lum_tint.mode == model_tint_mode::luminance && lum_tint.rgb[0] == 0.0f
			           && lum_tint.rgb[1] > 0.0f,
			       "item tint: a tint_spec becomes its shader tint (add signed, luminance clamped)");
			// the hidden-zone rule: rank 3 covers zone 2, rank 2 zones 2 and 5, rank 1 zone 7 and "none" (zone 0)
			const std::array<model_cover, 3> worn{{{3, 1U << 2}, {2, (1U << 2) | (1U << 5)}, {1, (1U << 7) | 1U}}};
			const std::uint32_t body_hidden = player_model_library::hidden_zones_above(worn, 0);
			const std::uint32_t under_hidden = player_model_library::hidden_zones_above(worn, 1);
			const std::uint32_t mid_hidden = player_model_library::hidden_zones_above(worn, 2);
			const std::uint32_t top_hidden = player_model_library::hidden_zones_above(worn, 3);
			expect(body_hidden == ((1U << 2) | (1U << 5) | (1U << 7)) && under_hidden == ((1U << 2) | (1U << 5))
			           && mid_hidden == (1U << 2) && top_hidden == 0,
			       "item draw: a layer hides the zones of every piece of a higher rank, never zone 0, never its own rank");
		}

	}

	namespace
	{
		// Pose correctives, the driver's maths: the twist about an axis (swing-twist split) and the ramp's clamp, on
		// hand-built rotations; then a corrective on the real skeleton read back from a hand-built pose.
		void check_corrective_maths(const std::function<void(bool, std::string_view)>& expect)
		{
			constexpr auto degrees_per_radian_f = static_cast<float>(hb::client::degrees_per_radian);
			constexpr float angle_tolerance_degrees = 0.01f;
			constexpr float weight_tolerance = 1e-5f;
			const math::vec3 axis{1.0f, 0.0f, 0.0f};
			const math::vec3 across{0.0f, 0.6f, 0.8f}; // unit, perpendicular to axis
			const auto twist_of = [](const math::quat& q, const math::vec3& about)
			{ return math::twist_radians(q, about) * degrees_per_radian_f; };
			bool pure = true;
			for (const float degrees : {-150.0f, -60.0f, 0.0f, 30.0f, 90.0f, 170.0f})
			{
				const math::quat q = math::axis_angle(axis, degrees / degrees_per_radian_f);
				const math::quat negated{-q.x, -q.y, -q.z, -q.w}; // the same rotation
				pure = pure && std::abs(twist_of(q, axis) - degrees) <= angle_tolerance_degrees
				       && std::abs(twist_of(negated, axis) - degrees) <= angle_tolerance_degrees;
			}
			expect(pure, "player model corrective: a turn about the axis reads back as its angle (either sign of q)");
			constexpr float swing_degrees = 70.0f;
			expect(std::abs(twist_of(math::axis_angle(across, swing_degrees / degrees_per_radian_f), axis))
			           <= angle_tolerance_degrees,
			       "player model corrective: a swing about a perpendicular axis has no twist");
			constexpr float twist_degrees = 40.0f;
			constexpr float mixed_swing_degrees = 50.0f;
			const math::quat swung = math::multiply(math::axis_angle(across, mixed_swing_degrees / degrees_per_radian_f),
			                                        math::axis_angle(axis, twist_degrees / degrees_per_radian_f));
			expect(std::abs(twist_of(swung, axis) - twist_degrees) <= angle_tolerance_degrees,
			       "player model corrective: swing after twist reads back the twist alone");

			struct ramp_case
			{
				float angle;
				float start;
				float full;
				float weight;
			};
			constexpr auto ramps = std::to_array<ramp_case>({
				{-5.0f, 0.0f, 60.0f, 0.0f},   // before the start
				{10.0f, 0.0f, 60.0f, 1.0f / 6.0f},
				{30.0f, 20.0f, 40.0f, 0.5f},
				{90.0f, 0.0f, 60.0f, 1.0f},   // past full
				{-30.0f, 0.0f, -60.0f, 0.5f}, // a ramp the other way
				{-90.0f, 0.0f, -60.0f, 1.0f},
				{10.0f, 10.0f, 10.0f, 0.0f},  // no span: never weighted
			});
			bool ramped = true;
			for (const ramp_case& ramp : ramps)
			{
				ramped = ramped && std::abs(model_pose_sampler::corrective_weight(ramp.angle, ramp.start, ramp.full)
				                            - ramp.weight) <= weight_tolerance;
			}
			expect(ramped, "player model corrective: the weight ramps start..full and clamps to 0..1");
		}

		// The tint mask and the regions measured under it: each body carries a mask whose skin and underwear strengths never
		// sum past 1, both regions have a mean, and the recolour an instance builds is the identity for the identity row.
		void check_tint_mask(const asset_archives& archives, const std::function<void(bool, std::string_view)>& expect)
		{
			constexpr int byte_max = 255;
			constexpr int rounding_slack = 2; // the mask's 8-bit rounding of two soft regions
			constexpr std::size_t sample_stride = 8 * 4; // every 8th texel of the RGBA bytes
			constexpr color tanned{219, 191, 161, 255};  // a skin row (appearance_colors skin id 2)
			constexpr color dyed{130, 14, 14, 255};      // an underwear row (underwear id 1)
			const model_recolor none{};
			player_model_library library;
			const bool loaded = library.load(archives);
			for (std::size_t sex_index = 0; sex_index < sexes.size(); ++sex_index)
			{
				const std::string_view sex = sexes[sex_index];
				const auto which = static_cast<model_sex>(sex_index);
				const player_model* const model = library.model(which);
				expect(loaded && model != nullptr, std::format("player model {}: loads for the tint mask", sex));
				if (model == nullptr || model->gpu_submeshes().empty())
				{
					continue;
				}
				const model_gpu_submesh& body = model->gpu_submeshes()[0];
				const std::span<const model_gpu_image> images = model->images();
				const bool masked = body.mask_image >= 0 && body.image >= 0
				                    && static_cast<std::size_t>(body.mask_image) < images.size()
				                    && static_cast<std::size_t>(body.image) < images.size();
				expect(masked, std::format("player model {}: the body names a tint mask beside its painted texture", sex));
				if (!masked)
				{
					continue;
				}
				const model_gpu_image& mask = images[static_cast<std::size_t>(body.mask_image)];
				const model_gpu_image& painted = images[static_cast<std::size_t>(body.image)];
				bool disjoint = true;
				std::size_t skin_texels = 0;
				std::size_t underwear_texels = 0;
				for (std::size_t at = 0; at + 1 < mask.rgba.size(); at += sample_stride)
				{
					disjoint = disjoint && mask.rgba[at] + mask.rgba[at + 1] <= byte_max + rounding_slack;
					skin_texels += mask.rgba[at] > 0 ? 1 : 0;
					underwear_texels += mask.rgba[at + 1] > 0 ? 1 : 0;
				}
				expect(mask.width == painted.width && mask.height == painted.height && disjoint && skin_texels > 0
				           && underwear_texels > 0,
				       std::format("player model {}: the mask is the texture's size, skin + underwear <= 1, both regions "
				                   "present (sampled {} / {} texels)", sex, skin_texels, underwear_texels));

				model_instance plain{};
				plain.sex = which;
				plain.tints = {untinted_color, untinted_color, untinted_color};
				expect(player_model_library::recolor_for(*model, plain) == none,
				       std::format("player model {}: skin id 1 and an unset underwear colour show the painted texture", sex));
				model_instance dressed = plain;
				dressed.tints.skin = tanned;
				dressed.tints.underwear = dyed;
				const model_recolor shifted = player_model_library::recolor_for(*model, dressed);
				expect(shifted.skin != none.skin && shifted.underwear != none.underwear,
				       std::format("player model {}: a skin row and an underwear row each shift their own region", sex));
				model_instance bare = dressed;
				bare.underwear_hidden = true;
				const model_recolor hidden = player_model_library::recolor_for(*model, bare);
				model_instance bare_plain = plain;
				bare_plain.underwear_hidden = true;
				const model_recolor hidden_plain = player_model_library::recolor_for(*model, bare_plain);
				const player_model::tint_regions_info& regions = model->tint_regions();
				const std::array<float, 3> to_painted_skin = model_recolor_math::shift_between(regions.skin, regions.underwear);
				expect(hidden.skin == shifted.skin && hidden.underwear != shifted.underwear
				           && hidden_plain.skin == none.skin && hidden_plain.underwear[0] == to_painted_skin[0]
				           && hidden_plain.underwear[1] == to_painted_skin[1] && hidden_plain.underwear[2] == to_painted_skin[2],
				       std::format("player model {}: with the underwear hidden its region takes the skin colour", sex));
			}
		}

		// The recolour's maths: the Lab conversion matches the texture tool's (OpenCV RGB2Lab values), a round trip returns the
		// colour, no shift is the texel untouched, a shift moves L at the mask's strength only, and L clamps.
		void check_recolor_maths(const std::function<void(bool, std::string_view)>& expect)
		{
			constexpr float lab_tolerance = 0.2f;   // measured against cv2: within 0.07 on these colours
			constexpr float trip_tolerance = 2e-3f;
			constexpr float shift_tolerance = 0.01f;
			const model_lab::lab known = model_lab::from_srgb({0.8f, 0.6f, 0.5f}); // cv2: 67.352, 15.625, 20.766
			expect(std::abs(known[0] - 67.352f) <= lab_tolerance && std::abs(known[1] - 15.625f) <= lab_tolerance
			           && std::abs(known[2] - 20.766f) <= lab_tolerance,
			       std::format("recolour: Lab of (0.8, 0.6, 0.5) is {:.3f} {:.3f} {:.3f}", known[0], known[1], known[2]));
			bool round_trip = true;
			for (const std::array<float, 3>& texel : {std::array<float, 3>{0.8f, 0.6f, 0.5f}, {0.1f, 0.2f, 0.9f},
			                                           {0.02f, 0.01f, 0.03f}, {1.0f, 1.0f, 1.0f}, {0.5f, 0.5f, 0.5f}})
			{
				const model_lab::rgb back = model_lab::to_srgb(model_lab::from_srgb(texel));
				for (std::size_t channel = 0; channel < back.size(); ++channel)
				{
					round_trip = round_trip && std::abs(back[channel] - texel[channel]) <= trip_tolerance;
				}
			}
			expect(round_trip, "recolour: sRGB -> Lab -> sRGB returns the colour");
			const std::array<float, 3> texel{0.8f, 0.6f, 0.5f};
			model_recolor lighter{};
			lighter.skin = {10.0f, 0.0f, 0.0f, 0.0f};
			const std::array<float, 3> same = model_recolor_math::apply(model_recolor{}, 1.0f, 1.0f, texel);
			const model_lab::lab off_mask = model_lab::from_srgb(model_recolor_math::apply(lighter, 0.0f, 0.0f, texel));
			const model_lab::lab half = model_lab::from_srgb(model_recolor_math::apply(lighter, 0.5f, 0.0f, texel));
			const model_lab::lab full = model_lab::from_srgb(model_recolor_math::apply(lighter, 1.0f, 0.0f, texel));
			const model_lab::lab other = model_lab::from_srgb(model_recolor_math::apply(lighter, 0.0f, 1.0f, texel));
			expect(same == texel && std::abs(off_mask[0] - known[0]) <= shift_tolerance
			           && std::abs(half[0] - known[0] - 5.0f) <= shift_tolerance
			           && std::abs(full[0] - known[0] - 10.0f) <= shift_tolerance
			           && std::abs(other[0] - known[0]) <= shift_tolerance,
			       "recolour: no shift is the texel, a shift lands at the mask's strength on its own region only");
			model_recolor blown{};
			blown.skin = {200.0f, 0.0f, 0.0f, 0.0f};
			const std::array<float, 3> white = model_recolor_math::apply(blown, 1.0f, 0.0f, texel);
			expect(white[0] > 0.99f && white[1] > 0.99f && white[2] > 0.99f, "recolour: L clamps at 100 (white)");
		}
		// The transition lookup order: the exact row, then "* -> to", then "from -> *", else a hard cut; so an attack
		// interrupted by hit or dying blends by the target's own row, and an attack into a walk by the attack's.
		void check_transition_order(const std::function<void(bool, std::string_view)>& expect)
		{
			using hb::shared::game::entity_action;
			constexpr float exact_blend = 0.05f;
			constexpr float hit_blend = 0.08f;
			constexpr float dying_blend = 0.12f;
			constexpr float attack_exit_blend = 0.2f;
			const std::vector<model_transition> rows{
				{entity_action::stand_combat, entity_action::attack_combat, exact_blend},
				{std::nullopt, entity_action::hit, hit_blend},
				{std::nullopt, entity_action::dying, dying_blend},
				{entity_action::attack_combat, std::nullopt, attack_exit_blend},
			};
			const auto blend = [&rows](entity_action from, entity_action to)
			{ return player_model_library::blend_from_rows(rows, from, to); };
			expect(blend(entity_action::attack_combat, entity_action::hit) == hit_blend
			           && blend(entity_action::attack_combat, entity_action::dying) == dying_blend,
			       "transitions: attack_combat -> hit / dying blend by the target's own row, not the attack's wildcard");
			expect(blend(entity_action::attack_combat, entity_action::walk_combat) == attack_exit_blend
			           && blend(entity_action::attack_combat, entity_action::run) == attack_exit_blend,
			       "transitions: attack_combat -> walk / run blend by the attack's from-any row");
			expect(blend(entity_action::stand_combat, entity_action::attack_combat) == exact_blend
			           && blend(entity_action::stand_peace, entity_action::walk_peace) == 0.0f,
			       "transitions: an exact row wins, and no row at all is a hard cut");
		}

		// The foot touchdowns derived from each distance-driven clip: two per gait cycle (a left and a right step), evenly
		// spread, so a footstep fires once per step and never twice for one.
		void check_foot_contacts(const asset_archives& archives, const std::function<void(bool, std::string_view)>& expect)
		{
			// a step lands within this share of an even half-cycle from the last (a gait is not metronome-exact)
			constexpr float spacing_slack = 0.4f;
			constexpr float steps_per_cycle = 2.0f;
			player_model_library library;
			const bool loaded = library.load(archives);
			expect(loaded, "player model foot contacts: the library loads");
			for (std::size_t sex_index = 0; loaded && sex_index < sexes.size(); ++sex_index)
			{
				const auto which = static_cast<model_sex>(sex_index);
				for (const auto& [clip_name, metres] : library.config(which).loop_metres)
				{
					const std::span<const float> contacts = library.foot_contacts(which, clip_name);
					const float want = steps_per_cycle * library.loop_strides(which, clip_name);
					const float ideal_gap = 1.0f / want;
					bool spaced = contacts.size() > 1;
					std::string phases;
					for (std::size_t index = 0; index < contacts.size(); ++index)
					{
						const float next = contacts[(index + 1) % contacts.size()] + (index + 1 == contacts.size() ? 1.0f : 0.0f);
						const float gap = next - contacts[index];
						spaced = spaced && std::abs(gap - ideal_gap) <= ideal_gap * spacing_slack;
						phases += std::format(" {:.3f}", contacts[index]);
					}
					expect(static_cast<float>(contacts.size()) == want && spaced,
					       std::format("player model {}: clip {} lands {} feet (want {}), evenly: phases{}", sexes[sex_index],
					                   clip_name, contacts.size(), want, phases));
				}
			}
		}

		// The herb-gather clip: where player_models.json names one ("clips"."gather"), it resolves to a clip the model
		// has that lasts; unnamed, the library reports none and the pickup action's own clip plays.
		void check_gather_clip(const asset_archives& archives, const std::function<void(bool, std::string_view)>& expect)
		{
			player_model_library library;
			const bool loaded = library.load(archives);
			expect(loaded, "player model gather clip: the library loads");
			for (std::size_t sex_index = 0; loaded && sex_index < sexes.size(); ++sex_index)
			{
				const auto which = static_cast<model_sex>(sex_index);
				const std::string& named = library.config(which).gather_clip;
				const std::string_view resolved = library.gather_clip(which);
				const player_model* const model = library.model(which);
				const player_model::clip* const clip = model != nullptr ? model->find_clip(resolved) : nullptr;
				const bool ok = named.empty() ? resolved.empty() : clip != nullptr && clip->duration_seconds > 0.0f;
				expect(ok, std::format("player model {}: gather clip '{}' {}", sexes[sex_index], named,
				                       named.empty() ? "is not authored (the pickup clip plays)"
				                                     : "resolves to a clip that lasts"));
			}
		}

		// A corrective on the real skeleton: bone LeftUpLeg (and LeftLeg, two joints under) relative to Hips, its turn
		// set by hand; the library's own correctives (data/player_models.json) each fit the model; resolve hands each
		// draw its pose's weights.
		void check_correctives(const asset_archives& archives, const std::function<void(bool, std::string_view)>& expect)
		{
			constexpr std::string_view hips = "mixamorig:Hips";
			constexpr std::string_view up_leg = "mixamorig:LeftUpLeg";
			constexpr std::string_view leg = "mixamorig:LeftLeg";
			constexpr auto degrees_per_radian_f = static_cast<float>(hb::client::degrees_per_radian);
			constexpr float flex_degrees = 45.0f;
			constexpr float full_degrees = 90.0f;
			constexpr float tolerance = 1e-3f;
			player_model_library library;
			const bool loaded = library.load(archives);
			library.stand_in_meshes();
			for (std::size_t sex_index = 0; sex_index < sexes.size(); ++sex_index)
			{
				const std::string_view sex = sexes[sex_index];
				const auto which = static_cast<model_sex>(sex_index);
				const player_model* const model = library.model(which);
				expect(loaded && model != nullptr, std::format("player model {}: loads for the correctives", sex));
				if (model == nullptr)
				{
					continue;
				}
				const std::span<const std::string> keys = model->morph_targets();
				std::string names;
				for (const std::string& key : keys)
				{
					names += (names.empty() ? "" : ", ") + key;
				}
				const bool unique = std::ranges::all_of(keys, [&keys](const std::string& key)
				                                        { return !key.empty() && std::ranges::count(keys, key) == 1; });
				expect(keys.size() <= max_model_morphs && unique,
				       std::format("player model {}: {} shape keys, at most {} ({})", sex, keys.size(), max_model_morphs, names));
				expect(model->morph_offsets().size() == model->vertices().size() * keys.size(),
				       std::format("player model {}: one offset per vertex per key (got {} for {} x {})", sex,
				                   model->morph_offsets().size(), model->vertices().size(), keys.size()));

				// the hand-built pose: LeftUpLeg turned flex_degrees about the hips' x on top of its bind rotation
				const std::span<const player_model::joint> joints = model->joints();
				const auto index_of = [&joints](std::string_view name)
				{
					const auto found = std::ranges::find(joints, name, &player_model::joint::name);
					return found == joints.end() ? -1 : static_cast<std::int32_t>(found - joints.begin());
				};
				const std::int32_t hips_at = index_of(hips);
				const std::int32_t up_leg_at = index_of(up_leg);
				const std::int32_t leg_at = index_of(leg);
				const bool rig = hips_at >= 0 && up_leg_at >= 0 && leg_at >= 0
				                 && joints[static_cast<std::size_t>(up_leg_at)].parent == hips_at
				                 && joints[static_cast<std::size_t>(leg_at)].parent == up_leg_at;
				expect(rig, std::format("player model {}: {} -> {} -> {} is a chain", sex, hips, up_leg, leg));
				if (!rig)
				{
					continue;
				}
				const auto up_leg_index = static_cast<std::uint16_t>(up_leg_at);
				const auto leg_index = static_cast<std::uint16_t>(leg_at);
				const math::vec3 axis{1.0f, 0.0f, 0.0f};
				model_corrective direct{};
				direct.chain = {up_leg_index};
				direct.rest_inverse = math::inverse(math::normalize(joints[up_leg_index].rest.rotation));
				direct.axis = axis;
				direct.angle_full_degrees = full_degrees;
				model_corrective two_down = direct;
				two_down.slot = 1;
				two_down.chain = {up_leg_index, leg_index};
				two_down.rest_inverse = math::inverse(math::normalize(
					math::multiply(joints[up_leg_index].rest.rotation, joints[leg_index].rest.rotation)));
				model_pose pose;
				model_pose_sampler::rest_pose(*model, pose);
				const std::array<model_corrective, 2> both{direct, two_down};
				model_morph_weights rested{};
				model_pose_sampler::corrective_weights(both, pose, rested);
				math::joint_transform& turned = pose.local[up_leg_index];
				turned.rotation = math::multiply(math::axis_angle(axis, flex_degrees / degrees_per_radian_f), turned.rotation);
				model_morph_weights flexed{};
				model_pose_sampler::corrective_weights(both, pose, flexed);
				const float angle = model_pose_sampler::corrective_angle_degrees(direct, pose);
				constexpr float half = 0.5f;
				expect(rested[0] == 0.0f && rested[1] == 0.0f && std::abs(angle - flex_degrees) <= tolerance
				           && std::abs(flexed[0] - half) <= tolerance && std::abs(flexed[1] - half) <= tolerance
				           && flexed[2] == 0.0f && flexed[3] == 0.0f,
				       std::format("player model {}: {} turned {} deg about the hips' x reads {} deg, weight {} / {} "
				                   "(two joints down {})",
				                   sex, up_leg, flex_degrees, angle, half, flexed[0], flexed[1]));

				// the authored rows: each one resolves (a named key, a bone under its parent), into a pose key's lane
				const std::size_t authored = library.config(which).correctives.size();
				const std::span<const model_corrective> resolved = library.correctives(which);
				const bool lanes = std::ranges::all_of(resolved, [&keys](const model_corrective& c)
				                                       { return c.slot < keys.size() && !c.chain.empty(); });
				expect(resolved.size() == authored && lanes,
				       std::format("player model {}: {} of {} authored correctives fit the model, each on a pose key",
				                   sex, resolved.size(), authored));

				// resolve: each draw carries its pose's weights (pose_morphs of the same sample)
				std::vector<model_instance> instances;
				std::vector<model_pose> expected_poses;
				for (const player_model::clip& clip : model->clips())
				{
					constexpr float probe_share = 0.37f;
					model_instance instance{};
					instance.sex = which;
					instance.pose = model_clip_sample{clip.name, clip.duration_seconds * probe_share, true};
					instances.push_back(instance);
					model_pose& expected = expected_poses.emplace_back();
					model_pose_sampler::sample(*model, clip, instance.pose.time_seconds, true, expected);
				}
				std::vector<model_draw> draws;
				std::vector<std::size_t> sources;
				library.resolve(instances, draws, sources);
				bool carried = draws.size() == instances.size();
				std::size_t weighted = 0;
				for (std::size_t index = 0; carried && index < draws.size(); ++index)
				{
					const model_morph_weights want = library.pose_morphs(which, expected_poses[sources[index]]);
					carried = draws[index].morph_weights == want;
					weighted += std::ranges::any_of(want, [](float w) { return w != 0.0f; }) ? 1 : 0;
				}
				expect(carried, std::format("player model {}: every resolved draw carries its pose's corrective weights "
				                            "({} of {} clips weight a key)",
				                            sex, weighted, instances.size()));
			}
		}
	}

	bool player_model_self_test(const asset_archives& archives)
	{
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
		check_palette_sharing(archives, expect);
		check_tint_mask(archives, expect);
		check_recolor_maths(expect);
		check_items(archives, expect);
		check_item_draw_maths(expect);
		check_corrective_maths(expect);
		check_correctives(archives, expect);
		check_foot_contacts(archives, expect);
		check_transition_order(expect);
		check_gather_clip(archives, expect);

		const std::vector<std::uint8_t> config_bytes = archives.read_data(player_models_entry);
		const nlohmann::json config = nlohmann::json::parse(config_bytes.begin(), config_bytes.end(), nullptr, false);
		expect(config.is_object(), std::format("player model: {} parses", player_models_entry));

		std::vector<std::string> loaded;
		// the first loaded sex's clip lengths, which the other must match (the same animations retargeted)
		std::vector<std::pair<std::string_view, float>> first_durations;
		for (std::size_t sex_at = 0; sex_at < sexes.size(); ++sex_at)
		{
			const std::string_view sex = sexes[sex_at];
			const nlohmann::json side = config.is_object() ? config.value(std::string(sex), nlohmann::json::object())
			                                               : nlohmann::json::object();
			const std::string path = side.value("model", std::string());
			expect(!path.empty(), std::format("player model {}: {} names its model", sex, player_models_entry));
			const nlohmann::json yaws = side.value("direction_yaw_offsets_degrees", nlohmann::json::array());
			expect(yaws.is_array() && yaws.size() == expected_direction_count,
			       std::format("player model {}: {} direction yaw offsets", sex, expected_direction_count));
			expect(side.value("px_per_metre", 0.0) > 0.0 && side.contains("camera_pitch_degrees"),
			       std::format("player model {}: camera pitch and px_per_metre set", sex));
			expect(!side.contains("hair_model") && !side.contains("skin_base_color"),
			       std::format("player model {}: no hair model and no skin base colour (both are painted into the texture)", sex));

			const std::unique_ptr<player_model> model = player_model::load(archives, path);
			expect(model != nullptr, std::format("player model {}: {} loads", sex, path));
			if (model == nullptr)
			{
				continue;
			}
			expect(model->joints().size() == expected_joint_count,
			       std::format("player model {}: {} joints (got {})", sex, expected_joint_count, model->joints().size()));
			// the body alone: every submesh drawn in skin; what it wears (later gear) adds submeshes of its own
			std::size_t body_triangles = 0;
			for (std::size_t part = 0; part < model->submeshes().size(); ++part)
			{
				if (model->submeshes()[part].material == model_material_skin)
				{
					body_triangles += model->gpu_submeshes()[part].index_count / triangle_corners;
				}
			}
			const std::size_t want_triangles = expected_body_triangle_counts[sex_at];
			expect(body_triangles == want_triangles,
			       std::format("player model {}: the body has {} triangles (got {})", sex, want_triangles, body_triangles));
			expect(model->submeshes().size() == 1 && model->tint_regions().has_skin && model->tint_regions().has_underwear,
			       std::format("player model {}: one body mesh, its tint mask read with a skin and an underwear region", sex));
			// the character sheet doll: its block names a clip the model has and a framing
			const nlohmann::json doll = side.value("doll", nlohmann::json::object());
			const std::string doll_clip = doll.value("clip", std::string());
			expect(!doll_clip.empty() && model->find_clip(doll_clip) != nullptr
			           && doll.value("bottom", 0.0) > doll.value("top", 0.0),
			       std::format("player model {}: the doll block names clip '{}' and a framing", sex, doll_clip));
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
