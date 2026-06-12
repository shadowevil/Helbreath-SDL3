#include "entity_renderer.h"

#include "appearance_colors.h"
#include "renderer.h"

#include <format>

namespace hb::client
{

namespace game = hb::shared::game;

entity_renderer::entity_renderer(renderer& target, const std::filesystem::path& asset_root)
	: m_target(target), m_sprites(asset_root / "sprites")
{
}

void entity_renderer::ensure_loaded(std::uint8_t sex)
{
	sex_set& set = m_sets[sex % game::appearance_sex_count];
	if (set.loaded)
	{
		return;
	}
	const char* suffix = (sex % game::appearance_sex_count) == 1 ? "female" : "male";
	static_cast<void>(set.body.load_pak(m_target, m_sprites / std::format("body_{}.pak", suffix)));
	static_cast<void>(
		set.underwear.load_pak(m_target, m_sprites / std::format("underwear_{}.pak", suffix)));
	static_cast<void>(set.hair.load_pak(m_target, m_sprites / std::format("hair_{}.pak", suffix)));
	set.loaded = true;
}

void entity_renderer::draw(const game::entity& subject, int x, int y)
{
	const game::appearance& look = subject.look();
	ensure_loaded(look.sex);
	sex_set& set = m_sets[look.sex % game::appearance_sex_count];

	const auto action = static_cast<std::size_t>(subject.action());
	const std::size_t frame = subject.animation_frame();
	const appearance::appearance_tints tints = appearance::tints_for(look);

	set.body[action].draw_tinted(m_target, frame, x, y, tints.skin);
	set.underwear[action].draw_tinted(m_target, frame, x, y, tints.underwear);
	const std::size_t hair_sprite =
		(look.hair_style % game::appearance_hair_style_count) * game::entity_action_count + action;
	set.hair[hair_sprite].draw_tinted(m_target, frame, x, y, tints.hair);
}

} // namespace hb::client