#pragma once

#include "entity_renderer.h"
#include "model_gpu.h"
#include "player_model_doll.h"
#include "player_model_library.h"
#include "player_renderer.h"
#include "renderer.h"

#include "shared/game/entity.h"
#include "shared/util/claude_testing.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// The 3D player body (wave 6): wraps the sprite player_renderer and draws each prepared player's body and
	// underwear from its cell of the model atlas, a sprite of model_cell_width world px at the foot anchor whose cell
	// is rendered at the output resolution. In the world's sprite pass the screen holds the body and the layers over it
	// for the output-space composite (renderer begin_output_capture), which cuts and lights them as the sprite pass
	// would; anywhere else (the depth stamp, the player mask, the shadow) the cell draws at world size. The hair is 3D
	// too where the sex has a hair model (else the sprite hair); the worn gear, the ground contact and the hitmask
	// stay on the sprite data. Any call it cannot serve goes to the
	// sprites: models off, the model or the action's clip missing (pickup), no Vulkan model path, a page the GPU
	// refused, or a body the frame did not prepare (a doll on another screen).
	class player_model_renderer final : public entity_renderer
	{
	public:
		player_model_renderer(renderer& target, const asset_archives& archives, player_renderer& sprites);

		// Sprite bodies (false, the default until the Graphics setting exists) or 3D bodies, switched live.
		void set_models_enabled(bool enabled);
		[[nodiscard]] bool models_enabled() const { return m_enabled; }
		// The models, loaded and uploaded on the first ask; nullptr when they cannot run here (latched).
		[[nodiscard]] player_model_library* library();

		// --- the frame: every player about to be drawn is posed into the atlas in one pre-pass ---
		void prepare_frame(std::span<const prepared_body> bodies, bool output_composite) override;
		[[nodiscard]] bool wants_output_composite() const override { return m_enabled && !m_failed; }
		[[nodiscard]] bool composites_in_output(const hb::shared::game::entity& subject) override;
		// the feet of the model, where its distance-driven clip's touchdown phases are crossed
		[[nodiscard]] bool drives_footfalls(const hb::shared::game::entity& subject) override;
		[[nodiscard]] bool take_footfall(const hb::shared::game::entity& subject) override;

		// --- the body: the atlas cell (body + underwear), then the sprite hair ---
		void draw(const hb::shared::game::entity& subject, int x, int y) override;
		void draw_with_alpha(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha) override;
		void draw_self_composite(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha,
		                         const color& modulate) override;
		// the flat cell in `tint`, then the worn pieces' sprite footprints
		void draw_silhouette(const hb::shared::game::entity& subject, std::span<const equipped_visual> worn, int x,
		                     int y, const color& tint, tint_blend blend) override;

		// the footprint cell laid along the projection (draw_cell_shadow); the sprite shadow for a body without one
		void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode,
		                 const shadow_projection& projection) override;

		// --- the sprite data, forwarded whole ---
		void draw_ghost(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame, int x, int y,
		                std::uint8_t alpha) override;
		void draw_pose_silhouette(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame,
		                          std::span<const equipped_visual> worn, int x, int y, const color& tint,
		                          tint_blend blend) override;
		// the worn pieces the 3D body did not draw as meshes (per-piece fallback to the sprites)
		[[nodiscard]] std::span<const equipped_visual> sprite_worn(const hb::shared::game::entity& subject,
		                                                           std::span<const equipped_visual> worn) override;
		void draw_equipment(const hb::shared::game::appearance& look, std::span<const equipped_visual> worn,
		                    std::uint8_t action, std::size_t frame, int x, int y, std::uint8_t facing,
		                    std::uint8_t alpha) override;
		void draw_equipment_under_body(const hb::shared::game::appearance& look,
		                               std::span<const equipped_visual> worn, std::uint8_t action, std::size_t frame,
		                               int x, int y, std::uint8_t facing, std::uint8_t alpha) override;
		[[nodiscard]] const shadow_caster::contact_shape* ground_contact(const hb::shared::game::entity& subject,
		                                                              bool lying) override;
		void draw_equipment_self_composite(const hb::shared::game::appearance& look,
		                                   std::span<const equipped_visual> worn, std::uint8_t action,
		                                   std::size_t frame, int x, int y, std::uint8_t facing, std::uint8_t alpha,
		                                   const color& modulate) override;
		void draw_equipment_under_body_self_composite(const hb::shared::game::appearance& look,
		                                              std::span<const equipped_visual> worn, std::uint8_t action,
		                                              std::size_t frame, int x, int y, std::uint8_t facing,
		                                              std::uint8_t alpha, const color& modulate) override;
		void clear_worn_glow_lights() override { m_sprites.clear_worn_glow_lights(); }
		void set_worn_glow_light_queued(bool queued, int x_shift) override
		{
			m_sprites.set_worn_glow_light_queued(queued, x_shift);
		}
		[[nodiscard]] std::size_t worn_glow_light_count() const override { return m_sprites.worn_glow_light_count(); }
		void worn_glow_light_foot(std::size_t index, int& x, int& y) const override
		{
			m_sprites.worn_glow_light_foot(index, x, y);
		}
		void draw_worn_glow_light(std::size_t index) override { m_sprites.draw_worn_glow_light(index); }
		void configure_entity(hb::shared::game::entity& subject) override { m_sprites.configure_entity(subject); }

		// --- the character sheet's doll: the 3D body in its doll pose while models are on ---
		[[nodiscard]] doll_body draw_doll_body(const hb::shared::game::appearance& look, int left, int top) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] player_model_doll& doll() { return m_doll; }
