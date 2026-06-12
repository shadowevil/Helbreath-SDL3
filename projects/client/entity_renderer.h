#pragma once

#include "sprite_collection.h"

#include "shared/game/entity.h"

#include <filesystem>

namespace hb::client
{

class renderer;

// Draws any entity from its shared simulation state: the entity supplies action,
// direction, animation frame and appearance; this class supplies sprites and
// tints. Layer order follows the original draw code: body (x skin tint),
// underwear (x color), hair (x color). Equipment layers (the verified original
// order: weapon-behind by direction, pants, arms, boots, armor, helm hiding
// hair, shield, cape by direction table) slot in here when items join the
// appearance data.
class entity_renderer
{
public:
	entity_renderer(renderer& target, const std::filesystem::path& asset_root);

	void draw(renderer& target, const hb::shared::game::entity& subject, int x, int y);

private:
	struct sex_set
	{
		sprite_collection body{"body"};
		sprite_collection underwear{"underwear"};
		sprite_collection hair{"hair"};
		bool loaded = false;
	};

	void ensure_loaded(std::uint8_t sex);

	renderer& m_target;
	std::filesystem::path m_sprites;
	sex_set m_sets[2];
};

} // namespace hb::client