#pragma once

#include "entity_renderer.h"
#include "shadow.h"
#include "sprite_collection.h"

#include "shared/game/animation.h"  // direction_count (the per-facing depth tables)
#include "shared/game/appearance.h" // appearance_sex_count
#include "shared/game/entity.h"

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
		void draw_pose_silhouette(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame,
		                          std::span<const equipped_visual> worn, int x, int y, const color& tint,
		                          tint_blend blend) override;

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

	private:
		struct sex_set
		{
			sprite_collection body{"body"};
			sprite_collection underwear{"underwear"};
			sprite_collection hair{"hair"};
			shadow_caster body_shadow; // projected shadows of the body sprites (same action/frame indexing)
			bool loaded = false;
		};

		// Where a cape sits against the body at a facing (the original's _cMantleDrawingOrder).
		enum class cape_depth : std::uint8_t
		{
			behind_body, // drawn in the under-body pass; the body occludes it
			frontmost,   // over all other gear - facing away, the cape covers the back
			over_head    // above the head but below the hands - the side facings
		};

		// Per facing 0-7 (the original's direction 1-8 minus one): N/NE/E show the back, SE/S/SW face the camera.
		static constexpr std::array<cape_depth, hb::shared::game::direction_count> cape_depth_by_facing{
			cape_depth::frontmost, cape_depth::frontmost,   cape_depth::frontmost,  cape_depth::behind_body,
			cape_depth::behind_body, cape_depth::behind_body, cape_depth::over_head, cape_depth::over_head};
		// The main-hand weapon draws behind the body at N, W and NW (the original's _cDrawingOrder).
		static constexpr std::array<bool, hb::shared::game::direction_count> weapon_behind_by_facing{
			true, false, false, false, false, false, true, true};
		// A bow follows the LEFT hand: behind the body at N, NE and E, where that hand is hidden (HB-0385).
		static constexpr std::array<bool, hb::shared::game::direction_count> bow_behind_by_facing{
			true, true, true, false, false, false, false, false};

		// Over-body layer ranks (scaled x10 so a cape can slot at a half-step between head and left_hand).
		static constexpr int cape_frontmost_rank = 1000;
		static constexpr int cape_over_head_rank = 55;

		// The archive groups the character art loads from.
		static constexpr std::string_view underwear_group_male = "sprites/underwear_male";
		static constexpr std::string_view underwear_group_female = "sprites/underwear_female";
		static constexpr std::string_view hair_group_male = "sprites/hair_male";
		static constexpr std::string_view hair_group_female = "sprites/hair_female";

		// The per-facing layering rules.
		[[nodiscard]] static int equip_layer_rank(int equip_position);
		[[nodiscard]] static constexpr cape_depth cape_depth_for(std::uint8_t facing)
		{
			return cape_depth_by_facing[facing % hb::shared::game::direction_count];
		}
		[[nodiscard]] static constexpr bool cape_behind_body(std::uint8_t facing)
		{
			return cape_depth_for(facing) == cape_depth::behind_body;
		}
		[[nodiscard]] static constexpr int cape_over_body_rank(std::uint8_t facing)
		{
			return cape_depth_for(facing) == cape_depth::frontmost ? cape_frontmost_rank : cape_over_head_rank;
		}
		[[nodiscard]] static constexpr bool weapon_behind_body(std::uint8_t facing)
		{
			return weapon_behind_by_facing[facing % hb::shared::game::direction_count];
		}
		[[nodiscard]] static constexpr bool bow_behind_body(std::uint8_t facing)
		{
			return bow_behind_by_facing[facing % hb::shared::game::direction_count];
		}
		[[nodiscard]] static bool is_cape(const equipped_visual& piece);
		// The right-hand weapon only; a bow (left hand) and the shield are not, so they keep their own depth.
		[[nodiscard]] static bool is_weapon(const equipped_visual& piece);
		[[nodiscard]] static bool is_bow(const equipped_visual& piece);
		// Does this piece draw in the under-body pass at this facing?
		[[nodiscard]] static bool piece_behind_body(const equipped_visual& piece, std::uint8_t facing);
		// Does anything at all hide behind the body at this facing? (lets the under pass skip early)
		[[nodiscard]] static constexpr bool any_behind_body(std::uint8_t facing)
		{
			return cape_behind_body(facing) || weapon_behind_body(facing) || bow_behind_body(facing);
		}

		// The body layers.
		void ensure_loaded(std::uint8_t sex);
		// Hair sheets are style-major, action-minor: style S at action A is S * entity_action_count + A.
		[[nodiscard]] static std::size_t hair_slot(const hb::shared::game::appearance& look, std::size_t action);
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
		                                                                  std::uint8_t facing) const;

		// The worn footprints.
		// A model's white footprint bakes, from the same group as its pak; cached like equipment_pak.
		shadow_caster* equipment_silhouette(const std::string& model);
		// Stamps one worn piece's footprint. Mirrors draw_worn_piece's every rejection, so it is absent exactly
		// where the piece is.
		void stamp_worn_piece(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame, int x,
		                      int y, const color& tint, tint_blend blend);

		renderer& m_target;
		const asset_archives& m_archives;
		std::array<sex_set, hb::shared::game::appearance_sex_count> m_sets;
		std::unordered_map<std::string, std::unique_ptr<sprite_collection>> m_equipment_paks;
		// parallel to m_equipment_paks and populated on the same miss
		std::unordered_map<std::string, std::unique_ptr<shadow_caster>> m_equipment_silhouettes;
	};

} // namespace hb::client
