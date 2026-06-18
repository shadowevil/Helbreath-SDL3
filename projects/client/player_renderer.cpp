#include "player_renderer.h"

#include "appearance_colors.h"
#include "renderer.h"

#include "shared/game/entity_action.h" // entity_action_count (player hair indexing)

#include <format>

namespace hb::client
{

namespace game = hb::shared::game;

player_renderer::player_renderer(renderer& target, const std::filesystem::path& asset_root)
	: m_target(target), m_sprites(asset_root / "sprites")
{
}

void player_renderer::ensure_loaded(std::uint8_t sex)
{
	sex_set& set = m_sets[sex % game::appearance_sex_count];
	if (set.loaded)
	{
		return;
	}
	const char* suffix = (sex % game::appearance_sex_count) == 1 ? "female" : "male";
	const std::filesystem::path body_pak = m_sprites / std::format("body_{}.pak", suffix);
	static_cast<void>(set.body.load_pak(m_target, body_pak));
	static_cast<void>(
		set.underwear.load_pak(m_target, m_sprites / std::format("underwear_{}.pak", suffix)));
	static_cast<void>(set.hair.load_pak(m_target, m_sprites / std::format("hair_{}.pak", suffix)));
	// the body shadows project from the SAME body pak, so they index by the same (action, frame)
	static_cast<void>(set.body_shadow.load(body_pak));
	set.loaded = true;
}

void player_renderer::draw_shadow(const game::entity& subject, int x, int y, shadow_mode mode)
{
	if (mode == shadow_mode::off)
	{
		return;
	}
	const game::appearance& look = subject.look();
	ensure_loaded(look.sex);
	sex_set& set = m_sets[look.sex % game::appearance_sex_count];
	const auto action = static_cast<std::size_t>(subject.action());
	const std::size_t frame = subject.animation_frame();
	set.body_shadow.draw(m_target, mode, action, frame, x, y);
}

void player_renderer::draw(const game::entity& subject, int x, int y)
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

void player_renderer::draw_ghost(const game::appearance& look, std::uint8_t action_id, std::size_t frame,
                                 int x, int y, std::uint8_t alpha)
{
	ensure_loaded(look.sex);
	sex_set& set = m_sets[look.sex % game::appearance_sex_count];
	const auto action = static_cast<std::size_t>(action_id);
	const appearance::appearance_tints tints = appearance::tints_for(look);
	// draw the same layered character additively in its own colors, at `alpha` intensity, so overlapping
	// trail copies brighten and the whole thing fades as alpha drops
	const auto faded = [alpha](const color& c) { return color{c.r, c.g, c.b, alpha}; };
	set.body[action].draw_tinted_additive(m_target, frame, x, y, faded(tints.skin));
	set.underwear[action].draw_tinted_additive(m_target, frame, x, y, faded(tints.underwear));
	const std::size_t hair_sprite =
		(look.hair_style % game::appearance_hair_style_count) * game::entity_action_count + action;
	set.hair[hair_sprite].draw_tinted_additive(m_target, frame, x, y, faded(tints.hair));
}

} // namespace hb::client
