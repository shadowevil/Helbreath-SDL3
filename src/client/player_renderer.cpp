#include "player_renderer.h"

#include "appearance_colors.h"
#include "asset_archives.h"
#include "item_art.h"     // tint_for - a worn piece's tint (HB-0475)
#include "item_catalog.h" // model_group_prefix - where an item's worn sheets live
#include "renderer.h"

#include "shared/game/animation.h"     // direction_count (skip placeholder equipment sheets)
#include "shared/game/entity_action.h" // entity_action_count (player hair indexing)
#include "shared/game/item.h"          // equip_position (the worn-layer order)

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace hb::client
{

	namespace game = hb::shared::game;

	player_renderer::player_renderer(renderer& target, const asset_archives& archives)
		: m_target(target), m_archives(archives)
	{
	}

	// Back-to-front over-body order: clothing and armour first, then the hands; an unlisted slot draws last.
	int player_renderer::equip_layer_rank(int equip_position)
	{
		using ep = game::equip_position;
		switch (static_cast<ep>(equip_position))
		{
		case ep::back:
			return 0; // cape (its real depth is facing-driven; see cape_over_body_rank)
		case ep::pants:
			return 10;
		case ep::feet:
			return 20; // boots
		case ep::under_armor:
			return 25; // shirt / hauberk: under the chest armour and robes
		case ep::body:
		case ep::full_body:
			return 30; // chest armour / body suit
		case ep::head:
			return 50; // helm (over the hair)
		case ep::left_hand:
			return 60; // shield / off-hand
		case ep::right_hand:
			return 70; // one-handed weapon
		case ep::two_hand:
			return 80; // two-handed weapon
		case ep::bow:
			return 60; // bow: held in the left hand, so it shares the shield's depth
		default:
			return 90; // neck / fingers: no world overlay, drawn last if ever present
		}
	}

	bool player_renderer::is_cape(const equipped_visual& piece)
	{
		return static_cast<game::equip_position>(piece.equip_position) == game::equip_position::back;
	}

	bool player_renderer::is_weapon(const equipped_visual& piece)
	{
		const auto pos = static_cast<game::equip_position>(piece.equip_position);
		return pos == game::equip_position::right_hand || pos == game::equip_position::two_hand;
	}

	bool player_renderer::is_bow(const equipped_visual& piece)
	{
		return static_cast<game::equip_position>(piece.equip_position) == game::equip_position::bow;
	}

	bool player_renderer::piece_behind_body(const equipped_visual& piece, std::uint8_t facing)
	{
		return (is_cape(piece) && cape_behind_body(facing)) || (is_weapon(piece) && weapon_behind_body(facing)) ||
		       (is_bow(piece) && bow_behind_body(facing));
	}

	std::size_t player_renderer::hair_slot(const game::appearance& look, std::size_t action)
	{
		return (look.hair_style % game::appearance_hair_style_count) * game::entity_action_count + action;
	}

	// Multiplying by the appearance tint is what makes this a SELF-composite: it adds the pixel actually drawn.
	color player_renderer::modulated(const color& layer_tint, const color& modulate)
	{
		constexpr int full = 255;
		return color{static_cast<std::uint8_t>((static_cast<int>(layer_tint.r) * modulate.r) / full),
		             static_cast<std::uint8_t>((static_cast<int>(layer_tint.g) * modulate.g) / full),
		             static_cast<std::uint8_t>((static_cast<int>(layer_tint.b) * modulate.b) / full),
		             modulate.a};
	}

	void player_renderer::ensure_loaded(std::uint8_t sex)
	{
		sex_set& set = m_sets[sex % game::appearance_sex_count];
		if (set.loaded)
		{
			return;
		}
		const bool female = (sex % game::appearance_sex_count) == player_female_sex;
		const std::string_view body_prefix = female ? player_body_group_female : player_body_group_male;
		static_cast<void>(set.body.load_group(m_target, m_archives, body_prefix));
		static_cast<void>(
			set.underwear.load_group(m_target, m_archives, female ? underwear_group_female : underwear_group_male));
		static_cast<void>(set.hair.load_group(m_target, m_archives, female ? hair_group_female : hair_group_male));
		// the body shadows project from the SAME body group, so they index by the same (action, frame)
		static_cast<void>(set.body_shadow.load(m_archives, body_prefix));
		set.loaded = true;
	}

	void player_renderer::draw_shadow(const game::entity& subject, int x, int y, shadow_mode mode,
	                                  const shadow_projection& projection)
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
		set.body_shadow.draw(m_target, mode, action, frame, x, y, projection);
	}

	void player_renderer::draw_silhouette(const game::entity& subject, std::span<const equipped_visual> worn,
	                                      int x, int y, const color& tint, tint_blend blend)
	{
		draw_pose_silhouette(subject.look(), subject.action(), subject.animation_frame(), worn, x, y, tint, blend);
	}

	void player_renderer::draw_pose_silhouette(const game::appearance& look, std::uint8_t action_id,
	                                           std::size_t frame, std::span<const equipped_visual> worn, int x, int y,
	                                           const color& tint, tint_blend blend)
	{
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		set.body_shadow.draw_silhouette(m_target, static_cast<std::size_t>(action_id), frame, x, y, tint, blend);
		// flat-tinted stamps give the same coverage in any order, so every piece is stamped, hidden or not
		if (worn.empty())
		{
			return;
		}
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual& piece : worn)
		{
			stamp_worn_piece(piece, item_sprite, frame, x, y, tint, blend);
		}
	}

	template <typename blit_fn>
	void player_renderer::draw_character_layers(sex_set& set, std::size_t action, const game::appearance& look,
	                                            const blit_fn& blit)
	{
		const appearance::appearance_tints tints = appearance::tints_for(look);
		blit(set.body[action], tints.skin);
		blit(set.underwear[action], tints.underwear);
		blit(set.hair[hair_slot(look, action)], tints.hair);
	}

	void player_renderer::draw_faded_layers(sex_set& set, std::size_t action, const game::appearance& look,
	                                        std::size_t frame, int x, int y, std::uint8_t alpha, tinted_blit blit)
	{
		draw_character_layers(set, action, look, [&](sprite& layer, const color& tint)
		                      { (layer.*blit)(m_target, frame, x, y, color{tint.r, tint.g, tint.b, alpha}); });
	}

	void player_renderer::draw(const game::entity& subject, int x, int y)
	{
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];

		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		draw_character_layers(set, action, look, [&](sprite& layer, const color& tint)
		                      { layer.draw_tinted(m_target, frame, x, y, tint); });
	}

	void player_renderer::draw_with_alpha(const game::entity& subject, int x, int y, std::uint8_t alpha)
	{
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];

		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		// the fade rides each layer's alpha (255 reproduces draw())
		draw_faded_layers(set, action, look, frame, x, y, alpha, &sprite::draw_tinted);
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
		// pixels kept on the CPU: a tinted piece (HB-0475) recolors its frames from them
		const bool ok = pak->load_group(m_target, m_archives, std::string(item_catalog::model_group_prefix) + model, 0,
		                                false, sprite_collection::native_render_density, ui_smoothing::never, true);
		sprite_collection* raw = ok ? pak.get() : nullptr;
		m_equipment_paks.emplace(model, ok ? std::move(pak) : nullptr);
		return raw;
	}

	void player_renderer::draw_worn_piece(const equipped_visual& piece, std::size_t item_sprite, std::size_t frame,
	                                      int x, int y, std::uint8_t alpha, const color* modulate)
	{
		sprite_collection* pak = equipment_pak(piece.model);
		if (pak == nullptr || item_sprite >= pak->slot_count())
		{
			return;
		}
		sprite& sheet = (*pak)[item_sprite];
		// a placeholder slot (a single tiny frame) means this action has no art for the piece - skip it
		if (sheet.get_frame_count() < game::direction_count)
		{
			return;
		}
		// HB-0475: a tinted piece draws its recolored frame (the same blend as its icons; no mask = the whole piece)
		sprite* art = &sheet;
		std::size_t art_frame = frame;
		if (const std::optional<color> tint = item_art::tint_for(piece.display_id, piece.color_id); tint.has_value())
		{
			if (sprite* tinted = sheet.recolored(m_target, frame, sheet, sprite::no_mask, *tint); tinted != nullptr)
			{
				art = tinted;
				art_frame = 0;
			}
		}
		if (alpha == entity_opaque_alpha)
		{
			art->draw(m_target, art_frame, x, y);
		}
		else
		{
			art->draw_tinted(m_target, art_frame, x, y, untinted_fade(alpha));
		}
		if (modulate != nullptr)
		{
			// right after this piece, so the next piece's opaque blit covers it; deliberately not scaled by alpha
			art->draw_tinted_additive(m_target, art_frame, x, y, *modulate);
		}
	}

	std::vector<const equipped_visual*> player_renderer::over_body_order(std::span<const equipped_visual> worn,
	                                                                     std::uint8_t facing) const
	{
		const auto piece_rank = [facing](const equipped_visual& p)
		{ return is_cape(p) ? cape_over_body_rank(facing) : equip_layer_rank(p.equip_position); };
		std::vector<const equipped_visual*> order;
		order.reserve(worn.size());
		for (const equipped_visual& piece : worn)
		{
			if (piece_behind_body(piece, facing))
			{
				continue; // hidden behind the body for this facing - already drawn under
			}
			order.push_back(&piece);
		}
		std::sort(order.begin(), order.end(), [&](const equipped_visual* a, const equipped_visual* b)
		          { return piece_rank(*a) < piece_rank(*b); });
		return order;
	}

	shadow_caster* player_renderer::equipment_silhouette(const std::string& model)
	{
		if (model.empty())
		{
			return nullptr;
		}
		const auto found = m_equipment_silhouettes.find(model);
		if (found != m_equipment_silhouettes.end())
		{
			return found->second.get(); // may be nullptr (no art for this model, cached so we never retry)
		}
		// the pak's own group keeps the pak's indexing, so a piece is stamped by the (sheet, frame) it is drawn by
		auto caster = std::make_unique<shadow_caster>();
		const bool ok = caster->load(m_archives, std::string(item_catalog::model_group_prefix) + model);
		shadow_caster* raw = ok ? caster.get() : nullptr;
		m_equipment_silhouettes.emplace(model, ok ? std::move(caster) : nullptr);
		return raw;
	}

	void player_renderer::stamp_worn_piece(const equipped_visual& piece, std::size_t item_sprite,
	                                       std::size_t frame, int x, int y, const color& tint,
	                                       tint_blend blend)
	{
		// every rejection mirrors draw_worn_piece, using the pak's placeholder test as the draw does
		sprite_collection* pak = equipment_pak(piece.model);
		if (pak == nullptr || item_sprite >= pak->slot_count())
		{
			return;
		}
		if ((*pak)[item_sprite].get_frame_count() < game::direction_count)
		{
			return;
		}
		shadow_caster* silhouette = equipment_silhouette(piece.model);
		if (silhouette == nullptr)
		{
			return;
		}
		// the same (x, y) draw_worn_piece blits at; the bake keeps each frame's own pivot
		silhouette->draw_silhouette(m_target, item_sprite, frame, x, y, tint, blend);
	}

	std::size_t player_renderer::worn_item_sprite(const game::appearance& look, std::uint8_t action_id) const
	{
		const int sex = look.sex % game::appearance_sex_count;
		const auto action = static_cast<std::size_t>(action_id);
		// the model paks lay out male actions first, then female, so the slot is action + sex * action count
		return action + (sex == player_female_sex ? static_cast<std::size_t>(game::entity_action_count) : 0u);
	}

	void player_renderer::draw_equipment_under_body(const game::appearance& look,
	                                                std::span<const equipped_visual> worn, std::uint8_t action_id,
	                                                std::size_t frame, int x, int y, std::uint8_t facing,
	                                                std::uint8_t alpha)
	{
		if (worn.empty())
		{
			return;
		}
		if (!any_behind_body(facing))
		{
			return; // nothing hides behind the body at this facing
		}
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual& piece : worn)
		{
			if (piece_behind_body(piece, facing))
			{
				draw_worn_piece(piece, item_sprite, frame, x, y, alpha);
			}
		}
	}

	void player_renderer::draw_equipment(const game::appearance& look, std::span<const equipped_visual> worn,
	                                     std::uint8_t action_id, std::size_t frame, int x, int y,
	                                     std::uint8_t facing, std::uint8_t alpha)
	{
		if (worn.empty())
		{
			return;
		}
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual* piece : over_body_order(worn, facing))
		{
			draw_worn_piece(*piece, item_sprite, frame, x, y, alpha);
		}
	}

	void player_renderer::draw_ghost(const game::appearance& look, std::uint8_t action_id, std::size_t frame,
	                                 int x, int y, std::uint8_t alpha)
	{
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(action_id);
		// additive, so overlapping trail copies brighten and the whole fades as alpha drops
		draw_faded_layers(set, action, look, frame, x, y, alpha, &sprite::draw_tinted_additive);
	}

	void player_renderer::draw_self_composite(const game::entity& subject, int x, int y, std::uint8_t alpha,
	                                          const color& modulate)
	{
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		// per layer, not two loops: each layer's sheen must land before the layer above covers it
		draw_character_layers(set, action, look, [&](sprite& layer, const color& tint)
		{
			layer.draw_tinted(m_target, frame, x, y, color{tint.r, tint.g, tint.b, alpha});
			layer.draw_tinted_additive(m_target, frame, x, y, modulated(tint, modulate));
		});
	}

	void player_renderer::draw_equipment_self_composite(const game::appearance& look,
	                                                    std::span<const equipped_visual> worn,
	                                                    std::uint8_t action_id, std::size_t frame, int x, int y,
	                                                    std::uint8_t facing, std::uint8_t alpha,
	                                                    const color& modulate)
	{
		if (worn.empty())
		{
			return;
		}
		// the same filter and rank order as draw_equipment (over_body_order is shared)
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual* piece : over_body_order(worn, facing))
		{
			draw_worn_piece(*piece, item_sprite, frame, x, y, alpha, &modulate);
		}
	}

	void player_renderer::draw_equipment_under_body_self_composite(const game::appearance& look,
	                                                               std::span<const equipped_visual> worn,
	                                                               std::uint8_t action_id, std::size_t frame,
	                                                               int x, int y, std::uint8_t facing,
	                                                               std::uint8_t alpha, const color& modulate)
	{
		if (worn.empty())
		{
			return;
		}
		if (!any_behind_body(facing))
		{
			return; // nothing hides behind the body at this facing
		}
		// the body's opaque blit then wipes the sheen it covers; only the sliver poking past it keeps one
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual& piece : worn)
		{
			if (piece_behind_body(piece, facing))
			{
				draw_worn_piece(piece, item_sprite, frame, x, y, alpha, &modulate);
			}
		}
	}

} // namespace hb::client
