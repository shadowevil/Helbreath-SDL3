#include "player_renderer.h"

#include "appearance_colors.h"
#include "renderer.h"

#include "shared/game/animation.h"     // direction_count (skip placeholder equipment sheets)
#include "shared/game/entity_action.h" // entity_action_count (player hair indexing)
#include "shared/game/item.h"          // equip_position (the worn-layer order)

#include <algorithm>
#include <format>
#include <vector>

namespace hb::client
{

namespace game = hb::shared::game;

namespace
{
// the on-character equipment layer order, drawn back-to-front so a held weapon / shield sits over the
// body and armour: clothing/armour first, then the hands. Keyed by equip_position; an unlisted slot draws
// last. (The original's exact per-direction sub-order is undocumented; the model paks already bake the
// per-facing weapon side, so a fixed slot order reads correctly for the common cases.)
int equip_layer_rank(int equip_position)
{
	using ep = game::equip_position;
	switch (static_cast<ep>(equip_position))
	{
	case ep::back: return 0;       // cape
	case ep::pants: return 1;
	case ep::leggings: return 2;   // boots
	case ep::body: return 3;       // chest armour
	case ep::arms: return 4;
	case ep::head: return 5;       // helm (over the hair)
	case ep::left_hand: return 6;  // shield / off-hand
	case ep::right_hand: return 7; // one-handed weapon
	case ep::two_hand: return 8;   // two-handed weapon / bow
	default: return 9;             // neck / fingers: no world overlay, drawn last if ever present
	}
}
} // namespace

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

sprite_collection* player_renderer::equipment_pak(const std::string& model)
{
	if (model.empty())
	{
		return nullptr;
	}
	const auto found = m_equipment_paks.find(model);
	if (found != m_equipment_paks.end())
	{
		return found->second.get(); // may be nullptr (a model with no pak, cached so we never retry)
	}
	auto pak = std::make_unique<sprite_collection>(model);
	const bool ok = pak->load_pak(m_target, m_sprites / "items" / (model + ".pak"));
	sprite_collection* raw = ok ? pak.get() : nullptr;
	m_equipment_paks.emplace(model, ok ? std::move(pak) : nullptr);
	return raw;
}

void player_renderer::draw_equipment(const game::appearance& look, std::span<const equipped_visual> worn,
                                     std::uint8_t action_id, std::size_t frame, int x, int y)
{
	if (worn.empty())
	{
		return;
	}
	const int sex = look.sex % game::appearance_sex_count;
	const auto action = static_cast<std::size_t>(action_id);
	// the model paks lay each character action out as a sprite: 0-11 male, 12-23 female (recipe), so the slot
	// is action + sex*entity_action_count, and the frame is the SAME body animation frame.
	const std::size_t item_sprite =
		action + (sex == 1 ? static_cast<std::size_t>(game::entity_action_count) : 0u);

	// draw in slot layer order (a held weapon over the body); the input order is not guaranteed.
	std::vector<const equipped_visual*> order;
	order.reserve(worn.size());
	for (const equipped_visual& piece : worn)
	{
		order.push_back(&piece);
	}
	std::sort(order.begin(), order.end(), [](const equipped_visual* a, const equipped_visual* b)
	          { return equip_layer_rank(a->equip_position) < equip_layer_rank(b->equip_position); });

	for (const equipped_visual* piece : order)
	{
		sprite_collection* pak = equipment_pak(piece->model);
		if (pak == nullptr || item_sprite >= pak->slot_count())
		{
			continue;
		}
		sprite& sheet = (*pak)[item_sprite];
		// a placeholder slot (a single tiny frame) means this action has no art for the piece - skip it
		if (sheet.get_frame_count() < game::direction_count)
		{
			continue;
		}
		sheet.draw(m_target, frame, x, y);
	}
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
