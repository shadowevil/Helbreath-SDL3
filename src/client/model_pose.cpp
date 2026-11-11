#include "model_pose.h"

#include "angles.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <span>
#include <vector>

namespace hb::client
{

	void model_pose_sampler::rest_pose(const player_model& model, model_pose& out)
	{
		const std::span<const player_model::joint> joints = model.joints();
		out.local.resize(joints.size());
		for (std::size_t index = 0; index < joints.size(); ++index)
		{
			out.local[index] = joints[index].rest;
		}
	}

	float model_pose_sampler::clip_time(float duration_seconds, float time_seconds, bool loop)
	{
		if (!(duration_seconds > 0.0f) || !std::isfinite(time_seconds))
		{
			return 0.0f;
		}
		if (!loop)
		{
			return std::clamp(time_seconds, 0.0f, duration_seconds);
		}
		float wrapped = std::fmod(time_seconds, duration_seconds);
		if (wrapped < 0.0f)
		{
			wrapped += duration_seconds;
		}
		// fmod of a negative time can round back up to exactly the duration
		return wrapped >= duration_seconds ? 0.0f : wrapped;
	}

	template <typename value_type>
	std::size_t model_pose_sampler::key_before(const player_model::track<value_type>& track, float time)
	{
		// raw pointers: a hot loop over checked containers costs several times the maths in Debug
		const float* const times = track.times.data();
		const std::size_t last = track.times.size() - 1;
		if (!(track.keys_per_second > 0.0f))
		{
			const float* const next = std::upper_bound(times, times + last + 1, time);
			return static_cast<std::size_t>(next - times) - 1;
		}
		// the guess from the key rate (exact for evenly spaced keys), walked to the key it must be
		// clamped as a float first: a cast of an out-of-range (or infinite) float is undefined
		const float guess = std::min((time - times[0]) * track.keys_per_second, static_cast<float>(last - 1));
		std::size_t previous = guess > 0.0f ? static_cast<std::size_t>(guess) : 0;
		while (times[previous + 1] <= time)
		{
			++previous;
		}
		while (times[previous] > time)
		{
			--previous;
		}
		return previous;
	}

	template <typename value_type>
	value_type model_pose_sampler::sample_track(const player_model::track<value_type>& track, float time)
	{
		const float* const times = track.times.data();
		const value_type* const values = track.values.data();
		const std::size_t last = track.times.size() - 1;
		if (track.constant || time <= times[0])
		{
			return values[0];
		}
		if (time >= times[last])
		{
			return values[last];
		}
		// times[0] < time < times[last], so the key before time and the one after both exist
		const std::size_t previous = key_before(track, time);
		const std::size_t next = previous + 1;
		if (track.mode == player_model::interpolation::step)
		{
			return values[previous];
		}
		const float span = times[next] - times[previous];
		const float fraction = span > 0.0f ? (time - times[previous]) / span : 0.0f;
		return model_math::lerp(values[previous], values[next], fraction);
	}

	// the two value types a track holds, for callers outside this file (the self-test's hand-built tracks)
	template model_math::vec3 model_pose_sampler::sample_track(const player_model::track<model_math::vec3>&, float);
	template model_math::quat model_pose_sampler::sample_track(const player_model::track<model_math::quat>&, float);

	template <typename value_type>
	value_type model_pose_sampler::sample_or_rest(const player_model::track<value_type>& track, float time,
	                                              const value_type& rest)
	{
		return track.empty() ? rest : sample_track(track, time);
	}

	void model_pose_sampler::sample(const player_model& model, const player_model::clip& clip, float time_seconds,
	                                bool loop, model_pose& out)
	{
		const std::span<const player_model::joint> joints = model.joints();
		const float time = clip_time(clip.duration_seconds, time_seconds, loop);
		out.local.resize(joints.size());
		const player_model::joint* const joint_data = joints.data();
		const player_model::joint_tracks* const clip_tracks = clip.joints.data();
		model_math::joint_transform* const locals = out.local.data();
		const std::size_t animated = std::min(joints.size(), clip.joints.size());
		for (std::size_t index = 0; index < animated; ++index)
		{
			const model_math::joint_transform& rest = joint_data[index].rest;
			model_math::joint_transform& local = locals[index];
			const player_model::joint_tracks& tracks = clip_tracks[index];
			local.translation = sample_or_rest(tracks.translation, time, rest.translation);
			local.rotation = sample_or_rest(tracks.rotation, time, rest.rotation);
			local.scale = sample_or_rest(tracks.scale, time, rest.scale);
		}
		for (std::size_t index = animated; index < joints.size(); ++index)
		{
			locals[index] = joint_data[index].rest;
		}
	}

