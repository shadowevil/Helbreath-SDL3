#include "player_renderer.h"

#include "appearance_colors.h"
#include "asset_archives.h"
#include "renderer.h"

#include "shared/game/animation.h"     // direction_count (skip placeholder equipment sheets)
#include "shared/game/entity_action.h" // entity_action_count (player hair indexing)
#include "shared/game/item.h"          // equip_position (the worn-layer order)

#include <algorithm>
#include <array>
#include <format>
#include <vector>

namespace hb::client
{

	namespace game = hb::shared::game;

	namespace
	{
		// the on-character equipment layer order, drawn back-to-front so a held weapon / shield sits over the
		// body and armour: clothing/armour first, then the hands. Keyed by equip_position; an unlisted slot draws
		// last. Scaled x10 so a cape can slot at a half-step (see cape_over_body_rank). (The model paks already bake
		// the per-facing weapon side, so a fixed slot order reads correctly for the common cases.)
		int equip_layer_rank(int equip_position)
		{
			using ep = game::equip_position;
			switch (static_cast<ep>(equip_position))
			{
			case ep::back: return 0;        // cape (its real depth is facing-driven; see cape_over_body_rank)
			case ep::pants: return 10;
			case ep::leggings: return 20;   // boots
			case ep::body: return 30;       // chest armour
			case ep::arms: return 40;
			case ep::head: return 50;       // helm (over the hair)
			case ep::left_hand: return 60;  // shield / off-hand
			case ep::right_hand: return 70; // one-handed weapon
			case ep::two_hand: return 80;   // two-handed weapon / bow
			default: return 90;             // neck / fingers: no world overlay, drawn last if ever present
			}
		}

		// a cape's depth changes with facing, mirroring the original client's _cMantleDrawingOrder table (indexed
		// there by direction 1-8; our facing 0-7 equals that index minus one). Three phases:
		//   0 = BEHIND the body (drawn in the under-body pass; the body then occludes it) - facing the camera
		//   1 = OVER all other gear (frontmost) - facing away, the cape covers the back
		//   2 = above the head but below the hands - the side facings
		// N/NE/E show the back so the cape is frontmost; SE/S/SW face us so it hides behind the body; W/NW are sideways.
		constexpr int cape_phase_for_facing(std::uint8_t facing)
		{
			constexpr std::array<int, game::direction_count> phase{1, 1, 1, 0, 0, 0, 2, 2};
			return phase[facing % game::direction_count];
		}

		// true when the cape hides behind the body for this facing (phase 0), so the under-body pass draws it and the
		// over-body pass skips it.
		constexpr bool cape_behind_body(std::uint8_t facing)
		{
			return cape_phase_for_facing(facing) == 0;
		}

		// the over-body draw rank of a cape at this facing: frontmost (phase 1, over every rank) or just above the
		// head but below the hands (phase 2, between head=50 and left_hand=60). Phase-0 capes never reach here.
		constexpr int cape_over_body_rank(std::uint8_t facing)
		{
			return cape_phase_for_facing(facing) == 1 ? 1000 : 55;
		}

		// the main-hand WEAPON's per-facing depth, a direct port of the original's _cDrawingOrder
		// ({0,1,0,0,0,0,0,1,1} indexed by direction 1-8). Per our facing 0-7 that is {1,0,0,0,0,0,1,1}: the weapon
		// draws BEHIND the body at N (0), W (6) and NW (7) - the far-hand side at those facings, where drawing it over
		// the body makes the blade "show through" - and over the body everywhere else. The shield / off-hand keeps its
		// fixed over-body rank (the original tracked it separately).
		constexpr bool weapon_behind_body(std::uint8_t facing)
		{
			constexpr std::array<bool, game::direction_count> behind{true, false, false, false, false, false, true, true};
			return behind[facing % game::direction_count];
		}

		// The hair sheet slot for a look + action: hair sheets are laid out style-major, action-minor, so
		// style S at action A lives at S * entity_action_count + A. Named so both character-composite draws share it.
		std::size_t hair_slot(const game::appearance& look, std::size_t action)
		{
			return (look.hair_style % game::appearance_hair_style_count) * game::entity_action_count + action;
		}

		// the fully opaque alpha - the ordinary draw, and what every caller that is not fading a corpse passes
		constexpr std::uint8_t opaque_alpha = 255;
	} // namespace

