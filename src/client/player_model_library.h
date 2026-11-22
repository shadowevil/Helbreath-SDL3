#pragma once

#include "appearance_colors.h" // appearance_tints: the body and underwear colours
#include "item_model_library.h"
#include "model_gpu.h"
#include "model_pose.h"
#include "model_sex.h"
#include "player_model.h"
#include "renderer.h"
#include "tint_recolor.h" // tint_spec: a worn piece's item colour

#include "shared/game/entity_action.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	class asset_archives;

	inline constexpr std::size_t model_direction_count = 8; // the game's eight facings, north first, clockwise
	inline constexpr float model_degrees_per_direction = 45.0f;

	// A rigid piece of gear on a socket bone (equipment design; always empty in milestone 1).
	struct model_attachment
	{
		std::uint32_t socket_joint = 0;
		model_mesh_id mesh = no_model_mesh;
	};

	// One worn piece to draw as a mesh on a body (3D items, wave 3): the renderer offers only pieces whose item has a
	// ready mesh; resolve takes the mesh, rank and covers from item_model_library by display id.
	struct model_worn_piece
	{
		std::uint32_t display_id = 0;
		std::uint8_t slot = 0;            // the equip position (0..model_worn_slot_count - 1): the pieces' order
		bool tinted = false;              // false: the item draws as authored
		tint_recolor::tint_spec tint{};   // item_art::tint_for's result, when tinted
	};

	// A worn piece as the hidden-zone rule sees it: its rank and the zones it covers fully.
	struct model_cover
	{
		std::int32_t rank = 0;
		std::uint32_t covers = 0;
	};

	// One clip at one time; an empty clip name is the bind (rest) pose.
	struct model_clip_sample
	{
		std::string_view clip;
		float time_seconds = 0.0f;
		bool loop = true;
	};

	// One player to pose this frame. Wave 7's transitions fill blend_from / blend_weight (a crossfade from the action
	// left behind) and turn facing_degrees smoothly; wave 5 leaves them at a hard cut and a snapped facing.
	struct model_instance
	{
		model_sex sex = model_sex::male;
		model_clip_sample pose{};
		model_clip_sample blend_from{};      // the clip faded out; used only while blend_weight < 1
		float blend_weight = 1.0f;           // 0 = all blend_from, 1 = all pose
		float facing_degrees = 0.0f;         // compass: north 0, clockwise (direction * 45)
		appearance::appearance_tints tints{};
		// the underwear region takes the skin colour (the character sheet's "underwear off", a worn piece hiding it)
		bool underwear_hidden = false;
		std::span<const model_attachment> attachments; // empty in milestone 1
		// the worn items drawn as meshes, in slot order (the renderer's pose key holds the same list); borrowed
		std::span<const model_worn_piece> worn;
	};

	// One row of a sex's transition table: switching from one action to another crossfades over blend_seconds; an
	// empty end is "*" (any action). No row for a switch = a hard cut.
	struct model_transition
	{
		std::optional<hb::shared::game::entity_action> from;
		std::optional<hb::shared::game::entity_action> to;
		float blend_seconds = 0.0f;
	};

	// One row of a sex's "correctives" as authored: shape key `target` weighted by bone's turn about axis (in parent's
	// frame) from angle_start_deg (0) to angle_full_deg (1). Resolved against the model at load (model_corrective).
	struct model_corrective_config
	{
		std::string target;
		std::string bone;
		std::string parent;
		model_math::vec3 axis{};
		float angle_start_degrees = 0.0f;
		float angle_full_degrees = 0.0f;
	};

	// how fast a body turns to a new facing when the config names no rate (two eighths of a turn in 1/8 s)
	inline constexpr float default_turn_degrees_per_second = 720.0f;

	// One sex's entry in data/player_models.json.
	struct model_sex_config
	{
		std::string model_entry; // "model": the .glb's entry in models.hba
		float camera_pitch_degrees = 27.0f;
		float px_per_metre = 33.25f;
		std::array<float, model_direction_count> direction_yaw_offsets_degrees{};
		std::array<std::string, hb::shared::game::entity_action_count> clips; // by entity_action; empty = no clip
		// "clips"."gather": the clip looped while a herb pick's frame hold is open; empty = none (the pickup clip plays)
		std::string gather_clip;
		// "turn_degrees_per_second": a new facing is turned to at this rate, never snapped (0 snaps)
		float turn_degrees_per_second = default_turn_degrees_per_second;
		// "loop_metres": clip name -> the ground one loop covers; such a clip advances by the distance its body moves
		std::vector<std::pair<std::string, float>> loop_metres;
		// "loop_strides": clip name -> whole gait cycles (left and right step) one loop holds; 1 when absent. A
		// walk <-> run crossfade carries the gait's phase, not the loop's share, so the feet stay on the same step.
		std::vector<std::pair<std::string, float>> loop_strides;
		// "footfall_phases": clip name -> the loop phases (0..1, ascending) at which a foot lands, set by hand where the
		// clip's own feet cannot time them (the sprite stride's steps); such a clip derives none
		std::vector<std::pair<std::string, std::vector<float>>> footfall_phases;
		// "transitions": [{from, to, blend_ms}], action names or "*"
		std::vector<model_transition> transitions;
		// "correctives": [{target, bone, parent, axis, angle_start_deg, angle_full_deg}], a malformed row skipped
		std::vector<model_corrective_config> correctives;
	};

	// Both player models, their data/player_models.json settings and their uploaded meshes, and the step that turns
	// a frame's model_instances into the renderer's model_draws (pose sampled, palette built, camera and tints set).
	class player_model_library
	{
	public:
		// Reads data/player_models.json and every sex's glb; false (logged) when none loads.
		[[nodiscard]] bool load(const asset_archives& archives);

		// Uploads each loaded model's mesh once; false when the renderer has no model path.
		[[nodiscard]] bool upload(renderer& target);

		[[nodiscard]] const player_model* model(model_sex sex) const;
		// Whether a sex's model is loaded AND uploaded, so resolve draws it.
		[[nodiscard]] bool ready(model_sex sex) const;
		// A sex's uploaded mesh (no_model_mesh until uploaded): a draw built outside resolve (the doll) names it.
		[[nodiscard]] model_mesh_id mesh(model_sex sex) const { return m_sexes[static_cast<std::size_t>(sex)].mesh; }
		// The body's recolour for an instance (skin id 1, the identity row, shows the painted texture: no shift): the skin
		// region toward its mean times the skin tint, the underwear region toward its own colour, or toward the skin's
		// when underwear_hidden; a region the model's mask lacks never shifts.
		[[nodiscard]] static model_recolor recolor_for(const player_model& model, const model_instance& instance);
		[[nodiscard]] const model_sex_config& config(model_sex sex) const;
		// An item is posed by the body's palette, so it must hold the body's joints in the body's order
		// with the same inverse binds (float noise aside); false (logged) otherwise. tail == nullptr: the joint count
		// must be equal. Otherwise joints appended past the body's are allowed and counted into *tail.
		[[nodiscard]] static bool same_skeleton(const player_model& body, const player_model& piece,
		                                        std::string_view label, std::size_t* tail = nullptr);
		// The 3D item meshes (loaded after the bodies; empty when data/item_models.json is absent).
		[[nodiscard]] item_model_library& items()
		{
			return m_items;
		}
		[[nodiscard]] const item_model_library& items() const
		{
			return m_items;
		}
		// The cover zones to drop from a layer of `rank`: the union of `covers` of every worn piece of a higher rank
		// (the body and underwear are rank 0). Zone 0 ("none") is never hidden.
		[[nodiscard]] static std::uint32_t hidden_zones_above(std::span<const model_cover> worn, std::int32_t rank);
		// A worn piece's tint as the fragment stage takes it (add: signed / 255; luminance: the colour, 0..1)
		[[nodiscard]] static model_tint item_tint_of(const tint_recolor::tint_spec& spec);
		// A sex's correctives that resolved against its model (a shape key it carries, a bone under the parent).
		[[nodiscard]] std::span<const model_corrective> correctives(model_sex sex) const
		{
			return m_sexes[static_cast<std::size_t>(sex)].correctives;
		}
		// The shape key weights a pose of a sex's model drives (its correctives; every other lane 0).
		[[nodiscard]] model_morph_weights pose_morphs(model_sex sex, const model_pose& pose) const;

		// The clip an action plays for a sex ("" = none: the sprite draws instead).
		[[nodiscard]] std::string_view clip_for(model_sex sex, hb::shared::game::entity_action action) const;
		// The herb-gather clip a sex has ("" = none authored, or the model lacks it: today's pickup behaviour).
		[[nodiscard]] std::string_view gather_clip(model_sex sex) const;
		// How far into the pickup clip the body is at its lowest, 0..1 (default_pickup_low_phase when unknown).
		[[nodiscard]] float pickup_low_phase(model_sex sex) const
		{
			return m_sexes[static_cast<std::size_t>(sex)].pickup_low_phase;
		}
		// The ground one loop of a clip covers, metres; 0 = the clip plays on its own clock, not by distance.
		[[nodiscard]] float loop_metres(model_sex sex, std::string_view clip) const;
		// The gait cycles one loop of a clip holds (loop_strides; 1 when unset).
		[[nodiscard]] float loop_strides(model_sex sex, std::string_view clip) const;
		// The loop phases (0..1, ascending) at which a foot touches down in a distance-driven clip, derived from the clip
		// at load; empty for any other clip (an idle, a one-shot) or one the model has no feet for.
		[[nodiscard]] std::span<const float> foot_contacts(model_sex sex, std::string_view clip) const;
		// How long switching actions crossfades; 0 = a hard cut. Precedence: the exact from -> to row, then "* -> to"
		// (an interrupt target such as hit or dying keeps its own blend), then "from -> *", then none.
		[[nodiscard]] static float blend_from_rows(std::span<const model_transition> rows,
		                                           hb::shared::game::entity_action from,
		                                           hb::shared::game::entity_action to);
		[[nodiscard]] float blend_seconds(model_sex sex, hb::shared::game::entity_action from,
		                                  hb::shared::game::entity_action to) const;

		// The draw for each instance whose model is loaded and uploaded, in order (an instance with neither is skipped,
		// and its index is absent from `sources`). The draws borrow this library's palettes until the next resolve.
		void resolve(std::span<const model_instance> instances, std::vector<model_draw>& draws,
		             std::vector<std::size_t>& sources);
#ifdef DEF_CLAUDE_TESTING
		// Self-test only: every loaded model takes a stand-in mesh id, so resolve runs with no renderer.
		void stand_in_meshes();
#endif
		// The camera for a facing: the per-direction yaw offsets blended between the two nearest directions.
		[[nodiscard]] static model_camera camera_for(const model_sex_config& config, float facing_degrees);

	private:
		static constexpr float south_degrees = 180.0f; // the bind pose faces the viewer, which is south
		// player_models.json "clips" keys: the entity_action names
		static constexpr auto action_names = std::to_array<std::pair<std::string_view, hb::shared::game::entity_action>>({
			{"stand_peace", hb::shared::game::entity_action::stand_peace},
			{"stand_combat", hb::shared::game::entity_action::stand_combat},
			{"walk_peace", hb::shared::game::entity_action::walk_peace},
			{"walk_combat", hb::shared::game::entity_action::walk_combat},
			{"run", hb::shared::game::entity_action::run},
			{"attack_peace", hb::shared::game::entity_action::attack_peace},
			{"attack_combat", hb::shared::game::entity_action::attack_combat},
			{"bow_attack", hb::shared::game::entity_action::bow_attack},
			{"spell_charge", hb::shared::game::entity_action::spell_charge},
			{"pickup", hb::shared::game::entity_action::pickup},
			{"hit", hb::shared::game::entity_action::hit},
			{"dying", hb::shared::game::entity_action::dying},
		});
		static constexpr std::string_view gather_clip_key = "gather"; // the "clips" key of the herb-gather clip
		static constexpr auto sex_names = std::to_array<std::string_view>({"male", "female"});

		struct sex_slot
		{
			std::unique_ptr<player_model> model;
			model_sex_config config{};
			model_mesh_id mesh = no_model_mesh;
			std::vector<model_corrective> correctives;     // config.correctives resolved against model
			// where the pickup clip's hips are lowest, 0..1 of the clip: a herb pick's stand-up plays from here to the end
			float pickup_low_phase = default_pickup_low_phase;
			// per distance-driven clip (config.loop_metres): its foot touchdown phases (foot_contacts)
			std::vector<std::pair<std::string, std::vector<float>>> foot_contacts;
		};
		// slot.pickup_low_phase from the pickup clip's hips height
		static void derive_pickup_low_phase(sex_slot& slot);
		static constexpr std::string_view hips_joint_name = "mixamorig:Hips";
		// the stoop's low point when it cannot be found: the middle of the clip
		static constexpr float default_pickup_low_phase = 0.5f;
		// slot.foot_contacts from the model's clips: each clip that loop_metres names, its feet's touchdowns
		static void derive_foot_contacts(sex_slot& slot);
		static constexpr std::size_t expected_feet = 2; // a left and a right foot
		static constexpr std::string_view left_foot_joint_name = "mixamorig:LeftFoot";
		static constexpr std::string_view right_foot_joint_name = "mixamorig:RightFoot";
		// config.correctives into slot.correctives: each row naming a key, a bone and an ancestor of it the model has
		// (any other row logged and dropped)
		static void resolve_correctives(sex_slot& slot, std::string_view sex_name);
		static constexpr float inverse_bind_tolerance = 1.0e-4f;

		[[nodiscard]] bool read_config(const asset_archives& archives);
		// An action name as the "clips" keys spell it, or "*" (nullopt); false for anything else.
		[[nodiscard]] static bool action_or_any(std::string_view name,
		                                        std::optional<hb::shared::game::entity_action>& out);
		static constexpr std::string_view any_action = "*";
		static constexpr float milliseconds_per_second = 1000.0f;
		// The pose an instance asks for into m_pose (crossfaded from blend_from while blend_weight < 1).
		void sample_instance(const player_model& model, const model_instance& instance);
		void sample_into(const player_model& model, const model_clip_sample& sample, model_pose& out) const;
		// One skeleton posed this resolve: every instance sampling the same clips at the same times shares its palette
		// (facing, colours and lights are per draw; the palette is not), so a crowd in step is posed once.
		struct posed_sample
		{
			model_sex sex = model_sex::male;
			model_clip_sample pose{};
			model_clip_sample blend_from{};
			float blend_weight = 1.0f;
			std::size_t palette_at = 0; // in m_palettes
			std::size_t joints = 0; // the body's, then its worn pieces' tail joints
			std::vector<std::uint32_t> tail_ids; // display ids of the pieces whose tail joints follow the body's
			// the correctives' weights for this pose: they follow from the pose, so every draw sharing the palette
			// shares them (and the renderer's pose key, which decides cell reuse, already holds what they follow from)
			model_morph_weights morphs{};
		};
		// Whether an instance poses exactly as an earlier sample did (the crossfade source compared only while used),
		// with the same tail-joint pieces (`tails`: the display ids of its pieces that append joints, in order): a
		// palette is shared only between bodies whose palettes hold the same joints.
		[[nodiscard]] static bool same_pose(const posed_sample& posed, const model_instance& instance,
		                                    std::span<const std::uint32_t> tails);
		// One worn piece of an instance, resolved for this frame's draw
		struct resolved_piece
		{
			const item_view* view = nullptr; // item_model_library's cached view; never null once in m_pieces
			model_worn_piece worn;
			std::uint32_t tail_offset = 0; // its first tail joint past the body's, within the draw's palette
		};
		// Where one instance's pieces sit in m_pieces, and its tail pieces' display ids in m_tail_pool
		struct instance_pieces
		{
			std::size_t first = 0;
			std::size_t count = 0;
			std::uint32_t tail_joints = 0; // the joints its pieces add to the body's palette
			std::size_t tail_first = 0;
			std::size_t tail_count = 0;
		};
		// An instance's drawable pieces appended to m_pieces, tail offsets assigned in order
		[[nodiscard]] instance_pieces resolve_pieces(const model_instance& instance);
		// The worn pieces' overlays, and the body's hidden zones
		void add_item_overlays(const instance_pieces& pieces, const model_instance& instance, std::size_t body_joints,
		                       model_draw& draw);

		std::array<sex_slot, model_sex_count> m_sexes{};
		item_model_library m_items;
		model_pose_sampler m_sampler;
		model_pose m_pose;
		model_pose m_from_pose;
		std::vector<model_math::mat4> m_palettes; // this frame's, one per posed sample after the last
		std::vector<posed_sample> m_posed;        // this resolve's
		std::vector<model_math::mat4> m_palette_scratch;
		std::vector<resolved_piece> m_pieces;      // this resolve's worn pieces, instance after instance
		std::vector<std::uint32_t> m_tail_pool;    // the tail pieces' display ids, instance after instance
		std::vector<instance_pieces> m_instance_pieces; // per instance of this resolve
		std::vector<model_cover> m_covers;         // scratch: the pieces' ranks and covers for one draw
	};

} // namespace hb::client
