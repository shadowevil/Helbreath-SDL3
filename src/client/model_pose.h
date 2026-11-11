#pragma once

#include "model_math.h"
#include "player_model.h"

#include <vector>

namespace hb::client
{

	// One skeleton's local joint transforms (joint order), produced by sampling a clip or blending two poses.
	struct model_pose
	{
		std::vector<model_math::joint_transform> local;
	};

	// Turns poses into the skinning palette. Holds its scratch so a per-frame call does not allocate once warm;
	// never throws.
	class model_pose_sampler
	{
	public:
		// The skeleton's rest pose (every joint at its node TRS).
		static void rest_pose(const player_model& model, model_pose& out);

		// The clip at time_seconds into out.local. loop wraps the time into [0, duration); otherwise it clamps
		// to [0, duration]. A channel the clip does not animate holds the joint's rest value.
		static void sample(const player_model& model, const player_model::clip& clip, float time_seconds, bool loop,
		                   model_pose& out);

		// Crossfade: weight 0 is from, 1 is to (lerp translation / scale, shortest-arc lerp rotation). Poses of
		// different sizes leave out as from.
		static void blend(const model_pose& from, const model_pose& to, float weight, model_pose& out);

		// The model-space matrix of every joint (parents composed first, root-parent node included).
		void compute_globals(const player_model& model, const model_pose& pose);

		// compute_globals, then palette[j] = global[j] * inverse_bind[j]: the matrices vertex skinning multiplies
		// by (column-major 4x4, one per joint).
		void compute_palette(const player_model& model, const model_pose& pose,
		                     std::vector<model_math::mat4>& palette);

		[[nodiscard]] const std::vector<model_math::mat4>& globals() const
		{
			return m_globals;
		}

		// The time sample() reads for a clip of this duration: wrapped or clamped as above; 0 for a zero-length
		// clip or a non-finite time.
		[[nodiscard]] static float clip_time(float duration_seconds, float time_seconds, bool loop);

		// One track at time (already wrapped / clamped); the track is not empty. Instantiated for vec3 and quat.
		template <typename value_type>
		[[nodiscard]] static value_type sample_track(const player_model::track<value_type>& track, float time);

	private:
		// The key at or before time, with a later key after it: times[0] < time < times[last] (sample_track checks).
		template <typename value_type>
		[[nodiscard]] static std::size_t key_before(const player_model::track<value_type>& track, float time);

		// The track's value at time, or rest when the clip does not animate it.
		template <typename value_type>
		[[nodiscard]] static value_type sample_or_rest(const player_model::track<value_type>& track, float time,
		                                               const value_type& rest);

		std::vector<model_math::mat4> m_globals;
	};

} // namespace hb::client
