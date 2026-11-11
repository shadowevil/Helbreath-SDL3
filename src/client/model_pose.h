#pragma once

#include "model_gpu.h"
#include "model_math.h"
#include "player_model.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace hb::client
{

	// One skeleton's local joint transforms (joint order), produced by sampling a clip or blending two poses.
	struct model_pose
	{
		std::vector<model_math::joint_transform> local;
	};

	// One pose corrective, resolved against a model (data/player_models.json "correctives"): a shape key weighted by
	// how far a bone turns, relative to its bind pose, about an axis in its parent's frame (the twist about that axis,
	// so a swing about any other leaves it be), ramped from angle_start to angle_full.
	struct model_corrective
	{
		std::size_t slot = 0;              // the shape key's lane (player_model::morph_targets)
		std::vector<std::uint16_t> chain;  // the joints under the parent down to the bone, top first
		model_math::quat rest_inverse{};   // the chain's bind rotation, inverted
		model_math::vec3 axis{1.0f, 0.0f, 0.0f}; // unit, in the parent's frame
		float angle_start_degrees = 0.0f;  // weight 0 here and before
		float angle_full_degrees = 0.0f;   // weight 1 here and past (never equal to the start)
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

		// The bone's turn about the corrective's axis in this pose, degrees in (-180, 180], relative to its bind pose.
		[[nodiscard]] static float corrective_angle_degrees(const model_corrective& corrective, const model_pose& pose);
		// The weight for an angle: (angle - start) / (full - start), clamped to 0..1 (full below start ramps down).
		[[nodiscard]] static float corrective_weight(float angle_degrees, float start_degrees, float full_degrees);
		// Every corrective's weight for the pose into its lane: out is zeroed first, and a lane two correctives drive
		// takes the larger.
		static void corrective_weights(std::span<const model_corrective> correctives, const model_pose& pose,
		                               model_morph_weights& out);

		// The loop phases (0..1, ascending) at which a foot of `feet` (joint indices) touches down: each foot's height
		// is sampled across one loop of `clip`, and a touchdown is where it drops into the lowest foot_plant_band of
		// its own range (linearly interpolated between samples). A touchdown re-arms only after the foot has risen
		// above foot_rearm_band of its range (a wobble inside a plant is one touchdown), and a foot keeps at most
		// `touchdowns_per_foot` of them, the longest plants. A foot that never lifts contributes none.
		[[nodiscard]] std::vector<float> foot_contact_phases(const player_model& model, const player_model::clip& clip,
		                                                     std::span<const std::uint16_t> feet,
		                                                     std::size_t touchdowns_per_foot);

		// The loop phase (0..1) at which `joint` sits lowest over one loop of `clip` (the hips at the bottom of a stoop).
		// nullopt when the joint never moves (flat: nothing to find).
		[[nodiscard]] std::optional<float> lowest_phase(const player_model& model, const player_model::clip& clip,
		                                                std::uint16_t joint);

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

		// a foot is planted while within this share of its own height range above its lowest; 0.3 catches the heel
		// strike of a walk and a run (the ankle is still a few cm up) without waiting for the flat of the foot
		// where a joint's height sits in a global matrix: model space is y up, the translation in the last column
		static constexpr std::size_t height_row = 1;
		static constexpr std::size_t translation_col = 3;
		static constexpr float foot_plant_band = 0.3f;
		// a foot must rise above this share of its range before it can touch down again
		static constexpr float foot_rearm_band = 0.6f;
		// samples per loop: ~4 ms of a 1 s gait, fine for a phase that is only compared against a frame's advance
		static constexpr std::size_t foot_contact_samples = 240;
		// a foot whose height range is under this (metres) never lifted
		static constexpr float foot_min_lift_metres = 0.005f;

		std::vector<model_math::mat4> m_globals;
	};

} // namespace hb::client
