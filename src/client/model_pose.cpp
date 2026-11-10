#include "model_pose.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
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
	value_type model_pose_sampler::sample_track(const player_model::track<value_type>& track, float time)
	{
		const std::vector<float>& times = track.times;
		if (time <= times.front())
		{
			return track.values.front();
		}
		if (time >= times.back())
		{
			return track.values.back();
		}
		// the first key after time; one exists, since time is below the last
		const std::size_t next = static_cast<std::size_t>(
			std::distance(times.begin(), std::upper_bound(times.begin(), times.end(), time)));
		if (next == 0 || next >= times.size())
		{
			return track.values.back(); // unreachable for finite, ordered keys (the loader refuses others)
		}
		const std::size_t previous = next - 1;
		if (track.mode == player_model::interpolation::step)
		{
			return track.values[previous];
		}
		const float span = times[next] - times[previous];
		const float fraction = span > 0.0f ? (time - times[previous]) / span : 0.0f;
		return model_math::lerp(track.values[previous], track.values[next], fraction);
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
		for (std::size_t index = 0; index < joints.size(); ++index)
		{
			const model_math::joint_transform& rest = joints[index].rest;
			model_math::joint_transform& local = out.local[index];
			if (index >= clip.joints.size())
			{
				local = rest;
				continue;
			}
			const player_model::joint_tracks& tracks = clip.joints[index];
			local.translation = sample_or_rest(tracks.translation, time, rest.translation);
			local.rotation = sample_or_rest(tracks.rotation, time, rest.rotation);
			local.scale = sample_or_rest(tracks.scale, time, rest.scale);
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
		out.local.resize(from.local.size());
		for (std::size_t index = 0; index < from.local.size(); ++index)
		{
			// read both inputs before writing: out may be from or to
			const model_math::joint_transform& a = from.local[index];
			const model_math::joint_transform& b = to.local[index];
			model_math::joint_transform mixed{};
			mixed.translation = model_math::lerp(a.translation, b.translation, t);
			mixed.rotation = model_math::lerp(a.rotation, b.rotation, t);
			mixed.scale = model_math::lerp(a.scale, b.scale, t);
			out.local[index] = mixed;
		}
	}

	void model_pose_sampler::compute_globals(const player_model& model, const model_pose& pose)
	{
		const std::span<const player_model::joint> joints = model.joints();
		m_globals.resize(joints.size());
		for (const std::uint16_t index : model.evaluation_order())
		{
			const player_model::joint& joint = joints[index];
			const model_math::mat4 local =
				model_math::from_transform(index < pose.local.size() ? pose.local[index] : joint.rest);
			const model_math::mat4& parent =
				joint.parent < 0 ? joint.root_parent_world : m_globals[static_cast<std::size_t>(joint.parent)];
			m_globals[index] = model_math::multiply(parent, local);
		}
	}

	void model_pose_sampler::compute_palette(const player_model& model, const model_pose& pose,
	                                         std::vector<model_math::mat4>& palette)
	{
		compute_globals(model, pose);
		const std::span<const player_model::joint> joints = model.joints();
		palette.resize(joints.size());
		for (std::size_t index = 0; index < joints.size(); ++index)
		{
			palette[index] = model_math::multiply(m_globals[index], joints[index].inverse_bind);
		}
	}

} // namespace hb::client