	void model_pose_sampler::blend(const model_pose& from, const model_pose& to, float weight, model_pose& out)
	{
		if (from.local.size() != to.local.size())
		{
			out.local = from.local;
			return;
		}
		const float t = std::clamp(weight, 0.0f, 1.0f);
		const std::size_t count = from.local.size();
		out.local.resize(count);
		const model_math::joint_transform* const from_data = from.local.data();
		const model_math::joint_transform* const to_data = to.local.data();
		model_math::joint_transform* const out_data = out.local.data();
		for (std::size_t index = 0; index < count; ++index)
		{
			// read both inputs before writing: out may be from or to
			const model_math::joint_transform& a = from_data[index];
			const model_math::joint_transform& b = to_data[index];
			model_math::joint_transform mixed{};
			mixed.translation = model_math::lerp(a.translation, b.translation, t);
			mixed.rotation = model_math::lerp(a.rotation, b.rotation, t);
			mixed.scale = model_math::lerp(a.scale, b.scale, t);
			out_data[index] = mixed;
		}
	}

	float model_pose_sampler::corrective_angle_degrees(const model_corrective& corrective, const model_pose& pose)
	{
		constexpr auto degrees_per_radian_f = static_cast<float>(hb::client::degrees_per_radian);
		// the bone's rotation in the parent's frame: the local turns from the parent's child down to the bone
		model_math::quat chained{};
		for (const std::uint16_t joint : corrective.chain)
		{
			if (joint >= pose.local.size())
			{
				return 0.0f;
			}
			chained = model_math::multiply(chained, pose.local[joint].rotation);
		}
		// its change from the bind pose, in the parent's frame: chained = delta * rest
		const model_math::quat delta = model_math::multiply(chained, corrective.rest_inverse);
		return model_math::twist_radians(delta, corrective.axis) * degrees_per_radian_f;
	}

	float model_pose_sampler::corrective_weight(float angle_degrees, float start_degrees, float full_degrees)
	{
		const float span = full_degrees - start_degrees;
		if (span == 0.0f || !std::isfinite(angle_degrees))
		{
			return 0.0f;
		}
		return std::clamp((angle_degrees - start_degrees) / span, 0.0f, 1.0f);
	}

	void model_pose_sampler::corrective_weights(std::span<const model_corrective> correctives, const model_pose& pose,
	                                            model_morph_weights& out)
	{
		out.fill(0.0f);
		for (const model_corrective& corrective : correctives)
		{
			if (corrective.slot >= out.size())
			{
				continue;
			}
			const float weight = corrective_weight(corrective_angle_degrees(corrective, pose),
			                                       corrective.angle_start_degrees, corrective.angle_full_degrees);
			out[corrective.slot] = std::max(out[corrective.slot], weight);
		}
	}

	void model_pose_sampler::compute_globals(const player_model& model, const model_pose& pose)
	{
		const std::span<const player_model::joint> joints = model.joints();
		m_globals.resize(joints.size());
		const player_model::joint* const joint_data = joints.data();
		const model_math::joint_transform* const locals = pose.local.data();
		const std::size_t posed = pose.local.size();
		model_math::mat4* const globals = m_globals.data();
		const std::span<const std::uint16_t> order = model.evaluation_order();
		const std::uint16_t* const order_data = order.data();
		for (std::size_t at = 0; at < order.size(); ++at)
		{
			const std::uint16_t index = order_data[at];
			const player_model::joint& joint = joint_data[index];
			const model_math::mat4 local = model_math::from_transform(index < posed ? locals[index] : joint.rest);
			const model_math::mat4& parent =
				joint.parent < 0 ? joint.root_parent_world : globals[static_cast<std::size_t>(joint.parent)];
			globals[index] = model_math::multiply(parent, local);
		}
	}

