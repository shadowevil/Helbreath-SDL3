#pragma once

#include "model_math.h"
#include "model_pose.h"
#include "player_model.h"
#include "player_model_library.h"
#include "renderer.h"

#include "shared/game/entity.h"
#include "shared/util/claude_testing.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// The character sheet's paper doll in 3D: the model held in its doll clip, seen through the camera the clip was
	// fitted at (data/player_models.json "doll": an orthographic front view pitched down, the figure's height spanning
	// the 1999 doll art's rows top..bottom, its origin at centre_x), so the worn pieces' doll sprites meet its hands.
	// A slow breath and a slight arm sway ride on the pose. Each frame it is rendered into the renderer's doll target
	// at the doll's output size and drawn 1:1 where the doll body sprite was.
	class player_model_doll
	{
	public:
		// The body for `look` with the doll art's top-left at (left, top), UI logical px; false (nothing drawn) when a
		// model cannot draw it, so the sprite doll does. The doll blocks are read on the first call.
		[[nodiscard]] bool draw(renderer& target, const asset_archives& archives, player_model_library& library,
		                        const hb::shared::game::appearance& look, int left, int top);

#ifdef DEF_CLAUDE_TESTING
		// The bridge's doll_probe: hold the layered motion at `seconds` (nullopt: the live clock again).
		void set_fixed_time(std::optional<float> seconds) { m_fixed_time = seconds; }
		// The bridge's before/after: the corrective shape key off (false) or on (true, as shipped).
		void set_morph_enabled(bool enabled) { m_morph_enabled = enabled; }
		// ...and the underwear off, so the shape key's skin shows (the body under each garment drawn instead).
		void set_underwear_shown(bool shown) { m_underwear_shown = shown; }
		// One hand's grip as the fit measured it, in doll art px: the middle finger's joints' mean, and the grip
		// line (index knuckle to little-finger knuckle) on screen, degrees from straight up.
		struct grip_probe
		{
			float x = 0.0f;
			float y = 0.0f;
			float degrees = 0.0f;
		};
		// The last draw: where it went and how it was framed.
		struct probe
		{
			bool drawn = false;
			int sex = 0;
			int cell_side = 0;
			rect pixels{};
			float art_px_per_metre = 0.0f; // doll art px per model metre
			float feet_x = 0.0f;           // the model origin in doll art px
			float feet_y = 0.0f;
			float time_seconds = 0.0f;
			float morph_weight = 0.0f;       // model_morph_doll's weight (0: the model has no such key)
			model_morph_weights morph_weights{}; // every key's, in the model's key order
			grip_probe right{};
			grip_probe left{};
		};
		[[nodiscard]] const probe& last_probe() const { return m_probe; }
#endif

	private:
		// the cell's units per doll art px: a 1.76 m figure spanning ~137 art px stands ~91 units tall, inside the
		// cell's 108 units above the feet; the cell then covers 192 art px square
		static constexpr float art_px_per_cell_unit = 1.5f;
		// the doll pose's corrective shape key (model_morph_doll) applies whole: it was authored for exactly this pose
		static constexpr float doll_morph_weight = 1.0f;
		static_assert(model_cell_width == model_cell_height, "the doll's cell is square");

		// THE LAYERED MOTION, small enough that the hands stay on the sprite grips (measured: doll_probe)
		static constexpr float breath_seconds = 4.0f;         // one breath, in and out
		static constexpr float sway_seconds = 6.5f;           // the arms' slower drift, off the breath's beat
		static constexpr float sway_left_phase = 1.9f;        // radians: the arms never move in step
		static constexpr float spine_breath_degrees = 0.6f;   // the lower chest's lift
		static constexpr float chest_breath_degrees = 0.9f;   // the upper chest's, on top of it
		static constexpr float shoulder_breath_degrees = 1.2f; // the shoulders rise with the inhale
		static constexpr float arm_sway_degrees = 0.8f;       // the upper arm, forward and back
		static constexpr float elbow_sway_degrees = 1.0f;     // the forearm, a little more bend and less
		static constexpr float full_turn_radians = 6.28318530718f;
		static constexpr float degrees_to_radians = full_turn_radians / 360.0f;

		// the joints the motion turns, Mixamo names; each layer turns its subtree to a model-space rotation, so the
		// arms keep their fitted angle while the chest under them breathes
		enum class layer : std::uint8_t
		{
			spine,
			chest,
			neck,
			left_shoulder,
			right_shoulder,
			left_arm,
			right_arm,
			left_forearm,
			right_forearm,
			count,
		};
		static constexpr std::size_t layer_count = static_cast<std::size_t>(layer::count);
		static constexpr std::size_t no_layer = layer_count;
		struct layer_joint
		{
			std::string_view name;
			std::size_t parent_layer = no_layer; // the nearest layered ancestor
		};
		static constexpr std::array<layer_joint, layer_count> layer_joints{{
			{"mixamorig:Spine1", no_layer},
			{"mixamorig:Spine2", static_cast<std::size_t>(layer::spine)},
			{"mixamorig:Neck", static_cast<std::size_t>(layer::chest)},
			{"mixamorig:LeftShoulder", static_cast<std::size_t>(layer::chest)},
			{"mixamorig:RightShoulder", static_cast<std::size_t>(layer::chest)},
			{"mixamorig:LeftArm", static_cast<std::size_t>(layer::left_shoulder)},
			{"mixamorig:RightArm", static_cast<std::size_t>(layer::right_shoulder)},
			{"mixamorig:LeftForeArm", static_cast<std::size_t>(layer::left_arm)},
			{"mixamorig:RightForeArm", static_cast<std::size_t>(layer::right_arm)},
		}};

#ifdef DEF_CLAUDE_TESTING
		// the fit's grip joints: four middle-finger joints, and the knuckles the grip line runs between
		static constexpr std::size_t grip_middle_joints = 4;
		struct grip_joints
		{
			std::array<std::int32_t, grip_middle_joints> middle{};
			std::int32_t index = -1;
			std::int32_t pinky = -1;
		};
#endif

		// "doll" in a sex's data/player_models.json entry
		struct doll_config
		{
			std::string clip;
			float camera_pitch_degrees = 0.0f;
			float centre_x = 0.0f; // the model origin's column, doll art px
			float top = 0.0f;      // the rows the figure's height spans, doll art px
			float bottom = 0.0f;
		};
		struct sex_doll
		{
			bool tried = false;
			bool ready = false;
			doll_config config{};
			model_pose base;                      // the clip's one pose
			std::array<std::int32_t, layer_count> joints{}; // -1: absent (the motion is left off)
			std::array<model_math::quat, layer_count> parent_rotation{}; // each layer joint's parent, model space, posed
			bool layered = false;
			float up_min = 0.0f; // the posed mesh along the camera's up, metres
			float up_max = 0.0f;
			float art_px_per_metre = 0.0f;
#ifdef DEF_CLAUDE_TESTING
			std::array<grip_joints, 2> grips{}; // right, left
#endif
		};

		void read_configs(const asset_archives& archives);
		// the base pose, the layer joints and the framing, once per sex; false: no doll for this sex
		[[nodiscard]] bool prepare(sex_doll& doll, const player_model& model, const player_model_library& library,
		                           model_sex sex);
		// The doll's shape key weights for a pose: the pose correctives, and model_morph_doll whole.
		[[nodiscard]] static model_morph_weights doll_morphs(const player_model& model,
		                                                     const player_model_library& library, model_sex sex,
		                                                     const model_pose& pose);
		// the base pose with the breath and sway at `seconds` into m_pose
		void layered_pose(const sex_doll& doll, float seconds);
		[[nodiscard]] float clock_seconds();
		[[nodiscard]] static model_camera camera_of(const sex_doll& doll);
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] grip_probe grip_of(const sex_doll& doll, const grip_joints& grip) const;
#endif

		bool m_configs_read = false;
		std::array<sex_doll, model_sex_count> m_sexes{};
		model_pose_sampler m_sampler;
		model_pose m_pose;
		std::vector<model_math::mat4> m_palette;
		std::chrono::steady_clock::time_point m_started{};
		bool m_has_started = false;
#ifdef DEF_CLAUDE_TESTING
		std::optional<float> m_fixed_time;
		bool m_morph_enabled = true;
		bool m_underwear_shown = true;
		probe m_probe{};
#endif
	};

} // namespace hb::client