	player_renderer::player_renderer(renderer& target, const asset_archives& archives)
		: m_target(target), m_archives(archives)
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
		const std::string body_prefix = std::format("sprites/body_{}", suffix);
		static_cast<void>(set.body.load_group(m_target, m_archives, body_prefix));
		static_cast<void>(
			set.underwear.load_group(m_target, m_archives, std::format("sprites/underwear_{}", suffix)));
		static_cast<void>(set.hair.load_group(m_target, m_archives, std::format("sprites/hair_{}", suffix)));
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
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		set.body_shadow.draw_silhouette(m_target, action, frame, x, y, tint, blend);
		// THE GEAR TOO, when the caller asked for it. Layer ORDER does not matter here and that is worth
		// saying, because the draw next door goes to some trouble over it: these stamps all carry the same
		// flat tint and land on the same buffer, so overlapping them in any sequence gives the identical
		// coverage. What the draw needs ranks for - which piece is seen on top - has no meaning for a
		// footprint. So every piece is stamped, including the ones the body hides at this facing: they still
		// occupy their own pixels, and a light passing that way is still stopped by them.
		if (worn.empty())
		{
			return;
		}
		const std::size_t item_sprite = worn_item_sprite(look, subject.action());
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
		// the same layered composite draw() makes, each layer keeping its own appearance colour but carrying
		// the fade in the tint's alpha (255 reproduces draw() exactly)
		draw_character_layers(set, action, look, [&](sprite& layer, const color& tint)
		                      { layer.draw_tinted(m_target, frame, x, y,
		                                          color{tint.r, tint.g, tint.b, alpha}); });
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
		const bool ok = pak->load_group(m_target, m_archives, "sprites/items/" + model);
		sprite_collection* raw = ok ? pak.get() : nullptr;
		m_equipment_paks.emplace(model, ok ? std::move(pak) : nullptr);
		return raw;
	}

	// true when this worn piece is a cape (back slot).
	namespace
	{
		bool is_cape(const equipped_visual& piece)
		{
			return static_cast<game::equip_position>(piece.equip_position) == game::equip_position::back;
		}
		// the main-hand weapon (one-handed or two-handed); the off-hand / shield (left_hand) is NOT a weapon here - it
		// keeps its fixed over-body rank, matching the original's separate shield handling.
		bool is_weapon(const equipped_visual& piece)
		{
			const auto pos = static_cast<game::equip_position>(piece.equip_position);
			return pos == game::equip_position::right_hand || pos == game::equip_position::two_hand;
		}
	} // namespace

	// draws one worn piece's model sheet at the shared body pose; a no-op for a model with no pak or no art for
	// this action. `item_sprite` is the (action, sex) sheet slot common to every piece.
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
		if (alpha == opaque_alpha)
		{
			sheet.draw(m_target, frame, x, y);
		}
		else
		{
			// a fading corpse: a white tint carries the fade and leaves the art's own colours alone
			sheet.draw_tinted(m_target, frame, x, y, color{255, 255, 255, alpha});
		}
		if (modulate != nullptr)
		{
			// THE SELF-COMPOSITE, immediately after this piece's own blit so the NEXT piece's opaque blit
			// covers both. The art is added back over itself in its own colours, scaled per channel - the
			// piece's highlights bloom, its dark folds stay dark, and it reads as lit from inside rather than
			// as painted. Deliberately NOT scaled by `alpha`: the gear can go faint, the sheen does not.
			sheet.draw_tinted_additive(m_target, frame, x, y, *modulate);
		}
	}

	std::vector<const equipped_visual*> player_renderer::over_body_order(std::span<const equipped_visual> worn,
	                                                                     std::uint8_t facing) const
	{
		// draw in slot layer order (a held weapon over the body); the input order is not guaranteed. A cape gets a
		// facing-dependent rank; a behind-the-body cape (phase 0) is skipped here (draw_equipment_under_body drew it).
		const auto piece_rank = [facing](const equipped_visual& p)
		{ return is_cape(p) ? cape_over_body_rank(facing) : equip_layer_rank(p.equip_position); };
		std::vector<const equipped_visual*> order;
		order.reserve(worn.size());
		for (const equipped_visual& piece : worn)
		{
			if (is_cape(piece) && cape_behind_body(facing))
			{
				continue; // hidden behind the body for this facing - already drawn under
			}
			if (is_weapon(piece) && weapon_behind_body(facing))
			{
				continue; // weapon behind the body at N/W/NW - already drawn under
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
		// THE SAME GROUP THE PAK CAME FROM. equipment_pak loads "sprites/items/<model>" and indexes sheets by
		// the group's own sprite index, and shadow_caster::load preserves that indexing - which is what lets a
		// piece be stamped by the very (item_sprite, frame) it is drawn by, with no second mapping to keep in
		// step. The alpha masks are resident; the white footprints are built lazily per (sheet, frame) and
		// memoized inside the caster, so a worn piece is scanned once per pose for the life of the client.
		auto caster = std::make_unique<shadow_caster>();
		const bool ok = caster->load(m_archives, "sprites/items/" + model);
		shadow_caster* raw = ok ? caster.get() : nullptr;
		m_equipment_silhouettes.emplace(model, ok ? std::move(caster) : nullptr);
		return raw;
	}

	void player_renderer::stamp_worn_piece(const equipped_visual& piece, std::size_t item_sprite,
	                                       std::size_t frame, int x, int y, const color& tint,
	                                       tint_blend blend)
	{
		// EVERY REJECTION HERE MIRRORS draw_worn_piece, and they have to stay mirrored: this stamp says "the
		// piece is here", so it must be absent exactly where the piece is. The pak is consulted for the
		// placeholder test rather than the caster because that is the test the DRAW makes - a slot with fewer
		// frames than the directions is an action this piece has no art for, and stamping it would put a
		// footprint under nothing.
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
		// the same (x, y) draw_worn_piece blits at - the bake keeps each frame's own pivot, so the footprint
		// lands on the art rather than near it
		silhouette->draw_silhouette(m_target, item_sprite, frame, x, y, tint, blend);
	}

	std::size_t player_renderer::worn_item_sprite(const game::appearance& look, std::uint8_t action_id) const
	{
		const int sex = look.sex % game::appearance_sex_count;
		const auto action = static_cast<std::size_t>(action_id);
		// the model paks lay each character action out as a sprite: 0-11 male, 12-23 female (recipe), so the slot
		// is action + sex*entity_action_count, and the frame is the SAME body animation frame.
		return action + (sex == 1 ? static_cast<std::size_t>(game::entity_action_count) : 0u);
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
		const bool cape_under = cape_behind_body(facing);
		const bool weapon_under = weapon_behind_body(facing);
		if (!cape_under && !weapon_under)
		{
			return; // nothing hides behind the body at this facing
		}
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual& piece : worn)
		{
			if ((is_cape(piece) && cape_under) || (is_weapon(piece) && weapon_under))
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
		// draw the same layered character additively in its own colors, at `alpha` intensity, so overlapping
		// trail copies brighten and the whole thing fades as alpha drops
		draw_character_layers(set, action, look, [&](sprite& layer, const color& tint)
		                      { layer.draw_tinted_additive(m_target, frame, x, y,
		                                                    color{tint.r, tint.g, tint.b, alpha}); });
	}

	namespace
	{
		// ONE LAYER'S ADDED COLOUR: the layer's own appearance tint scaled per channel by the status's modulate,
		// carrying the modulate's alpha as the intensity of the added pass. Multiplying by the appearance tint
		// rather than using the modulate alone is what makes this a SELF-composite: what gets added is the pixel
		// that was actually drawn (texel x appearance tint), biased, not a colour of the status's own choosing.
		[[nodiscard]] color modulated(const color& layer_tint, const color& modulate)
		{
			constexpr int full = 255;
			return color{static_cast<std::uint8_t>((static_cast<int>(layer_tint.r) * modulate.r) / full),
			             static_cast<std::uint8_t>((static_cast<int>(layer_tint.g) * modulate.g) / full),
			             static_cast<std::uint8_t>((static_cast<int>(layer_tint.b) * modulate.b) / full),
			             modulate.a};
		}
	} // namespace

	void player_renderer::draw_self_composite(const game::entity& subject, int x, int y, std::uint8_t alpha,
	                                          const color& modulate)
	{
		const game::appearance& look = subject.look();
		ensure_loaded(look.sex);
		sex_set& set = m_sets[look.sex % game::appearance_sex_count];
		const auto action = static_cast<std::size_t>(subject.action());
		const std::size_t frame = subject.animation_frame();
		// EXACTLY draw_with_alpha, PLUS the second blit, PER LAYER. The order matters and is the whole reason
		// this is not two loops: underwear draws over the body and hair over both, so a layer's sheen has to
		// be laid down before the layer above covers it. Two passes would have added the body's chest through
		// the underwear and the skull through the hair.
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
		// the SAME filter and the SAME rank order draw_equipment uses - over_body_order is shared so a piece
		// can never be treated at a facing where it is not drawn, or drawn in one order and treated in another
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
		const bool cape_under = cape_behind_body(facing);
		const bool weapon_under = weapon_behind_body(facing);
		if (!cape_under && !weapon_under)
		{
			return; // nothing hides behind the body at this facing
		}
		// The sheen laid here on the part of the piece the body then covers is WIPED by the body's own opaque
		// blit, which is exactly what should happen: only the sliver that pokes out past the body is on
		// screen, and only that sliver keeps it. Drawing this after the body instead would have put a ghost
		// of the blade across the character's chest.
		const std::size_t item_sprite = worn_item_sprite(look, action_id);
		for (const equipped_visual& piece : worn)
		{
			if ((is_cape(piece) && cape_under) || (is_weapon(piece) && weapon_under))
			{
				draw_worn_piece(piece, item_sprite, frame, x, y, alpha, &modulate);
			}
		}
	}

} // namespace hb::client