	std::vector<float> model_pose_sampler::foot_contact_phases(const player_model& model,
	                                                           const player_model::clip& clip,
	                                                           std::span<const std::uint16_t> feet,
	                                                           std::size_t touchdowns_per_foot)
	{
		std::vector<float> phases;
		if (clip.duration_seconds <= 0.0f || feet.empty())
		{
			return phases;
		}
		// heights[foot][sample]
		std::vector<std::vector<float>> heights(feet.size(), std::vector<float>(foot_contact_samples, 0.0f));
		model_pose pose;
		for (std::size_t sample = 0; sample < foot_contact_samples; ++sample)
		{
			const float time = clip.duration_seconds * static_cast<float>(sample) / static_cast<float>(foot_contact_samples);
			model_pose_sampler::sample(model, clip, time, true, pose);
			compute_globals(model, pose);
			for (std::size_t foot = 0; foot < feet.size(); ++foot)
			{
				heights[foot][sample] = m_globals[feet[foot]].at(height_row, translation_col);
			}
		}
		struct touchdown
		{
			float phase = 0.0f;
			std::size_t planted_samples = 0;
		};
		for (const std::vector<float>& height : heights)
		{
			const auto [low, high] = std::ranges::minmax(height);
			if (high - low < foot_min_lift_metres)
			{
				continue;
			}
			const float planted = low + (high - low) * foot_plant_band;
			const float rearmed = low + (high - low) * foot_rearm_band;
			// walk the loop from the foot's highest sample, where it is certainly armed
			const std::size_t start = static_cast<std::size_t>(std::ranges::max_element(height) - height.begin());
			std::vector<touchdown> found;
			bool armed = true;
			for (std::size_t step = 1; step <= foot_contact_samples; ++step)
			{
				const std::size_t sample = (start + step) % foot_contact_samples;
				const std::size_t before = (sample + foot_contact_samples - 1) % foot_contact_samples;
				if (height[sample] > rearmed)
				{
					armed = true;
				}
				if (armed && height[sample] <= planted)
				{
					// the crossing, between the sample above the band and the one inside it
					const float gap = height[before] - height[sample];
					const float across = gap > 0.0f ? (height[before] - planted) / gap : 1.0f;
					const float at = static_cast<float>(before) + across;
					found.push_back({std::fmod(at / static_cast<float>(foot_contact_samples), 1.0f), 0});
					armed = false;
				}
				if (!armed && !found.empty() && height[sample] <= planted)
				{
					++found.back().planted_samples;
				}
			}
			// more touchdowns than a foot has strides: keep the longest plants
			std::ranges::stable_sort(found, std::ranges::greater{}, &touchdown::planted_samples);
			if (found.size() > touchdowns_per_foot)
			{
				found.resize(touchdowns_per_foot);
			}
			for (const touchdown& kept : found)
			{
				phases.push_back(kept.phase);
			}
		}
		std::ranges::sort(phases);
		return phases;
	}

	std::optional<float> model_pose_sampler::lowest_phase(const player_model& model, const player_model::clip& clip,
	                                                      std::uint16_t joint)
	{
		if (clip.duration_seconds <= 0.0f)
		{
			return std::nullopt;
		}
		model_pose pose;
		float lowest = std::numeric_limits<float>::infinity();
		float highest = -std::numeric_limits<float>::infinity();
		std::size_t at = 0;
		// the last sample included: the clip's end is a candidate too
		for (std::size_t sample = 0; sample <= foot_contact_samples; ++sample)
		{
			const float time = clip.duration_seconds * static_cast<float>(sample) / static_cast<float>(foot_contact_samples);
			model_pose_sampler::sample(model, clip, time, false, pose);
			compute_globals(model, pose);
			const float height = m_globals[joint].at(height_row, translation_col);
			highest = std::max(highest, height);
			if (height < lowest)
			{
				lowest = height;
				at = sample;
			}
		}
		if (highest - lowest < foot_min_lift_metres)
		{
			return std::nullopt;
		}
		return static_cast<float>(at) / static_cast<float>(foot_contact_samples);
	}

	void model_pose_sampler::compute_palette(const player_model& model, const model_pose& pose,
	                                         std::vector<model_math::mat4>& palette)
	{
		compute_globals(model, pose);
		const std::span<const player_model::joint> joints = model.joints();
		palette.resize(joints.size());
		const player_model::joint* const joint_data = joints.data();
		const model_math::mat4* const globals = m_globals.data();
		model_math::mat4* const out = palette.data();
		for (std::size_t index = 0; index < joints.size(); ++index)
		{
			out[index] = model_math::multiply(globals[index], joint_data[index].inverse_bind);
		}
	}

} // namespace hb::client
