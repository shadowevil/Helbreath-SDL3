#pragma once

#include "entity_renderer.h"
#include "item_glows.h"
#include "shadow.h"
#include "sprite_collection.h"

#include "shared/game/animation.h"  // direction_count (the per-facing depth tables)
#include "shared/game/appearance.h" // appearance_sex_count
#include "shared/game/entity.h"
#include "shared/game/entity_action.h" // entity_action::run (the run cape table)

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class renderer;

	// The appearance sex that selects the female sheets (0 male, 1 female).
	inline constexpr int player_female_sex = 1;
	// The player body sheets per sex - also the art entity_hitmask tests a player against.
	inline constexpr std::string_view player_body_group_male = "sprites/body_male";
	inline constexpr std::string_view player_body_group_female = "sprites/body_female";

	// Composites a PLAYER character from its shared simulation state: body (x skin tint), underwear (x colour),
	// hair (x colour), per sex, then the worn equipment in the verified original layer order.
	class player_renderer final : public entity_renderer
	{
	public:
		player_renderer(renderer& target, const asset_archives& archives);

		// --- the body ---
		void draw(const hb::shared::game::entity& subject, int x, int y) override;
		// The layered character faded uniformly - a slain player's corpse fades exactly like a creature's.
		void draw_with_alpha(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha) override;
		// Additive afterimage at a captured pose (the dash trail), each layer in its appearance colour.
		void draw_ghost(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame, int x,
		                int y, std::uint8_t alpha) override;

		// --- worn equipment ---
		void draw_equipment(const hb::shared::game::appearance& look, std::span<const equipped_visual> worn,
		                    std::uint8_t action, std::size_t frame, int x, int y, std::uint8_t facing,
		                    std::uint8_t alpha) override;
		void draw_equipment_under_body(const hb::shared::game::appearance& look,
		                               std::span<const equipped_visual> worn, std::uint8_t action,
		                               std::size_t frame, int x, int y, std::uint8_t facing,
		                               std::uint8_t alpha) override;

		// --- shadow and footprint ---
		// Faithful to the original, the shadow is cast from the BODY sprite alone. A no-op when the mode is off.
		void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode,
		                 const shadow_projection& projection) override;
		// The body always; the worn gear too when `worn` is non-empty (see entity_renderer::draw_silhouette).
		void draw_silhouette(const hb::shared::game::entity& subject, std::span<const equipped_visual> worn,
		                     int x, int y, const color& tint, tint_blend blend) override;
		// the body's feet; worn gear (a robe's hem) is not measured
		[[nodiscard]] const shadow_caster::contact_shape* ground_contact(const hb::shared::game::entity& subject,
		                                                              bool lying) override;
		void draw_pose_silhouette(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame,
		                          std::span<const equipped_visual> worn, int x, int y, const color& tint,
		                          tint_blend blend) override;

		// --- worn glow light (entity_renderer, HB-0870) ---
		void clear_worn_glow_lights() override { m_glow_lights.clear(); }
		void set_worn_glow_light_queued(bool queued, int x_shift) override
		{
			m_queue_glow_light = queued;
			m_glow_light_x_shift = x_shift;
		}
		[[nodiscard]] std::size_t worn_glow_light_count() const override { return m_glow_lights.size(); }
		void worn_glow_light_foot(std::size_t index, int& x, int& y) const override;
		void draw_worn_glow_light(std::size_t index) override;
		// Queues a worn piece's glow light without drawing the piece (a 3D body draws it as a mesh): the same light as
		// draw_worn_piece queues, from the piece's sprite footprint at this action and frame. Nothing when queueing is
		// off, the piece has no light, or no sprite art exists for the action.
		// The one place the light's gating lives: draw_worn_piece calls this overload, with the pak's sprite slot.
		void queue_worn_glow_light(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame, int x, int y);
		void queue_worn_glow_light(const equipped_visual& piece, const hb::shared::game::appearance& look,
		                           std::uint8_t action_id, std::size_t frame, int x, int y);

		// --- the self-composite trio (entity_renderer) ---
		// Each layer and piece re-drawn additively right after it is drawn; hair included, unlike the silhouette.
		void draw_self_composite(const hb::shared::game::entity& subject, int x, int y, std::uint8_t alpha,
		                         const color& modulate) override;
		void draw_equipment_self_composite(const hb::shared::game::appearance& look,
		                                   std::span<const equipped_visual> worn, std::uint8_t action,
		                                   std::size_t frame, int x, int y, std::uint8_t facing,
		                                   std::uint8_t alpha, const color& modulate) override;
		void draw_equipment_under_body_self_composite(const hb::shared::game::appearance& look,
		                                              std::span<const equipped_visual> worn,
		                                              std::uint8_t action, std::size_t frame, int x, int y,
		                                              std::uint8_t facing, std::uint8_t alpha,
		                                              const color& modulate) override;

		// --- the pieces a 3D body keeps from the sprites (player_model_renderer) ---
		// The hair layer alone, in its colour, faded by `alpha`; with `modulate`, re-drawn additively (self-composite).
		void draw_hair(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame, int x, int y,
		               std::uint8_t alpha, const color* modulate = nullptr);
		// Where the sprite art's skull tops out in this frame, px from the foot anchor (negative is up): the hair
		// frame's top, less how far the hair rises over the body's top when standing. The hair follows the head in
		// every frame, where the body frame's own top is a raised arm in a cast or a swing. With no hair frame, the
		// body frame's top. False with no body frame.
		[[nodiscard]] bool sprite_crown(const hb::shared::game::appearance& look, std::uint8_t action,
		                                std::size_t frame, int& crown_y);
		// Only the worn pieces' footprints: draw_pose_silhouette without the body.
		void stamp_worn(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame,
		                std::span<const equipped_visual> worn, int x, int y, const color& tint, tint_blend blend);

	private:
		struct sex_set
		{
			sprite_collection body{"body"};
			sprite_collection underwear{"underwear"};
			sprite_collection hair{"hair"};
			shadow_caster body_shadow; // projected shadows of the body sprites (same action/frame indexing)
			bool loaded = false;
			bool hair_overflow_logged = false; // the hair roster outgrew this sheet group; warned once
		};

		// Where a cape sits against the body at a facing (the original's _cMantleDrawingOrder).
		enum class cape_depth : std::uint8_t
		{
			behind_body, // drawn in the under-body pass; the body occludes it
			frontmost,   // over all other gear - facing away, the cape covers the back
			over_head    // above the head but below the hands - the side facings
		};

		// The layering rules, read from entities.hba data/player_layers.json (HB-0544).
		struct layer_rules
		{
			std::array<cape_depth, hb::shared::game::direction_count> cape_depth_by_facing{};
			std::array<cape_depth, hb::shared::game::direction_count> cape_depth_on_run_by_facing{}; // the run table
			std::array<bool, hb::shared::game::direction_count> weapon_behind_by_facing{};
			int cape_frontmost_rank = 0;
			int cape_over_head_rank = 0;
			int default_rank = 0;
			std::unordered_map<int, int> equip_rank; // equip_position id -> back-to-front rank
		};

		static constexpr std::string_view layer_rules_path = "data/player_layers.json";

		// The archive groups the character art loads from.
		static constexpr std::string_view underwear_group_male = "sprites/underwear_male";
		static constexpr std::string_view underwear_group_female = "sprites/underwear_female";
		static constexpr std::string_view hair_group_male = "sprites/hair_male";
		static constexpr std::string_view hair_group_female = "sprites/hair_female";

		// Reads layer_rules_path into m_rules; a missing or bad file logs an error and leaves every rank 0 (gear layers visibly wrong).
		void load_layer_rules();
		// The per-facing layering rules.
		[[nodiscard]] int equip_layer_rank(int equip_position) const;
		[[nodiscard]] cape_depth cape_depth_for(std::uint8_t facing, bool running) const
		{
			const auto& table = running ? m_rules.cape_depth_on_run_by_facing : m_rules.cape_depth_by_facing;
			return table[facing % hb::shared::game::direction_count];
		}
		[[nodiscard]] bool cape_behind_body(std::uint8_t facing, bool running) const
		{
			return cape_depth_for(facing, running) == cape_depth::behind_body;
		}
		[[nodiscard]] int cape_over_body_rank(std::uint8_t facing, bool running) const
		{
			return cape_depth_for(facing, running) == cape_depth::frontmost ? m_rules.cape_frontmost_rank
			                                                       : m_rules.cape_over_head_rank;
		}
		[[nodiscard]] bool weapon_behind_body(std::uint8_t facing) const
		{
			return m_rules.weapon_behind_by_facing[facing % hb::shared::game::direction_count];
		}
		[[nodiscard]] static bool is_cape(const equipped_visual& piece);
		// The right-hand weapon or a bow (the 1999 client drew both as the weapon); the shield keeps its own depth.
		[[nodiscard]] static bool is_weapon(const equipped_visual& piece);
		// Does this piece draw in the under-body pass at this facing?
		[[nodiscard]] bool piece_behind_body(const equipped_visual& piece, std::uint8_t facing, bool running) const;
		// Does anything at all hide behind the body at this facing? (lets the under pass skip early)
		[[nodiscard]] bool any_behind_body(std::uint8_t facing, bool running) const
		{
			return cape_behind_body(facing, running) || weapon_behind_body(facing);
		}

		// The body layers.
		void ensure_loaded(std::uint8_t sex);
		// Hair sheets are style-major, action-minor: style S at action A is S * entity_action_count + A. The style wraps
		// by the cached roster, clamped to the styles the loaded group holds.
		[[nodiscard]] static std::size_t hair_slot(sex_set& set, const hb::shared::game::appearance& look,
		                                           std::size_t action);
		// The layer's appearance tint scaled per channel by the status modulate, carrying modulate's alpha.
		[[nodiscard]] static color modulated(const color& layer_tint, const color& modulate);
		// The body->underwear->hair composite; `blit(sprite&, const color&)` paints one layer. Defined in the .cpp.
		template <typename blit_fn>
		void draw_character_layers(sex_set& set, std::size_t action,
		                           const hb::shared::game::appearance& look, const blit_fn& blit);
		// One tinted sprite blit: &sprite::draw_tinted or &sprite::draw_tinted_additive.
		using tinted_blit = void (sprite::*)(renderer&, std::size_t, int, int, const color&);
		// The composite with each layer keeping its own colour and carrying `alpha`, painted by `blit`.
		void draw_faded_layers(sex_set& set, std::size_t action, const hb::shared::game::appearance& look,
		                       std::size_t frame, int x, int y, std::uint8_t alpha, tinted_blit blit);

		// The worn pieces.
		// Loads + caches an equipment pak by model; nullptr (also cached) when the model has none.
		sprite_collection* equipment_pak(const std::string& model);
		// The (action, sex) sheet slot shared by every worn piece for this pose.
		std::size_t worn_item_sprite(const hb::shared::game::appearance& look, std::uint8_t action) const;
		// One worn piece at the shared body pose. `modulate` non-null adds the self-composite second blit.
		void draw_worn_piece(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame, int x,
		                     int y, std::uint8_t alpha, const color* modulate = nullptr);
		// The pieces drawn OVER the body at this facing, in layer order - shared by both over-body draws.
		[[nodiscard]] std::vector<const equipped_visual*> over_body_order(std::span<const equipped_visual> worn,
		                                                                  std::uint8_t facing, bool running) const;
		// The run gait has its own cape table (the original's _cMantleDrawingOrderOnRun).
		[[nodiscard]] static bool is_running(std::uint8_t action_id)
		{
			return action_id == static_cast<std::uint8_t>(hb::shared::game::entity_action::run);
		}

		// The worn footprints.
		// A model's white footprint bakes, from the same group as its pak; cached like equipment_pak.
		shadow_caster* equipment_silhouette(const std::string& model);
		// Stamps one worn piece's footprint. Mirrors draw_worn_piece's every rejection, so it is absent exactly
		// where the piece is.
		void stamp_worn_piece(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame, int x,
		                      int y, const color& tint, tint_blend blend);

		// One lit worn piece drawn this frame: where its own footprint goes into the light layer (HB-0870).
		struct glow_light_piece
		{
			shadow_caster* silhouette = nullptr;
			const item_glows::item_glow* glow = nullptr;
			std::size_t sheet = 0;
			std::size_t frame = 0;
			int x = 0;
			int y = 0;
			bool weapon = false; // a weapon piece takes the glow's weapon_intensity on its core light
		};

		renderer& m_target;
		std::vector<glow_light_piece> m_glow_lights;
		bool m_queue_glow_light = false; // on only inside a world body pass, once per body (the screen sets and resets it)
		int m_glow_light_x_shift = 0;    // added to a queued piece's x: undoes a ripple band's offset
		const asset_archives& m_archives;
		std::array<sex_set, hb::shared::game::appearance_sex_count> m_sets;
		layer_rules m_rules;
		std::unordered_map<std::string, std::unique_ptr<sprite_collection>> m_equipment_paks;
		// parallel to m_equipment_paks and populated on the same miss
		std::unordered_map<std::string, std::unique_ptr<shadow_caster>> m_equipment_silhouettes;
	};

} // namespace hb::client