#endif

#ifdef DEF_CLAUDE_TESTING
		// The last prepare_frame: bodies offered, distinct poses, bodies with a cell, and bodies left to the sprites;
		// the atlas cells drawn; and its CPU time (steady clock, ms): the whole pre-pass, and the atlas render's
		// share of it (the GPU submit included, the GPU's own work not)
		struct frame_stats
		{
			std::size_t bodies = 0;
			std::size_t poses = 0;
			std::size_t modelled = 0;
			std::size_t sprite_fallbacks = 0;
			std::size_t morphed = 0; // poses with a shape key weighted (a pose corrective at work)
			std::size_t cells = 0;
			double prepare_ms = 0.0;
			double atlas_render_ms = 0.0;
		};
		[[nodiscard]] const frame_stats& last_stats() const { return m_stats; }
		// The sprite hair's placement over each 3D body this frame (world px, y down from the feet): the model's
		// crown, the sprite art's crown (player_renderer::sprite_crown), and the offset the hair moved by (applied
		// false: no model crown known).
		struct hair_probe
		{
			std::uint32_t id = 0;
			bool applied = false;
			float head_top_y = 0.0f;
			int sprite_top_y = 0;
			float offset_y = 0.0f; // world px, unrounded (the composite draws the hair there)
		};
		[[nodiscard]] std::span<const hair_probe> last_hair_probes() const { return m_hair_probes; }
		// Per body drawn from a model last frame (bridge model_items_probe): the worn pieces drawn as meshes (the
		// item's key and display id) and those left to the sprites, the body's hidden cover zones and its overlay count
		struct item_piece_probe
		{
			std::string key;
			std::uint32_t display_id = 0;
		};
		struct items_probe
		{
			std::uint32_t id = 0;
			std::size_t pose = 0; // its pose's draw, which the hidden zones and overlay count are read from
			std::vector<item_piece_probe> meshes;
			std::vector<std::uint32_t> fallback; // display ids
			std::uint32_t hidden_zones = 0;
			std::size_t overlays = 0;
		};
		[[nodiscard]] std::span<const items_probe> last_items_probes() const { return m_items_probes; }
