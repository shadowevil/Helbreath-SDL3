#pragma once

#include "entity_renderer.h"
#include "shadow.h"
#include "sprite_collection.h"

#include "shared/game/entity.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>

namespace hb::client
{

class renderer;

// Composites a PLAYER character from its shared simulation state: body (x skin tint), underwear
// (x color), hair (x color), per sex. Layer order follows the verified original draw code; the
// remaining equipment layers (weapon, pants, arms, boots, armor, helm, shield, cape) slot in here
// when items join the appearance data. (This is the former concrete entity_renderer, now one
// implementation of the abstract entity_renderer interface.)
class player_renderer final : public entity_renderer
{
public:
	player_renderer(renderer& target, const asset_archives& archives);

	void draw(const hb::shared::game::entity& subject, int x, int y) override;

	void draw_equipment(const hb::shared::game::appearance& look, std::span<const equipped_visual> worn,
	                    std::uint8_t action, std::size_t frame, int x, int y, std::uint8_t facing) override;

	void draw_equipment_under_body(const hb::shared::game::appearance& look,
	                               std::span<const equipped_visual> worn, std::uint8_t action,
	                               std::size_t frame, int x, int y, std::uint8_t facing) override;

	// Faithful to the original, the shadow is cast from the BODY sprite alone (the dominant
	// silhouette); hair and equipment do not cast their own. A no-op when the mode is off.
	void draw_shadow(const hb::shared::game::entity& subject, int x, int y, shadow_mode mode,
	                 const shadow_projection& projection) override;

	// The body's upright footprint, for the shadow mask - same sprite the shadow casts from.
	void draw_silhouette(const hb::shared::game::entity& subject, int x, int y,
	                     const color& tint) override;

	// Additive afterimage of the player at a captured pose (the dash trail): the layered body/underwear/
	// hair drawn additively in their appearance colors at `alpha` intensity.
	void draw_ghost(const hb::shared::game::appearance& look, std::uint8_t action, std::size_t frame, int x,
	                int y, std::uint8_t alpha) override;

private:
	struct sex_set
	{
		sprite_collection body{"body"};
		sprite_collection underwear{"underwear"};
		sprite_collection hair{"hair"};
		shadow_caster body_shadow; // projected shadows of the body sprites (same action/frame indexing)
		bool loaded = false;
	};

	void ensure_loaded(std::uint8_t sex);

	// loads + caches an on-character equipment pak (items/<model>.pak) by model name; returns nullptr (cached)
	// when the model has no pak, so a missing piece is skipped without retrying every frame.
	sprite_collection* equipment_pak(const std::string& model);

	// the (action, sex) sheet slot shared by every worn piece for this pose.
	std::size_t worn_item_sprite(const hb::shared::game::appearance& look, std::uint8_t action) const;

	// draws one worn piece's model sheet at the shared body pose (no-op when it has no pak / no art here).
	void draw_worn_piece(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame, int x, int y);

	// The body->underwear->hair character composite shared by draw() and draw_ghost(). `blit(sprite&,
	// const color&)` paints one layer's sheet at the shared pose in that layer's appearance tint - draw()
	// blends it normally, the ghost trail draws it additively at its fade alpha. Defined in the .cpp (only
	// those two draws instantiate it).
	template <typename blit_fn>
	void draw_character_layers(sex_set& set, std::size_t action,
	                           const hb::shared::game::appearance& look, const blit_fn& blit);

	renderer& m_target;
	const asset_archives& m_archives;
	sex_set m_sets[2];
	std::unordered_map<std::string, std::unique_ptr<sprite_collection>> m_equipment_paks;
};

} // namespace hb::client