#endif

	private:
		// the pose cache's time step: fine enough that a pose is sampled every frame at any refresh rate (a coarser
		// step stutters), still letting two bodies at the same instant share one cell
		static constexpr float pose_steps_per_second = 240.0f;
		// a crossfade's weight and a turn's facing, quantized only as finely as the eye can tell apart
		static constexpr float blend_weight_steps = 64.0f;
		static constexpr float facing_steps_per_degree = 4.0f;
		static constexpr float full_turn_degrees = 360.0f;
		static constexpr float half_turn_degrees = 180.0f;
		// a frame gap beyond this (a hitch, the window dragged) advances the clocks by this much, not the gap
		static constexpr float max_frame_seconds = 0.25f;
		// a move this long in one frame is a teleport or a respawn, not a stride: the walk does not spin through it
		static constexpr double max_stride_px = 96.0;
		// the crossfade into and out of the herb-gather clip when the transitions table has no row for it: long enough
		// to hide the pop between the standing pose and the stoop
		static constexpr float gather_blend_seconds = 0.25f;
		// below this weight the incoming clip of a crossfade is the lesser part of the pose
		static constexpr float half_weight = 0.5f;
		// a pose takes two cells: lit, and its flat white footprint
		static constexpr std::size_t cells_per_pose = 2;
		// a soft shadow mode's tip: the band laid this many times, its tip spread across the mode's blur radius
		static constexpr int soft_shadow_layers = 3;
		static constexpr std::uint32_t channel_bits = 8;
		static constexpr std::size_t tint_key_colors = 3; // skin, underwear, hair
		static constexpr std::size_t no_sprite_worn = static_cast<std::size_t>(-1);
		// a light's view direction, per axis: 10 bits (three fill a key word) are finer than a cell's shading shows
		static constexpr std::uint32_t light_direction_bits = 10;
		static constexpr std::uint32_t light_direction_steps = (1U << light_direction_bits) - 1;
		static constexpr std::uint32_t channel_steps = (1U << channel_bits) - 1;
		static constexpr std::size_t light_axes = 3;
		// a unit direction's axis (-1..1) to the key's 0..1 and back: (v + offset) * half, and v / half - offset
		static constexpr float signed_unit_offset = 1.0f;
		static constexpr float signed_unit_half = 0.5f;
		// a light this close to the body's aim point (world px) has no side to come from: the light layer lifts it whole
		static constexpr float light_min_reach_px = 4.0f;

		// One worn piece drawn as a mesh, as the pose key holds it
		struct worn_key
		{
			bool present = false;
			std::uint32_t display_id = 0;
			std::uint64_t tint = 0; // pack_tint

			[[nodiscard]] bool operator==(const worn_key&) const = default;
		};
		// A tint_for result as one word (0 = untinted): the top bit marks one, then the blend mode and the channels
		static constexpr std::uint64_t tint_present_bit = 1ULL << 63;
		static constexpr std::uint32_t tint_mode_shift = 48;
		static constexpr std::uint32_t tint_channel_bits = 16;
		static constexpr std::uint64_t tint_channel_mask = 0xFFFF;
		[[nodiscard]] static std::uint64_t pack_tint(const std::optional<tint_recolor::tint_spec>& tint);
		[[nodiscard]] static model_worn_piece worn_piece_of(std::size_t slot, const worn_key& key);

		// What makes two bodies draw the same: one cell serves every body with an equal key.
		struct pose_key
		{
			model_sex sex = model_sex::male;
			const player_model::clip* clip = nullptr;
			std::uint32_t time_step = 0; // the time, in pose_steps_per_second steps
			bool loop = true;
			const player_model::clip* from_clip = nullptr; // the crossfade's outgoing clip (nullptr: none)
			std::uint32_t from_step = 0;
			bool from_loop = true;
			std::uint32_t weight_step = 0; // the incoming clip's weight, in blend_weight_steps
			std::uint32_t facing_step = 0; // the turned facing, in facing_steps_per_degree
			std::array<std::uint32_t, tint_key_colors> tints{}; // skin, underwear and hair, each packed rgb
			std::uint32_t visible = all_model_submeshes;
			std::int32_t hair_piece = no_hair_piece; // the hair model's submesh the look wears
			// the worn pieces drawn as meshes, by equip slot; a piece with no ready mesh stays a sprite and is not here,
			// so it never splits a cell. The tint is packed (pack_tint); different tints or items are different cells.
			std::array<worn_key, model_worn_slot_count> worn{};
			// wave 7b: the lights shading the cell, quantized (light_direction_bits per view axis, a share's
			// channel_bits per channel); a body under no light keeps all zero and shares its cell as before
			std::array<std::uint32_t, max_model_lights> light_directions{};
			std::array<std::uint32_t, max_model_lights> light_shares{};

			[[nodiscard]] bool operator==(const pose_key&) const = default;
		};
		struct body_pose
		{
			pose_key key{};
			std::size_t pose = 0;
			std::uint32_t id = 0;    // the body it was prepared for: a reused address or a new action draws a sprite
			std::uint8_t action = 0;
			// what the screen's whole-px placement rounds away (world px): the cell is drawn there, unsnapped, in
			// every pass (the composite, the stamps, the mask), so they all agree
			float shift_x = 0.0f;
			float shift_y = 0.0f;
			// the pool entry of the worn pieces that stay sprites (m_sprite_worn); no_sprite_worn = every piece does
			std::size_t sprite_worn = no_sprite_worn;
		};
		// One body's animation clock, kept across frames (wave 7): the clip and its time, the crossfade from the
		// action left behind, the turned facing, and where the body stood last frame (its stride).
		struct body_clock
		{
			std::uint32_t id = 0;
			std::uint8_t action = 0;
			const player_model::clip* clip = nullptr;
			float time = 0.0f;
			bool loop = true;
			const player_model::clip* from_clip = nullptr;
			float from_time = 0.0f;
			bool from_loop = true;
			float blend_elapsed = 0.0f;
			float blend_seconds = 0.0f;
			float facing_degrees = 0.0f;
			double world_x = 0.0;
			double world_y = 0.0;
			std::uint64_t seen = 0; // the prepare_frame serial that last advanced it
			bool gather_rise = false; // standing up from a gather pick: the pickup clip plays from its low point
			bool driven = false;    // the last prepare drew this body from a model (else the sprites, and their steps)
			// the footfall watch: the clip whose loop phase was last read (nullptr: none, or a different clip took over),
			// that phase, and whether a touchdown was crossed since take_footfall
			const player_model::clip* contact_clip = nullptr;
			float contact_phase = 0.0f;
			bool pending_footfall = false;
			// the contacts of clip / from_clip, looked up once when that clip changes (empty: none derived)
			const player_model::clip* contacts_of_clip = nullptr;
			std::span<const float> clip_contacts;
			const player_model::clip* contacts_of_from = nullptr;
			std::span<const float> from_contacts;
		};
		// Reads the body's dominant clip's phase and flags a touchdown phase crossed since the last read.
		void watch_footfalls(body_clock& clock, model_sex sex);
		// `clip`'s contacts, through the body's cache (`cached_for` / `cached`)
		[[nodiscard]] std::span<const float> contacts_cached(model_sex sex, const player_model::clip* clip,
		                                                     const player_model::clip*& cached_for,
		                                                     std::span<const float>& cached) const;

		// Advances a body's clock by this frame and gives the pose it shows, or false when no model can draw it (the
		// sprites do): walk and run by the ground covered, idles on their own clock, one-shots over the action.
		[[nodiscard]] bool advance_body(const prepared_body& body, float frame_seconds, pose_key& out,
		                                std::uint32_t& drawn_mask);
		[[nodiscard]] body_clock& clock_for(std::uint32_t id, bool& fresh);
		// a clip's time after `metres` of ground (a distance-driven loop) or `seconds` (any other clip)
		[[nodiscard]] float advanced(model_sex sex, const player_model::clip& clip, float time, bool loop,
		                             float metres, float seconds) const;
		[[nodiscard]] static float turned(float facing, float target, float max_step);
		// The body's lit (flat = false) or footprint cell this frame, or nullptr: the sprites draw it.
		[[nodiscard]] const model_cell* cell_for(const hb::shared::game::entity& subject, bool flat);
		// Where a cell lands (world px): its top-left and how many texels make one world px.
		struct cell_place
		{
			float left = 0.0f;
			float top = 0.0f;
			float texels_per_pixel = 1.0f;
		};
		[[nodiscard]] cell_place place_cell(const hb::shared::game::entity& subject, const model_cell& cell, int x,
		                                    int y) const;
		void draw_cell(const hb::shared::game::entity& subject, const model_cell& cell, int x, int y,
		               const color& tint, tint_blend blend) const;
		// The body's own shadow: its footprint cell laid along the projection as a sprite band is (shadow.cpp).
		void draw_cell_shadow(const hb::shared::game::entity& subject, const model_cell& cell, int x, int y,
		                      shadow_mode mode, const shadow_projection& projection) const;
		// The band above the ground line onto its quad: once, or in soft_shadow_layers layers whose tips spread across
		// `blur` world px and compound to `darkness`.
		void draw_shadow_band(const texture& atlas, const rect& band, const quad_corners& corner_xs,
		                      const quad_corners& corner_ys, int blur, float darkness) const;
		// A darkness 0..1 as the alpha of a black tint.
		[[nodiscard]] static std::uint8_t shadow_alpha(float darkness);
		// The hair over the body: nothing when the sex has 3D hair (the cell carries it, tinted by the hair colour);
		// otherwise the sprite hair (native art, nearest-upscaled by the composite), moved onto the 3D head.
		void draw_hair_piece(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha,
		                     const color* modulate);
		[[nodiscard]] static std::array<std::uint32_t, tint_key_colors> tint_key(
			const appearance::appearance_tints& tints);
		// The body's lights into its key: each direction turned into the camera's view (pitch only: the body's own
		// facing turns the mesh, not the world's lights), quantized; and back out to the cell's draw.
		static void light_key(const prepared_body& body, const model_sex_config& config, pose_key& out);
		// The body's worn pieces that have a ready 3D mesh, into the key's slots (the library loads and uploads each
		// item's mesh on its first ask); a second piece in a slot, or one without a mesh, is left to the sprites.
		// Returns which of body.worn (by index, the first max_worn_mask) it drew as meshes.
		[[nodiscard]] std::uint32_t worn_key_of(const prepared_body& body, model_sex sex, pose_key& out);
		// The worn pieces not in `drawn` (bit i = body.worn[i] is a mesh), kept for sprite_worn: a pool entry (or
		// no_sprite_worn when no piece is a mesh)
		[[nodiscard]] std::size_t keep_sprite_worn(std::span<const equipped_visual> worn, std::uint32_t drawn);
		// A body's worn list and which pieces were chosen as meshes, held until resolve says which got an overlay
		struct pending_worn
		{
			const hb::shared::game::entity* subject = nullptr;
			std::span<const equipped_visual> worn;
			std::uint32_t drawn = 0;
			std::size_t pose = 0;
			std::size_t probe = 0; // its items_probe (testing builds)
		};
		std::vector<pending_worn> m_pending_worn;
		std::size_t m_items_probe_count = 0;
		// sprite_worn for the lit cell (flat = false) or the footprint cell (flat = true): a piece is left out of the
		// sprites only where THAT cell is what draws the body
		[[nodiscard]] std::span<const equipped_visual> sprite_worn_for(const hb::shared::game::entity& subject,
		                                                               std::span<const equipped_visual> worn, bool flat);
		// The mesh pieces' worn glow lights, queued as the sprite path queues them (the sprite's own footprint)
		void queue_mesh_glow_lights(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha);
		static constexpr std::size_t max_worn_mask = 32; // body.worn indices a drawn mask can name
		static void lights_of(const pose_key& key, model_draw& draw);
		[[nodiscard]] const body_pose* find_body(const hb::shared::game::entity& subject) const;

		renderer& m_target;
		const asset_archives& m_archives;
		player_renderer& m_sprites;
		player_model_library m_library;
		player_model_doll m_doll;
		bool m_enabled = false;
		bool m_loaded = false; // the library's one load + upload has been tried
		bool m_failed = false; // ...and could not run here: every body stays a sprite

		// this frame's poses, rebuilt by prepare_frame (the vectors keep their capacity across frames)
		std::vector<pose_key> m_pose_keys;
		std::vector<model_instance> m_instances; // one per pose
		// one per pose: the worn meshes its instance draws (a model_instance borrows the list; set after the last pose)
		struct worn_list
		{
			std::array<model_worn_piece, model_worn_slot_count> pieces{};
			std::size_t count = 0;
		};
		std::vector<worn_list> m_instance_worn;
		// per body drawn from a model with some piece as a mesh: the pieces left to the sprites (vectors reused)
		struct kept_worn
		{
			std::vector<equipped_visual> sprites; // the pieces left to the sprites
			std::vector<equipped_visual> glowing; // the mesh pieces with a worn glow: their light is queued as sprites'
		};
		std::vector<kept_worn> m_sprite_worn;
		std::size_t m_sprite_worn_used = 0;
		std::vector<model_draw> m_pose_draws;    // one per pose, as resolved
		std::vector<model_draw> m_draws;         // two per pose: lit, then flat (sharing the lit draw's palette)
		// per pose: where the head tops out, world px from the feet (the sprite hair sits on it); nullopt = unknown
		std::vector<std::optional<model_head_top>> m_head_tops;
		std::vector<std::size_t> m_sources;
		std::vector<model_cell> m_cells;
		std::size_t m_drawn_cells = 0;
		// NON-OWNING keys: valid for the frame that prepared them; a draw re-derives its key and compares, so a stale
		// or reused address can never pick up another body's cell
		// (a vector searched linearly: a screen holds a few dozen players, and it allocates nothing once warm)
		std::vector<std::pair<const hb::shared::game::entity*, body_pose>> m_bodies;
		// every body's clock, by entity id (searched linearly, as m_bodies); one not prepared this frame is dropped
		std::vector<body_clock> m_clocks;
		std::uint64_t m_frame_serial = 0;
		std::chrono::steady_clock::time_point m_last_prepare{};
		bool m_has_last_prepare = false;
		// this frame's bodies composite in output space: their cells (and held hair and gear) take the sub-pixel
		// place; otherwise everything of them lands on whole world px, as the sprite pass draws it
		bool m_output_composite = false;
#ifdef DEF_CLAUDE_TESTING
		frame_stats m_stats{};
		std::vector<hair_probe> m_hair_probes; // one per body, the latest draw's
		std::vector<items_probe> m_items_probes; // one per body drawn from a model, this frame's
#endif
	};

} // namespace hb::client
